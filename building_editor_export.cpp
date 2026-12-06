#include "building_editor_export.h"

#include "tesmio_api.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <limits>
#include <string>
#include <vector>

namespace live_ui::building_editor_export {
namespace {

using Byte = unsigned char;
constexpr std::size_t ownerRva = 0x9e0360, buildMeshRva = 0x0d4450;
constexpr std::size_t customMesh = 0x1f0, exported = 0x1f1, projectName = 0x5b8, meshPointer = 0x7d8;
constexpr std::size_t meshCount = 0x44, meshReady = 0x8d, meshParts = 0x58, partStride = 0xf8;
constexpr std::size_t objectTemplate = 0xe0, objectKind = 0x20, objectPosition = 0x88;
constexpr std::size_t lightColor = 0xe8, lightOn = 0xf4, lightSize = 0xf8;
constexpr unsigned lightKind = 0x18;

template<class T> T read(const void* pointer, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const Byte*>(pointer) + offset, sizeof value);
    return value;
}

template<std::size_t N> bool bytesAt(const TsmHost* host, std::size_t rva, const Byte (&bytes)[N])
{
    return rva < host->exeSize && N <= host->exeSize - rva && std::memcmp(host->exeBase + rva, bytes, N) == 0;
}

struct Float3 {
    float x, y, z;

    bool finite() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
};

struct Light {
    Float3 position;
    Float3 color;
    float size;
    bool alwaysOn;
};

std::wstring projectDirectory(const TsmHost* host, const void* editor)
{
    const auto* name = read<const wchar_t*>(editor, projectName);
    constexpr std::size_t nameLimit = 256;
    if (!host->readablePtr(name, nameLimit * sizeof(wchar_t))) return {};
    const auto* end = std::wmemchr(name, L'\0', nameLimit);
    if (!end || end == name) return {};
    const std::wstring project(name, end);
    if (project.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos || project.back() == L'.' || project.back() == L' ')
        return {};

    constexpr wchar_t relative[] = L"media_soviet\\buildingeditor\\userbuildings\\";
    const auto directory = relative + project;
    const DWORD attributes = GetFileAttributesW(directory.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return {};
    return directory;
}

bool collectLights(const TsmHost* host, const void* editor, std::vector<Light>& lights)
{
    const auto begin = read<std::uintptr_t>(editor, 0), end = read<std::uintptr_t>(editor, 8);
    if (begin == end) return true;
    if (!begin || end < begin || (end - begin) % sizeof(void*) || (end - begin) / sizeof(void*) > 65536 ||
        !host->readablePtr(reinterpret_cast<const void*>(begin), end - begin)) return false;

    for (auto address = begin; address < end; address += sizeof(void*)) {
        const auto* object = read<const void*>(reinterpret_cast<const void*>(address), 0);
        if (!host->readablePtr(object, objectTemplate + sizeof(void*))) return false;
        const auto* descriptor = read<const void*>(object, objectTemplate);
        if (!host->readablePtr(descriptor, objectKind + sizeof(unsigned))) return false;
        if (read<unsigned>(descriptor, objectKind) != lightKind) continue;
        if (!host->readablePtr(object, lightSize + sizeof(float))) return false;
        const Light light{read<Float3>(object, objectPosition), read<Float3>(object, lightColor),
                          read<float>(object, lightSize), read<float>(object, lightOn) != 0.f};
        if (!light.position.finite() || !light.color.finite() || !std::isfinite(light.size)) return false;
        lights.push_back(light);
    }
    return true;
}

bool debrisCount(const TsmHost* host, const void* mesh, int& debris)
{
    if (!host->readablePtr(mesh, meshParts + sizeof(void*))) return false;
    const auto count = read<unsigned>(mesh, meshCount);
    const auto* parts = read<const Byte*>(mesh, meshParts);
    if (count > 65536 || (count && !host->readablePtr(parts, count * partStride))) return false;
    float volume = 0.f;
    for (unsigned index = 0; index < count; ++index) {
        const auto* part = parts + index * partStride;
        const auto low = read<Float3>(part, 0xcc), high = read<Float3>(part, 0xd8);
        volume += (high.y - low.y) * (high.x - low.x) * (high.z - low.z);
    }
    const float countForVolume = volume / 1000.f;
    if (!std::isfinite(countForVolume) || countForVolume < std::numeric_limits<int>::min() ||
        double(countForVolume) > std::numeric_limits<int>::max()) return false;
    debris = static_cast<int>(countForVolume);
    return true;
}

void writeLight(FILE* file, const Light& light, double& precedingRed)
{
    const auto [x, y, z] = light.position;
    const auto [red, green, blue] = light.color;
    if (!red && !green && !blue) {
        if (light.alwaysOn) {
            std::fprintf(file, "LIGHT %.4f %.4f %.4f %.0f\n", x, y, z, light.size);
        } else {
            // Stock writes a 32-bit 1 into the low half of the previous red argument.
            std::uint64_t redBytes = 0;
            std::memcpy(&redBytes, &precedingRed, sizeof redBytes);
            redBytes = (redBytes & 0xffffffff00000000ull) | 1;
            std::memcpy(&precedingRed, &redBytes, sizeof precedingRed);
            std::fprintf(file, "LIGHT_RGB_BLICK %.4f %.4f %.4f %.0f %.4f %.4f %.4f\n",
                         x, y, z, light.size, precedingRed, 1.0, double(0.55f));
        }
        return;
    }
    precedingRed = red;
    std::fprintf(file, light.alwaysOn ? "LIGHT_RGB %.4f %.4f %.4f %.0f %.4f %.4f %.4f\n" :
                     "LIGHT_RGB_BLICK %.4f %.4f %.4f %.0f %.4f %.4f %.4f\n",
                 x, y, z, light.size, red, green, blue);
}

void renderConfig(FILE* file, bool custom, int debris, const std::vector<Light>& lights)
{
    std::fputs("$TYPE_WORKSHOP\n", file);
    std::fputs(custom ? "MODEL custom.nmf\nMATERIAL custom.mtl\nMATERIALEMISSIVE custom_e.mtl\n" :
                        "MODEL final.nmf\nMATERIAL final.mtl\nMATERIALEMISSIVE final_e.mtl\n", file);
    std::fputs("LIFE 3800.0\nEXPLOSION_GROUP 0\nDERBIS_FALLING_FX buildingfall1 1.000000\n"
               "DERBIS_FALLED_FX buildingfall2 1.400000\nDERBIS_FALLED_SFX collapse\n", file);
    std::fprintf(file, "DERBIS_NUM %d\n", debris);
    std::fputs("DERBIS_FALLING_FX_MAXTIME 3.000000\nDERBIS_SCALE 1.400000\n"
               "DERBIS_MESH buildings/buildingwreck1.nmf buildings/buildingwreck.mtl\n"
               "DERBIS_MESH buildings/buildingwreck2.nmf buildings/buildingwreck.mtl\n"
               "DERBIS_MESH buildings/buildingwreck3.nmf buildings/buildingwreck.mtl\n", file);
    double precedingRed = 0.0;
    for (const auto& light : lights) writeLight(file, light, precedingRed);
    std::fputs("END", file);
}

bool exportProject(const TsmHost* host, void* editor, const std::wstring& directory, const std::wstring& path)
{
    const bool custom = read<Byte>(editor, customMesh) != 0;
    auto* mesh = read<void*>(editor, meshPointer);
    if (!custom && (!host->readablePtr(mesh, meshReady + 1) || !read<Byte>(mesh, meshReady))) {
        reinterpret_cast<void (*)(void*, bool)>(host->exeBase + buildMeshRva)(editor, false);
        mesh = read<void*>(editor, meshPointer);
    }

    int debris = 0;
    std::vector<Light> lights;
    if (!debrisCount(host, mesh, debris) || !collectLights(host, editor, lights)) return false;

    wchar_t temporary[MAX_PATH]{};
    if (!GetTempFileNameW(directory.c_str(), L"rpe", 0, temporary)) return false;
    auto* output = _wfopen(temporary, L"wt");
    bool complete = false;
    if (output) {
        renderConfig(output, custom, debris, lights);
        const bool flushed = std::fflush(output) == 0 && !std::ferror(output);
        complete = std::fclose(output) == 0 && flushed;
    }
    if (complete && MoveFileExW(temporary, path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temporary);
    return false;
}

} // namespace

bool available(const TsmHost* host)
{
    constexpr Byte prepare[]{0x33,0xd2,0x48,0x8b,0xce,0xe8,0x2d,0xd7,0xfe,0xff,0xc6,0x86,0xf1,0x01,0x00,0x00,0x01};
    constexpr Byte buildMesh[]{0x48,0x8b,0xc4,0x55,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57};
    constexpr Byte meshBounds[]{0x48,0x69,0xc8,0xf8,0x00,0x00,0x00,0x48,0x8b,0x42,0x58,0x4c,0x8d,0x80,0xcc,0x00,0x00,0x00};
    constexpr Byte lightKindSite[]{0x48,0x8b,0x81,0xe0,0x00,0x00,0x00,0x83,0x78,0x20,0x18};
    constexpr Byte removeFlag[]{0x44,0x88,0xae,0xf1,0x01,0x00,0x00,0x4c,0x8b,0x86,0xb8,0x05,0x00,0x00};
    return host && host->exeBase && host->readablePtr && host->exeSize > ownerRva + sizeof(void*) &&
           bytesAt(host, 0x0e6d19, prepare) && bytesAt(host, buildMeshRva, buildMesh) &&
           bytesAt(host, 0x0e6e42, meshBounds) && bytesAt(host, 0x0e6f37, lightKindSite) &&
           bytesAt(host, 0x0e72c0, removeFlag);
}

bool included(const void* editor)
{
    return read<Byte>(editor, exported) != 0;
}

bool setIncluded(const TsmHost* host, void* editor, bool include)
{
    if (!host->readablePtr(editor, meshPointer + sizeof(void*)) || read<void*>(host->exeBase, ownerRva) != editor)
        return false;
    if (included(editor) == include) return true;
    const auto directory = projectDirectory(host, editor);
    if (directory.empty()) return false;
    const auto path = directory + L"\\renderconfig.ini";
    const bool success = include ? exportProject(host, editor, directory, path) :
                                   DeleteFileW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
    if (success) static_cast<Byte*>(editor)[exported] = include ? 1 : 0;
    return success;
}

} // namespace live_ui::building_editor_export
