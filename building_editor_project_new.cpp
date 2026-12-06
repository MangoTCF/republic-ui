#include "building_editor_project_new.h"

#include "tesmio_api.h"

#include <windows.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <unordered_set>

namespace live_ui::building_editor_project_new {
namespace {

using Byte = unsigned char;
using Release = void (*)(void*, std::size_t);
using DeleteObject = void* (*)(void*, unsigned);
using Destroy = void (*)(void*);
using Reload = int (*)(void*);
using CreateLight = void (*)(void*, void*);
using LoadLight = int (*)(void*, const char*, bool);

constexpr std::size_t editorOwnerRva = 0x9e0360, middlepointRva = 0xa34d90;
constexpr std::size_t lightDestroyRva = 0x8b12d0, lightCreateRva = 0x8b12e0, lightLoadRva = 0x8b12d8;
constexpr std::size_t dayWeatherRva = 0x8cc008, defaultNameRva = 0x8cc188, defaultPartNameRva = 0x8cc198;
constexpr std::size_t materialReloadRva = 0x8b1bd0, meshDestroyRva = 0x8b1bd8;
constexpr std::size_t copyNameRva = 0x0a8300, allocateRva = 0x890c14, releaseRva = 0x890c04;
constexpr std::size_t addPhaseRva = 0x0cd480, destroyPhaseRva = 0x0cb960, clearStorageRva = 0x0c8cf0;
constexpr std::size_t pushPointerRva = 0x020c00, constructPartRva = 0x0a8ae0, releasePartRva = 0x0b1980;

constexpr std::size_t scene = 0, parts = 0x30, selectedPart = 0x4c, weather = 0x144;
constexpr std::size_t pickedElement = 0x1c8, highlights = 0x1d8, connectionAreas = 0x208, connectionRoutes = 0x220;
constexpr std::size_t customMesh = 0x1f0, exported = 0x1f1, phases = 0x330, phaseField = 0x378;
constexpr std::size_t signPosition = 0x3a8, signEnd = 0x3b4, signEnabled = 0x3c0;
constexpr std::size_t activeEmitters = 0x560, name = 0x5b0, savedName = 0x5b8;
constexpr std::size_t storage = 0x778, mesh = 0x7d8, formSelection = 0x7e0, confirmNew = 0x7ec;
constexpr std::size_t lighting = 0xad8, lightingSize = 0x270, material = 0x190;
constexpr std::array resourceLists{0x648u, 0x678u, 0x660u, 0x690u};
constexpr std::size_t maxRecords = 1u << 20;

template<class T> T read(const void* ptr, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const Byte*>(ptr) + offset, sizeof value);
    return value;
}

template<class T> void write(void* ptr, std::size_t offset, const T& value)
{
    std::memcpy(static_cast<Byte*>(ptr) + offset, &value, sizeof value);
}

template<class Fn> Fn entry(const TsmHost* host, std::size_t rva)
{
    return reinterpret_cast<Fn>(host->exeBase + rva);
}

template<std::size_t Size> bool bytesAt(const TsmHost* host, std::size_t rva, const Byte (&bytes)[Size])
{
    return rva < host->exeSize && Size <= host->exeSize - rva &&
           std::memcmp(host->exeBase + rva, bytes, Size) == 0;
}

bool hasProtection(const void* address, std::size_t bytes, DWORD protection)
{
    MEMORY_BASIC_INFORMATION memory{};
    if (!address || !VirtualQuery(address, &memory, sizeof memory) || memory.State != MEM_COMMIT ||
        (memory.Protect & PAGE_GUARD) || !(memory.Protect & protection)) return false;
    const auto offset = reinterpret_cast<std::uintptr_t>(address) - reinterpret_cast<std::uintptr_t>(memory.BaseAddress);
    return offset < memory.RegionSize && bytes <= memory.RegionSize - offset;
}

bool writable(const void* address, std::size_t bytes)
{
    return hasProtection(address, bytes, PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
}

bool executable(const void* address)
{
    return hasProtection(address, 1, PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
}

struct List {
    Byte* first = nullptr;
    std::size_t count = 0;
    bool valid = false;
};

List list(const TsmHost* host, const void* owner, std::size_t offset, std::size_t stride = sizeof(void*))
{
    const auto first = read<std::uintptr_t>(owner, offset);
    const auto end = read<std::uintptr_t>(owner, offset + 8);
    const auto limit = read<std::uintptr_t>(owner, offset + 16);
    if (end < first || limit < end || (limit && !first) || (end - first) % stride ||
        (limit - first) % stride || (limit - first) / stride > maxRecords) return {};
    auto* data = reinterpret_cast<Byte*>(first);
    if (limit != first && !host->readablePtr(data, limit - first)) return {};
    return {data, (end - first) / stride, true};
}

DeleteObject deletingDestructor(const void* object)
{
    return read<DeleteObject>(read<const void*>(object, 0), 0x18);
}

bool validateOwnedObjects(const TsmHost* host, const List& objects, std::unordered_set<const void*>& owners)
{
    for (std::size_t index = 0; index < objects.count; ++index) {
        const auto* object = read<const void*>(objects.first, index * 8);
        if (!object) continue;
        if (!owners.insert(object).second || !host->readablePtr(object, 8) ||
            !host->readablePtr(read<const void*>(object, 0), 0x20) ||
            !executable(reinterpret_cast<const void*>(deletingDestructor(object)))) return false;
    }
    return true;
}

bool validateParts(const TsmHost* host, const List& otherParts, std::unordered_set<const void*>& owners)
{
    for (std::size_t index = 0; index < otherParts.count; ++index) {
        const auto* part = read<const void*>(otherParts.first, index * 8);
        if (!part) continue;
        if (!owners.insert(part).second || !writable(part, 0x28)) return false;
        const auto* title = read<const void*>(part, 0x20);
        if (title && (!host->readablePtr(title, 1) || !owners.insert(title).second)) return false;
        const auto floors = list(host, part, 0);
        if (!floors.valid || (floors.count && !writable(floors.first, floors.count * 8))) return false;
        for (std::size_t i = 0; i < floors.count; ++i) {
            const auto* floor = read<const void*>(floors.first, i * 8);
            if (floor && (!owners.insert(floor).second || !writable(floor, 0x28) || !list(host, floor, 0).valid))
                return false;
        }
    }
    return true;
}

bool validatePhases(const TsmHost* host, const List& oldPhases, std::unordered_set<const void*>& owners)
{
    for (std::size_t index = 0; index < oldPhases.count; ++index) {
        const auto* phase = read<const void*>(oldPhases.first, index * 8);
        if (phase && (!owners.insert(phase).second || !writable(phase, 0x58) || !list(host, phase, 0x10, 4).valid ||
                      !list(host, phase, 0x28, 12).valid || !list(host, phase, 0x40, 4).valid)) return false;
    }
    return true;
}

void clearList(void* editor, std::size_t offset)
{
    write(editor, offset + 8, read<void*>(editor, offset));
}

template<class Dispose> void clearOwned(void* editor, std::size_t offset, const List& vector, Dispose dispose)
{
    for (std::size_t index = 0; index < vector.count; ++index) {
        const auto slot = index * sizeof(void*);
        if (auto* object = read<void*>(vector.first, slot)) {
            dispose(object);
            write<void*>(vector.first, slot, nullptr);
        }
    }
    clearList(editor, offset);
}

} // namespace

bool available(const TsmHost* host)
{
    if (!host || !host->exeBase || !host->readablePtr || host->exeSize != 0xae9000) return false;
    constexpr Byte accept[]{0x44, 0x89, 0xae, 0x44, 0x01, 0x00, 0x00, 0x48, 0x8d, 0x8e, 0xd8, 0x0a, 0x00, 0x00};
    constexpr Byte clearPrompt[]{0xc6, 0x86, 0xec, 0x07, 0x00, 0x00, 0x00};
    constexpr Byte phase[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18};
    constexpr Byte destroyPhase[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0x41, 0x10};
    constexpr Byte storageClear[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57};
    constexpr Byte releasePart[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9, 0xe8, 0x72, 0x72, 0xff, 0xff};
    constexpr Byte buildPart[]{0x48, 0x89, 0x4c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x30};
    constexpr Byte push[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec};
    constexpr Byte nameCopy[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9};
    constexpr Byte allocate[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9, 0xeb, 0x21};
    constexpr Byte release[]{0xe9, 0x17, 0x01, 0x00, 0x00};
    return bytesAt(host, 0x0e768b, accept) && bytesAt(host, 0x0e7bb7, clearPrompt) &&
           bytesAt(host, addPhaseRva, phase) && bytesAt(host, destroyPhaseRva, destroyPhase) &&
           bytesAt(host, clearStorageRva, storageClear) && bytesAt(host, releasePartRva, releasePart) &&
           bytesAt(host, constructPartRva, buildPart) && bytesAt(host, pushPointerRva, push) &&
           bytesAt(host, copyNameRva, nameCopy) && bytesAt(host, allocateRva, allocate) && bytesAt(host, releaseRva, release);
}

bool reset(const TsmHost* host, void* editor)
{
    if (!available(host) || !writable(editor, lighting + lightingSize) ||
        read<void*>(host->exeBase, editorOwnerRva) != editor) return false;
    const auto lightDestroy = read<Destroy>(host->exeBase, lightDestroyRva);
    const auto lightCreate = read<CreateLight>(host->exeBase, lightCreateRva);
    const auto lightLoad = read<LoadLight>(host->exeBase, lightLoadRva);
    if (!executable(reinterpret_cast<const void*>(lightDestroy)) || !executable(reinterpret_cast<const void*>(lightCreate)) ||
        !executable(reinterpret_cast<const void*>(lightLoad))) return false;

    auto* oldName = read<void*>(editor, name);
    auto* oldFolder = read<void*>(editor, savedName);
    auto* oldMesh = read<void*>(editor, mesh);
    const auto dropMesh = read<Destroy>(host->exeBase, meshDestroyRva);
    const auto reloadMaterial = read<Reload>(host->exeBase, materialReloadRva);
    if (oldMesh && (!host->readablePtr(oldMesh, material + 8) ||
                    !executable(reinterpret_cast<const void*>(dropMesh)))) return false;
    auto* oldMaterial = oldMesh ? read<void*>(oldMesh, material) : nullptr;
    if (oldMaterial && (!host->readablePtr(oldMaterial, 1) ||
                        !executable(reinterpret_cast<const void*>(reloadMaterial)))) return false;
    auto* coefficient = read<void*>(editor, phaseField);
    if (!writable(coefficient, 0x228) || !host->readablePtr(read<const void*>(coefficient, 0x18), 0x70) ||
        !host->readablePtr(read<const void*>(coefficient, 0x220), 8)) return false;

    const auto placed = list(host, editor, scene);
    const auto modelParts = list(host, editor, parts);
    const auto areas = list(host, editor, connectionAreas);
    const auto routes = list(host, editor, connectionRoutes);
    const auto projectPhases = list(host, editor, phases);
    const auto stores = list(host, editor, storage, 0xe0);
    if (!stores.valid || (stores.count && !writable(stores.first, stores.count * 0xe0))) return false;
    for (const auto& items : {placed, modelParts, areas, routes, projectPhases}) {
        if (!items.valid || (items.count && !writable(items.first, items.count * 8))) return false;
    }

    std::unordered_set<const void*> owners;
    for (const auto* string : {oldName, oldFolder}) {
        if (string && (!host->readablePtr(string, 1) || !owners.insert(string).second)) return false;
    }
    if (!validateOwnedObjects(host, placed, owners) || !validateOwnedObjects(host, areas, owners) ||
        !validateOwnedObjects(host, routes, owners) || !validateParts(host, modelParts, owners) ||
        !validatePhases(host, projectPhases, owners)) return false;

    auto* title = entry<char* (*)(const char*)>(host, copyNameRva)(entry<const char*>(host, defaultNameRva));
    if (!title) return false;
    auto* memory = entry<void* (*)(std::size_t)>(host, allocateRva)(0x28);
    auto* part = entry<void* (*)(void*, const char*)>(host, constructPartRva)(memory, entry<const char*>(host, defaultPartNameRva));
    const auto release = entry<Release>(host, releaseRva);

    write(editor, weather, 0);
    auto* weatherState = static_cast<Byte*>(editor) + lighting;
    lightDestroy(weatherState);
    lightCreate(weatherState, host->exeBase + middlepointRva);
    lightLoad(weatherState, entry<const char*>(host, dayWeatherRva), false);

    write<void*>(editor, pickedElement, nullptr);
    write<Byte>(editor, formSelection, 0);
    clearList(editor, highlights);
    constexpr std::array<float, 3> zero{};
    write(editor, signPosition, zero);
    write(editor, signEnd, zero);
    write<Byte>(editor, signEnabled, 0);

    const auto deleteObject = [](void* object) { deletingDestructor(object)(object, 1); };
    clearOwned(editor, scene, placed, deleteObject);
    clearOwned(editor, parts, modelParts, entry<void* (*)(void*)>(host, releasePartRva));
    if (oldName) release(oldName, 0);
    if (oldFolder) release(oldFolder, 0);
    write<void*>(editor, name, nullptr);
    write<void*>(editor, savedName, nullptr);
    write(editor, selectedPart, 0);

    clearOwned(editor, connectionAreas, areas, deleteObject);
    clearOwned(editor, connectionRoutes, routes, deleteObject);
    clearOwned(editor, phases, projectPhases, [&](void* phase) {
        entry<Destroy>(host, destroyPhaseRva)(phase);
        release(phase, 0x58);
    });
    for (const auto offset : resourceLists) clearList(editor, offset);
    clearList(editor, activeEmitters);
    entry<Destroy>(host, clearStorageRva)(static_cast<Byte*>(editor) + storage);
    write<Byte>(editor, exported, 0);
    entry<Destroy>(host, addPhaseRva)(editor);

    if (oldMaterial) reloadMaterial(oldMaterial);
    if (oldMesh) dropMesh(oldMesh);
    write<void*>(editor, mesh, nullptr);
    write<Byte>(editor, customMesh, 0);
    write(editor, name, title);
    entry<void (*)(void*, void* const*)>(host, pushPointerRva)(static_cast<Byte*>(editor) + parts, &part);
    write<Byte>(editor, confirmNew, 0);
    return true;
}

} // namespace live_ui::building_editor_project_new
