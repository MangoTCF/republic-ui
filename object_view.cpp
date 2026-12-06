#include "object_view.h"

#include "compact_widgets.h"
#include "dialog_view.h"
#include "native_actions.h"
#include "native_render.h"
#include "network_view.h"
#include "object_list_icons.h"
#include "progression_views.h"
#include "replacement_view.h"
#include "review_capture.h"
#include "tesmio_api.h"
#include "traffic_view.h"
#include "vehicle_instruments.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <unordered_set>
#include <vector>

namespace live_ui {
namespace {

using Byte = unsigned char;
constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t windowList = 0xcb60;
constexpr std::size_t buildingsList = 0x11bb8;
constexpr std::size_t vehicleList = 0x128c8;
constexpr std::size_t focusRva = 0x3f67a0;
constexpr std::size_t openRva = 0x7242f0;
constexpr std::size_t toolLookupRva = 0x03d8d0;
constexpr std::size_t resetToolRva = 0x2cdbe0;
constexpr std::size_t toolEligibleRva = 0x2cdc30;
constexpr std::size_t lineManager = 0x128b8;
constexpr std::size_t lineStops = 0x210;
constexpr std::size_t lineRules = 0x228;
constexpr std::size_t lineVehicles = 0x240;
constexpr std::size_t stopSize = 0x198;
constexpr std::size_t lineDraft = 0x270;
constexpr std::size_t selectedStop = 0x264;
constexpr std::size_t activeTool = 0xd4c8;
constexpr std::size_t toolTarget = 0xd338;
constexpr std::size_t toolWindow = 0xd340;
constexpr char vehicleAddStop[] = "vehicle_addstop";
constexpr char vehicleCopySchedule[] = "vehicle_addstop_copy";
constexpr char vehicleChooseDepot[] = "vehicle_godepo";
constexpr std::size_t roadZoneGraphRva = 0x59f250;
constexpr std::size_t releaseRoadVectorRva = 0x001a90;
constexpr std::size_t roadNodeMarkerRva = 0x46c680;
constexpr std::size_t roadSignMarkerRva = 0x441c10;
constexpr std::size_t roadSignCameraRva = 0x017bb0;
constexpr std::size_t prepareVehicleCompatibilityRva = 0x3fd740;
constexpr std::size_t vehicleCatalogueOffset = 0x128f8, vehicleCandidatesOffset = 0x12910;
constexpr std::size_t vehicleDefinitionSize = 0xa0c8;
constexpr std::size_t loadSideSize = 0xc8;
constexpr std::size_t vehicleStops = 0x680, vehicleStopRules = 0x638;
constexpr std::size_t loadFilterPrepareRva = 0x3fdaa0, pickerParentOffset = 0x6c8;
constexpr std::size_t lineRefreshRva = 0x4bfc10;
constexpr int productionPickerMode = 7, productionPickerSource = 3, productionBuildingType = 0x28;
constexpr std::size_t productionPrepareRva = 0x3fcc20, productionAppendRva = 0x21a8b0;
constexpr std::size_t productionMeshRva = 0x409eb0, productionMaterialRva = 0x409930, modelLengthRva = 0x2773d0;
constexpr std::size_t productionModelOffset = 0x11c8, productionVariantOffset = 0x11d0, productionQueueOffset = 0x11d8;
constexpr std::size_t productionProgressOffset = 0xfc0, productionRandomLiveryOffset = 0x1271;

enum class CompatibilityMode { None, Carriers = 9, Loads = 10 };
enum class LoadFilterMode { Vehicles = 0xc, Trains = 0xd };

constexpr Byte vehiclePickerBody[]{0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
constexpr Byte prepareVehicleCompatibility[]{0x48, 0x89, 0x6c, 0x24, 0x20, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x57};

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

template<std::size_t N> bool bytesAt(const TsmHost* host, std::size_t rva, const Byte (&expected)[N])
{
    return rva < host->exeSize && N <= host->exeSize - rva &&
           std::memcmp(host->exeBase + rva, expected, N) == 0;
}

bool matchesGame(const TsmHost* host, const void* game)
{
    if (!host || !host->exeBase || !host->readablePtr || host->exeSize != 0xae9000 ||
        game != host->exeBase + gameRva || !read<Byte>(host->exeBase, 0x9dec98) ||
        read<std::uint16_t>(host->exeBase, 0) != IMAGE_DOS_SIGNATURE) return false;
    const auto pe = read<std::uint32_t>(host->exeBase, 0x3c);
    constexpr Byte open[]{0x48, 0x8b, 0xc4, 0x44, 0x89, 0x48, 0x20, 0x89, 0x50, 0x10};
    return pe <= host->exeSize - 0x58 && read<std::uint32_t>(host->exeBase, pe) == IMAGE_NT_SIGNATURE &&
           read<std::uint16_t>(host->exeBase, pe + 4) == IMAGE_FILE_MACHINE_AMD64 &&
           read<std::uint32_t>(host->exeBase, pe + 8) == 0x6b05a574 &&
           read<std::uint32_t>(host->exeBase, pe + 0x50) == host->exeSize && bytesAt(host, openRva, open);
}

struct Span {
    const Byte* first = nullptr;
    std::size_t count = 0;

    const void* pointer(std::size_t i) const { return read<const void*>(first, i * sizeof(void*)); }
    bool contains(const void* object) const
    {
        for (std::size_t i = 0; i < count; ++i) if (pointer(i) == object) return true;
        return false;
    }
};

Span span(const TsmHost* host, const void* object, std::size_t offset, std::size_t max,
          std::size_t stride = sizeof(void*))
{
    const auto first = read<std::uintptr_t>(object, offset);
    const auto end = read<std::uintptr_t>(object, offset + sizeof(void*));
    if (!first || end < first || (end - first) % stride || (end - first) / stride > max ||
        (end != first && !host->readablePtr(reinterpret_cast<const void*>(first), end - first))) return {};
    return {reinterpret_cast<const Byte*>(first), (end - first) / stride};
}

bool roadZoneAvailable(const TsmHost* host)
{
    constexpr Byte body[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x50, 0x10, 0x48, 0x89, 0x48, 0x08};
    constexpr Byte graph[]{0x48, 0x8b, 0xc4, 0x44, 0x88, 0x40, 0x18, 0x48, 0x89, 0x50, 0x10};
    constexpr Byte release[]{0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0xca, 0x48, 0x83, 0xc8, 0xff};
    constexpr Byte node[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20};
    constexpr Byte sign[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x8c, 0x03, 0x00, 0x00};
    constexpr Byte camera[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10};
    return bytesAt(host, 0x799890, body) && bytesAt(host, roadZoneGraphRva, graph) &&
           bytesAt(host, releaseRoadVectorRva, release) && bytesAt(host, roadNodeMarkerRva, node) &&
           bytesAt(host, roadSignMarkerRva, sign) && bytesAt(host, roadSignCameraRva, camera);
}

bool zoneEntrance(int sign) { return sign == 0x28 || sign == 0x2a; }
bool zoneExit(int sign) { return sign == 0x2b || sign == 0x2d; }

bool writable(const void* object, std::size_t size)
{
    const auto address = reinterpret_cast<std::uintptr_t>(object);
    if (!address || size > UINTPTR_MAX - address) return false;
    MEMORY_BASIC_INFORMATION memory{};
    if (!VirtualQuery(object, &memory, sizeof memory) || memory.State != MEM_COMMIT ||
        (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
        !(memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
    return address + size <= reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
}

bool productionPickerAvailable(const TsmHost* host, const void* game, const void* building)
{
    constexpr Byte order[]{0x8b, 0x93, 0x3c, 0x02, 0, 0, 0x83, 0xfa, 0x07, 0x0f, 0x85, 0x05, 0x02, 0, 0};
    constexpr Byte prepare[]{0x4c, 0x8b, 0xdc, 0x4d, 0x89, 0x43, 0x18, 0x89, 0x54, 0x24, 0x10};
    constexpr Byte append[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0x41, 0x08};
    constexpr Byte mesh[]{0x40, 0x55, 0x56, 0x57, 0x48, 0x8d, 0xac, 0x24, 0x70, 0xff, 0xff, 0xff};
    constexpr Byte material[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57};
    if (read<int>(game, 0x13230) != -1 || !building || !host->readablePtr(building, 0x1272) ||
        !span(host, game, buildingsList, 1'000'000).contains(building) || read<Byte>(building, 0xea8) ||
        read<Byte>(building, 0x1198) || !(read<float>(building, 0x604) >= 1.f) ||
        !bytesAt(host, 0x853038, order) || !bytesAt(host, productionPrepareRva, prepare) ||
        !bytesAt(host, productionAppendRva, append) || !bytesAt(host, productionMeshRva, mesh) ||
        !bytesAt(host, productionMaterialRva, material)) return false;
    const auto* definition = read<const Byte*>(building, 0x318);
    if (!definition || !host->readablePtr(definition, 0x370) || read<int>(definition, 0x368) != productionBuildingType) return false;
    const int subtype = read<int>(definition, 0x36c);
    return subtype != 0x1a && subtype != 0x2b;
}

ObjectWindow readWindow(const TsmHost* host, const void* window)
{
    if (!window || !host->readablePtr(window, 0x24c) || read<Byte>(window, 0) ||
        read<int>(window, 0x34)) return {};
    const auto category = read<int>(window, 0x248);
    const auto mode = read<int>(window, 0x23c);
    const bool compatibility = category == 1 && (mode == int(CompatibilityMode::Carriers) || mode == int(CompatibilityMode::Loads));
    const bool replacement = category == 0xc && mode == 0xb;
    const bool license = category == 0 && (mode == 5 || mode == 6);
    const bool purchase = ((category == 0 || category == 0xe) && (mode == 1 || mode == 2)) || license;
    const bool production = category == 0 && mode == productionPickerMode && host->readablePtr(window, 0x250) &&
                            read<int>(window, 0x24c) == productionPickerSource;
    const bool loadFilter = category == 0xd && (mode == int(LoadFilterMode::Vehicles) || mode == int(LoadFilterMode::Trains));
    const bool siteOffices = category == 0 && (mode == 8 || mode == 0xe);
    if (mode && !compatibility && !replacement && !purchase && !production && !loadFilter && !siteOffices) return {};
    const auto* object = read<const void*>(window, 0x240);
    if (!object) return {};
    ObjectKind kind = ObjectKind::None;
    switch (category) {
    case 0:
    case 0xe:
        if (siteOffices) {
            constexpr Byte coBody[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d, 0xa8, 0xe8, 0xf8, 0xff, 0xff};
            constexpr Byte doBody[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d, 0xa8, 0x28, 0xf9, 0xff, 0xff};
            const bool matched = mode == 0xe ? bytesAt(host, 0x74beb0, doBody) : bytesAt(host, 0x7481a0, coBody);
            if (!matched || !host->readablePtr(object, 0xeb0)) return {};
            kind = ObjectKind::SiteOffices;
            break;
        }
        if ((!purchase && !production) || !bytesAt(host, 0x84d720, vehiclePickerBody)) return {};
        kind = production ? ObjectKind::VehicleProduction : ObjectKind::VehiclePurchase;
        break;
    case 1: {
        constexpr Byte code[]{0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
        if (!host->readablePtr(object, 0x1bc4) || !bytesAt(host, 0x813a40, code)) return {};
        const auto* definition = read<const void*>(object, 0x1748);
        if (!definition || !host->readablePtr(definition, 0x8678)) return {};
        if (compatibility && !bytesAt(host, 0x84d720, vehiclePickerBody)) return {};
        kind = compatibility ? ObjectKind::VehicleCompatibility : ObjectKind::Vehicle;
        break;
    }
    case 2: {
        constexpr Byte code[]{0x48, 0x8b, 0xc4, 0x53, 0x48, 0x83, 0xec, 0x40, 0x80, 0x7a, 0x01, 0x00};
        if (!host->readablePtr(object, 0x74c) || !bytesAt(host, 0x80d480, code)) return {};
        kind = ObjectKind::Citizen;
        break;
    }
    case 3: {
        constexpr Byte code[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55};
        if (!host->readablePtr(object, 0x1c0) || !bytesAt(host, 0x80d530, code)) return {};
        kind = ObjectKind::City;
        break;
    }
    case 8: {
        constexpr Byte code[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x0b, 0x55, 0x00, 0x00};
        if (!host->readablePtr(object, 0x290) || !bytesAt(host, 0x80e520, code)) return {};
        kind = ObjectKind::Line;
        break;
    }
    case 0xa:
        if (!traffic::validWindow(host, window)) return {};
        kind = ObjectKind::Intersection;
        break;
    case 0xb:
        if (!roadZoneAvailable(host) || !host->readablePtr(object, 0x1b8) || read<int>(object, 0x14) != 5) return {};
        kind = ObjectKind::RoadZone;
        break;
    case 0xc:
        if (!replacement || !bytesAt(host, 0x84d720, vehiclePickerBody)) return {};
        kind = ObjectKind::VehicleReplacement;
        break;
    case 0xd:
        if (!loadFilter || !bytesAt(host, 0x84d720, vehiclePickerBody)) return {};
        kind = ObjectKind::VehicleLoadFilter;
        break;
    default: return {};
    }
    constexpr std::size_t autoClose = 0x5f0;
    const bool pinned = host->readablePtr(window, autoClose + 1) && !read<Byte>(window, autoClose);
    return {kind, window, object, read<Byte>(window, 1) != 0, pinned, {}};
}

std::string utf8(const TsmHost* host, const wchar_t* text, int limit)
{
    if (!text || !host->readablePtr(text, static_cast<std::size_t>(limit) * sizeof(wchar_t))) return {};
    int length = 0;
    while (length < limit && text[length]) ++length;
    char buffer[1024]{};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, length, buffer, sizeof buffer, nullptr, nullptr);
    return {buffer, static_cast<std::size_t>(std::max(0, size))};
}

struct Model {
    const TsmHost* host;
    void* game;

    std::string label(int key) const
    {
        using Lang = const wchar_t* (*)(const void*, int);
        const auto translate = read<Lang>(host->exeBase, 0x8b1930);
        return translate && key > 0 ? utf8(host, translate(host->exeBase + 0x9e15a0, key), 224) : std::string{};
    }

    std::string buildingName(const void* object) const
    {
        constexpr Byte code[]{0x40, 0x55, 0x41, 0x56, 0x41, 0x57, 0xb8, 0x60, 0x10, 0x00, 0x00};
        if (!object || !host->readablePtr(object, 0x605) || !bytesAt(host, 0x351600, code) ||
            (!read<const void*>(object, 0x318) && !read<const void*>(object, 0x5d0))) return {};
        reinterpret_cast<void (*)(void*, const void*, int, bool, bool)>(host->exeBase + 0x351600)(game, object, 256, true, false);
        return utf8(host, reinterpret_cast<const wchar_t*>(static_cast<Byte*>(game) + 0x1185c), 255);
    }

    std::string vehicleName(const void* object) const
    {
        constexpr Byte code[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10};
        if (!bytesAt(host, 0x351ef0, code)) return {};
        const auto format = reinterpret_cast<const wchar_t* (*)(void*, const void*, int)>(host->exeBase + 0x351ef0);
        return utf8(host, format(game, object, 256), 255);
    }

    std::string citizenName(const void* object) const
    {
        std::string name;
        for (const std::size_t part : {8, 4, 12}) {
            const auto term = label(read<int>(object, part));
            if (term.empty()) continue;
            if (!name.empty()) name += ' ';
            name += term;
        }
        return name;
    }

    void open(const void* object, int category, const ObjectWindow& parent) const
    {
        using Open = void* (*)(void*, unsigned, const void*, int, unsigned, int, int, const wchar_t*, const void*);
        reinterpret_cast<Open>(host->exeBase + openRva)(game, 2, object, category, 0, 0, 0, nullptr, parent.window);
    }

    void focus(const void* object, int category) const
    {
        constexpr Byte code[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x55, 0x56, 0x57, 0x48, 0x8b, 0xec};
        if (bytesAt(host, focusRva, code))
            reinterpret_cast<void (*)(void*, const void*, int)>(host->exeBase + focusRva)(game, object, category);
    }
};

void focusControl(const Model& model, const ObjectWindow& window, int category)
{
    auto* camera = read<void*>(model.game, 0x40);
    if (!camera || !model.host->readablePtr(camera, 0x110)) return;
    const bool following = category != 3 && read<Byte>(camera, 0x5f) &&
        read<const void*>(camera, category == 1 ? 0x78 : 0x80) == window.object;
    if (!ImGui::Button(following ? "Stop following" : category == 3 ? "Locate city" : "Follow")) return;
    if (!following) {
        model.focus(window.object, category);
        return;
    }
    constexpr Byte test[]{0x80, 0x79, 0x5f, 0x00, 0x74, 0x2a, 0x48, 0x8b, 0x41, 0x78};
    constexpr Byte restore[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x40, 0x80, 0xb9, 0xc0, 0, 0, 0, 0};
    constexpr Byte stop[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x30};
    if (!bytesAt(model.host, 0x017840, stop)) return;
    if (bytesAt(model.host, 0x017f50, test) && bytesAt(model.host, 0x017e80, restore) &&
        reinterpret_cast<bool (*)(void*)>(model.host->exeBase + 0x017f50)(camera))
        reinterpret_cast<void (*)(void*)>(model.host->exeBase + 0x017e80)(camera);
    reinterpret_cast<void (*)(void*)>(model.host->exeBase + 0x017840)(camera);
}

bool toolAllowed(const Model& model, const void* object, const char* key)
{
    constexpr Byte guard[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x56, 0x48, 0x83, 0xec, 0x20};
    return bytesAt(model.host, toolEligibleRva, guard) &&
           reinterpret_cast<bool (*)(void*, const void*, const char*)>(model.host->exeBase + toolEligibleRva)(model.game, object, key);
}

bool liveVehicle(const Model& model, const void* vehicle)
{
    return span(model.host, model.game, vehicleList, 1'000'000).contains(vehicle);
}

bool tutorialVehicleAction(const Model& model, const void* vehicle, const char* action)
{
    return read<int>(model.game, 0x13230) >= 0 && !(read<float>(model.game, 0x13234) > 0.f) &&
           !(read<float>(model.game, 0x136d8) > 0.f) &&
           read<const void*>(model.game, 0x133f0) == vehicle &&
           std::memcmp(static_cast<const char*>(model.game) + 0x13400, action, std::strlen(action) + 1) == 0;
}

void selectTool(const Model& model, const ObjectWindow& window, const char* key)
{
    constexpr Byte lookup[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10};
    constexpr Byte reset[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9};
    const auto windows = span(model.host, model.game, windowList, 1024);
    if (!windows.count || windows.pointer(0) != window.window || read<const void*>(model.game, 0xd4c8) ||
        !liveVehicle(model, window.object) ||
        !toolAllowed(model, window.object, key) || !bytesAt(model.host, toolLookupRva, lookup) ||
        !bytesAt(model.host, resetToolRva, reset)) return;
    const auto find = reinterpret_cast<const void* (*)(void*, const char*)>(model.host->exeBase + toolLookupRva);
    const auto* tool = find(model.game, key);
    if (!tool) return;
    write(model.game, 0xd338, window.object);
    write(model.game, 0xd340, window.window);
    write(model.game, 0xd348, 0);
    reinterpret_cast<void (*)(void*)>(model.host->exeBase + resetToolRva)(model.game);
    write(model.game, 0xd4c8, tool);
}

bool liveLine(const Model& model, const void* line)
{
    const auto* manager = read<const void*>(model.game, lineManager);
    return manager && line && model.host->readablePtr(manager, 0x60) && model.host->readablePtr(line, 0x290) &&
        (span(model.host, manager, 0, 65536).contains(line) || span(model.host, manager, 0x18, 65536).contains(line));
}

bool lineEditorAvailable(const TsmHost* host)
{
    constexpr Byte clone[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x48, 0x08, 0x53, 0x41, 0x55};
    constexpr Byte equivalent[]{0x44, 0x88, 0x4c, 0x24, 0x20, 0x4c, 0x89, 0x44, 0x24, 0x18};
    constexpr Byte cleanup[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20};
    constexpr Byte release[]{0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0xca};
    return bytesAt(host, 0x4bcd00, clone) && bytesAt(host, 0x4b9e00, equivalent) &&
           bytesAt(host, 0x4b8e50, cleanup) && bytesAt(host, 0x001a90, release);
}

bool validSchedule(const Model& model, const void* line)
{
    if (!line || !model.host->readablePtr(line, 0x290)) return false;
    const auto stops = span(model.host, line, lineStops, 4096);
    const auto rules = span(model.host, line, lineRules, 4096, stopSize);
    const auto* name = static_cast<const Byte*>(line) + 0xc;
    return stops.count == rules.count &&
        (stops.first || read<const void*>(line, lineStops + 8) == read<const void*>(line, lineStops)) &&
        (rules.first || read<const void*>(line, lineRules + 8) == read<const void*>(line, lineRules)) &&
        std::find(reinterpret_cast<const wchar_t*>(name), reinterpret_cast<const wchar_t*>(name) + 256, L'\0') !=
            reinterpret_cast<const wchar_t*>(name) + 256;
}

bool changedSchedule(const Model& model, const ObjectWindow& window)
{
    const auto* draft = read<const void*>(window.window, lineDraft);
    if (!draft || !validSchedule(model, draft) || !validSchedule(model, window.object)) return false;
    const auto compare = reinterpret_cast<bool (*)(void*, const void*, const void*, bool, bool)>(model.host->exeBase + 0x4b9e00);
    return !compare(model.game, window.object, draft, true, true);
}

const void* routeTool(const Model& model, const char* key)
{
    constexpr Byte lookup[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10};
    if (!bytesAt(model.host, toolLookupRva, lookup)) return nullptr;
    return reinterpret_cast<const void* (*)(void*, const char*)>(model.host->exeBase + toolLookupRva)(model.game, key);
}

bool routeToolMatches(const TsmHost* host, const void* tool, const char* name)
{
    const auto size = std::strlen(name) + 1;
    return tool && host->readablePtr(tool, size) && std::memcmp(tool, name, size) == 0;
}

enum class VehicleMapPicker { None, Stop, Copy, Depot };

VehicleMapPicker vehicleMapPicker(const TsmHost* host, void* game, const void* owner)
{
    const auto* tool = read<const void*>(game, activeTool);
    auto mode = VehicleMapPicker::None;
    if (routeToolMatches(host, tool, vehicleAddStop)) mode = VehicleMapPicker::Stop;
    else if (routeToolMatches(host, tool, vehicleCopySchedule)) mode = VehicleMapPicker::Copy;
    else if (routeToolMatches(host, tool, vehicleChooseDepot)) mode = VehicleMapPicker::Depot;
    if (mode == VehicleMapPicker::None) return mode;

    const auto* window = read<const void*>(game, toolWindow);
    if (!window || (owner && owner != window) || native::frontWindow(game) != window)
        return VehicleMapPicker::None;
    const auto vehicle = readWindow(host, window);
    const Model model{host, game};
    if (vehicle.kind != ObjectKind::Vehicle || vehicle.object != read<const void*>(game, toolTarget) ||
        !liveVehicle(model, vehicle.object)) return VehicleMapPicker::None;
    if (mode == VehicleMapPicker::Depot && (read<int>(game, 0xd348) ||
        !toolAllowed(model, vehicle.object, vehicleChooseDepot))) return VehicleMapPicker::None;
    return mode;
}

void startRouteTool(const Model& model, const void* window, const void* target, const char* name)
{
    const auto* tool = routeTool(model, name);
    if (!tool) return;
    write(model.game, toolTarget, target);
    write(model.game, toolWindow, window);
    write(model.game, activeTool, tool);
}

void clearRouteTool(const Model& model, const void* window)
{
    if (read<const void*>(model.game, toolWindow) != window) return;
    write<const void*>(model.game, activeTool, nullptr);
    write<const void*>(model.game, toolTarget, nullptr);
    write<const void*>(model.game, toolWindow, nullptr);
}

void releaseLineDraft(const Model& model, const ObjectWindow& window)
{
    clearRouteTool(model, window.window);
    auto* record = const_cast<void*>(window.window);
    auto* draft = read<void*>(record, lineDraft);
    if (!draft || !writable(draft, 0x290)) return;
    reinterpret_cast<void (*)(void*)>(model.host->exeBase + 0x4b8e50)(draft);
    reinterpret_cast<void (*)(void*, std::size_t, std::size_t)>(model.host->exeBase + 0x001a90)(draft, 1, 0x290);
    write<void*>(record, lineDraft, nullptr);
    write(record, selectedStop, -1);
}

bool commitSchedule(const Model& model, const ObjectWindow& window, const void* draft)
{
    const auto* host = model.host;
    constexpr Byte copy[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x11, 0x05, 0x00, 0x00};
    constexpr Byte merge[]{0x48, 0x89, 0x4c, 0x24, 0x08, 0x55, 0x53, 0x56};
    constexpr Byte index[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x4c, 0x24, 0x08};
    constexpr Byte update[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0xf5, 0x02, 0x00, 0x00};
    constexpr Byte recaption[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x78, 0x01, 0x00, 0x00};
    if (!bytesAt(host, 0x4bbcb0, copy) || !bytesAt(host, 0x4baa20, merge) || !bytesAt(host, 0x245730, index) ||
        !bytesAt(host, 0x4bdad0, update) || !bytesAt(host, 0x4bfa80, recaption)) return false;

    auto* manager = read<Byte*>(model.game, lineManager);
    auto* line = const_cast<void*>(window.object);
    const auto stops = span(host, draft, lineStops, 4096);
    const auto vehicles = span(host, line, lineVehicles, 65536);
    if (stops.count < 2 && (!read<Byte>(line, 1) || vehicles.count)) return false;
    const auto buildings = span(host, model.game, buildingsList, 1'000'000);
    const auto rules = span(host, draft, lineRules, 4096, stopSize);
    for (std::size_t i = 0; i < stops.count; ++i) {
        const auto* target = stops.pointer(i);
        if (target && !buildings.contains(target)) return false;
        if (!target && !host->readablePtr(read<const void*>(rules.first, i * stopSize + 0x190), 0x10)) return false;
    }
    // Apply the native draft, reconcile matching schedules, then refresh assigned vehicles.
    reinterpret_cast<void (*)(void*, void*, const void*, bool)>(host->exeBase + 0x4bbcb0)(model.game, line, draft, false);
    releaseLineDraft(model, window);
    reinterpret_cast<void (*)(void*, void*)>(host->exeBase + 0x4baa20)(manager, line);
    const auto current = span(host, line, lineVehicles, 65536);
    for (std::size_t i = 0; i < current.count; ++i) {
        auto* vehicle = const_cast<void*>(current.pointer(i));
        if (writable(vehicle, 0x670)) write(vehicle, 0x66c, -1.f);
    }
    reinterpret_cast<void (*)(void*, void*)>(host->exeBase + 0x245730)(line, manager + 0x48);
    reinterpret_cast<void (*)(void*, void*)>(host->exeBase + 0x4bdad0)(manager, line);
    if (!read<Byte>(line, 1))
        reinterpret_cast<void (*)(void*, void*)>(host->exeBase + 0x4bfa80)(model.game, line);
    write(model.game, 0xc758, read<const void*>(model.game, 0xc750));
    return true;
}

bool depotStop(const Model& model, const void* building)
{
    const auto* entry = static_cast<const Byte*>(building);
    for (int i = 0; i < 32 && model.host->readablePtr(entry, 0x5b8); ++i) {
        const auto* parent = read<const Byte*>(entry, 0x5b0);
        if (parent) {
            entry = parent;
            continue;
        }
        const auto* definition = read<const Byte*>(entry, 0x318);
        if (!model.host->readablePtr(definition, 0x36c)) return false;
        const auto type = read<unsigned>(definition, 0x368);
        return type < 0x30 && (0x84000000c000ull & (1ull << type));
    }
    return false;
}

void moveLineStop(const Model& model, void* draft, Span stops, Span rules, int from, int to)
{
    constexpr Byte reset[]{0x48, 0x8b, 0x81, 0x68, 0x02, 0x00, 0x00, 0x45, 0x33, 0xd2};
    if (!bytesAt(model.host, 0x4b7a30, reset) || !writable(stops.first, stops.count * sizeof(void*)) ||
        !writable(rules.first, rules.count * stopSize)) return;
    const auto* selected = stops.pointer(from);
    auto* stopData = const_cast<Byte*>(stops.first);
    write(stopData, from * sizeof(void*), stops.pointer(to));
    write(stopData, to * sizeof(void*), selected);
    auto* a = const_cast<Byte*>(rules.first) + from * stopSize;
    auto* b = const_cast<Byte*>(rules.first) + to * stopSize;
    // Move the entire rule record so its resource lists and waypoint move with the stop.
    std::swap_ranges(a, a + stopSize, b);
    reinterpret_cast<void (*)(void*)>(model.host->exeBase + 0x4b7a30)(draft);
}

const void* closeLineRequest = nullptr;

void removeLineStop(const Model& model, void* draft, int index)
{
    constexpr Byte code[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x9f, 0x00, 0x00, 0x00};
    if (bytesAt(model.host, 0x4bb330, code))
        reinterpret_cast<void (*)(void*, void*, int)>(model.host->exeBase + 0x4bb330)(model.game, draft, index);
}

bool lineStopRule(const Model& model, Byte* data, int locale, const char* fallback)
{
    ImGui::PushID(data);
    const auto name = model.label(locale);
    const auto label = name.empty() ? fallback : name.c_str();
    bool enabled = read<Byte>(data, 0) != 0;
    bool changed = live_ui::checkbox(label, &enabled);
    if (changed) write(data, 0, static_cast<Byte>(enabled));
    if (enabled) {
        if (const auto value = read<float>(data, 4); std::isfinite(value)) {
            int percent = static_cast<int>(std::lround(100.f * std::clamp(value, 0.f, 1.f)));
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
            if (ImGui::SliderInt("##amount", &percent, 0, 100, "%d%%")) {
                write(data, 4, percent / 100.f);
                changed = true;
            }
            const auto amount = std::string(label) + " amount";
            review::nameItem(amount.c_str());
        }
    }
    ImGui::PopID();
    return changed;
}

struct LoadFilterOffsets {
    std::size_t groups, resources, models, condition, marker;
};

LoadFilterOffsets loadFilterOffsets(LoadFilterMode mode)
{
    if (mode == LoadFilterMode::Trains) return {0x50, 0x80, 0xb0, 0x30, 0xc440};
    return {0x38, 0x68, 0x98, 0x2c, 0xc438};
}

constexpr Byte refreshVehicleLineCode[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x54, 0x24, 0x10, 0x57};
constexpr Byte loadFilterPrepareCode[]{0x4c, 0x89, 0x4c, 0x24, 0x20, 0x4c, 0x89, 0x44, 0x24, 0x18, 0x88, 0x54, 0x24, 0x10};
constexpr Byte vehicleDepotGateCode[]{0x4d, 0x8b, 0xd0, 0x48, 0x85, 0xd2, 0x75, 0x03, 0x32, 0xc0, 0xc3};

bool canRefreshVehicleLine(const Model& model, const void* vehicle)
{
    auto* manager = read<void*>(model.game, lineManager);
    return bytesAt(model.host, lineRefreshRva, refreshVehicleLineCode) &&
           writable(manager, 0x78) && writable(vehicle, 0x670);
}

const void* routeResource(const Model& model, const char* key)
{
    constexpr Byte lookup[]{0x40, 0x55, 0x57, 0x41, 0x56, 0x48, 0x8b, 0xec, 0x48, 0x83, 0xec, 0x40};
    if (!bytesAt(model.host, 0x2c6380, lookup)) return nullptr;
    using Lookup = const void* (*)(const void*, const char*);
    return reinterpret_cast<Lookup>(model.host->exeBase + 0x2c6380)(model.game, key);
}

bool stockDepotStop(const Model& model, const void* vehicle, const void* building)
{
    using IsDepot = bool (*)(const void*, const void*, const void*, bool);
    return reinterpret_cast<IsDepot>(model.host->exeBase + 0x3da6a0)(model.game, building, vehicle, false);
}

bool mayEditVehicleStopRules(const Model& model, const void* vehicle)
{
    if (read<int>(model.game, 0x13230) != -1 || !bytesAt(model.host, 0x3da6a0, vehicleDepotGateCode)) return false;
    const auto* assigned = read<const void*>(vehicle, 0x4f8);
    if (!assigned) return true;
    if (!model.host->readablePtr(assigned, 0x5b8)) return false;
    if (stockDepotStop(model, vehicle, assigned)) return true;
    const auto* definition = read<const void*>(assigned, 0x318);
    if (!model.host->readablePtr(definition, 0x370)) return false;
    const int kind = read<int>(definition, 0x368), subtype = read<int>(definition, 0x36c);
    if ((kind == 0 || kind == 1) && subtype == 0x20) return true;
    const auto* vehicleDefinition = read<const void*>(vehicle, 0x1748);
    if (!model.host->readablePtr(vehicleDefinition, 0x2bc)) return false;
    const auto vehicleKind = read<int>(vehicleDefinition, 0x2b8);
    if (kind == 0x28) return subtype == 0x21 && vehicleKind == 8;
    const auto* parent = read<const void*>(assigned, 0x5b0);
    if (kind != 0x2f || !model.host->readablePtr(parent, 0x320) || (vehicleKind != 8 && vehicleKind != 10)) return false;
    const auto* parentDefinition = read<const void*>(parent, 0x318);
    return model.host->readablePtr(parentDefinition, 0x370) && read<int>(parentDefinition, 0x368) == 0x28 &&
           read<int>(parentDefinition, 0x36c) == 0x21;
}

void refreshVehicleLine(const Model& model, const void* vehicle)
{
    using Refresh = void (*)(void*, const void*);
    const auto refresh = reinterpret_cast<Refresh>(model.host->exeBase + lineRefreshRva);
    refresh(read<void*>(model.game, lineManager), vehicle);
}

bool stopSupportsLoadFilters(const Model& model, const void* vehicle, const void* building, bool unloading)
{
    if (!building || !span(model.host, model.game, buildingsList, 1'000'000).contains(building) ||
        !model.host->readablePtr(building, 0x5b8)) return false;
    const auto* definition = read<const void*>(building, 0x318);
    if (!model.host->readablePtr(definition, 0x36c)) return false;
    if (read<int>(definition, 0x368) == 0x60) {
        const auto* vehicleDefinition = read<const void*>(vehicle, 0x1748);
        return unloading && model.host->readablePtr(vehicleDefinition, 0x8654) &&
               read<int>(vehicleDefinition, 0x2b8) == 1 && read<int>(vehicleDefinition, 0x8650) == 3;
    }
    return bytesAt(model.host, 0x3da6a0, vehicleDepotGateCode) && !stockDepotStop(model, vehicle, building);
}

struct VehicleStopFilter {
    Byte* rule = nullptr;
    const void* vehicle = nullptr;
    const void* stop = nullptr;
    bool unloading = false;
};

struct VehicleStopFilterOwner {
    const void* window = nullptr;
    int mode = 0;
    VehicleStopFilter policy;
};

VehicleStopFilterOwner vehicleStopFilterOwner;

VehicleStopFilter findVehicleStopFilter(const Model& model, const void* vehicle, const void* rule)
{
    if (!liveVehicle(model, vehicle) || !model.host->readablePtr(vehicle, 0x1750) ||
        !writable(rule, loadSideSize) || !mayEditVehicleStopRules(model, vehicle)) return {};
    const auto rules = span(model.host, vehicle, vehicleStopRules, 4096, stopSize);
    const auto stops = span(model.host, vehicle, vehicleStops, 4096);
    const auto offset = reinterpret_cast<std::uintptr_t>(rule) - reinterpret_cast<std::uintptr_t>(rules.first);
    const auto side = offset % stopSize;
    const auto index = offset / stopSize;
    if (!rules.first || rules.count != stops.count || index >= stops.count || (side != 0 && side != loadSideSize) ||
        (index + 1 == stops.count && read<Byte>(vehicle, 0x5fd))) return {};
    const auto* stop = stops.pointer(index);
    if (!read<Byte>(rule, 0) || !stopSupportsLoadFilters(model, vehicle, stop, side != 0)) return {};
    return {static_cast<Byte*>(const_cast<void*>(rule)), vehicle, stop, side != 0};
}

VehicleStopFilter readVehicleStopFilter(const Model& model, const ObjectWindow& window)
{
    if (!model.host->readablePtr(window.window, pickerParentOffset + sizeof(void*))) return {};
    const int mode = read<int>(window.window, 0x23c);
    const auto& anchor = vehicleStopFilterOwner;
    if (anchor.window == window.window && anchor.mode == mode && anchor.policy.rule == window.object) {
        const auto policy = findVehicleStopFilter(model, anchor.policy.vehicle, window.object);
        return policy.stop == anchor.policy.stop && policy.unloading == anchor.policy.unloading ? policy : VehicleStopFilter{};
    }
    const auto* parent = read<const void*>(window.window, pickerParentOffset);
    if (span(model.host, model.game, windowList, 1024).contains(parent)) {
        const auto owner = readWindow(model.host, parent);
        if (owner.kind == ObjectKind::Vehicle) {
            const auto policy = findVehicleStopFilter(model, owner.object, window.object);
            if (policy.rule) vehicleStopFilterOwner = {window.window, mode, policy};
            return policy;
        }
    }
    // Stock can omit or close the parent inspector while leaving its live vehicle rule in the picker.
    const auto vehicles = span(model.host, model.game, vehicleList, 1'000'000);
    const auto address = reinterpret_cast<std::uintptr_t>(window.object);
    for (std::size_t i = 0; i < vehicles.count; ++i) {
        const auto* vehicle = vehicles.pointer(i);
        if (!model.host->readablePtr(vehicle, vehicleStopRules + 2 * sizeof(void*))) continue;
        const auto first = read<std::uintptr_t>(vehicle, vehicleStopRules);
        const auto end = read<std::uintptr_t>(vehicle, vehicleStopRules + sizeof(void*));
        if (address < first || address >= end) continue;
        const auto policy = findVehicleStopFilter(model, vehicle, window.object);
        if (policy.rule) vehicleStopFilterOwner = {window.window, mode, policy};
        return policy;
    }
    return {};
}

void openVehicleStopFilter(const Model& model, const ObjectWindow& owner, Byte* rule, LoadFilterMode mode)
{
    if (native::frontWindow(model.game) != owner.window ||
        !bytesAt(model.host, loadFilterPrepareRva, loadFilterPrepareCode) ||
        !canRefreshVehicleLine(model, owner.object)) return;
    const auto policy = findVehicleStopFilter(model, owner.object, rule);
    if (!policy.rule) return;
    using Prepare = void (*)(void*, bool, const void*, const void*);
    const auto prepare = reinterpret_cast<Prepare>(model.host->exeBase + loadFilterPrepareRva);
    prepare(model.game, mode == LoadFilterMode::Trains, owner.object, nullptr);
    using Open = void* (*)(void*, unsigned, const void*, int, unsigned, int, int, const wchar_t*, const void*);
    const auto open = reinterpret_cast<Open>(model.host->exeBase + openRva);
    const auto* picker = open(model.game, 3, rule, 0xd, static_cast<unsigned>(mode), 0, 0, nullptr, owner.window);
    if (picker) vehicleStopFilterOwner = {picker, static_cast<int>(mode), policy};
}

struct LoadFilterCapabilities {
    bool vehicles = false, trains = false, passengers = false;
    std::vector<const void*> cargo;
};

LoadFilterCapabilities loadFilterCapabilities(const Model& model, const ObjectWindow& owner, const void* draft = nullptr)
{
    constexpr Byte resources[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x40, 0x01, 0x00, 0x00, 0x44, 0x88, 0x4c, 0x24, 0x20};
    constexpr Byte lineResources[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x7b, 0x02, 0x00, 0x00, 0x53, 0x55};
    constexpr Byte release[]{0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0xca};
    if (!bytesAt(model.host, 0x001a90, release)) return {};
    struct NativeRange { const void** first = nullptr; const void** end = nullptr; const void** limit = nullptr; } range;
    if (owner.kind == ObjectKind::Line && draft && read<int>(draft, 8) >= 0 && bytesAt(model.host, 0x2c6800, lineResources)) {
        using Collect = void (*)(void*, NativeRange*, const void*);
        reinterpret_cast<Collect>(model.host->exeBase + 0x2c6800)(model.game, &range, draft);
    } else if (owner.kind == ObjectKind::Vehicle && bytesAt(model.host, 0x6f2de0, resources)) {
        using Collect = void (*)(const void*, NativeRange*, bool, bool);
        reinterpret_cast<Collect>(model.host->exeBase + 0x6f2de0)(owner.object, &range, false, false);
    }
    LoadFilterCapabilities result;
    if (range.first) {
        const auto cargo = span(model.host, &range, 0, 4096);
        result.vehicles = cargo.contains(read<const void*>(model.game, 0xc438));
        result.trains = cargo.contains(read<const void*>(model.game, 0xc440));
        result.passengers = cargo.contains(routeResource(model, "workers"));
        result.cargo.reserve(cargo.count);
        for (std::size_t i = 0; i < cargo.count; ++i) result.cargo.push_back(cargo.pointer(i));
        using Release = void (*)(void*, std::size_t, std::size_t);
        reinterpret_cast<Release>(model.host->exeBase + 0x001a90)(range.first, range.limit - range.first, sizeof(void*));
    }
    return result;
}

bool stopRuleFlag(const Model& model, Byte* rule, std::size_t offset, const char* label)
{
    bool flag = read<Byte>(rule, offset) != 0;
    if (!stockCheckbox(model.host, model.game, label, &flag)) return false;
    write(rule, offset, static_cast<Byte>(flag));
    return true;
}

bool stopPassengerGroup(const Model& model, Byte* rule, std::size_t first, const char* heading,
                        std::initializer_list<int> subgroups)
{
    bool changed = stopRuleFlag(model, rule, first, heading);
    if (changed) std::fill_n(rule + first + 1, subgroups.size(), rule[first]);
    ImGui::Indent();
    bool childChanged = false;
    std::size_t offset = first + 1;
    for (const int locale : subgroups) {
        const auto label = model.label(locale);
        if (!label.empty()) childChanged |= stopRuleFlag(model, rule, offset, label.c_str());
        ++offset;
    }
    ImGui::Unindent();
    if (childChanged)
        rule[first] = std::any_of(rule + first + 1, rule + offset, [](Byte value) { return value != 0; });
    return changed || childChanged;
}

bool drawStopTransfer(const Model& model, Byte* rule)
{
    constexpr Byte append[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20};
    const auto* transfer = read<const void*>(model.game, 0xc368);
    if (!transfer || !bytesAt(model.host, 0x0c8fe0, append)) return false;
    const auto saved = span(model.host, rule, 8, 1024, 16);
    if (saved.count > 1 || (saved.count && read<const void*>(saved.first, 0) != transfer)) return false;
    bool active = saved.count != 0;
    if (!stockCheckbox(model.host, model.game, "Force passengers to transfer", &active)) return false;
    if (active) {
        const struct { const void* resource; std::uint64_t zero; } entry{transfer, 0};
        using Append = void (*)(void*, const void*);
        reinterpret_cast<Append>(model.host->exeBase + 0x0c8fe0)(rule + 8, &entry);
    } else write(rule, 0x10, saved.first);
    return true;
}

bool drawPassengerStopRule(const Model& model, Byte* rule, bool transfer, bool enabledChanged)
{
    ImGui::PushID(rule);
    bool changed = stopPassengerGroup(model, rule, 0x20, "Workers", {0x73a, 0x73b, 0x73c});
    changed |= stopRuleFlag(model, rule, 0x24, "Passengers");
    changed |= stopPassengerGroup(model, rule, 0x25, "Students", {0x73d, 0x73e});
    changed |= stopRuleFlag(model, rule, 0x28, "Tourists");
    if (transfer) changed |= drawStopTransfer(model, rule);
    if ((changed || enabledChanged) && !(rule[0x20] || rule[0x24] || rule[0x25] || rule[0x28])) {
        rule[0] = 0;
        std::fill_n(rule + 0x20, 9, Byte(1));
    }
    ImGui::PopID();
    return changed;
}

bool stopFilterMarker(const Model& model, const Byte* rule, LoadFilterOffsets offsets)
{
    const auto* marker = read<const void*>(model.game, offsets.marker);
    const auto active = span(model.host, rule, 8, 1024, 16);
    for (std::size_t i = 0; i < active.count; ++i) {
        if (marker && read<const void*>(active.first, i * 16) == marker) return true;
    }
    return false;
}

bool toggleStopFilterMarker(const Model& model, Byte* rule, LoadFilterMode mode, bool selected)
{
    constexpr Byte add[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x30};
    if (selected) {
        if (!bytesAt(model.host, 0x700450, add)) return false;
        using Add = void (*)(void*, bool);
        reinterpret_cast<Add>(model.host->exeBase + 0x700450)(rule, mode == LoadFilterMode::Trains);
        return true;
    }
    constexpr std::size_t entrySize = 16;
    const auto* marker = read<const void*>(model.game, loadFilterOffsets(mode).marker);
    const auto active = span(model.host, rule, 8, 1024, entrySize);
    for (std::size_t i = 0; i < active.count; ++i) {
        auto* entry = const_cast<Byte*>(active.first) + i * entrySize;
        if (read<const void*>(entry, 0) != marker) continue;
        const auto size = (active.count - i) * entrySize;
        if (!writable(entry, size)) return false;
        std::memmove(entry, entry + entrySize, size - entrySize);
        write(rule, 0x10, active.first + (active.count - 1) * entrySize);
        return true;
    }
    return false;
}

std::size_t countStopFilters(const Model& model, const Byte* rule, LoadFilterOffsets offsets)
{
    return span(model.host, rule, offsets.groups, 4096, sizeof(int)).count +
           span(model.host, rule, offsets.resources, 4096).count + span(model.host, rule, offsets.models, 100000).count;
}

bool isPrisonerTransport(const Model& model, const ObjectWindow& owner)
{
    const auto hasPrisonerRole = [&](const void* vehicle) {
        if (!vehicle || !model.host->readablePtr(vehicle, 0x1750)) return false;
        const auto* def = read<const void*>(vehicle, 0x1748);
        if (!def || !model.host->readablePtr(def, 0x8640)) return false;
        const auto roles = span(model.host, def, 0x8630, 1024, 0x10);
        for (std::size_t i = 0; i < roles.count; ++i) {
            if (read<int>(roles.first, i * 0x10) == 0x25) return true;
        }
        return false;
    };
    if (owner.kind == ObjectKind::Vehicle) return hasPrisonerRole(owner.object);
    if (owner.kind == ObjectKind::Line) {
        const auto vehicles = span(model.host, owner.object, lineVehicles, 65536);
        return vehicles.count && hasPrisonerRole(vehicles.pointer(0));
    }
    return false;
}

bool isHorseTransport(const Model& model, const ObjectWindow& owner)
{
    if (owner.kind != ObjectKind::Vehicle || !model.host->readablePtr(owner.object, 0x1750)) return false;
    const auto* def = read<const void*>(owner.object, 0x1748);
    if (!def || !model.host->readablePtr(def, 0x8654)) return false;
    return read<int>(def, 0x8650) == 6 &&
           (read<std::uintptr_t>(def, 0x7c90) - read<std::uintptr_t>(def, 0x7c88)) >= 0x80;
}

bool drawStopPercentage(const Model& model, Byte* rule, bool unloading)
{
    const float current = read<float>(rule, 4);
    int pct = std::isfinite(current) ? std::clamp(static_cast<int>(std::lround(current * 100.0f)), 0, 100) : 100;
    const auto lbl = model.label(unloading ? 0x6c5 : 0x6c4);
    const char* title = lbl.empty() ? (unloading ? "On this station unload" : "On this station load") : lbl.c_str();
    ImGui::TextUnformatted(title);
    ImGui::SameLine();
    bool changed = false;
    if (ImGui::SmallButton("-10%")) {
        pct = std::max(0, pct - 10);
        changed = true;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.5f);
    if (ImGui::SliderInt("##pct", &pct, 0, 100, "%d%%")) changed = true;
    ImGui::SameLine();
    if (ImGui::SmallButton("+10%")) {
        pct = std::min(100, pct + 10);
        changed = true;
    }
    if (changed) write<float>(rule, 4, static_cast<float>(pct) / 100.0f);
    return changed;
}

std::string stopRuleSummary(const Byte* rule)
{
    const bool load = read<Byte>(rule, 0) != 0;
    const bool unload = read<Byte>(rule, loadSideSize) != 0;
    if (!load && !unload) return "Pass through";
    auto side = [](const Byte* r, const char* verb) {
        const float v = read<float>(r, 4);
        const int p = std::isfinite(v) ? std::clamp(static_cast<int>(std::lround(v * 100.0f)), 0, 100) : 100;
        char buf[48];
        std::snprintf(buf, sizeof buf, "%s %d%%%s", verb, p, read<Byte>(r, 0x28) ? " (wait)" : "");
        return std::string(buf);
    };
    if (load && unload) return side(rule, "Load") + " / " + side(rule + loadSideSize, "Unload");
    return load ? side(rule, "Load") : side(rule + loadSideSize, "Unload");
}

bool drawStopFilterControls(const Model& model, const ObjectWindow& owner, Byte* rule, bool unloading,
                            LoadFilterCapabilities capabilities)
{
    bool changed = false;
    ImGui::PushID(rule);
    const bool canOpen = owner.kind == ObjectKind::Vehicle &&
                         bytesAt(model.host, loadFilterPrepareRva, loadFilterPrepareCode);
    const bool horses = isHorseTransport(model, owner);
    for (const auto mode : {LoadFilterMode::Vehicles, LoadFilterMode::Trains}) {
        const bool trains = mode == LoadFilterMode::Trains;
        const auto offsets = loadFilterOffsets(mode);
        bool marker = stopFilterMarker(model, rule, offsets);
        const auto count = countStopFilters(model, rule, offsets);
        const bool available = (canOpen || owner.kind == ObjectKind::Line) &&
                               (trains ? capabilities.trains : capabilities.vehicles);
        if (!marker && !count && !available) continue;
        ImGui::PushID(int(mode));
        const auto breedLabel = (!trains && horses) ? model.label(0x361f) : std::string{};
        const auto* action = (!trains && horses)
            ? (breedLabel.empty() ? "Open breed selection" : breedLabel.c_str())
            : trains ? (unloading ? "Unload train types" : "Load train types")
                     : (unloading ? "Unload vehicle types" : "Load vehicle types");
        if (canOpen) {
            if (ImGui::SmallButton(action)) openVehicleStopFilter(model, owner, rule, mode);
        } else ImGui::TextUnformatted(action);
        if (count) {
            ImGui::SameLine();
            ImGui::TextDisabled(marker ? "%zu selected" : "%zu saved", count);
        }
        if (stockCheckbox(model.host, model.game, trains ? "Include train types" : "Include vehicle types", &marker))
            changed |= toggleStopFilterMarker(model, rule, mode, marker);
        review::nameItem(trains ? (unloading ? "Include train types when unloading" : "Include train types when loading") :
                                 (unloading ? "Include vehicle types when unloading" : "Include vehicle types when loading"));
        if (marker) {
            constexpr const char* conditions[]{"New and used", "New only", "Used only"};
            int condition = std::clamp(read<int>(rule, offsets.condition), 0, 2);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.f);
            if (live_ui::combo("##condition", &condition, conditions, IM_ARRAYSIZE(conditions))) {
                write(rule, offsets.condition, condition);
                changed = true;
            }
            review::nameItem(trains ? (unloading ? "Unload train condition" : "Load train condition") :
                                     (unloading ? "Unload vehicle condition" : "Load vehicle condition"));
            if (count) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Clear selection")) {
                    for (auto list : {offsets.groups, offsets.resources, offsets.models})
                        write(rule, list + sizeof(void*), read<const void*>(rule, list));
                    changed = true;
                }
                review::nameItem(unloading ? "Clear Unload selection" : "Clear Load selection");
            }
        }
        ImGui::PopID();
    }
    ImGui::PopID();
    return changed;
}

struct StopCommodity {
    const void* resource;
    std::uint64_t settings;
};
static_assert(sizeof(StopCommodity) == 0x10);
constexpr std::size_t stopCommoditiesOffset = 8, stopCommodityLimit = 4096;
constexpr Byte reserveStopCommodityCode[]{0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0x51, 0x10, 0x4c, 0x8b, 0xc9};

bool writeStopCommodities(const Model& model, Byte* rule, const std::vector<StopCommodity>& selection)
{
    constexpr auto stride = sizeof(StopCommodity);
    auto* storage = rule + stopCommoditiesOffset;
    const auto start = read<std::uintptr_t>(storage, 0);
    const auto end = read<std::uintptr_t>(storage, 8);
    const auto capacity = read<std::uintptr_t>(storage, 16);
    if (!writable(storage, 24) || capacity < end || end < start || (end - start) % stride ||
        (capacity - start) % stride || (capacity - start) / stride > stopCommodityLimit * 2 ||
        selection.size() > stopCommodityLimit || (!start && capacity) ||
        (start && capacity != start && !writable(reinterpret_cast<const void*>(start), capacity - start))) return false;

    const auto size = selection.size() * stride;
    if (size > capacity - start) {
        if (!bytesAt(model.host, 0x0c9690, reserveStopCommodityCode)) return false;
        using Reserve = void (*)(void*, std::size_t);
        reinterpret_cast<Reserve>(model.host->exeBase + 0x0c9690)(storage, selection.size() - (end - start) / stride);
    }
    auto* data = read<Byte*>(storage, 0);
    if (size && !writable(data, size)) return false;
    if (size) std::memcpy(data, selection.data(), size);
    write(storage, 8, size ? data + size : data);
    return true;
}

unsigned stopLiquidModes(const Model& model, const void* vehicle, bool includeVehicle)
{
    const auto definition = [&](const void* item) -> const void* {
        return model.host->readablePtr(item, 0x1750) ? read<const void*>(item, 0x1748) : nullptr;
    };
    const auto modes = [&](const void* item) {
        if (!model.host->readablePtr(item, 0x8654)) return 0u;
        const auto type = read<unsigned>(item, 0x8650) - 0xfu;
        return type < 2 ? 1u << type : 0u;
    };
    const auto* lead = definition(vehicle);
    if (!model.host->readablePtr(lead, 0x2bc)) return 0;
    unsigned result = includeVehicle ? modes(lead) : 0;
    if (read<unsigned>(lead, 0x2b8) - 3u < 3u) {
        const auto consist = span(model.host, vehicle, 0x3a0, 4096);
        for (std::size_t i = 0; i < consist.count; ++i) result |= modes(definition(consist.pointer(i)));
    }
    return result;
}

std::vector<const void*> stopCommodityOptions(const Model& model, const ObjectWindow& owner, const void* draft,
                                              Span selected, const LoadFilterCapabilities& capabilities,
                                              bool& hiddenLiquid)
{
    std::vector<const void*> options;
    const auto* transfer = read<const void*>(model.game, 0xc368);
    const auto add = [&](const void* resource) {
        if (!resource || resource == transfer || !model.host->readablePtr(resource, 0x50)) return;
        const int group = read<int>(resource, 0x44);
        if (group <= -5 || group == -2 || group == -1) return;
        if (std::find(options.begin(), options.end(), resource) == options.end()) options.push_back(resource);
    };
    for (const auto* resource : capabilities.cargo) add(resource);
    for (std::size_t i = 0; i < selected.count; ++i) add(read<const void*>(selected.first, i * sizeof(StopCommodity)));
    const auto* water = read<const void*>(model.game, 0xc428);
    const auto* sewage = read<const void*>(model.game, 0xc430);
    if (std::find(options.begin(), options.end(), water) == options.end() &&
        std::find(options.begin(), options.end(), sewage) == options.end()) return options;

    unsigned liquids = 0;
    if (owner.kind == ObjectKind::Vehicle) liquids = stopLiquidModes(model, owner.object, true);
    if (owner.kind == ObjectKind::Line && draft) {
        const auto vehicles = span(model.host, owner.object, lineVehicles, 65536);
        if (vehicles.count) {
            const auto type = read<unsigned>(draft, 8) - 0xfu;
            if (type < 2) liquids = 1u << type;
            for (std::size_t i = 0; i < vehicles.count && liquids != 3; ++i)
                liquids |= stopLiquidModes(model, vehicles.pointer(i), false);
        }
    }
    if (liquids == 1 || liquids == 2) {
        const auto end = std::remove(options.begin(), options.end(), liquids == 1 ? sewage : water);
        hiddenLiquid = end != options.end();
        options.erase(end, options.end());
    }
    return options;
}

bool drawStopCommodities(const Model& model, const ObjectWindow& owner, Byte* rule, bool unloading, const void* draft,
                          const LoadFilterCapabilities& capabilities)
{
    const auto active = span(model.host, rule, stopCommoditiesOffset, stopCommodityLimit, sizeof(StopCommodity));
    if (!active.first && read<const void*>(rule, 8) != read<const void*>(rule, 16)) return false;
    bool hiddenLiquid = false;
    auto options = stopCommodityOptions(model, owner, draft, active, capabilities, hiddenLiquid);
    const auto* vehicles = read<const void*>(model.game, 0xc438);
    const auto* trains = read<const void*>(model.game, 0xc440);
    const bool advancedAvailable = capabilities.vehicles || capabilities.trains ||
                                   std::find(options.begin(), options.end(), vehicles) != options.end() ||
                                   std::find(options.begin(), options.end(), trains) != options.end();
    options.erase(std::remove_if(options.begin(), options.end(), [&](const void* item) {
        return item == trains || item == vehicles;
    }), options.end());
    if (options.empty()) return false;

    const char* heading = unloading ? "Unload commodities" : "Load commodities";
    if (!ImGui::TreeNode(heading)) return false;
    const auto includes = [&](const void* item) {
        for (std::size_t i = 0; i < active.count; ++i) {
            if (read<const void*>(active.first, i * sizeof(StopCommodity)) == item) return true;
        }
        return false;
    };
    const bool filtered = std::any_of(options.begin(), options.end(), includes);
    const bool clear = filtered && ImGui::SmallButton("Clear commodity selection");
    if (filtered) review::nameItem(unloading ? "Clear unload commodities" : "Clear load commodities");
    else if (!active.count) ImGui::TextDisabled("Any compatible commodity");
    const void* clicked = nullptr;
    for (const auto* item : options) {
        const auto label = model.label(read<int>(item, 0x40));
        if (label.empty()) continue;
        ImGui::PushID(item);
        objectListIcon(managedSprite(model.host, read<const void*>(item, 0x48)));
        bool selected = includes(item);
        if (stockCheckbox(model.host, model.game, label.c_str(), &selected)) clicked = item;
        review::nameItem((std::string(unloading ? "Unload " : "Load ") + label).c_str());
        ImGui::PopID();
    }
    ImGui::TreePop();
    if (!clear && !clicked) return false;

    constexpr std::size_t wasteFractions[]{0xc458, 0xc468, 0xc470, 0xc478, 0xc480, 0xc488, 0xc490, 0xc4a0};
    const auto isWasteFraction = [&](const void* item) {
        return item && std::any_of(std::begin(wasteFractions), std::end(wasteFractions), [&](std::size_t offset) {
            return read<const void*>(model.game, offset) == item;
        });
    };
    const bool add = clicked && !includes(clicked);
    const bool replaceWaste = add && isWasteFraction(clicked);
    std::vector<StopCommodity> next;
    next.reserve(active.count + 1);
    for (std::size_t i = 0; i < active.count; ++i) {
        const auto entry = read<StopCommodity>(active.first, i * sizeof(StopCommodity));
        if (clear && std::find(options.begin(), options.end(), entry.resource) != options.end()) continue;
        if (clicked && (entry.resource == clicked || (replaceWaste && isWasteFraction(entry.resource)))) continue;
        next.push_back(entry);
    }
    if (add) next.push_back({clicked, 0});
    // Stock represents all compatible commodities with an empty vector. Keep any explicitly selected vehicle types.
    if (add && !advancedAvailable && !hiddenLiquid && next.size() == options.size() &&
        std::all_of(options.begin(), options.end(), [&](const void* item) {
            return std::any_of(next.begin(), next.end(), [item](const StopCommodity& entry) { return entry.resource == item; });
        })) next.clear();
    return writeStopCommodities(model, rule, next);
}

bool drawScheduleStopSide(const Model& model, const ObjectWindow& owner, Byte* rule, bool unloading,
                          bool transfer, const LoadFilterCapabilities& capabilities, const void* draft = nullptr)
{
    bool changed = lineStopRule(model, rule, unloading ? 0x6bf : 0x6c0, unloading ? "Unload" : "Load");
    if (!read<Byte>(rule, 0)) return changed;
    ImGui::PushID(rule);
    changed |= drawStopPercentage(model, rule, unloading);
    if (isPrisonerTransport(model, owner)) {
        const auto lbl = model.label(0x93dd);
        ImGui::TextDisabled("%s", lbl.empty() ? "Prisoners" : lbl.c_str());
        ImGui::PopID();
        return changed;
    }
    if (capabilities.passengers) {
        const bool pChanged = drawPassengerStopRule(model, rule, unloading && transfer, changed);
        ImGui::PopID();
        return pChanged || changed;
    }
    const auto waitLbl = model.label(unloading ? 0x6ff : 0x6fe);
    changed |= stopRuleFlag(model, rule, 0x28, waitLbl.empty() ? (unloading ? "Wait until unloaded" : "Wait until loaded") : waitLbl.c_str());
    changed |= drawStopCommodities(model, owner, rule, unloading, draft, capabilities);
    ImGui::PopID();
    return drawStopFilterControls(model, owner, rule, unloading, capabilities) || changed;
}

void lineSpacing(const Model& model, const ObjectWindow& window, Span vehicles, bool picking)
{
    const auto* line = window.object;
    constexpr Byte eligibility[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0x81, 0x48, 0x02, 0x00};
    constexpr Byte current[]{0x4c, 0x8b, 0xc1, 0x48, 0x8b, 0x89, 0x48, 0x02, 0x00, 0x00};
    if (read<int>(line, 4) != 1 || picking || !bytesAt(model.host, 0x4b76c0, eligibility) ||
        !bytesAt(model.host, 0x4b7980, current)) return;
    const auto allow = reinterpret_cast<bool (*)(const void*)>(model.host->exeBase + 0x4b76c0);
    const auto state = reinterpret_cast<bool (*)(const void*)>(model.host->exeBase + 0x4b7980);
    const bool eligible = allow(line);
    bool enabled = eligible && state(line);
    ImGui::BeginDisabled(!eligible);
    if (live_ui::checkbox("Line spacing", &enabled)) {
        for (std::size_t i = 0; i < vehicles.count; ++i) {
            auto* vehicle = const_cast<void*>(vehicles.pointer(i));
            if (writable(vehicle, 0x65c)) write(vehicle, 0x658, enabled ? 1 : 0);
        }
        write(const_cast<void*>(line), 0, static_cast<Byte>(enabled));
    }
    ImGui::EndDisabled();
    if (!eligible) ImGui::TextDisabled("The current route does not support spacing.");
    const auto lap = read<float>(line, 0x25c);
    if (std::isfinite(lap) && lap > 0) ImGui::Text("Average lap time  %.2f s", static_cast<double>(lap));
}

void drawLineSchedule(const Model& model, const ObjectWindow& window)
{
    const auto* host = model.host;
    auto* record = const_cast<void*>(window.window);
    const auto* line = window.object;
    if (!lineEditorAvailable(host) || !writable(record, lineDraft + sizeof(void*)) || !validSchedule(model, line)) return;
    auto* draft = read<void*>(record, lineDraft);
    if (!draft) {
        const auto clone = reinterpret_cast<void* (*)(void*, const void*)>(host->exeBase + 0x4bcd00);
        draft = clone(model.game, line);
        write(record, lineDraft, draft);
        write(record, selectedStop, -1);
    }
    if (!validSchedule(model, draft) || !writable(draft, 0x290)) return;

    const auto vehicles = span(host, line, lineVehicles, 65536);
    const auto stops = span(host, draft, lineStops, 4096);
    const auto rules = span(host, draft, lineRules, 4096, stopSize);
    const auto* manager = read<const void*>(model.game, lineManager);
    const bool custom = read<Byte>(line, 1) != 0;
    const bool front = native::frontWindow(model.game) == window.window;
    const auto* tool = read<const void*>(model.game, activeTool);
    const bool picking = tool && read<const void*>(model.game, toolWindow) == window.window;
    const bool stopPicking = picking && routeToolMatches(host, tool, "line_addstop");
    const bool assigning = picking && routeToolMatches(host, tool, "line_addstop_copy");
    const bool changes = changedSchedule(model, window);
    const bool sufficientStops = stops.count >= 2 || (custom && vehicles.count == 0);
    auto stop = read<int>(record, selectedStop);
    stop = std::clamp(stop, -1, static_cast<int>(stops.count) - 1);

    ImGui::TextDisabled("%zu stops  ·  %zu vehicles%s", stops.count, vehicles.count, changes ? "  ·  Unsaved changes" : "");
    if (custom) {
        std::array<char, 1021> name{};
        const auto current = utf8(host, reinterpret_cast<const wchar_t*>(static_cast<Byte*>(draft) + 0xc), 256);
        std::snprintf(name.data(), name.size(), "%s", current.c_str());
        ImGui::BeginDisabled(!front);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .66f);
        if (ImGui::InputText("Line name", name.data(), name.size())) {
            std::array<wchar_t, 256> converted{};
            if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), -1, converted.data(), converted.size()))
                std::memcpy(static_cast<Byte*>(draft) + 0xc, converted.data(), sizeof converted);
        }
        ImGui::EndDisabled();
    }

    bool detailTabActive = false;
    if (ImGui::BeginTabBar("Line details")) {
        if (ImGui::BeginTabItem("Schedule")) {
            ImGui::BeginDisabled(!front || (tool && !stopPicking));
            if (ImGui::Button(stopPicking ? "Finish picking stops" : "Add stop on map")) {
                if (stopPicking) clearRouteTool(model, record);
                else {
                    write(record, selectedStop, stop);
                    startRouteTool(model, record, draft, "line_addstop");
                }
            }
            ImGui::EndDisabled();
            const int lineType = read<int>(line, 4);
            constexpr Byte addStopSig[]{0x4c, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89, 0x4c, 0x24, 0x08, 0x55, 0x56};
            if ((lineType == 6 || lineType == 8 || lineType == 10) && bytesAt(host, 0x4bea20, addStopSig)) {
                const auto addBorderStop = [&](std::size_t borderOffset) {
                    const auto* border = read<const void*>(model.game, borderOffset);
                    if (!border) return;
                    reinterpret_cast<void (*)(std::uintptr_t, void*, const void*, int)>(
                        const_cast<Byte*>(host->exeBase) + 0x4bea20)(0, draft, border, stop);
                };
                ImGui::BeginDisabled(!front || picking);
                ImGui::SameLine();
                if (ImGui::SmallButton("Soviet border")) addBorderStop(0x11ba0);
                if (ImGui::IsItemHovered()) live_ui::tooltip("%s", model.label(0x1915).c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("Western border")) addBorderStop(0x11ba8);
                if (ImGui::IsItemHovered()) live_ui::tooltip("%s", model.label(0x1914).c_str());
                ImGui::EndDisabled();
            }
            if (stopPicking) ImGui::TextWrapped("Select a compatible stop or waypoint on the map.");
            if (!stops.count) ImGui::TextDisabled("No stops assigned.");
            const auto buildings = span(host, model.game, buildingsList, 1'000'000);
            if (ImGui::BeginChild("Scheduled stops", {0, ImGui::GetTextLineHeightWithSpacing() * 5.5f},
                                  ImGuiChildFlags_Borders)) {
                const auto clicked = ImGuiSelectableFlags_AllowDoubleClick;
                for (std::size_t i = 0; i < stops.count; ++i) {
                    const auto* target = stops.pointer(i);
                    const bool building = buildings.contains(target);
                    const auto name = building ? model.buildingName(target) : target ? "Unavailable stop" : "Waypoint";
                    const auto label = std::to_string(i + 1) + ". " + name;
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(label.c_str(), static_cast<int>(i) == stop, clicked) && front) {
                        stop = static_cast<int>(i);
                        write(record, selectedStop, stop);
                        if (!picking && building && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                            model.focus(target, 0);
                            model.open(target, 0, window);
                        }
                    }
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
            if (stop >= 0) {
                const auto* target = stops.pointer(stop);
                const bool special = depotStop(model, target);
                int move = -1;
                ImGui::BeginDisabled(!front || picking || special || stop == 0 || depotStop(model, stops.pointer(stop - 1)));
                if (ImGui::SmallButton("Move up")) move = stop - 1;
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(!front || picking || special || stop + 1 >= static_cast<int>(stops.count) ||
                                     depotStop(model, stops.pointer(stop + 1)));
                if (ImGui::SmallButton("Move down")) move = stop + 1;
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(!front || picking);
                const bool remove = ImGui::SmallButton("Remove stop");
                const bool liveStop = target && buildings.contains(target);
                if (liveStop) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Locate stop")) model.focus(target, 0);
                }
                if (move >= 0) {
                    moveLineStop(model, draft, stops, rules, stop, move);
                    write(record, selectedStop, move);
                } else if (remove) {
                    removeLineStop(model, draft, stop);
                    write(record, selectedStop, std::min(stop, static_cast<int>(stops.count) - 2));
                } else if (liveStop && !special) {
                    if (ImGui::TreeNode("Stop loading and unloading")) {
                        auto* rule = const_cast<Byte*>(rules.first) + stop * stopSize;
                        const auto capabilities = loadFilterCapabilities(model, window, draft);
                        const auto* definition = model.host->readablePtr(target, 0x320) ?
                                                 read<const void*>(target, 0x318) : nullptr;
                        const bool terminal = model.host->readablePtr(definition, 0x36c) && read<int>(definition, 0x368) == 0x60;
                        const bool mayUnload = !terminal || (read<int>(draft, 4) == 1 && read<int>(draft, 8) == 3);
                        const bool editable = front && !picking && read<int>(model.game, 0x13230) == -1;
                        ImGui::BeginDisabled(!editable);
                        if (!terminal) drawScheduleStopSide(model, window, rule, false, false, capabilities, draft);
                        else if (editable) write(rule, 0, Byte(0));
                        if (mayUnload) drawScheduleStopSide(model, window, rule + loadSideSize, true, true, capabilities, draft);
                        else if (editable) write(rule, loadSideSize, Byte(0));
                        ImGui::EndDisabled();
                        ImGui::TreePop();
                    }
                }
                ImGui::EndDisabled();
            }
            if (custom && stops.count) {
                ImGui::BeginDisabled(!front || picking);
                if (ImGui::SmallButton("Clear stops")) {
                    for (int i = static_cast<int>(stops.count); i-- > 0;) removeLineStop(model, draft, i);
                    write(record, selectedStop, -1);
                }
                ImGui::EndDisabled();
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Assigned vehicles")) {
            const auto liveStops = span(host, line, lineStops, 4096);
            ImGui::BeginDisabled(!front || liveStops.count < 2 || (tool && !assigning));
            if (ImGui::Button(assigning ? "Finish assigning vehicles" : "Assign vehicle on map")) {
                if (assigning) clearRouteTool(model, record);
                else startRouteTool(model, record, line, "line_addstop_copy");
            }
            ImGui::EndDisabled();
            constexpr Byte launchSig[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x50, 0x83, 0xb9};
            const bool canLaunch = bytesAt(host, 0x3da390, launchSig);
            const auto canLaunchVehicle = [&](const void* vehicle) -> bool {
                if (!canLaunch || !host->readablePtr(vehicle, 0x1750) || !liveVehicle(model, vehicle)) return false;
                if (!read<const void*>(vehicle, 0x4f8) || read<const void*>(vehicle, 0x4a0) || read<Byte>(vehicle, 0x608))
                    return false;
                const auto* def = read<const void*>(vehicle, 0x1748);
                if (def && host->readablePtr(def, 0x8678)) {
                    const int vtype = read<int>(def, 0x2b8);
                    const float speed = read<float>(def, 0x8674);
                    if (speed <= 1.0f && ((vtype - 3u) & ~3u) != 0 && vtype != 5) return false;
                }
                return true;
            };
            std::vector<const void*> parkedLaunchable;
            for (std::size_t i = 0; i < vehicles.count; ++i) {
                const auto* v = vehicles.pointer(i);
                if (canLaunchVehicle(v)) parkedLaunchable.push_back(v);
            }
            if (!parkedLaunchable.empty()) {
                ImGui::SameLine();
                ImGui::BeginDisabled(!front || picking);
                if (ImGui::Button("Launch all in depot")) {
                    const auto launchFn = reinterpret_cast<void (*)(void*, const void*)>(
                        const_cast<Byte*>(host->exeBase) + 0x3da390);
                    for (const auto* v : parkedLaunchable) {
                        if (liveVehicle(model, v) && writable(v, 0x1750)) launchFn(model.game, v);
                    }
                }
                ImGui::EndDisabled();
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(!front || picking);
            auto sellAll = model.label(0x4e29);
            if (sellAll.empty()) sellAll = "Sell all vehicles";
            if (ImGui::Button(sellAll.c_str())) requestSellAllVehicles(host, model.game, window.window);
            review::nameItem(sellAll.c_str());
            ImGui::EndDisabled();
            if (assigning) ImGui::TextWrapped("Select a compatible vehicle on the map to assign it to this line.");
            if (!vehicles.count) ImGui::TextDisabled("No vehicles use this line.");
            if (vehicles.count && ImGui::BeginTable("Line vehicles", 3, ImGuiTableFlags_RowBg)) {
                ImGui::TableSetupColumn("Vehicle", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed,
                                        ImGui::CalcTextSize("Heading to depot").x);
                ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Launch").x + 16.f);
                for (std::size_t i = 0; i < vehicles.count; ++i) {
                    const auto* vehicle = vehicles.pointer(i);
                    if (!host->readablePtr(vehicle, 0x1750) || !liveVehicle(model, vehicle)) continue;
                    const auto name = model.vehicleName(vehicle);
                    const auto* definition = read<const void*>(vehicle, 0x1748);
                    ImGui::PushID(vehicle);
                    ImGui::TableNextColumn();
                    if (objectListName(vehicleListIcon(host, definition), name.c_str()) && front && !picking) {
                        model.focus(vehicle, 1);
                        model.open(vehicle, 1, window);
                    }
                    review::nameItem(name.c_str());
                    ImGui::TableNextColumn();
                    drawLineVehicleStatus(vehicle);
                    ImGui::TableNextColumn();
                    if (canLaunchVehicle(vehicle)) {
                        ImGui::BeginDisabled(!front || picking);
                        auto launchLabel = model.label(0x6b2);
                        if (launchLabel.empty()) launchLabel = "Launch";
                        if (ImGui::SmallButton(launchLabel.c_str()) && liveVehicle(model, vehicle) && writable(vehicle, 0x1750))
                            reinterpret_cast<void (*)(void*, const void*)>(
                                const_cast<Byte*>(host->exeBase) + 0x3da390)(model.game, vehicle);
                        ImGui::EndDisabled();
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::EndTabItem();
        }
        if (vehicles.count && ImGui::BeginTabItem("Line detail")) {
            constexpr Byte clearSig[]{0x48, 0x8b, 0x81, 0x68, 0x02, 0x00, 0x00, 0x45, 0x33, 0xd2, 0x48, 0x2b};
            constexpr Byte spacingSupSig[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0x81, 0x48, 0x02, 0x00};
            constexpr Byte spacingOnSig[]{0x4c, 0x8b, 0xc1, 0x48, 0x8b, 0x89, 0x48, 0x02, 0x00, 0x00, 0x49, 0x2b};
            constexpr Byte lengthSig[]{0x4c, 0x8b, 0xdc, 0x49, 0x89, 0x5b, 0x10, 0x49, 0x89, 0x73, 0x18, 0x55};
            constexpr Byte activeCntSig[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x8b, 0x81, 0x48, 0x02, 0x00, 0x00};
            const auto segs = span(host, line, 0x260, 4096, sizeof(float));
            bool allSegsMeasured = segs.count > 0;
            for (std::size_t i = 0; i < segs.count; ++i) {
                if (read<float>(segs.first, i * sizeof(float)) < 0.0f) {
                    allSegsMeasured = false;
                    break;
                }
            }
            const float lapTime = read<float>(line, 0x25c);
            const int lineType = read<int>(line, 4);
            if (lineType == 1 && bytesAt(host, 0x4b76c0, spacingSupSig) && bytesAt(host, 0x4b7980, spacingOnSig)) {
                const bool supported = reinterpret_cast<bool (*)(const void*)>(host->exeBase + 0x4b76c0)(line);
                const bool enabled = supported && reinterpret_cast<bool (*)(const void*)>(host->exeBase + 0x4b7980)(line);
                if (!supported) {
                    ImGui::TextColored({.85f, .3f, .25f, 1.f}, "%s",
                                       model.label(0xbf1).empty() ? "Line spacing is not supported." : model.label(0xbf1).c_str());
                } else {
                    const char* statusText = vehicles.count < 2 ? "Need more vehicles"
                        : !enabled ? "Line spacing is disabled."
                        : !allSegsMeasured ? "Need to compute line length." : "Line spacing is enabled.";
                    const int statusId = vehicles.count < 2 ? 0xbed : !enabled ? 0xbee : !allSegsMeasured ? 0xbef : 0xbf0;
                    const auto localizedStatus = model.label(statusId);
                    bool spacing = enabled;
                    ImGui::BeginDisabled(!front || picking || !writable(line, 4));
                    if (live_ui::checkbox(localizedStatus.empty() ? statusText : localizedStatus.c_str(), &spacing)) {
                        for (std::size_t i = 0; i < vehicles.count; ++i) {
                            const auto* v = vehicles.pointer(i);
                            if (v && liveVehicle(model, v) && writable(v, 0x65c))
                                write<std::uint32_t>(const_cast<void*>(v), 0x658, spacing ? 1u : 0u);
                        }
                        write<Byte>(const_cast<void*>(line), 0, spacing ? 1 : 0);
                    }
                    ImGui::EndDisabled();
                }
            }
            using ReadInt = int (*)(const void*, const char*);
            detailTabActive = true;
            const auto setting = read<ReadInt>(host->exeBase, 0x8b10c8);
            const bool imperial = setting && setting(host->exeBase + 0xa07fd0, "UNITS_METRIC_IMPERIAL");
            const float factor = imperial ? 3.2808f : 1.0f;
            const auto unit = model.label(imperial ? 0x3607 : 0x254);
            const char* unitStr = unit.empty() ? (imperial ? "ft" : "m") : unit.c_str();
            const auto lenLabel = model.label(0xbeb);
            const auto spaceLabel = model.label(0xbec);
            const auto lapLabel = model.label(0xbfd);
            float lineLength = 0.0f;
            const bool hasLength = allSegsMeasured && bytesAt(host, 0x4b7ae0, lengthSig);
            if (hasLength) lineLength = reinterpret_cast<float (*)(const void*)>(host->exeBase + 0x4b7ae0)(line);
            if (hasLength && std::isfinite(lineLength))
                ImGui::Text("%s: %.2f %s", lenLabel.empty() ? "Line length" : lenLabel.c_str(),
                            double(lineLength * factor), unitStr);
            else
                ImGui::Text("%s: ---", lenLabel.empty() ? "Line length" : lenLabel.c_str());
            if (lineType == 1) {
                const int activeCount = (hasLength && vehicles.count >= 2 && bytesAt(host, 0x4b8530, activeCntSig))
                    ? reinterpret_cast<int (*)(const void*)>(host->exeBase + 0x4b8530)(line) : 0;
                if (activeCount >= 2 && std::isfinite(lineLength))
                    ImGui::Text("%s: %.2f %s", spaceLabel.empty() ? "Spacing length" : spaceLabel.c_str(),
                                double((lineLength / float(activeCount)) * factor), unitStr);
                else
                    ImGui::Text("%s: ---", spaceLabel.empty() ? "Spacing length" : spaceLabel.c_str());
            }
            if (std::isfinite(lapTime) && lapTime > 0.0f)
                ImGui::Text("%s: %.2f s", lapLabel.empty() ? "Average lap time" : lapLabel.c_str(), double(lapTime));
            else
                ImGui::Text("%s: ---", lapLabel.empty() ? "Average lap time" : lapLabel.c_str());
            if (bytesAt(host, 0x4b7a30, clearSig)) {
                ImGui::BeginDisabled(!front || picking || (!allSegsMeasured && lapTime <= 0.0f) || !writable(line, 0x270));
                const auto clearLabel = model.label(0xc0b);
                if (ImGui::SmallButton(clearLabel.empty() ? "Clear line data" : clearLabel.c_str()))
                    reinterpret_cast<void (*)(void*)>(const_cast<Byte*>(host->exeBase) + 0x4b7a30)(const_cast<void*>(line));
                ImGui::EndDisabled();
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    ImGui::Separator();
    ImGui::BeginDisabled(!front);
    if (!detailTabActive) lineSpacing(model, window, vehicles, picking);
    if (!sufficientStops) ImGui::TextDisabled("An operating schedule needs at least two stops.");
    ImGui::BeginDisabled(!changes || !sufficientStops || picking);
    const bool apply = ImGui::Button("Accept schedule changes");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!changes);
    const bool discard = ImGui::Button("Discard draft");
    ImGui::EndDisabled();
    if (custom) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Delete line")) ImGui::OpenPopup("Delete line?");
    }
    ImGui::EndDisabled();

    if (closeLineRequest == window.window) {
        closeLineRequest = nullptr;
        ImGui::OpenPopup("Discard schedule changes?");
    }
    if (ImGui::BeginPopupModal("Discard schedule changes?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Close the editor and discard this draft?");
        if (ImGui::Button("Discard and close")) {
            if (prepareLineWindowClose(host, model.game, window.window, false))
                native::closeInspector(model.game, window.window);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Keep editing")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopupModal("Delete line?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("Delete this line? Its assigned vehicles retain their individual schedules.");
        constexpr Byte code[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20, 0xc6, 0x41};
        if (ImGui::Button("Confirm delete line") && bytesAt(host, 0x4ba760, code)) {
            releaseLineDraft(model, window);
            reinterpret_cast<void (*)(const void*, const void*)>(host->exeBase + 0x4ba760)(manager, line);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (discard) releaseLineDraft(model, window);
    if (apply && commitSchedule(model, window, draft)) host->log("Republic UI  committed line schedule");
}

void buildingLink(const Model& model, const ObjectWindow& parent, const void* building, const char* label)
{
    auto name = model.buildingName(building);
    if (name.empty()) return;
    ImGui::PushID(label);
    ImGui::TextUnformatted(label);
    ImGui::SameLine();
    const auto* definition = model.host->readablePtr(building, 0x320) ? read<const void*>(building, 0x318) : nullptr;
    objectListIcon(buildingListIcon(model.host, model.game, definition));
    if (ImGui::SmallButton(name.c_str())) {
        const auto buildings = span(model.host, model.game, buildingsList, 1'000'000);
        if (buildings.contains(building)) model.open(building, 0, parent);
    }
    ImGui::PopID();
}

void vehicleSchedule(const Model& model, const ObjectWindow& window)
{
    const auto* vehicle = window.object;
    const auto* line = read<const void*>(vehicle, 0x650);
    if (liveLine(model, line)) {
        const auto name = utf8(model.host, reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(line) + 0xc), 255);
        if (!name.empty()) ImGui::TextWrapped("Line  %s", name.c_str());
        if (ImGui::Button("Edit route")) model.open(line, 8, window);
    }
    const auto picker = vehicleMapPicker(model.host, model.game, window.window);
    const bool pickingStops = picker == VehicleMapPicker::Stop;
    const bool copying = picker == VehicleMapPicker::Copy;
    const bool mayEdit = toolAllowed(model, vehicle, vehicleAddStop);
    const bool mayCopy = toolAllowed(model, vehicle, vehicleCopySchedule);
    const bool otherTool = read<const void*>(model.game, activeTool) && !pickingStops && !copying;
    const bool front = native::frontWindow(model.game) == window.window;
    ImGui::BeginDisabled(!front || otherTool);
    if (mayEdit || pickingStops) {
        if (liveLine(model, line)) ImGui::SameLine();
        ImGui::BeginDisabled(copying);
        if (ImGui::Button(pickingStops ? "Finish picking stops" : "Add stop on map")) {
            if (pickingStops) clearRouteTool(model, window.window);
            else selectTool(model, window, vehicleAddStop);
        }
        if (front && !pickingStops && !otherTool && tutorialVehicleAction(model, vehicle, "AddVehicleStop"))
            drawTutorialControlCue("Tutorial vehicle cue", "Select a stop for the tutorial vehicle");
        ImGui::EndDisabled();
    }
    if (mayCopy || copying) {
        ImGui::BeginDisabled(pickingStops);
        if (ImGui::Button(copying ? "Finish copying schedule" : "Copy schedule to another vehicle")) {
            if (copying) clearRouteTool(model, window.window);
            else selectTool(model, window, vehicleCopySchedule);
        }
        ImGui::EndDisabled();
    }
    ImGui::EndDisabled();
    if (pickingStops) {
        ImGui::TextWrapped("Select a compatible stop or waypoint on the map.");
        review::nameHoverRegion("Vehicle stop selection");
    } else if (copying) {
        ImGui::TextWrapped("Select a compatible vehicle on the map.");
        review::nameHoverRegion("Vehicle schedule copy");
    }
    const auto stops = span(model.host, vehicle, vehicleStops, 4096);
    const auto entries = span(model.host, vehicle, vehicleStopRules, 4096, stopSize);
    if (!stops.count) {
        ImGui::TextDisabled("No stops assigned");
        return;
    }
    const auto current = read<unsigned>(vehicle, 0x698);
    const bool headingToDepot = read<Byte>(vehicle, 0x5fd) != 0;
    constexpr Byte removeSignature[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x56, 0x57, 0x41, 0x56};
    const bool mayRemove = mayEdit && !read<const void*>(model.game, activeTool) &&
        !line && !headingToDepot && stops.count == entries.count &&
        (stops.count > 2 || (stops.count > 1 && read<const void*>(vehicle, 0x4f0))) &&
        canRefreshVehicleLine(model, vehicle) && bytesAt(model.host, 0x6afe00, removeSignature);
    const bool mayEditPolicy = native::frontWindow(model.game) == window.window && stops.count == entries.count &&
                               !read<const void*>(model.game, activeTool) && canRefreshVehicleLine(model, vehicle) &&
                               mayEditVehicleStopRules(model, vehicle);
    int remove = -1;
    for (std::size_t i = 0; i < stops.count; ++i) {
        const auto* building = stops.pointer(i);
        if (headingToDepot && i + 1 == stops.count) ImGui::TextDisabled("Temporary depot stop");
        else if (building) {
            char label[32];
            std::snprintf(label, sizeof label, "%zu%s", i + 1, i == current ? "  Next" : "");
            buildingLink(model, window, building, label);
        } else {
            std::string name;
            if (i < entries.count) {
                const auto* city = read<const Byte*>(entries.first + i * 0x198, 0x190);
                if (city && model.host->readablePtr(city, 0x110))
                    name = utf8(model.host, reinterpret_cast<const wchar_t*>(city + 0x10), 128);
            }
            ImGui::Text("%zu%s  %s", i + 1, i == current ? "  Next" : "", name.empty() ? "Waypoint" : name.c_str());
        }
        if (mayRemove) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::SmallButton("Remove stop")) remove = static_cast<int>(i);
            ImGui::PopID();
        }
        if (stops.count != entries.count || (headingToDepot && i + 1 == stops.count)) continue;
        const bool loading = stopSupportsLoadFilters(model, vehicle, building, false);
        const bool unloading = stopSupportsLoadFilters(model, vehicle, building, true);
        if (!loading && !unloading) continue;
        auto* rule = const_cast<Byte*>(entries.first) + i * stopSize;
        const auto label = "Stop " + std::to_string(i + 1) + "  (" + stopRuleSummary(rule) + ")###stop" + std::to_string(i);
        if (ImGui::TreeNode(label.c_str())) {
            const auto capabilities = loadFilterCapabilities(model, window);
            ImGui::BeginDisabled(!mayEditPolicy || !writable(rule, stopSize));
            bool changed = false;
            if (loading) changed |= drawScheduleStopSide(model, window, rule, false, false, capabilities);
            if (unloading) {
                const auto* definition = read<const void*>(building, 0x318);
                changed |= drawScheduleStopSide(model, window, rule + loadSideSize, true,
                                                read<int>(definition, 0x368) == 1, capabilities);
            }
            ImGui::EndDisabled();
            if (changed) refreshVehicleLine(model, vehicle);
            ImGui::TreePop();
        }
    }
    if (remove >= 0 && liveVehicle(model, vehicle) && writable(vehicle, 0xd79) && writable(window.window, 0x268) &&
        writable(stops.first, stops.count * sizeof(void*)) && writable(entries.first, entries.count * 0x198)) {
        const auto* building = stops.pointer(static_cast<std::size_t>(remove));
        const auto erase = reinterpret_cast<bool (*)(const void*, int)>(model.host->exeBase + 0x6afe00);
        if (erase(vehicle, remove)) {
            refreshVehicleLine(model, vehicle);
            if (building && building == read<const void*>(vehicle, 0x530))
                write<const void*>(const_cast<void*>(vehicle), 0x530, nullptr);
            write<int>(const_cast<void*>(window.window), 0x264, -1);
        }
    }
}

const char* compatibilityTitle(CompatibilityMode mode)
{
    return mode == CompatibilityMode::Carriers ? "Can transport this vehicle" : "Can be loaded onto this vehicle";
}

CompatibilityMode vehicleCompatibilityMode(const Model& model, const void* vehicle, const void* definition)
{
    constexpr Byte smallLoad[]{0xf3, 0x0f, 0x10, 0x05, 0xa4, 0x08, 0x55, 0x00, 0x0f, 0x2f, 0x82, 0x74, 0x86};
    constexpr Byte stockAction[]{0x49, 0x8b, 0x97, 0x48, 0x17, 0x00, 0x00, 0xe8, 0x2d, 0xa0, 0xbe, 0xff};
    if (!bytesAt(model.host, prepareVehicleCompatibilityRva, prepareVehicleCompatibility) ||
        !bytesAt(model.host, 0x8176a7, stockAction) || !bytesAt(model.host, 0x4016e0, smallLoad) ||
        read<Byte>(definition, 0x294)) return CompatibilityMode::None;

    const auto type = read<unsigned>(definition, 0x2b8);
    const auto isSmallLoad = reinterpret_cast<bool (*)(const void*, const void*)>(model.host->exeBase + 0x4016e0);
    // Stock uses the same slot for unloaded cargo-capable vehicles and small loads.
    constexpr unsigned transportableTypes = 0x29a, carrierTypes = 0x40a;
    if (type <= 9 && (transportableTypes & (1u << type)) &&
        (read<int>(vehicle, 0x182c) || isSmallLoad(model.game, definition))) return CompatibilityMode::Carriers;

    const auto hasDeck = [&](const void* item) {
        return item && model.host->readablePtr(item, 0x7c90 + sizeof(void*)) &&
               span(model.host, item, 0x7c88, 1024, 0x80).count;
    };
    if (type == 4) {
        const auto consist = span(model.host, vehicle, 0x3a0, 4096);
        for (std::size_t i = 0; i < consist.count; ++i) {
            const auto* part = consist.pointer(i);
            if (part && model.host->readablePtr(part, 0x1750) && hasDeck(read<const void*>(part, 0x1748)))
                return CompatibilityMode::Loads;
        }
    } else if (type <= 10 && (carrierTypes & (1u << type)) && hasDeck(definition)) {
        return CompatibilityMode::Loads;
    }
    return CompatibilityMode::None;
}

void openVehicleCompatibility(const Model& model, const ObjectWindow& window, CompatibilityMode mode)
{
    const auto windows = span(model.host, model.game, windowList, 1024);
    auto* game = static_cast<Byte*>(model.game);
    if (!windows.count || windows.pointer(0) != window.window || !liveVehicle(model, window.object) ||
        !writable(game + vehicleCandidatesOffset, 0x48) || !writable(game + 0x129c8, sizeof(int))) return;
    const auto prepare = reinterpret_cast<void (*)(void*, int, const void*)>(
        model.host->exeBase + prepareVehicleCompatibilityRva);
    prepare(model.game, int(mode), window.object);
    write<int>(model.game, 0x129c8, -1);
    using Open = void* (*)(void*, unsigned, const void*, int, unsigned, int, int, const wchar_t*, const void*);
    reinterpret_cast<Open>(model.host->exeBase + openRva)(
        model.game, 3, window.object, 1, unsigned(mode), 0, 0, nullptr, window.window);
}

void vehicleCargo(const Model& model, const ObjectWindow& window)
{
    const auto* definition = read<const void*>(window.object, 0x1748);
    const auto mode = vehicleCompatibilityMode(model, window.object, definition);
    if (mode != CompatibilityMode::None) {
        const auto name = model.label(mode == CompatibilityMode::Carriers ? 0x178 : 0x179);
        if (ImGui::Button(name.empty() ? compatibilityTitle(mode) : name.c_str()))
            openVehicleCompatibility(model, window, mode);
    }

    const auto cargo = span(model.host, window.object, 0x3b8, 256, 0x10);
    for (std::size_t i = 0; i < cargo.count; ++i) {
        const auto* row = cargo.first + i * 0x10;
        const auto* resource = read<const void*>(row, 0);
        const float amount = read<float>(row, 8);
        if (!resource || !model.host->readablePtr(resource, 0x50) || !std::isfinite(amount) || amount <= 0.0f) continue;
        const auto name = model.label(read<int>(resource, 0x40));
        if (name.empty()) continue;
        const auto icon = managedSprite(model.host, read<const void*>(resource, 0x48));
        if (icon.image) {
            const float size = ImGui::GetTextLineHeight();
            ImGui::Image(icon.image, {size, size}, icon.min, icon.max);
            ImGui::SameLine();
        }
        ImGui::Text("%s  %.2f t", name.c_str(), double(amount));
    }
    const auto onboard = span(model.host, window.object, 0x488, 65536);
    if (onboard.count) ImGui::Text("Vehicles on board  %zu", onboard.count);
    if (vehicleCanDiscardCargo(model.host, model.game, window.object)) {
        auto label = model.label(0xbd9);
        if (label.empty()) label = "Discard all cargo";
        ImGui::BeginDisabled(native::frontWindow(model.game) != window.window);
        if (ImGui::Button(label.c_str())) requestDiscardVehicleCargo(model.host, model.game, window.window);
        review::nameItem(label.c_str());
        ImGui::EndDisabled();
    }
}

bool drawVehicleDefinitionPreview(const Model& model, const void* definition, int variant, float side,
                                  bool* cycleLivery = nullptr)
{
    auto preview = vehicleListIcon(model.host, definition, variant);
    if (!preview.image && variant != 0) preview = vehicleListIcon(model.host, definition);
    if (!preview.image) return false;

    if (cycleLivery) {
        *cycleLivery = ImGui::InvisibleButton("##vehicle artwork", {side, side}, ImGuiButtonFlags_EnableNav);
        review::nameItem("Change livery");
        itemTooltip("Change livery");
    } else ImGui::Dummy({side, side});
    const auto min = ImGui::GetItemRectMin();
    const auto max = ImGui::GetItemRectMax();
    drawSpriteOverlay(stockSprite(Art::hudWell, model.host, model.game), min, max);
    drawSpriteOverlay(preview, min, max);

    // The vehicle catalogue uses these definition fields for the same overlays as buildings.
    constexpr std::size_t workshopOffset = 0x9cf0, subscribedOffset = 0x9cf1, dlcOffset = 0x9cf4;
    using Badge = construction::BuildingBadge;
    if (model.host->readablePtr(definition, dlcOffset + sizeof(int))) {
        const auto dlc = read<int>(definition, dlcOffset);
        if (dlc >= int(Badge::DLC1) && dlc <= int(Badge::DLC5))
            drawSpriteOverlay(buildingBadgeSprite(model.host, model.game, static_cast<Badge>(dlc)), min, max);
        if (read<Byte>(definition, workshopOffset)) {
            const auto badge = read<Byte>(definition, subscribedOffset) ? Badge::Subscribed : Badge::Workshop;
            drawSpriteOverlay(buildingBadgeSprite(model.host, model.game, badge), min, max);
        }
    }
    return true;
}

bool canCycleVehicleLivery(const Byte* definition)
{
    return read<int>(definition, 0x6670) > 1 &&
           read<const void*>(definition, 0x7c58) == read<const void*>(definition, 0x7c60) &&
           writable(definition + 0x6674, sizeof(int));
}

void cycleVehicleLivery(const Byte* definition, int current)
{
    constexpr int variants = 32;
    current = std::clamp(current, 0, variants - 1);
    for (int i = 1; i < variants; ++i) {
        const int next = (current + i) % variants;
        if (!read<Byte>(definition, 0x2450 + next)) continue;
        write(const_cast<Byte*>(definition), 0x6674, next);
        return;
    }
}

bool drawVehiclePreview(const Model& model, const void* vehicle, const void* definition, const char* name)
{
    constexpr std::size_t colorVariantOffset = 0x1738;
    const auto variant = read<int>(vehicle, colorVariantOffset);
    if (!drawVehicleDefinitionPreview(model, definition, variant, ImGui::GetTextLineHeight() * 4.25f)) return false;
    itemTooltip("%s", name);
    return true;
}

std::string vehicleTypeName(const Model& model, int group)
{
    if (group < 0) return model.label(0x787);
    constexpr std::size_t typeSize = 0x44;
    const auto types = span(model.host, model.game, 0x128a0, 4096, typeSize);
    if (static_cast<std::size_t>(group) >= types.count) return {};
    const auto lookup = read<const wchar_t* (*)(const void*, int)>(model.host->exeBase, 0x8b1930);
    const int key = read<int>(types.first, static_cast<std::size_t>(group) * typeSize + 0x40);
    return lookup ? utf8(model.host, lookup(model.host->exeBase + 0x9e15a0, key), 224) : std::string{};
}

bool vehicleFavorite(const Model& model, const void* definition)
{
    constexpr Byte lookup[]{0x4c, 0x8b, 0x81, 0x20, 0x4e, 0x01, 0x00, 0x48, 0xb8};
    if (!bytesAt(model.host, 0x4e2fd0, lookup)) return false;
    const auto favored = reinterpret_cast<bool (*)(const void*, const char*)>(model.host->exeBase + 0x4e2fd0);
    return favored(model.game, reinterpret_cast<const char*>(static_cast<const Byte*>(definition) + 0x200));
}

void toggleVehicleFavorite(const Model& model, const void* definition, bool favored)
{
    constexpr Byte add[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18};
    constexpr Byte remove[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10};
    constexpr std::size_t favorites = 0x14e18;
    if (!bytesAt(model.host, 0x4e3060, add) || !bytesAt(model.host, 0x4e3220, remove) ||
        !writable(static_cast<Byte*>(model.game) + favorites, 3 * sizeof(void*))) return;
    const auto toggle = reinterpret_cast<void (*)(void*, const char*, int)>(model.host->exeBase +
                                                                           (favored ? 0x4e3220 : 0x4e3060));
    toggle(model.game, reinterpret_cast<const char*>(static_cast<const Byte*>(definition) + 0x200), 1);
}

void sortVehicleDefinitions(const Model& model, std::vector<const Byte*>& rows, int sort, bool direction)
{
    if (sort == 0) {
        std::stable_partition(rows.begin(), rows.end(), [&](const Byte* row) { return vehicleFavorite(model, row); });
        return;
    }
    constexpr Byte signature[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0xdf, 0x00, 0x00, 0x00, 0x48, 0x89, 0x4c, 0x24, 0x08};
    if (rows.size() < 2 || !bytesAt(model.host, 0x411940, signature)) return;
    struct NativeRange { const Byte** first; const Byte** end; const Byte** limit; };
    const auto end = rows.data() + rows.size();
    NativeRange range{rows.data(), end, end};
    const auto order = reinterpret_cast<void (*)(int, NativeRange*, int, bool)>(model.host->exeBase + 0x411940);
    // These stock comparators sort the pointer range in place. The sort never takes ownership of it.
    order(sort, &range, sort, direction);
}

void drawFixedConsistSummary(const Model& model, Span catalogue, const Byte* definition)
{
    constexpr std::size_t memberStride = 0x110, modelOffset = 0x100;
    const auto members = span(model.host, definition, 0x7c58, 256, memberStride);
    if (!members.count) return;
    const auto origin = reinterpret_cast<std::uintptr_t>(catalogue.first);
    for (std::size_t i = 0; i < members.count; ++i) {
        const auto address = read<std::uintptr_t>(members.first, i * memberStride + modelOffset);
        if (address < origin || (address - origin) % vehicleDefinitionSize ||
            (address - origin) / vehicleDefinitionSize >= catalogue.count) return;
    }
    ImGui::TextDisabled("%zu units", members.count + 1);
    review::nameHoverRegion("Fixed vehicle consist");
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) || !ImGui::BeginTooltip()) return;
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto translate = read<Lookup>(model.host->exeBase, 0x8b1930);
    ImGui::TextUnformatted("Fixed consist");
    for (std::size_t i = 0; translate && i < members.count; ++i) {
        const auto* part = read<const void*>(members.first, i * memberStride + modelOffset);
        const auto name = utf8(model.host, translate(model.host->exeBase + 0x9e15a0, read<int>(part, 0x280)), 224);
        if (name.empty()) ImGui::BulletText("Unit %zu", i + 2);
        else ImGui::BulletText("%s", name.c_str());
    }
    ImGui::EndTooltip();
}

const void* drawVehicleCatalogue(const Model& model, const ObjectWindow& window, const void* subject,
                                 const void* current, bool front, const VehiclePurchasePicker* purchase = nullptr,
                                 Span selection = {})
{
    const auto candidates = span(model.host, model.game, vehicleCandidatesOffset, 100000);
    const auto catalogue = span(model.host, model.game, vehicleCatalogueOffset, 100000, vehicleDefinitionSize);
    const bool replacement = window.kind == ObjectKind::VehicleReplacement;
    const bool loadFilter = window.kind == ObjectKind::VehicleLoadFilter;
    const bool production = window.kind == ObjectKind::VehicleProduction;
    const bool used = purchase && purchase->used;
    struct CatalogueViewState {
        const void* window = nullptr;
        const void* subject = nullptr;
        ObjectKind kind = ObjectKind::None;
        char search[128]{};
        bool vanilla = true;
        bool workshop = true;
        int group = -1;
        int sort = 0;
        bool direction = true;
        std::string notice;
    };
    static CatalogueViewState state;
    if (state.window != window.window || state.subject != subject || state.kind != window.kind) {
        state = {};
        state.window = window.window;
        state.subject = subject;
        state.kind = window.kind;
    }

    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##vehicle catalogue search", "Search vehicles", state.search, sizeof state.search);
    review::nameItem("Search vehicles");
    const auto vanillaLabel = model.label(0x9f02);
    const auto workshopLabel = model.label(0x9f01);
    stockCheckbox(model.host, model.game, vanillaLabel.empty() ? "Vanilla items" : vanillaLabel.c_str(), &state.vanilla);
    ImGui::SameLine();
    stockCheckbox(model.host, model.game, workshopLabel.empty() ? "Workshop items" : workshopLabel.c_str(), &state.workshop);

    const auto lookupName = read<const wchar_t* (*)(const void*, int)>(model.host->exeBase, 0x8b1930);
    wchar_t search[128]{};
    const bool searching = state.search[0] &&
        MultiByteToWideChar(CP_UTF8, 0, state.search, -1, search, IM_ARRAYSIZE(search)) > 1;
    std::vector<const Byte*> rows;
    std::vector<int> groups;
    std::unordered_set<const Byte*> seenUsed;
    rows.reserve(candidates.count);
    for (std::size_t i = 0; lookupName && i < candidates.count; ++i) {
        const auto* definition = static_cast<const Byte*>(candidates.pointer(i));
        const auto offset = reinterpret_cast<std::uintptr_t>(definition) - reinterpret_cast<std::uintptr_t>(catalogue.first);
        if (!catalogue.first || offset % vehicleDefinitionSize || offset / vehicleDefinitionSize >= catalogue.count) continue;
        if (purchase && !vehiclePurchaseCandidate(model.host, model.game, *purchase, definition)) continue;
        if (used && !seenUsed.insert(definition).second) continue;
        const bool workshop = read<Byte>(definition, 0x9cf0);
        if (!(workshop ? state.workshop : state.vanilla) && !vehicleFavorite(model, definition)) continue;
        const auto* name = lookupName(model.host->exeBase + 0x9e15a0, read<int>(definition, 0x280));
        if (!name || !model.host->readablePtr(name, 224 * sizeof(wchar_t)) || !*name) continue;
        if (searching && FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | NORM_IGNORECASE,
                                      name, -1, search, -1, nullptr, nullptr, nullptr, 0) < 0) continue;
        const auto types = span(model.host, definition, 0x9708, 256, sizeof(int));
        for (std::size_t j = 0; j < types.count; ++j) {
            const int type = read<int>(types.first, j * sizeof(int));
            if (std::find(groups.begin(), groups.end(), type) == groups.end()) groups.push_back(type);
        }
        rows.push_back(definition);
    }
    std::sort(groups.begin(), groups.end());
    if (std::find(groups.begin(), groups.end(), state.group) == groups.end()) state.group = -1;
    if (state.group >= 0) {
        rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const Byte* row) {
            const auto types = span(model.host, row, 0x9708, 256, sizeof(int));
            for (std::size_t i = 0; i < types.count; ++i) {
                if (read<int>(types.first, i * sizeof(int)) == state.group) return false;
            }
            return true;
        }), rows.end());
    }

    const auto type = vehicleTypeName(model, state.group);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.f);
    if (ImGui::BeginCombo("##vehicle type", type.empty() ? "Show all" : type.c_str())) {
        const auto all = vehicleTypeName(model, -1);
        if (ImGui::Selectable(all.empty() ? "Show all" : all.c_str(), state.group < 0)) state.group = -1;
        for (const int group : groups) {
            const auto name = vehicleTypeName(model, group);
            if (name.empty()) continue;
            ImGui::PushID(group);
            if (ImGui::Selectable(name.c_str(), state.group == group)) state.group = group;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    review::nameItem("Filter by type");
    ImGui::SameLine();
    constexpr int sortLabels[]{0x1f5f, 0x1f68, 0x1f4e, 0x1f53, 0x83e, 0x1f50, 0x1f52,
                               0x7a1, 0x79e, 0xbdf, 0x1fdb, 0x1fdc};
    if (state.sort == 2 && (state.group >= 0 || groups.size() < 2)) state.sort = 0;
    const auto sortLabel = model.label(sortLabels[state.sort]);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.f);
    if (ImGui::BeginCombo("##vehicle sort", sortLabel.empty() ? "Default" : sortLabel.c_str())) {
        for (int i = 0; i < IM_ARRAYSIZE(sortLabels); ++i) {
            if (i == 2 && (state.group >= 0 || groups.size() < 2)) continue;
            const auto label = model.label(sortLabels[i]);
            if (label.empty()) continue;
            ImGui::PushID(i);
            if (ImGui::Selectable(label.c_str(), state.sort == i)) {
                state.sort = i;
                state.direction = i < 3 || i > 5;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    review::nameItem("Sort vehicles");
    if (state.sort) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Reverse order")) state.direction = !state.direction;
    }
    if (rows.empty()) {
        const auto eligible = candidates.count - (replacement && candidates.count ? 1 : 0);
        ImGui::TextDisabled(eligible ? "No vehicles match these filters" : purchase ? "No vehicles available" :
                            production ? "No models available for production" : "No compatible vehicles");
        return nullptr;
    }
    sortVehicleDefinitions(model, rows, state.sort, state.direction);

    const char* currency = purchase && purchase->currency == 1 ? "USD" : "RUB";
    const auto present = model.label(0x7bf);
    const auto wear = used ? model.label(0x1030) : std::string{};
    const auto years = used ? model.label(0xdea9) : std::string{};
    const float thumb = ImGui::GetTextLineHeight() * 2.5f;
    constexpr auto tableFlags = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;
    const float footer = production ? -2.f * ImGui::GetFrameHeightWithSpacing() :
        purchase ? -ImGui::GetTextLineHeightWithSpacing() : 0.f;
    if (!ImGui::BeginTable("Vehicle catalogue", purchase ? 4 : 3, tableFlags, {0, footer})) return nullptr;
    ImGui::TableSetupColumn("Preview", ImGuiTableColumnFlags_WidthFixed, thumb);
    ImGui::TableSetupColumn("Vehicle", ImGuiTableColumnFlags_WidthStretch);
    if (purchase) ImGui::TableSetupColumn(currency, ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 7.f);
    ImGui::TableSetupColumn("Favorite", ImGuiTableColumnFlags_WidthFixed, ImGui::GetTextLineHeight());
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows.size()));
    const void* chosen = nullptr;
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const auto* row = rows[i];
            const auto name = utf8(model.host, lookupName(model.host->exeBase + 0x9e15a0, read<int>(row, 0x280)), 224);
            ImGui::PushID(row);
            ImGui::TableNextRow(0, thumb + ImGui::GetStyle().CellPadding.y * 2);
            ImGui::TableSetColumnIndex(0);
            bool cycle = false;
            const int livery = read<int>(row, 0x6674);
            const bool canCycle = (purchase || production) && front && canCycleVehicleLivery(row);
            drawVehicleDefinitionPreview(model, row, livery, thumb, canCycle ? &cycle : nullptr);
            if (cycle) cycleVehicleLivery(row, livery);
            ImGui::TableSetColumnIndex(1);
            if (replacement || purchase || loadFilter || production) {
                ImGui::BeginDisabled(!front);
                if (ImGui::Selectable(name.c_str(), row == current || selection.contains(row))) chosen = row;
                review::nameItem(name.c_str());
                ImGui::EndDisabled();
            } else {
                ImGui::TextUnformatted(name.c_str());
                review::nameHoverRegion(name.c_str());
            }
            const int first = std::max(1900, read<int>(row, 0x9ba0));
            const int last = read<int>(row, 0x9ba8);
            const auto country = model.label(read<int>(row, 0x9bb0));
            const char* separator = country.empty() ? "" : "  ·  ";
            if (last >= first && last < 2021)
                ImGui::TextDisabled("%d–%d%s%s", first, last, separator, country.c_str());
            else ImGui::TextDisabled("%d–%s%s%s", first, present.empty() ? "present" : present.c_str(),
                                     separator, country.c_str());
            const auto offer = used ? usedVehicleOffer(model.host, model.game, *purchase, row) : UsedVehicleOffer{};
            if (offer.valid) {
                ImGui::TextDisabled("%s %.0f%%  ·  %.0f %s", wear.empty() ? "Wear and tear" : wear.c_str(), offer.wear * 100.0,
                                    offer.ageYears, years.empty() ? "years" : years.c_str());
                review::nameHoverRegion((std::string(wear.empty() ? "Wear and tear" : wear.c_str()) + " " + name).c_str());
            }
            if (purchase) {
                ImGui::TableSetColumnIndex(2);
                const auto quote = vehiclePurchaseQuote(model.host, model.game, *purchase, row);
                if (quote.status == VehiclePurchaseStatus::AlreadyLicensed) {
                    ImGui::TextDisabled("Licensed");
                    review::nameHoverRegion("Licensed");
                } else if (quote.status != VehiclePurchaseStatus::Unsupported) {
                    char price[96]{};
                    if (quote.rub > 0 && quote.usd > 0)
                        std::snprintf(price, sizeof price, "%.2f RUB + %.2f USD", quote.rub, quote.usd);
                    else if (quote.usd > 0)
                        std::snprintf(price, sizeof price, "%.2f USD", quote.usd);
                    else if (quote.rub > 0)
                        std::snprintf(price, sizeof price, "%.2f RUB", quote.rub);
                    else
                        std::snprintf(price, sizeof price, "%.2f %s", used ? offer.price : quote.amount, currency);
                    ImGui::TextUnformatted(price);
                    review::nameHoverRegion(price);
                } else ImGui::TextDisabled("Stock controls");
                const auto team = !purchase->license ? vehiclePurchaseTeam(model.host, row) : VehiclePurchaseTeam{};
                if (team.maximum) {
                    char caption[32]{};
                    std::snprintf(caption, sizeof caption, "%u %s###Horse team", team.selected, team.selected == 1 ? "horse" : "horses");
                    ImGui::BeginDisabled(!front);
                    if (ImGui::SmallButton(caption)) cycleVehiclePurchaseTeam(model.host, model.game, window.window, row);
                    review::nameItem("Change horse team");
                    ImGui::EndDisabled();
                    itemTooltip("Change horse team size · up to %u", team.maximum);
                }
                drawFixedConsistSummary(model, catalogue, row);
            }
            ImGui::TableSetColumnIndex(purchase ? 3 : 2);
            const bool favored = vehicleFavorite(model, row);
            const char* starLabel = favored ? "Remove from favorites" : "Add to favorites";
            const auto star = gameSprite(model.host, model.game, 0xb110);
            ImGui::BeginDisabled(!front);
            bool toggle = false;
            if (star.image) {
                const ImVec4 ink = favored ? ImVec4{1.f, .76f, .32f, 1.f} : ImVec4{.72f, .72f, .72f, 1.f};
                toggle = framedIconButton(starLabel, star, ImGui::GetTextLineHeight(), favored, {}, 0.f, ink);
            } else {
                toggle = ImGui::SmallButton(favored ? "*" : "+");
                review::nameItem(starLabel);
                itemTooltip("%s", starLabel);
            }
            ImGui::EndDisabled();
            if (toggle) toggleVehicleFavorite(model, row, favored);
            ImGui::PopID();
        }
    }
    ImGui::EndTable();
    if (!purchase) return chosen;
    if (!state.notice.empty()) {
        ImGui::TextUnformatted(state.notice.c_str());
        review::nameHoverRegion(state.notice.c_str());
    }
    if (!chosen) return nullptr;

    const auto quote = vehiclePurchaseQuote(model.host, model.game, *purchase, chosen);
    using Status = VehiclePurchaseStatus;
    switch (quote.status) {
    case Status::Unsupported: state.notice = "Open Stock controls for this vehicle."; break;
    case Status::Unavailable: state.notice = "This vehicle cannot be added to the depot right now."; break;
    case Status::NoCustomsConnection: state.notice = model.label(0x87f4); break;
    case Status::CustomsFull: state.notice = model.label(0xe6ba); break;
    case Status::AlreadyLicensed: state.notice = "This blueprint is already licensed."; break;
    case Status::InsufficientFunds: state.notice = "Insufficient funds."; break;
    case Status::Available:
        if (applyVehiclePurchaseChoice(model.host, model.game, window.window, *purchase, chosen))
            state.notice = std::string(purchase->license ? "Licensed " : "Purchased ") +
                           utf8(model.host, lookupName(model.host->exeBase + 0x9e15a0,
                                                       read<int>(chosen, 0x280)), 224) + '.';
        else state.notice = "Purchase could not be completed.";
        break;
    }
    return nullptr;
}

void drawVehicleCompatibility(const Model& model, const ObjectWindow& window, bool front)
{
    const auto subject = model.vehicleName(window.object);
    if (!subject.empty()) ImGui::TextWrapped("%s", subject.c_str());
    drawVehicleCatalogue(model, window, window.object, nullptr, front);
}

void drawVehiclePurchasePicker(const Model& model, const ObjectWindow& window, bool front)
{
    const auto picker = vehiclePurchasePicker(model.host, model.game, window.window);
    if (!picker.building) return;
    const auto name = model.buildingName(picker.building);
    if (!name.empty()) ImGui::TextWrapped("%s", name.c_str());
    drawVehicleCatalogue(model, window, picker.building, nullptr, front, &picker);
}

struct ProductionOrder {
    const Byte* definition;
    int livery, quantity;
};

static_assert(sizeof(ProductionOrder) == 0x10);

struct ProductionQueue {
    const Byte* last = nullptr;
    bool appendable = false;
    bool valid = false;
};

ProductionQueue productionQueue(const Model& model, const Byte* building)
{
    const auto first = read<std::uintptr_t>(building, productionQueueOffset);
    const auto end = read<std::uintptr_t>(building, productionQueueOffset + sizeof(void*));
    const auto limit = read<std::uintptr_t>(building, productionQueueOffset + 2 * sizeof(void*));
    if (!first) return {nullptr, !end && !limit, !end && !limit};
    if (first % alignof(ProductionOrder) || end < first || limit < end || (limit - first) % sizeof(ProductionOrder) ||
        (end - first) % sizeof(ProductionOrder) || (limit - first) / sizeof(ProductionOrder) > 65536 ||
        !model.host->readablePtr(reinterpret_cast<const void*>(first), limit - first)) return {};
    const auto* last = end == first ? nullptr : reinterpret_cast<const Byte*>(end - sizeof(ProductionOrder));
    return {last, end == limit || writable(reinterpret_cast<const void*>(end), sizeof(ProductionOrder)), true};
}

bool productionCatalogueModel(const Model& model, const void* definition)
{
    const auto catalogue = span(model.host, model.game, vehicleCatalogueOffset, 100000, vehicleDefinitionSize);
    const auto first = reinterpret_cast<std::uintptr_t>(catalogue.first);
    const auto selected = reinterpret_cast<std::uintptr_t>(definition);
    if (!first || selected < first) return false;
    const auto offset = selected - first;
    return offset % vehicleDefinitionSize == 0 && offset / vehicleDefinitionSize < catalogue.count;
}

void prepareProductionCatalogue(const Model& model, const void* building)
{
    using Prepare = void (*)(void*, int, const void*, float, bool);
    reinterpret_cast<Prepare>(model.host->exeBase + productionPrepareRva)(model.game, productionPickerMode, building, 0.f, false);
}

bool applyProductionChoice(const Model& model, const ObjectWindow& window, const Byte* definition)
{
    if (!matchesGame(model.host, model.game) || native::frontWindow(model.game) != window.window ||
        read<const void*>(model.game, activeTool) || !span(model.host, model.game, windowList, 1024).contains(window.window)) return false;
    const auto picker = readWindow(model.host, window.window);
    auto* building = static_cast<Byte*>(const_cast<void*>(picker.object));
    if (picker.kind != ObjectKind::VehicleProduction || picker.minimized || picker.object != window.object ||
        !productionPickerAvailable(model.host, model.game, building) || !productionCatalogueModel(model, definition)) return false;

    prepareProductionCatalogue(model, building);
    const auto candidates = span(model.host, model.game, vehicleCandidatesOffset, 100000);
    if (!candidates.contains(definition)) return false;
    const auto* factory = read<const Byte*>(building, 0x318);
    const float maxLength = read<float>(factory, 0x2c8);
    if (!std::isfinite(maxLength)) return false;
    if (maxLength > 0.f && read<int>(definition, 0x2b8) == 1) {
        constexpr Byte lengthCode[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0xf3, 0x0f, 0x10, 0x91, 0xb0, 0x7a, 0, 0};
        if (!bytesAt(model.host, modelLengthRva, lengthCode)) return false;
        const auto length = reinterpret_cast<float (*)(const void*)>(model.host->exeBase + modelLengthRva)(definition);
        if (!std::isfinite(length) || length > maxLength) return false;
    }

    const auto queue = productionQueue(model, building);
    const auto* current = read<const Byte*>(building, productionModelOffset);
    if (!queue.valid || (current && !productionCatalogueModel(model, current))) return false;
    constexpr int maxLiveries = 32;
    const int selectedLivery = read<int>(definition, 0x6674);
    if (selectedLivery < 0 || selectedLivery >= maxLiveries) return false;
    if (current && queue.last) {
        const auto last = read<ProductionOrder>(queue.last, 0);
        if (last.definition == definition && last.livery == selectedLivery) {
            constexpr auto quantityOffset = offsetof(ProductionOrder, quantity);
            if (last.quantity <= 0 || last.quantity == std::numeric_limits<int>::max() ||
                !writable(queue.last + quantityOffset, sizeof(int))) return false;
            write(const_cast<Byte*>(queue.last), quantityOffset, last.quantity + 1);
            return true;
        }
    }

    const auto* materialPath = definition + 0x450 + selectedLivery * 0x100;
    if (!*materialPath || !std::memchr(materialPath, 0, 0x100) ||
        !writable(definition + 0x350 + selectedLivery * sizeof(void*), sizeof(void*))) return false;
    if (!read<const void*>(definition, 0x2c0) && (!definition[0x6a78] || !std::memchr(definition + 0x6a78, 0, 0x100) ||
        !writable(definition, vehicleDefinitionSize))) return false;
    if (current) {
        if (!queue.appendable || !writable(building + productionQueueOffset, 3 * sizeof(void*))) return false;
    } else if (!writable(building + productionProgressOffset, sizeof(float)) ||
               !writable(building + productionModelOffset, sizeof(void*) + sizeof(int))) return false;

    int livery = selectedLivery;
    if (read<Byte>(building, productionRandomLiveryOffset)) {
        const int count = read<int>(definition, 0x6670);
        using Random = int (*)(int);
        const auto random = read<Random>(model.host->exeBase, 0x8b1ad0);
        if (count < 1 || count > maxLiveries || !random) return false;
        livery = random(count);
        if (livery < 0 || livery >= count) return false;
    }
    if (current) {
        const ProductionOrder order{definition, livery, 1};
        using Append = void (*)(void*, const ProductionOrder*);
        reinterpret_cast<Append>(model.host->exeBase + productionAppendRva)(building + productionQueueOffset, &order);
    } else {
        write(building, productionProgressOffset, 0.f);
        write(building, productionVariantOffset, livery);
        write(building, productionModelOffset, definition);
    }
    using LoadMesh = void (*)(void*, const void*);
    using LoadMaterial = void (*)(void*, const void*, int);
    reinterpret_cast<LoadMesh>(model.host->exeBase + productionMeshRva)(model.game, definition);
    reinterpret_cast<LoadMaterial>(model.host->exeBase + productionMaterialRva)(model.game, definition, selectedLivery);
    return true;
}

void drawVehicleProductionPicker(const Model& model, const ObjectWindow& window, bool front)
{
    struct Selection {
        const void* window = nullptr;
        const void* building = nullptr;
        const Byte* choice = nullptr;
        int frame = -1;
        bool prepared = false;
        std::string notice;
    };
    static Selection selection;
    if (!productionPickerAvailable(model.host, model.game, window.object)) return;
    const bool active = front && native::frontWindow(model.game) == window.window && !read<const void*>(model.game, activeTool);
    const auto buildingName = model.buildingName(window.object);
    if (!buildingName.empty()) ImGui::TextWrapped("%s", buildingName.c_str());
    if (!active) {
        if (selection.window == window.window) selection.prepared = false;
        ImGui::TextDisabled("Bring this picker to the front to choose a model");
        return;
    }

    const int frame = ImGui::GetFrameCount();
    if (selection.window != window.window || selection.building != window.object || selection.frame + 1 < frame) {
        selection = {};
        selection.window = window.window;
        selection.building = window.object;
    }
    selection.frame = frame;
    if (!selection.prepared) {
        prepareProductionCatalogue(model, window.object);
        selection.prepared = true;
    }
    const auto candidates = span(model.host, model.game, vehicleCandidatesOffset, 100000);
    if (selection.choice && (!candidates.contains(selection.choice) || !productionCatalogueModel(model, selection.choice)))
        selection.choice = nullptr;
    if (const auto* row = drawVehicleCatalogue(model, window, window.object, selection.choice, active)) {
        selection.choice = static_cast<const Byte*>(row);
        selection.notice.clear();
    }

    ImGui::BeginDisabled(!selection.choice);
    if (ImGui::Button("Add to production")) {
        const auto name = model.label(read<int>(selection.choice, 0x280));
        selection.notice = applyProductionChoice(model, window, selection.choice) ? "Added to production  " + name :
            "This model could not be queued here";
    }
    ImGui::EndDisabled();
    if (!selection.notice.empty()) {
        ImGui::TextUnformatted(selection.notice.c_str());
        review::nameHoverRegion(selection.notice.c_str());
    }
}

std::vector<const void*> stopFilterResources(const Model& model)
{
    std::vector<const void*> choices;
    const auto add = [&](const void* item) {
        if (item && model.host->readablePtr(item, 0x50) && std::find(choices.begin(), choices.end(), item) == choices.end())
            choices.push_back(item);
    };
    add(read<const void*>(model.game, 0xc4c0));
    add(read<const void*>(model.game, 0xc4b8));
    const auto resources = span(model.host, model.game, 0xc350, 4096, 0x380);
    constexpr std::size_t stockCargoAmounts[]{0xcc, 0x16c, 0xec, 0x1cc, 0x14c, 0x10c, 0x12c, 0x2ac, 0x30c, 0x32c};
    for (const auto offset : stockCargoAmounts) {
        for (std::size_t i = 0; i < resources.count; ++i) {
            const auto* item = resources.first + i * 0x380;
            if (read<float>(item, offset) > 0) add(item);
        }
    }
    const auto mixed = span(model.host, model.game, 0x12118, 4096);
    for (std::size_t i = 0; i < mixed.count; ++i) add(mixed.pointer(i));
    for (const auto* key : {"nuclearfuel", "nuclearfuelburned", "uf6"}) add(routeResource(model, key));
    return choices;
}

void drawVehicleStopFilter(const Model& model, const ObjectWindow& window, bool front)
{
    const auto policy = readVehicleStopFilter(model, window);
    if (!policy.rule) {
        ImGui::TextDisabled("The original stop is no longer available.");
        return;
    }
    const auto mode = read<LoadFilterMode>(window.window, 0x23c);
    const bool trains = mode == LoadFilterMode::Trains;
    const auto offsets = loadFilterOffsets(mode);
    const auto name = model.buildingName(policy.stop);
    ImGui::TextWrapped("%s %s at %s", policy.unloading ? "Unload" : "Load", trains ? "trains" : "vehicles", name.c_str());
    front = front && native::frontWindow(model.game) == window.window &&
            (!read<const void*>(policy.vehicle, 0x650) || canRefreshVehicleLine(model, policy.vehicle));
    const auto selection = span(model.host, policy.rule, offsets.models, 100000);
    const auto chosenResources = span(model.host, policy.rule, offsets.resources, 4096);
    const auto chosenGroups = span(model.host, policy.rule, offsets.groups, 4096, sizeof(int));
    bool changed = false;
    if (!ImGui::BeginTabBar("Stop load filter")) return;
    if (ImGui::BeginTabItem("Models")) {
        const auto* chosen = drawVehicleCatalogue(model, window, policy.rule, nullptr, front, nullptr, selection);
        constexpr Byte toggle[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x14, 0x01, 0x00, 0x00};
        const auto candidates = span(model.host, model.game, vehicleCandidatesOffset, 100000);
        if (chosen && candidates.contains(chosen) && bytesAt(model.host, 0x700560, toggle)) {
            using Toggle = void (*)(void*, const void*, bool);
            reinterpret_cast<Toggle>(model.host->exeBase + 0x700560)(policy.rule, chosen, trains);
            changed = true;
        }
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Resources")) {
        constexpr Byte toggle[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x77, 0x01, 0x00, 0x00};
        ImGui::BeginDisabled(!front || !bytesAt(model.host, 0x700680, toggle));
        if (ImGui::BeginChild("Eligible cargo")) {
            for (const auto* item : stopFilterResources(model)) {
                const auto description = model.label(read<int>(item, 0x40));
                if (description.empty()) continue;
                ImGui::PushID(item);
                objectListIcon(managedSprite(model.host, read<const void*>(item, 0x48)));
                bool selected = chosenResources.contains(item);
                if (stockCheckbox(model.host, model.game, description.c_str(), &selected)) {
                    using Toggle = void (*)(void*, const void*, bool);
                    reinterpret_cast<Toggle>(model.host->exeBase + 0x700680)(policy.rule, item, trains);
                    changed = true;
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::EndDisabled();
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("All models by type")) {
        constexpr Byte toggle[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x18};
        const auto groups = span(model.host, model.game, 0x12958, 4096, sizeof(int));
        ImGui::BeginDisabled(!front || !bytesAt(model.host, 0x700810, toggle));
        if (ImGui::BeginChild("Eligible types")) {
            for (std::size_t i = 0; i < groups.count; ++i) {
                const int group = read<int>(groups.first, i * sizeof(int));
                const auto description = vehicleTypeName(model, group);
                if (description.empty()) continue;
                bool selected = false;
                for (std::size_t j = 0; j < chosenGroups.count; ++j)
                    selected |= group == read<int>(chosenGroups.first, j * sizeof(int));
                ImGui::PushID(group);
                if (stockCheckbox(model.host, model.game, description.c_str(), &selected)) {
                    using Toggle = void (*)(void*, int, bool);
                    reinterpret_cast<Toggle>(model.host->exeBase + 0x700810)(policy.rule, group, trains);
                    changed = true;
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::EndDisabled();
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    if (changed && read<const void*>(policy.vehicle, 0x650)) refreshVehicleLine(model, policy.vehicle);
}

void drawVehicleReplacementPicker(const Model& model, const ObjectWindow& window, bool front)
{
    const auto picker = vehicleReplacementPicker(model.host, model.game, window.window);
    if (!picker.source) return;
    const auto source = model.label(read<int>(picker.source, 0x280));
    const auto none = model.label(0x1078);
    const char* clear = none.empty() ? "No type" : none.c_str();
    const auto current = picker.current ? model.label(read<int>(picker.current, 0x280)) : std::string{};
    if (!source.empty()) ImGui::TextWrapped("Replacing %s", source.c_str());
    ImGui::TextDisabled("Current replacement  %s", picker.current ? current.c_str() : clear);
    ImGui::BeginDisabled(!front);
    const bool remove = ImGui::Button(clear);
    ImGui::SameLine();
    const bool cancel = ImGui::Button("Cancel");
    ImGui::EndDisabled();
    if (cancel && native::closeInspector(model.game, window.window)) return;
    if (remove && applyVehicleReplacementChoice(model.host, model.game, window.window, picker, nullptr)) return;
    if (const auto* chosen = drawVehicleCatalogue(model, window, picker.source, picker.current, front))
        applyVehicleReplacementChoice(model.host, model.game, window.window, picker, chosen);
}

constexpr std::size_t repairVehicleSize = 0x1c30, repairAssignment = 0x1c28;
constexpr std::size_t repairRequest = 0x1c08, repairCooldown = 0x1c10;
constexpr std::size_t repairJobSize = 0x48, repairMaterialSize = 0x10;
constexpr std::size_t repairTarget = 0x20, repairMaterials = 0x30;

bool vehicleRepairAvailable(const Model& model, const void* vehicle)
{
    constexpr Byte maintenance[]{0x83, 0xb9, 0xc0, 0x04, 0x00, 0x00, 0x00, 0x7f, 0x24, 0x48, 0x8b, 0x81};
    return read<int>(model.game, 0x5e4) > 0 && model.host->readablePtr(vehicle, repairVehicleSize) &&
           bytesAt(model.host, 0x6f5670, maintenance) &&
           reinterpret_cast<bool (*)(const void*)>(model.host->exeBase + 0x6f5670)(vehicle);
}

bool validRepairVehicle(const Model& model, const void* vehicle)
{
    if (!vehicle || !model.host->readablePtr(vehicle, repairVehicleSize)) return false;
    const auto* definition = read<const void*>(vehicle, 0x1748);
    if (!definition || !model.host->readablePtr(definition, 0x9f50)) return false;
    const auto* carrier = read<const void*>(vehicle, 0x398);
    if (!carrier || read<int>(vehicle, 0x4c0) <= 0) return true;
    if (!model.host->readablePtr(carrier, repairVehicleSize)) return false;
    const auto* carrierDefinition = read<const void*>(carrier, 0x1748);
    return carrierDefinition && model.host->readablePtr(carrierDefinition, 0x9f50);
}

const void* repairEstimateTarget(const Model& model, const void* vehicle, const Span& attachments)
{
    constexpr Byte select[]{0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0xc9, 0xe8, 0x34, 0xfd, 0xff, 0xff};
    if (!bytesAt(model.host, 0x6f6740, select) || !validRepairVehicle(model, vehicle) ||
        (read<const void*>(vehicle, 0x3a0) != read<const void*>(vehicle, 0x3a8) && !attachments.count)) return nullptr;
    for (std::size_t i = 0; i < attachments.count; ++i)
        if (!validRepairVehicle(model, attachments.pointer(i))) return nullptr;
    const auto* target = reinterpret_cast<const void* (*)(const void*)>(model.host->exeBase + 0x6f6740)(vehicle);
    return target == vehicle || attachments.contains(target) ? target : nullptr;
}

struct VehicleRepairJob {
    const void* office = nullptr;
    const void* vehicle = nullptr;
    const Byte* record = nullptr;
    int index = -1;
};

VehicleRepairJob vehicleRepairJob(const Model& model, const void* vehicle)
{
    if (!vehicle || !model.host->readablePtr(vehicle, repairVehicleSize)) return {};
    const auto* assigned = read<const void*>(vehicle, repairAssignment);
    if (!assigned) return {};
    const auto buildings = span(model.host, model.game, buildingsList, 1'000'000);
    if (!buildings.contains(assigned) || !model.host->readablePtr(assigned, 0x1028)) return {};
    const auto* parent = read<const void*>(assigned, 0x1020);
    const auto* owner = parent ? parent : assigned;
    if (parent && (!buildings.contains(parent) || !model.host->readablePtr(parent, 0x1028))) return {};
    const auto jobs = span(model.host, owner, 0xff0, 10000, repairJobSize);
    for (std::size_t i = 0; i < jobs.count; ++i) {
        const auto* job = jobs.first + i * repairJobSize;
        if (read<const void*>(job, repairTarget) == vehicle) return {owner, vehicle, job, static_cast<int>(i)};
    }
    return {owner, vehicle};
}

bool repairWindowCanAct(const Model& model, const ObjectWindow& window, bool front)
{
    return front && read<int>(model.game, 0x13230) == -1 && !read<const void*>(model.game, activeTool) &&
           native::frontWindow(model.game) == window.window;
}

bool repairCancellationAvailable(const Model& model)
{
    constexpr Byte cancel[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0xc4, 0x03, 0x00, 0x00, 0x56, 0x41, 0x54};
    return bytesAt(model.host, 0x1c6ee0, cancel);
}

void cancelVehicleRepair(const Model& model, const ObjectWindow& window, bool front, const VehicleRepairJob& requested)
{
    if (!requested.record || !repairWindowCanAct(model, window, front) || !repairCancellationAvailable(model) ||
        !liveVehicle(model, requested.vehicle)) return;
    const auto current = vehicleRepairJob(model, requested.vehicle);
    if (current.record == requested.record && current.office == requested.office && current.index == requested.index)
        reinterpret_cast<void (*)(void*, const void*, int, bool)>(model.host->exeBase + 0x1c6ee0)(
            model.game, current.office, current.index, false);
}

std::string repairLabel(const Model& model, int key, const char* fallback)
{
    auto label = model.label(key);
    return label.empty() ? std::string(fallback) : label;
}

void drawRepairCooldown(const Model& model, double cooldown)
{
    const auto reason = repairLabel(model, 0x1099, "Vehicle was recently repaired");
    ImGui::TextWrapped("%s", reason.c_str());
    const auto remaining = repairLabel(model, 0xdeac, "Time left");
    constexpr Byte format[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x50, 0x10, 0x55, 0x57, 0x41, 0x56};
    constexpr Byte release[]{0xe9, 0x17, 0x01, 0x00, 0x00};
    struct GameString {
        wchar_t* text;
        int length;
    } duration{};
    if (bytesAt(model.host, 0x44ef40, format) && bytesAt(model.host, 0x890c04, release)) {
        reinterpret_cast<GameString* (*)(void*, GameString*, double, bool)>(model.host->exeBase + 0x44ef40)(
            model.game, &duration, cooldown, false);
        const auto text = duration.length > 0 && duration.length <= 224 ?
            utf8(model.host, duration.text, duration.length) : std::string{};
        if (duration.text) reinterpret_cast<void (*)(void*)>(model.host->exeBase + 0x890c04)(duration.text);
        if (!text.empty()) {
            ImGui::TextWrapped("%s  %s", remaining.c_str(), text.c_str());
            return;
        }
    }
    const auto days = repairLabel(model, 0x170, "days");
    ImGui::TextWrapped("%s  %.0f %s", remaining.c_str(), std::ceil(cooldown), days.c_str());
}

void drawRepairMaterials(const Model& model, const Span& materials, bool active)
{
    if (!materials.count) return;
    const auto* workdays = read<const void*>(model.game, 0xc368);
    const auto resources = span(model.host, model.game, 0xc350, 4096, 0x380);
    const auto first = reinterpret_cast<std::uintptr_t>(resources.first);
    const auto heading = repairLabel(model, 0x108f, "Resources required");
    ImGui::SeparatorText(heading.c_str());
    if (!ImGui::BeginTable("Repair inputs", active ? 3 : 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) return;
    ImGui::TableSetupColumn("Input", ImGuiTableColumnFlags_WidthStretch, 2.0f);
    ImGui::TableSetupColumn("Required");
    if (active) ImGui::TableSetupColumn("Remaining");
    ImGui::TableHeadersRow();
    for (std::size_t i = 0; i < materials.count; ++i) {
        const auto* row = materials.first + i * repairMaterialSize;
        const auto* resource = read<const void*>(row, 0);
        const auto address = reinterpret_cast<std::uintptr_t>(resource);
        const float total = read<float>(row, 0xc), delivered = read<float>(row, 8);
        if (!resource || (resource != workdays && (address < first || (address - first) % 0x380 ||
             (address - first) / 0x380 >= resources.count)) || !model.host->readablePtr(resource, 0x50) ||
             !std::isfinite(total) || total <= 0.0f || (active && !std::isfinite(delivered))) continue;
        const auto label = repairLabel(model, read<int>(resource, 0x40), resource == workdays ? "Workdays" : "Material");
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        objectListIcon(managedSprite(model.host, read<const void*>(resource, 0x48)));
        ImGui::TextUnformatted(label.c_str());
        ImGui::TableNextColumn();
        ImGui::Text("%.2f%s", double(total), resource == workdays ? "" : " t");
        if (active) {
            ImGui::TableNextColumn();
            ImGui::Text("%.2f%s", double(std::max(total - delivered, 0.0f)), resource == workdays ? "" : " t");
        }
    }
    ImGui::EndTable();
}

void drawRepairWear(const Model& model, const void* vehicle, const void* record, bool active)
{
    constexpr Byte wear[]{0x48, 0x83, 0xec, 0x28, 0x48, 0x8b, 0x81, 0x98, 0x03, 0x00, 0x00};
    constexpr Byte lifetime[]{0x48, 0x8b, 0x81, 0x48, 0x17, 0x00, 0x00, 0x0f, 0x57, 0xc0};
    if (!validRepairVehicle(model, vehicle) || !bytesAt(model.host, 0x6f6480, wear)) return;
    const auto current = reinterpret_cast<double (*)(const void*)>(model.host->exeBase + 0x6f6480)(vehicle);
    const auto name = repairLabel(model, 0x1030, "Wear");
    if (std::isfinite(current)) ImGui::Text("%s  %.0f%%", name.c_str(), std::clamp(current, 0.0, 1.0) * 100.0);
    if (active || !bytesAt(model.host, 0x6f64f0, lifetime)) return;
    const bool overhaul = read<Byte>(record, 0) != 0;
    const auto maximum = reinterpret_cast<double (*)(const void*)>(model.host->exeBase + 0x6f64f0)(vehicle);
    const auto restored = read<double>(vehicle, 0x1b98) + read<double>(record, 0x18);
    if (!overhaul && (!std::isfinite(restored) || !std::isfinite(maximum) || maximum <= 0.0)) return;
    const auto projected = repairLabel(model, 0x1090, "Wear after repair");
    ImGui::Text("%s  %.0f%%", projected.c_str(), overhaul ? 0.0 : std::clamp(1.0 - restored / maximum, 0.0, 1.0) * 100.0);
}

float repairProgress(const Model& model, const Span& materials)
{
    const auto* workdays = read<const void*>(model.game, 0xc368);
    for (std::size_t i = 0; workdays && i < materials.count; ++i) {
        const auto* row = materials.first + i * repairMaterialSize;
        if (read<const void*>(row, 0) != workdays) continue;
        const float total = read<float>(row, 0xc), delivered = read<float>(row, 8);
        return std::isfinite(total) && std::isfinite(delivered) && total > 0.0f ?
            std::clamp(delivered / total, 0.0f, 1.0f) : -1.0f;
    }
    return -1.0f;
}

bool drawActiveVehicleRepair(const Model& model, const ObjectWindow& window, const void* vehicle,
                             const VehicleRepairJob& job, bool front, bool vehicleInspector)
{
    ImGui::PushID(vehicle);
    if (vehicleInspector) {
        const auto name = validRepairVehicle(model, vehicle) ? model.vehicleName(vehicle) : std::string{};
        ImGui::SeparatorText(name.empty() ? "Active repair" : name.c_str());
        buildingLink(model, window, job.office, "Repair office");
    }
    if (!job.record) {
        ImGui::TextDisabled("Waiting for a repair job");
        ImGui::PopID();
        return false;
    }
    const int kind = read<int>(job.record, 4), workers = read<int>(job.record, 8), limit = read<int>(job.record, 0xc);
    const auto* serviceVehicle = read<const void*>(job.record, 0x28);
    constexpr Byte status[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x20};
    if (bytesAt(model.host, 0x218960, status) && validRepairVehicle(model, vehicle) &&
        (!serviceVehicle || model.host->readablePtr(serviceVehicle, repairVehicleSize))) {
        int key = 0;
        reinterpret_cast<std::uintptr_t (*)(const void*, int*)>(model.host->exeBase + 0x218960)(job.record, &key);
        const auto state = model.label(key);
        if (!state.empty()) ImGui::TextWrapped("%s", state.c_str());
    }
    if (kind == 2 && serviceVehicle) {
        ImGui::TextUnformatted("Service vehicle");
        drawVehicleLink(model.host, model.game, window.window, serviceVehicle, front);
    }
    drawRepairWear(model, vehicle, job.record, true);
    const auto workerLabel = repairLabel(model, 0x249, "Workers");
    constexpr Byte nominalCapacity[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0x99, 0x48, 0x17, 0x00, 0x00};
    const int nominal = bytesAt(model.host, 0x6f6b20, nominalCapacity) && validRepairVehicle(model, vehicle) ?
        reinterpret_cast<int (*)(const void*)>(model.host->exeBase + 0x6f6b20)(vehicle) : 0;
    if (workers >= 0 && limit >= 0) {
        if (nominal > limit) ImGui::Text("%s  %d / %d (%d)", workerLabel.c_str(), workers, limit, nominal);
        else ImGui::Text("%s  %d / %d", workerLabel.c_str(), workers, limit);
    }
    const float productivity = read<float>(job.record, 0x10);
    if (std::isfinite(productivity) && productivity >= 0.0f) {
        const auto label = repairLabel(model, 0x4ba, "Productivity");
        const double average = workers > 0 ? double(productivity) / workers : 0.0;
        ImGui::Text("%s  %.0f%%", label.c_str(), average * 100.0);
    }
    const auto materials = span(model.host, job.record, repairMaterials, 256, repairMaterialSize);
    const auto progress = repairProgress(model, materials);
    if (progress >= 0.0f) ImGui::ProgressBar(progress, {-FLT_MIN, 0});
    drawRepairMaterials(model, materials, true);

    const bool canCancel = repairWindowCanAct(model, window, front) && repairCancellationAvailable(model);
    const auto cancelLabel = repairLabel(model, 0x1089, "Cancel repair");
    ImGui::BeginDisabled(!canCancel);
    const bool cancel = ImGui::Button(cancelLabel.c_str());
    review::nameItem("Cancel repair");
    ImGui::EndDisabled();
    ImGui::PopID();
    return canCancel && cancel;
}

void drawRepairOfficeJobRows(const Model& model, const ObjectWindow& window, const Span& jobs, bool front)
{
    const auto heading = repairLabel(model, 1999, "Vehicle repair jobs");
    ImGui::SeparatorText(heading.c_str());
    if (!jobs.count) {
        ImGui::TextDisabled("No vehicle repair jobs");
        return;
    }
    VehicleRepairJob cancel;
    const bool mayOpenVehicle = front && native::frontWindow(model.game) == window.window;
    for (std::size_t i = 0; i < jobs.count; ++i) {
        const auto* record = jobs.first + i * repairJobSize;
        const auto* vehicle = read<const void*>(record, repairTarget);
        if (!validRepairVehicle(model, vehicle)) continue;
        const auto name = model.vehicleName(vehicle);
        const auto* definition = read<const void*>(vehicle, 0x1748);
        const auto materials = span(model.host, record, repairMaterials, 256, repairMaterialSize);
        const auto progress = repairProgress(model, materials);
        ImGui::PushID(vehicle);
        objectListIcon(vehicleListIcon(model.host, definition));
        const auto* label = name.empty() ? "Vehicle" : name.c_str();
        const bool open = progress >= 0.0f ? ImGui::TreeNode("Repair job", "%s  ·  %.0f%%", label, double(progress) * 100.0) :
                                               ImGui::TreeNode("Repair job", "%s", label);
        review::nameItem(label);
        if (open) {
            ImGui::BeginDisabled(!mayOpenVehicle);
            if (ImGui::SmallButton("Open vehicle") && liveVehicle(model, vehicle)) model.open(vehicle, 1, window);
            ImGui::EndDisabled();
            const VehicleRepairJob job{window.object, vehicle, record, static_cast<int>(i)};
            if (drawActiveVehicleRepair(model, window, vehicle, job, front, false)) cancel = job;
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    cancelVehicleRepair(model, window, front, cancel);
}

void drawVehicleRepair(const Model& model, const ObjectWindow& window, bool front)
{
    const auto* vehicle = window.object;
    const auto attachments = span(model.host, vehicle, 0x3a0, 1024);
    bool assigned = false;
    VehicleRepairJob cancel;
    for (std::size_t i = 0; i <= attachments.count; ++i) {
        const auto* unit = i == 0 ? vehicle : attachments.pointer(i - 1);
        const auto job = vehicleRepairJob(model, unit);
        if (!job.office) continue;
        assigned = true;
        if (drawActiveVehicleRepair(model, window, unit, job, front, true)) cancel = job;
    }
    if (assigned) {
        cancelVehicleRepair(model, window, front, cancel);
        return;
    }

    constexpr Byte construct[]{0x48, 0x89, 0x4c, 0x24, 0x08, 0x53, 0x48, 0x83, 0xec, 0x30};
    constexpr Byte eligible[]{0x48, 0x8b, 0x41, 0x20, 0x48, 0x85, 0xc0, 0x74, 0x2c};
    constexpr Byte release[]{0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0xca, 0x48, 0x83, 0xc8, 0xff};
    const auto* target = repairEstimateTarget(model, vehicle, attachments);
    if (!target || !bytesAt(model.host, 0x217df0, construct) || !bytesAt(model.host, 0x218920, eligible) ||
        !bytesAt(model.host, releaseRoadVectorRva, release)) {
        ImGui::TextDisabled("Repair estimate unavailable");
        return;
    }

    alignas(8) std::array<Byte, repairJobSize> estimate{};
    reinterpret_cast<void* (*)(void*, const void*)>(model.host->exeBase + 0x217df0)(estimate.data(), target);
    const auto materials = span(model.host, estimate.data(), repairMaterials, 256, repairMaterialSize);
    const bool eligibleNow = materials.count &&
        reinterpret_cast<bool (*)(const void*)>(model.host->exeBase + 0x218920)(estimate.data());
    ImGui::SeparatorText("Repair estimate");
    if (target != vehicle) drawVehicleLink(model.host, model.game, window.window, target, front);
    if (eligibleNow) {
        if (read<Byte>(estimate.data(), 0)) {
            const auto overhaul = repairLabel(model, 0x109a, "Overhaul required");
            ImGui::TextWrapped("%s", overhaul.c_str());
        }
        drawRepairWear(model, target, estimate.data(), false);
        const auto label = repairLabel(model, 0x249, "Workers");
        ImGui::Text("%s  %d", label.c_str(), read<int>(estimate.data(), 0xc));
        drawRepairMaterials(model, materials, false);
    } else {
        drawRepairWear(model, target, estimate.data(), true);
        const double cooldown = read<double>(target, repairCooldown);
        if (std::isfinite(cooldown) && cooldown > 0.0) drawRepairCooldown(model, cooldown);
        else {
            const auto label = repairLabel(model, 0x1091, "This vehicle does not need repair yet.");
            ImGui::TextWrapped("%s", label.c_str());
        }
    }
    const bool requested = read<Byte>(vehicle, repairRequest) != 0;
    const auto label = repairLabel(model, requested ? 0x1094 : 0x1093,
                                  requested ? "Withdraw repair request" : "Send for repair");
    const bool canRequest = (requested || eligibleNow) && !read<const void*>(vehicle, repairAssignment) &&
                            repairWindowCanAct(model, window, front);
    ImGui::BeginDisabled(!canRequest);
    if (ImGui::Button(label.c_str()) && liveVehicle(model, vehicle) &&
        writable(static_cast<const Byte*>(vehicle) + repairRequest, 1))
        write(const_cast<void*>(vehicle), repairRequest, Byte(!requested));
    review::nameItem(requested ? "Withdraw repair request" : "Send for repair");
    ImGui::EndDisabled();

    // The estimate owns an engine-allocated material vector. Live job vectors are borrowed.
    const auto first = read<std::uintptr_t>(estimate.data(), repairMaterials);
    const auto capacity = read<std::uintptr_t>(estimate.data(), repairMaterials + 2 * sizeof(void*));
    if (first && capacity >= first && (capacity - first) % repairMaterialSize == 0)
        reinterpret_cast<void (*)(std::uintptr_t, std::size_t, std::size_t)>(model.host->exeBase + releaseRoadVectorRva)(
            first, (capacity - first) / repairMaterialSize, repairMaterialSize);
}

enum class RoadDepartureSource { None, Vehicle, Depot };

constexpr std::size_t roadDepartureRva = 0x3da390, roadDepartureCancelRepairRva = 0x6f9320;
constexpr Byte roadDepartureCode[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x50};
constexpr Byte roadDepartureCancelRepairCode[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x56, 0x48, 0x83, 0xec, 0x20};

bool ordinaryRoadDepot(const TsmHost* host, const void* depot)
{
    if (!host->readablePtr(depot, 0x1199) || read<Byte>(depot, 0xea8) || read<Byte>(depot, 0x1198) ||
        read<const void*>(depot, 0x5b0) || !(read<float>(depot, 0x604) >= 1.f)) return false;
    const auto* definition = read<const void*>(depot, 0x318);
    return host->readablePtr(definition, 0x370) && read<int>(definition, 0x368) == 0xe &&
           read<int>(definition, 0x36c) != 0x24;
}

RoadDepartureSource roadDepartureSource(const Model& model, const void* window, const void* vehicle)
{
    const auto* host = model.host;
    if (!matchesGame(host, model.game) || !host->readablePtr(window, 0x24c) ||
        read<Byte>(window, 0) || read<Byte>(window, 1) || read<int>(window, 0x34) || read<int>(window, 0x23c) ||
        !host->readablePtr(vehicle, repairVehicleSize) || read<Byte>(vehicle, 0x608) ||
        read<const void*>(vehicle, 0x398) || read<const void*>(vehicle, 0x4a0) ||
        !bytesAt(host, roadDepartureRva, roadDepartureCode)) return RoadDepartureSource::None;

    const auto* definition = read<const void*>(vehicle, 0x1748);
    if (!host->readablePtr(definition, 0x8678) || read<int>(definition, 0x2b8) != 1 ||
        !(read<float>(definition, 0x8674) >= 1.f)) return RoadDepartureSource::None;
    const auto* parked = read<const void*>(vehicle, 0x4f0);
    if (!ordinaryRoadDepot(host, parked)) return RoadDepartureSource::None;

    const auto* target = read<const void*>(window, 0x240);
    const int category = read<int>(window, 0x248);
    if (category == 0 && target == parked)
        return span(host, vehicle, vehicleStops, 4096).count >= 2 ? RoadDepartureSource::Depot : RoadDepartureSource::None;
    if (category != 1 || target != vehicle || !bytesAt(host, roadDepartureCancelRepairRva, roadDepartureCancelRepairCode))
        return RoadDepartureSource::None;

    // The vehicle toolbar uses this slot for repair or a depot trip when there is no compatible assignment.
    const auto* assigned = read<const void*>(vehicle, 0x4f8);
    if (assigned) {
        constexpr Byte compatibleDepot[]{0x4d, 0x8b, 0xd0, 0x48, 0x85, 0xd2, 0x75, 0x03, 0x32, 0xc0, 0xc3};
        using Compatible = bool (*)(const void*, const void*, const void*, bool);
        if ((assigned != parked && !ordinaryRoadDepot(host, assigned)) || !bytesAt(host, 0x3da6a0, compatibleDepot) ||
            !reinterpret_cast<Compatible>(host->exeBase + 0x3da6a0)(model.game, assigned, vehicle, false))
            return RoadDepartureSource::None;
    } else if (read<int>(model.game, 0x5e4) > 0 && !read<Byte>(vehicle, 0x5fd)) {
        constexpr Byte maintenance[]{0x83, 0xb9, 0xc0, 0x04, 0x00, 0x00, 0x00, 0x7f, 0x24, 0x48, 0x8b, 0x81};
        if (!bytesAt(host, 0x6f5670, maintenance) || vehicleRepairAvailable(model, vehicle)) return RoadDepartureSource::None;
    }
    return RoadDepartureSource::Vehicle;
}

void drawSpacecraftControls(const Model& model, const ObjectWindow& window, const void* vehicle,
                            const void* definition, bool front)
{
    if (!definition || !model.host->readablePtr(definition, 0x9f70) || !read<Byte>(definition, 0x294)) return;
    if (read<const void*>(vehicle, 0x398) || read<const void*>(vehicle, 0x4f0)) return;
    if (!model.host->readablePtr(vehicle, 0x1a70)) return;

    constexpr Byte detachCode[]{0x48, 0x8b, 0xc4, 0x55, 0x53, 0x56, 0x48, 0x8d, 0xa8, 0xf8, 0xfe, 0xff, 0xff, 0x48};
    constexpr Byte maneuverCode[]{0x48, 0x8b, 0x51, 0x08, 0x48, 0xb8, 0xab, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0x2a};
    constexpr Byte reentryChkCode[]{0x44, 0x8b, 0x89, 0x5c, 0x17, 0x00, 0x00, 0x4c, 0x8b, 0xd1, 0x45, 0x85, 0xc9, 0x78};
    constexpr Byte reentryPrepCode[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7c, 0x24};
    constexpr Byte reentryRunCode[]{0x40, 0x57, 0x48, 0x81, 0xec, 0x80, 0x00, 0x00, 0x00, 0x83, 0xb9, 0x60, 0x17, 0x00};
    constexpr Byte researchCode[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7c, 0x24};
    constexpr Byte toolCode[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7c, 0x24};
    constexpr Byte capsuleCode[]{0x48, 0x83, 0xec, 0x08, 0x4c, 0x8b, 0xd1, 0x48, 0x85, 0xc9, 0x75, 0x07, 0x33, 0xc0};

    const auto lbl = [&](int key, const char* fallback) {
        auto s = model.label(key);
        return s.empty() ? std::string(fallback) : s;
    };

    const int flightState = read<int>(vehicle, 0x1a6c);
    const bool inOrbit = flightState == 1;
    const float orbitProg = read<float>(vehicle, 0x1a68);
    const int targetOrbit = read<int>(vehicle, 0x1760);
    const bool reentering = (orbitProg < 1.f || flightState == 2) && targetOrbit == -2;
    const bool deorbiting = (orbitProg < 1.f || flightState == 2) && targetOrbit == -1;
    const auto* parentModule = read<const void*>(vehicle, 0x4a0);
    const auto children = span(model.host, vehicle, 0x488, 64);
    const bool hasAttached = parentModule != nullptr || children.count > 0;
    const bool hasManeuver = bytesAt(model.host, 0x0319a0, maneuverCode) &&
        reinterpret_cast<std::size_t (*)(const void*)>(model.host->exeBase + 0x0319a0)(
            static_cast<const Byte*>(vehicle) + 0x738) != 0;

    ImGui::SeparatorText("Orbital operations");
    if (reentering) ImGui::TextColored({.85f, .55f, .18f, 1.f}, "%s", lbl(0x4853, "Reentry in Progress").c_str());
    else if (deorbiting) ImGui::TextColored({.85f, .32f, .26f, 1.f}, "%s", lbl(0x4855, "Deorbit in Progress").c_str());

    if (parentModule) {
        const auto name = liveVehicleName(model.host, model.game, parentModule);
        ImGui::TextUnformatted(lbl(0x4859, "Attached to module").c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(name.empty() ? "Parent module" : name.c_str()) && front)
            model.open(parentModule, 1, window);
    }
    if (children.count) {
        ImGui::Text("%s: %zu", lbl(0x485a, "Modules attached").c_str(), children.count);
        for (std::size_t i = 0; i < children.count; ++i) {
            const auto* child = children.pointer(i);
            if (!child) continue;
            ImGui::PushID(static_cast<int>(i));
            const auto name = liveVehicleName(model.host, model.game, child);
            if (ImGui::SmallButton(name.empty() ? "Module" : name.c_str()) && front)
                model.open(child, 1, window);
            ImGui::PopID();
        }
    }

    const bool mapToolActive = read<const void*>(model.game, activeTool) != nullptr;
    if (inOrbit) {
        if (parentModule) {
            const auto text = lbl(0x4858, "Detach from module");
            ImGui::BeginDisabled(!front || mapToolActive || !bytesAt(model.host, 0x693d40, detachCode));
            if (ImGui::Button(text.c_str()) && liveVehicle(model, vehicle))
                reinterpret_cast<void (*)(void*)>(model.host->exeBase + 0x693d40)(const_cast<void*>(vehicle));
            ImGui::EndDisabled();
        } else {
            bool locked = false;
            std::string researchTip;
            if (read<Byte>(model.game, 0x1450b) && bytesAt(model.host, 0x314140, researchCode)) {
                using LookupResearch = const Byte* (*)(void*, const char*);
                const auto* node = reinterpret_cast<LookupResearch>(model.host->exeBase + 0x314140)(
                    model.game, "space_orbital_rendezvous");
                if (node && model.host->readablePtr(node, 0x124) && read<float>(node, 0x120) < 1.f) {
                    locked = true;
                    researchTip = lbl(0x2b04, "Research required") + ": " +
                                  lbl(read<int>(node, 0x60), "Orbital rendezvous");
                }
            }
            const auto text = lbl(0x4857, "Attach to other module");
            ImGui::BeginDisabled(!front || mapToolActive || locked || !bytesAt(model.host, 0x03d8d0, toolCode));
            if (ImGui::Button(text.c_str()) && liveVehicle(model, vehicle) &&
                writable(static_cast<Byte*>(model.game) + activeTool, sizeof(void*)) &&
                writable(static_cast<Byte*>(model.game) + 0xd338, sizeof(void*))) {
                using ToolLookup = void* (*)(void*, const char*);
                if (void* tool = reinterpret_cast<ToolLookup>(model.host->exeBase + 0x03d8d0)(model.game, "orbital_attach")) {
                    write<void*>(model.game, activeTool, tool);
                    write<const void*>(model.game, 0xd338, vehicle);
                }
            }
            ImGui::EndDisabled();
            if (locked && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                live_ui::itemTooltip("%s", researchTip.c_str());
        }
    }

    const bool canRunManeuver = bytesAt(model.host, 0x694920, reentryChkCode) &&
                                bytesAt(model.host, 0x694710, reentryPrepCode) &&
                                bytesAt(model.host, 0x694310, reentryRunCode);
    const auto triggerReturn = [&](int mode) {
        auto* target = const_cast<void*>(vehicle);
        if (!liveVehicle(model, vehicle) || !writable(target, 0x1a70)) return;
        write<float>(target, 0x1a68, 0.999f);
        write<int>(target, 0x1760, mode);
        if (reinterpret_cast<bool (*)(void*)>(model.host->exeBase + 0x694920)(target))
            reinterpret_cast<void (*)(void*)>(model.host->exeBase + 0x694710)(target);
        reinterpret_cast<void (*)(void*)>(model.host->exeBase + 0x694310)(target);
    };

    bool hasReentryCapsule = false;
    if (inOrbit && read<float>(vehicle, 0x664) > 60.f && bytesAt(model.host, 0x692c10, capsuleCode)) {
        const auto* cap = reinterpret_cast<const Byte* (*)(const void*)>(model.host->exeBase + 0x692c10)(definition);
        hasReentryCapsule = cap && model.host->readablePtr(cap, 0x86d8) && read<float>(cap, 0x86d4) > 0.f;
    }

    if (hasReentryCapsule && !reentering) {
        const bool blocked = hasAttached || hasManeuver || !canRunManeuver;
        const auto text = lbl(0x4852, "Initiate Reentry");
        ImGui::SameLine();
        ImGui::BeginDisabled(!front || mapToolActive || blocked);
        if (ImGui::Button(text.c_str())) triggerReturn(-2);
        ImGui::EndDisabled();
        if ((hasAttached || hasManeuver) && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            live_ui::itemTooltip("%s", (hasAttached ? lbl(0x485b, "Need to detach")
                                                    : lbl(0x485c, "Need to finish maneuver first")).c_str());
    }

    if (!deorbiting && !reentering) {
        const bool blocked = hasAttached || hasManeuver || (inOrbit && !canRunManeuver);
        const auto text = inOrbit ? lbl(0x4854, "Initiate Deorbit") : lbl(0x4856, "Autodestruct rocket");
        const auto shortText = text.substr(0, text.find_first_of("\r\n"));
        if (inOrbit) ImGui::SameLine();
        ImGui::BeginDisabled(!front || mapToolActive || blocked);
        if (ImGui::Button(shortText.c_str())) {
            if (inOrbit) {
                triggerReturn(-1);
            } else if (liveVehicle(model, vehicle) && writable(static_cast<const Byte*>(vehicle) + 0x1a6c, sizeof(int))) {
                write<int>(const_cast<void*>(vehicle), 0x1a6c, 10);
            }
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (hasAttached) live_ui::itemTooltip("%s", lbl(0x485b, "Need to detach").c_str());
            else if (hasManeuver) live_ui::itemTooltip("%s", lbl(0x485c, "Need to finish maneuver first").c_str());
            else if (shortText != text) live_ui::itemTooltip("%s", text.c_str());
        }
    }
}

void drawVehicleSpecifications(const Model& model, const void* definition)
{
    if (!definition || !model.host->readablePtr(definition, 0x86d8)) return;
    constexpr Byte roleCode[]{0x85, 0xc9, 0x75, 0x06, 0xb8, 0xf4, 0x06, 0x00, 0x00, 0xc3, 0x83, 0xf9, 0x01, 0x75};
    using ReadInt = int (*)(const void*, const char*);
    const auto setting = read<ReadInt>(model.host->exeBase, 0x8b10c8);
    const bool imperial = setting && setting(model.host->exeBase + 0xa07fd0, "UNITS_METRIC_IMPERIAL");

    const auto lbl = [&](int key, const char* fallback) {
        auto s = model.label(key);
        return s.empty() ? std::string(fallback) : s;
    };

    float emptyMass = read<float>(definition, 0x86cc);
    float enginePower = read<float>(definition, 0x86c8);
    const auto members = span(model.host, definition, 0x7c58, 256, 0x110);
    for (std::size_t i = 0; i < members.count; ++i) {
        const auto* part = read<const Byte*>(members.first + i * 0x110, 0x100);
        if (!part || !model.host->readablePtr(part, 0x86d0)) continue;
        emptyMass += read<float>(part, 0x86cc);
        enginePower += read<float>(part, 0x86c8);
    }

    if (!ImGui::BeginTable("VehicleSpecs", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) return;
    ImGui::TableSetupColumn("Property", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthFixed);
    const auto row = [](const char* key, const char* val) {
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(key);
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(val);
    };

    char buf[96]{};
    const int role = read<int>(definition, 0x8650);
    if (role != 0x14 && bytesAt(model.host, 0x2bda10, roleCode)) {
        const int roleLocale = reinterpret_cast<int (*)(int)>(model.host->exeBase + 0x2bda10)(role);
        row(lbl(0x6b1, "Cargo Type").c_str(), lbl(roleLocale, "Vehicle").c_str());
    }
    const int transportType = read<int>(definition, 0x2b8);
    const float maxSpeed = read<float>(definition, 0x8674);
    if (std::isfinite(maxSpeed) && maxSpeed > 0.f) {
        if (transportType == 6) {
            std::snprintf(buf, sizeof buf, "%.0f %s", double(maxSpeed * .33f), lbl(0x79c, "knots").c_str());
        } else {
            const double val = imperial ? double(maxSpeed) / 1.609344 : double(maxSpeed);
            std::snprintf(buf, sizeof buf, "%.0f %s", val,
                          lbl(imperial ? 0x3606 : 0x79b, imperial ? "MPH" : "km/h").c_str());
        }
        row(lbl(0x6a9, "Maximum speed").c_str(), buf);
    }
    if (std::isfinite(emptyMass) && emptyMass > 0.f) {
        std::snprintf(buf, sizeof buf, "%.1f %s", double(emptyMass), lbl(0x244, "t").c_str());
        row(lbl(0x79e, "Empty weight").c_str(), buf);
    }
    if (std::isfinite(enginePower) && enginePower > 0.f) {
        std::snprintf(buf, sizeof buf, "%.0f kW", double(enginePower));
        row(lbl(0x79f, "Engine power").c_str(), buf);
    }
    const float fuelCap = read<float>(definition, 0x86d4);
    if (std::isfinite(fuelCap) && fuelCap > 0.f) {
        std::snprintf(buf, sizeof buf, "%.2f t", double(fuelCap));
        row("Fuel tank capacity", buf);
    }
    if (model.host->readablePtr(definition, 0x7ab8)) {
        constexpr Byte lengthCode[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0xf3, 0x0f, 0x10, 0x91, 0xb0, 0x7a, 0, 0};
        if (bytesAt(model.host, modelLengthRva, lengthCode)) {
            const float len = reinterpret_cast<float (*)(const void*)>(model.host->exeBase + modelLengthRva)(definition);
            if (std::isfinite(len) && len > 0.f) {
                std::snprintf(buf, sizeof buf, "%.1f m", double(len));
                row(lbl(0xbdf, "Length").c_str(), buf);
            }
        }
    }
    ImGui::EndTable();
}

void drawVehicle(const Model& model, const ObjectWindow& window, OdometerAnimation& odometer, bool front)
{
    const auto* vehicle = window.object;
    const auto* definition = read<const void*>(vehicle, 0x1748);
    const int type = read<int>(definition, 0x2b8);
    const auto name = model.label(read<int>(definition, 0x280));
    if (!name.empty() && name != window.title) ImGui::TextDisabled("%s", name.c_str());
    focusControl(model, window, 1);
    if (type == 1 && drawParkedRoadVehicleLaunch(model.host, model.game, window.window, vehicle, front))
        launchParkedRoadVehicle(model.host, model.game, window.window, vehicle);
    const auto* parked = read<const void*>(vehicle, 0x4f0);
    constexpr Byte special[]{0x48, 0x8b, 0x81, 0x48, 0x17, 0x00, 0x00, 0x48, 0x85, 0xc0};
    constexpr Byte cancelRepair[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x56, 0x48, 0x83, 0xec, 0x20};
    constexpr Byte launch[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x50};
    if (type == 4 && parked && !read<Byte>(vehicle, 0x608) &&
        !read<const void*>(vehicle, 0x398) && !read<const void*>(vehicle, 0x4a0) &&
        model.host->readablePtr(vehicle, 0x1c30) && model.host->readablePtr(parked, 0x320) &&
        bytesAt(model.host, 0x6bdc80, special) && bytesAt(model.host, 0x6f9320, cancelRepair) &&
        bytesAt(model.host, 0x3da390, launch) &&
        !reinterpret_cast<bool (*)(const void*)>(model.host->exeBase + 0x6bdc80)(vehicle)) {
        const auto* depotDefinition = read<const void*>(parked, 0x318);
        if (model.host->readablePtr(depotDefinition, 0x36c) && read<int>(depotDefinition, 0x368) == 0xf) {
            ImGui::SameLine();
            const bool canAct = front && native::frontWindow(model.game) == window.window &&
                                !read<const void*>(model.game, activeTool);
            ImGui::BeginDisabled(!canAct);
            const auto label = model.label(0x6b2);
            const bool clicked = ImGui::Button(label.empty() ? "Launch" : label.c_str());
            if (canAct && tutorialVehicleAction(model, vehicle, "VehicleLaunch"))
                drawTutorialControlCue("Tutorial vehicle cue", "Launch the tutorial vehicle");
            ImGui::EndDisabled();
            if (clicked && liveVehicle(model, vehicle)) {
                const auto sections = span(model.host, vehicle, 0x3a0, 4096);
                bool together = sections.first || read<const void*>(vehicle, 0x3a0) == read<const void*>(vehicle, 0x3a8);
                for (std::size_t i = 0; together && i < sections.count; ++i) {
                    const auto* section = sections.pointer(i);
                    together = model.host->readablePtr(section, 0x1c30) &&
                               read<const void*>(section, 0x4f0) == parked;
                }
                if (together) {
                    reinterpret_cast<void (*)(const void*)>(model.host->exeBase + 0x6f9320)(vehicle);
                    reinterpret_cast<void (*)(void*, const void*)>(model.host->exeBase + 0x3da390)(model.game, vehicle);
                } else {
                    using Open = void* (*)(void*, unsigned, const void*, int, unsigned, int, int,
                                           const wchar_t*, const void*);
                    reinterpret_cast<Open>(model.host->exeBase + openRva)(
                        model.game, 1, vehicle, 1, 0, 1, 0x7c1, nullptr, window.window);
                }
            }
        }
    }
    const bool choosingDepot = vehicleMapPicker(model.host, model.game, window.window) == VehicleMapPicker::Depot;
    const bool mapToolActive = read<const void*>(model.game, activeTool) != nullptr;
    const bool mayChooseDepot = (type == 1 || type == 2 || type == 4 || type == 6 || type == 8 || type == 10) &&
                                toolAllowed(model, vehicle, vehicleChooseDepot);
    if (mayChooseDepot || choosingDepot) {
        ImGui::SameLine();
        ImGui::BeginDisabled(!front || (mapToolActive && !choosingDepot));
        if (ImGui::Button(choosingDepot ? "Finish choosing depot" : "Choose depot")) {
            if (choosingDepot) clearRouteTool(model, window.window);
            else selectTool(model, window, vehicleChooseDepot);
        }
        ImGui::EndDisabled();
    }
    const bool headingToDepot = read<Byte>(vehicle, 0x5fd) == 1;
    if (type == 1 && headingToDepot && !read<const void*>(vehicle, 0x530) &&
        !read<const void*>(vehicle, 0x600) && !read<const void*>(vehicle, 0x398) &&
        !read<const void*>(vehicle, 0x4a0)) {
        const auto stops = span(model.host, vehicle, 0x680, 4096);
        const auto entries = span(model.host, vehicle, 0x638, 4096, 0x198);
        constexpr Byte cancel[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x83, 0xb9, 0x00, 0x06, 0x00, 0x00, 0x00};
        if (stops.count && stops.count == entries.count && bytesAt(model.host, 0x6eb6c0, cancel)) {
            ImGui::SameLine();
            ImGui::BeginDisabled(!front || mapToolActive);
            if (ImGui::Button("Cancel depot trip") && liveVehicle(model, vehicle) && writable(vehicle, 0xd7a) &&
                writable(stops.first, stops.count * sizeof(void*)) && writable(entries.first, entries.count * 0x198))
                reinterpret_cast<void (*)(const void*)>(model.host->exeBase + 0x6eb6c0)(vehicle);
            ImGui::EndDisabled();
        }
    }
    if (choosingDepot) {
        ImGui::TextWrapped("Select a compatible depot or workplace on the map.");
        review::nameHoverRegion("Vehicle depot selection");
    }
    if (!ImGui::BeginTabBar("Vehicle inspector tabs")) return;
    if (ImGui::BeginTabItem("Overview")) {
        if (drawVehiclePreview(model, vehicle, definition, window.title.c_str())) ImGui::SameLine();
        ImGui::BeginGroup();
        const double age = read<double>(vehicle, 0x1ba0);
        if (std::isfinite(age) && age >= 0.0 && age < 365250.0) ImGui::Text("Age  %.1f years", age / 365.25);
        constexpr Byte maintenance[]{0x83, 0xb9, 0xc0, 0x04, 0x00, 0x00, 0x00, 0x7f, 0x24, 0x48, 0x8b, 0x81};
        constexpr Byte wear[]{0x48, 0x83, 0xec, 0x28, 0x48, 0x8b, 0x81, 0x98, 0x03, 0x00, 0x00};
        if (read<int>(model.game, 0x5e4) > 0 && model.host->readablePtr(definition, 0x9f50) &&
            bytesAt(model.host, 0x6f5670, maintenance) && bytesAt(model.host, 0x6f6480, wear) &&
            reinterpret_cast<bool (*)(const void*)>(model.host->exeBase + 0x6f5670)(vehicle)) {
            const auto value = reinterpret_cast<double (*)(const void*)>(model.host->exeBase + 0x6f6480)(vehicle);
            if (std::isfinite(value) && value >= 0.0 && value <= 1.0) ImGui::Text("Wear  %.0f%%", value * 100.0);
        }
        const auto* assigned = read<const void*>(vehicle, 0x4f8);
        buildingLink(model, window, assigned, "Workplace / depot");
        if (read<Byte>(vehicle, 0x5fd)) {
            const auto stops = span(model.host, vehicle, 0x680, 4096);
            ImGui::TextDisabled("Heading to depot");
            if (stops.count) buildingLink(model, window, stops.pointer(stops.count - 1), "Destination");
        }
        ImGui::EndGroup();
        drawVehicleInstruments(model.host, model.game, vehicle, definition, odometer);
        drawSpacecraftControls(model, window, vehicle, definition, front);
        const auto* fuelStation = read<const void*>(vehicle, 0x5e8);
        if (fuelStation && fuelStation != assigned) buildingLink(model, window, fuelStation, "Refueling station");
        constexpr Byte moveDebugSig[]{0x48, 0x8b, 0xc4, 0x53, 0x48, 0x81, 0xec, 0x90, 0x00, 0x00, 0x00, 0x0f};
        if (read<Byte>(model.game, 9) && bytesAt(model.host, 0x6e3f00, moveDebugSig) &&
            model.host->readablePtr(vehicle, 0xd4c)) {
            ImGui::SeparatorText("Movement diagnostics");
            const auto* actionNode = read<const void*>(vehicle, 0xcf0);
            if (actionNode && model.host->readablePtr(actionNode, 0x10)) {
                const double actionVal = read<double>(actionNode, 8);
                if (std::isfinite(actionVal)) ImGui::Text("Action  %.4f", actionVal);
            }
            const float speedVal = read<float>(vehicle, 0xd44);
            const float distVal = read<float>(vehicle, 0xd48);
            if (std::isfinite(speedVal)) ImGui::Text("Speed  %.4f", double(speedVal));
            if (std::isfinite(distVal)) ImGui::Text("Dst s  %.4f", double(distVal));
        }
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Schedule")) {
        vehicleSchedule(model, window);
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Cargo")) {
        vehicleCargo(model, window);
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Specs")) {
        drawVehicleSpecifications(model, definition);
        ImGui::EndTabItem();
    }
    if (vehicleRepairAvailable(model, vehicle) && ImGui::BeginTabItem("Repair")) {
        drawVehicleRepair(model, window, front);
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
}

void drawCitizen(const Model& model, const ObjectWindow& window)
{
    const auto* citizen = window.object;
    if (!model.host->readablePtr(citizen, 0x750)) return;
    focusControl(model, window, 2);

    const auto citizenName = [&](const void* person) -> std::string {
        if (!person || !model.host->readablePtr(person, 0x10)) return {};
        std::string full;
        for (const std::size_t off : {std::size_t{0x0c}, std::size_t{0x04}, std::size_t{0x08}}) {
            const auto part = model.label(read<int>(person, off));
            if (!part.empty()) {
                if (!full.empty()) full += ' ';
                full += part;
            }
        }
        return full.empty() ? "Citizen" : full;
    };
    const auto citizenLink = [&](const void* person, const char* role) {
        if (!person || !model.host->readablePtr(person, 0x10)) return;
        ImGui::PushID(person);
        ImGui::TextDisabled("%s", role);
        ImGui::SameLine();
        if (ImGui::SmallButton(citizenName(person).c_str())) model.open(person, 2, window);
        ImGui::PopID();
    };
    const auto vehicleLink = [&](const void* veh, const char* role) {
        if (!veh || !liveVehicle(model, veh)) return;
        ImGui::PushID(veh);
        ImGui::TextDisabled("%s", role);
        ImGui::SameLine();
        if (ImGui::SmallButton(model.vehicleName(veh).c_str())) {
            model.focus(veh, 1);
            model.open(veh, 1, window);
        }
        ImGui::PopID();
    };
    const auto formatHours = [](int totalMinutes, int maxHours) {
        char buf[48];
        std::snprintf(buf, sizeof buf, "%dh %dm / %dh", totalMinutes / 60, totalMinutes % 60, maxHours);
        return std::string(buf);
    };

    const float age = read<float>(citizen, 0xd4);
    if (std::isfinite(age) && age >= 0 && age < 150) ImGui::Text("Age  %d", static_cast<int>(age));
    const float education = read<float>(citizen, 0xa8);
    if (std::isfinite(education))
        ImGui::Text("Education  %.2f (%s)", double(education),
                    education >= 2.0f ? "Higher" : education >= 1.0f ? "Basic" : "None");
    const float lifespan = read<float>(citizen, 0x18);
    if (std::isfinite(lifespan) && lifespan > 0 && lifespan < 200) ImGui::Text("Life expectancy  %.0f years", double(lifespan));

    const int foreignWorker = read<int>(citizen, 0x748);
    if (foreignWorker != 0) {
        const auto fw = model.label(foreignWorker == 1 ? 0xdf18 : 0xdf17);
        ImGui::TextColored({.95f, .82f, .45f, 1.f}, "%s",
                           fw.empty() ? (foreignWorker == 1 ? "Foreign worker (Soviet)" : "Foreign worker (Western)") : fw.c_str());
    }

    const int tourist = read<int>(citizen, 0x71c);
    if (tourist != 0) {
        ImGui::SeparatorText(model.label(0x92eb).empty() ? "Tourist" : model.label(0x92eb).c_str());
        const auto origin = model.label(tourist == 1 ? 0x92e9 : 0x92ea);
        ImGui::Text("Origin  %s", origin.empty() ? (tourist == 1 ? "Soviet countries" : "Western countries") : origin.c_str());
        if (read<std::int8_t>(citizen, 0x721) > 0) {
            const float rating = read<float>(citizen, 0x738);
            if (std::isfinite(rating)) ImGui::Text("Trip rating  %.1f / 5.0", double(rating));
        }
        const int budget = read<std::int8_t>(citizen, 0x720);
        if (budget > 0) ImGui::Text("Budget tier  %d / 5", budget);
        const int days = read<std::int8_t>(citizen, 0x722);
        const int maxDays = read<std::int8_t>(citizen, 0x73c);
        if (maxDays > 0) ImGui::Text("Trip duration  %d / %d days", days, maxDays);
        const float spend = read<float>(citizen, 0x734);
        if (std::isfinite(spend))
            ImGui::Text("Tourist spend  %.0f %s", double(spend), tourist == 1 ? "RUB" : "USD");
    }

    const auto* home = read<const void*>(citizen, 0x20);
    const auto* work = read<const void*>(citizen, 0x78);
    const auto* destination = read<const void*>(citizen, 0x80);
    const int homeType = (home && model.host->readablePtr(home, 0x320) && read<const void*>(home, 0x318) &&
                          model.host->readablePtr(read<const void*>(home, 0x318), 0x36c))
                             ? read<int>(read<const void*>(home, 0x318), 0x368) : -1;
    buildingLink(model, window, home, tourist ? "Accommodated in hotel" : "Home");
    if (read<Byte>(citizen, 0x2c) && home) {
        const char* status = tourist ? "Currently at hotel"
            : homeType == 0x4c ? "Currently in prison"
            : homeType == 0x4a ? "Currently in orphanage" : "Currently at home";
        ImGui::TextDisabled("(%s)", status);
    }
    const auto sentenceTotal = read<std::int16_t>(citizen, 0x744);
    if (sentenceTotal > 0) {
        const auto sentenceServed = read<std::int16_t>(citizen, 0x742);
        ImGui::TextColored({.95f, .55f, .45f, 1.f}, "Serving a sentence  %.1f of %.1f years",
                           double(sentenceServed) * 60.0 / 365.0, double(sentenceTotal) * 60.0 / 365.0);
    }

    const auto* parent = read<const void*>(citizen, 0xc8);
    if (parent) citizenLink(parent, "Parent");
    for (int i = 0; i < 3; ++i) {
        const auto* child = read<const void*>(citizen, 0xb0 + static_cast<std::size_t>(i) * sizeof(void*));
        if (child) citizenLink(child, "Child");
    }
    if (const auto* car = read<const void*>(citizen, 0x688)) vehicleLink(car, "Own car");

    const int homeSubtype = (home && model.host->readablePtr(home, 0x320) && read<const void*>(home, 0x318) &&
                             model.host->readablePtr(read<const void*>(home, 0x318), 0x370))
                                ? read<int>(read<const void*>(home, 0x318), 0x36c) : -1;
    const int workType = (work && model.host->readablePtr(work, 0x320) && read<const void*>(work, 0x318) &&
                          model.host->readablePtr(read<const void*>(work, 0x318), 0x36c))
                             ? read<int>(read<const void*>(work, 0x318), 0x368) : -1;
    const float shiftTimer = read<float>(citizen, 0x90);
    if (work && workType == 0x19) {
        const auto lbl = model.label(0x9de);
        buildingLink(model, window, work, lbl.empty() ? "Treated at" : lbl.c_str());
    } else if (std::isfinite(shiftTimer) && shiftTimer < 60.0f) {
        if (work) {
            const auto schoolLbl = model.label(0x9ca);
            const int mins = static_cast<int>((shiftTimer / 60.0f) * 5.0f * 60.0f);
            ImGui::Text("%s  %s", schoolLbl.empty() ? "School time" : schoolLbl.c_str(), formatHours(mins, 5).c_str());
            const auto learnLbl = model.label(0x9d5);
            buildingLink(model, window, work, learnLbl.empty() ? "Learning at" : learnLbl.c_str());
        } else {
            const bool student = parent != nullptr || (homeType == 2 && homeSubtype == 1);
            const auto shiftLbl = model.label(student ? 0x9ca : 0x9c9);
            const int mins = static_cast<int>((shiftTimer / 60.0f) * 8.0f * 60.0f);
            ImGui::Text("%s  %s", shiftLbl.empty() ? (student ? "School time" : "Working shift") : shiftLbl.c_str(),
                        formatHours(mins, 8).c_str());
            if (destination) {
                const auto workLbl = model.label(0x9d6);
                buildingLink(model, window, destination, workLbl.empty() ? "Working at" : workLbl.c_str());
            }
        }
    } else {
        const float freeTimer = read<float>(citizen, 0x30);
        if (std::isfinite(freeTimer) && freeTimer >= 0.0f) {
            const auto freeLbl = model.label(0x9cb);
            const int mins = static_cast<int>((freeTimer / 60.0f) * 16.0f * 60.0f);
            ImGui::Text("%s  %s", freeLbl.empty() ? "Free time" : freeLbl.c_str(), formatHours(mins, 16).c_str());
        }
        if (work) {
            const bool shopping = workType == 3;
            const auto actLbl = model.label(shopping ? 0x9d2 : 0x9d9);
            buildingLink(model, window, work, actLbl.empty() ? (shopping ? "Shopping at" : "Spending time at") : actLbl.c_str());
        }
    }
    if (const auto* broadcast = read<const void*>(citizen, 0x678);
        broadcast && model.host->readablePtr(broadcast, 0x158)) {
        if (const auto* station = read<const void*>(broadcast, 0x150);
            station && model.host->readablePtr(station, 0x320)) {
            const auto* sdef = read<const void*>(station, 0x318);
            const bool radio = sdef && model.host->readablePtr(sdef, 0x370) && read<int>(sdef, 0x36c) == 0x17;
            const auto mediaLbl = model.label(radio ? 0xac9 : 0xac8);
            buildingLink(model, window, station, mediaLbl.empty() ? (radio ? "Listening to radio" : "Watching TV") : mediaLbl.c_str());
        }
    }

    const float health = read<float>(citizen, 0xe0);
    if (std::isfinite(health) && health <= 0.2f) {
        const auto urgent = model.label(0x9df);
        ImGui::TextColored({.95f, .3f, .25f, 1.f}, "%s",
                           urgent.empty() ? "Urgent! Needs an ambulance and transportation to hospital." : urgent.c_str());
    }
    if (!parent && !tourist) {
        if (read<Byte>(citizen, 0x2d)) {
            const bool baby = read<Byte>(citizen, 0x2e) != 0;
            const auto msg = model.label(baby ? 0x9d8 : 0x9d7);
            ImGui::TextColored({.95f, .72f, .35f, 1.f}, "%s",
                               msg.empty() ? (baby ? "Taking care of baby yesterday" : "Unemployed yesterday") : msg.c_str());
        }
        if (std::isfinite(education) && education < 1.0f) {
            const auto lowEdu = model.label(0x9db);
            ImGui::TextColored({.95f, .55f, .35f, 1.f}, "%s",
                               lowEdu.empty() ? "Education level is too low to work" : lowEdu.c_str());
        }
    }

    const auto* walkFrom = read<const void*>(citizen, 0x38);
    const auto* walkTo = read<const void*>(citizen, 0x40);
    if (walkFrom && walkTo) {
        buildingLink(model, window, walkFrom, "Walking from");
        buildingLink(model, window, walkTo, "Walking to");
    }
    if (const auto* ride = read<const void*>(citizen, 0x60)) {
        if (model.host->readablePtr(ride, 0x3a0) && read<const void*>(ride, 0x398))
            ride = read<const void*>(ride, 0x398);
        vehicleLink(ride, "Traveling in vehicle");
        const float rideTime = read<float>(citizen, 0x6c);
        if (std::isfinite(rideTime) && rideTime >= 0.f) {
            const bool longWait = (tourist || foreignWorker) && !home;
            const int mins = longWait ? static_cast<int>((rideTime / 600.f) * 720.f)
                                      : static_cast<int>((rideTime / 380.f) * 240.f);
            ImGui::TextDisabled("  In transit: %s", formatHours(mins, longWait ? 12 : 4).c_str());
        }
        if (liveVehicle(model, ride)) {
            const int stopIdx = read<int>(ride, 0x698);
            const auto stops = span(model.host, ride, 0x680, 4096);
            if (stopIdx >= 0 && static_cast<std::size_t>(stopIdx) < stops.count) {
                const auto* nextStop = stops.pointer(static_cast<std::size_t>(stopIdx));
                if (nextStop) buildingLink(model, window, nextStop, "Next stop");
                else ImGui::TextDisabled("Next stop: Waypoint");
            }
        }
    }
    if (const auto* carDest = read<const void*>(citizen, 0x690)) buildingLink(model, window, carDest, "In car heading to");
    if (const auto* waitAt = read<const void*>(citizen, 0x58)) {
        const int waitType = (model.host->readablePtr(waitAt, 0x320) && read<const void*>(waitAt, 0x318) &&
                              model.host->readablePtr(read<const void*>(waitAt, 0x318), 0x36c))
                                 ? read<int>(read<const void*>(waitAt, 0x318), 0x368) : -1;
        buildingLink(model, window, waitAt, waitType == 0x14 ? "Waiting at the border" : "Waiting on platform");
        const float waitVal = (!tourist && !foreignWorker) ? read<float>(citizen, 0x68)
            : waitType == 0x14 ? (read<float>(citizen, 0x68) / 500.f) * 720.f : (read<float>(citizen, 0x6c) / 600.f) * 720.f;
        if (std::isfinite(waitVal) && waitVal >= 0.f) {
            const bool longWait = tourist || foreignWorker;
            ImGui::TextDisabled("  Waiting: %s", formatHours(static_cast<int>(waitVal), longWait ? 12 : 1).c_str());
        }
    }
    const float totalTravel = read<float>(citizen, 0x70);
    if (std::isfinite(totalTravel) && totalTravel > 0.f) {
        const int mins = static_cast<int>((totalTravel / 440.f) * 300.f);
        ImGui::Text("Total time traveling  %s", formatHours(mins, 5).c_str());
    }

    constexpr Byte productivitySignature[]{0x48, 0x83, 0xec, 0x38, 0x48, 0x8b, 0x42, 0x20};
    if (age >= 21.0f && home && tourist == 0 && !parent &&
        bytesAt(model.host, 0x8659a0, productivitySignature)) {
        const auto compute = reinterpret_cast<float (*)(const void*, const void*)>(model.host->exeBase + 0x8659a0);
        if (const float value = compute(model.game, citizen); std::isfinite(value) && value >= 0.0f)
            ImGui::Text("Productivity  %.0f%%", double(value * 100.0f));
    }
    if (!tourist && !parent) {
        const float electronics = read<float>(citizen, 0xfc);
        if (std::isfinite(electronics) && electronics >= 0.f) {
            const char* tier = electronics >= 3.f ? "Computer" : electronics >= 2.f ? "TV" : electronics >= 1.f ? "Radio" : "None";
            ImGui::Text("Electronics  %.2f (%s)", double(electronics), tier);
        }
    }

    const bool hideLoyalty = home && homeType != 0x4a && homeType != 0x4c &&
                             model.host->readablePtr(home, 0x13e0) &&
                             read<float>(home, 0x13dc) <= 0.0f && !read<Byte>(model.game, 9);
    constexpr struct {
        const char* label;
        std::size_t fieldOffset;
        std::size_t texture;
    } indicators[]{
        {"Happiness", 0xd8, 0xb298}, {"Satiety", 0xdc, 0xb2a0}, {"Health", 0xe0, 0xb2a8},
        {"Government loyalty", 0xe4, 0xb2b0}, {"Alcohol addiction", 0xe8, 0xb2b8}, {"Culture", 0xec, 0xb2c0},
        {"Sport", 0xf0, 0xb2c8}, {"Religion", 0xf4, 0xb2d0}, {"Clothing", 0xf8, 0xb2d8},
        {"Criminality", 0x10c, 0xb300},
    };
    for (std::size_t i = 0; i < std::size(indicators); ++i) {
        const float value = read<float>(citizen, indicators[i].fieldOffset);
        if (!std::isfinite(value) || value < 0.0f || value > 1.2f) continue;
        const auto icon = managedSprite(model.host, read<const void*>(model.game, indicators[i].texture));
        const float height = ImGui::GetTextLineHeight();
        if (icon.image) {
            ImGui::Image(icon.image, {height, height}, icon.min, icon.max);
            ImGui::SameLine();
        }
        char text[64];
        if (i == 3 && hideLoyalty) {
            std::snprintf(text, sizeof text, "%s  ??", indicators[i].label);
            ImGui::ProgressBar(0.0f, {-1, height}, text);
            if (ImGui::IsItemHovered()) {
                const auto tip = model.label(0x70dc);
                live_ui::tooltip("%s", tip.empty() ? "Secret police need to visit citizen's home to display their government loyalty level" : tip.c_str());
            }
        } else {
            std::snprintf(text, sizeof text, "%s  %.0f%%", indicators[i].label, double(value * 100.0f));
            ImGui::ProgressBar(std::clamp(value, 0.0f, 1.0f), {-1, height}, text);
        }
    }

    const int demandCount = std::clamp(read<int>(citizen, 0x110), 0, 7);
    if (demandCount > 0) {
        using ReadInt = int (*)(void*, const char*);
        const auto getInt = read<ReadInt>(model.host->exeBase, 0x8b10c8);
        const bool imperial = getInt && getInt(model.host->exeBase + 0xa07fd0, "UNITS_METRIC_IMPERIAL") != 0;
        const bool isAttraction = read<Byte>(citizen, 0x73d) != 0;
        const auto head = model.label(0x9d3);
        ImGui::SeparatorText(head.empty() ? "Current demands (amount / satisfaction)" : head.c_str());
        for (int i = 0; i < demandCount; ++i) {
            const auto* entry = static_cast<const Byte*>(citizen) + 0x118 + static_cast<std::size_t>(i) * 0x80;
            const float remaining = read<float>(entry, 0x0);
            const float total = read<float>(entry, 0x4);
            const int kind = read<int>(entry, 0x8);
            const auto* res = read<const void*>(entry, 0x10);
            if (!std::isfinite(remaining) || !std::isfinite(total) || total <= 0.0f) continue;
            const int pct = static_cast<int>((1.0f - remaining / total) * 100.0f);
            int nameLocale = -1;
            float amount = 0.0f;
            int unitLocale = 0;
            const char* unitFallback = "";
            if ((kind == 1 || (kind == 2 && pct > 1)) && res && model.host->readablePtr(res, 0x44)) {
                nameLocale = read<int>(res, 0x40);
                amount = total * 1000.0f;
                if (imperial) amount /= 4.54609f;
                unitLocale = imperial ? 0x3605 : 0x9ec;
                unitFallback = imperial ? "lb" : "kg";
            } else if (kind == 5) {
                nameLocale = isAttraction ? 0x235b : 0x9e2;
                amount = (total / 10.0f) * 60.0f;
                unitLocale = 0x9ed;
                unitFallback = "minutes";
            } else if (kind == 4) {
                nameLocale = isAttraction ? 0x235b : 0x9e3;
                amount = (total / 10.0f) * 60.0f;
                unitLocale = 0x9ed;
                unitFallback = "minutes";
            } else if (kind == 6) {
                nameLocale = isAttraction ? 0x235b : 0x9e5;
                amount = (total / 10.0f) * 60.0f;
                unitLocale = 0x9ed;
                unitFallback = "minutes";
            } else if (kind == 3) {
                nameLocale = isAttraction ? 0x235b : 0x9e4;
                amount = total * 1000.0f;
                if (imperial) amount /= 4.54609f;
                unitLocale = imperial ? 0x360b : 0x9ee;
                unitFallback = imperial ? "gallon" : "liters";
            } else if (kind == 10) {
                nameLocale = 0x9e6;
                amount = total;
                unitLocale = 0x9ed;
                unitFallback = "minutes";
            }
            if (nameLocale < 0) continue;
            const auto name = model.label(nameLocale);
            const auto unit = model.label(unitLocale);
            ImGui::BulletText("%s (%.2f %s, %d%%)",
                              name.empty() ? "Demand" : name.c_str(), double(amount),
                              unit.empty() ? unitFallback : unit.c_str(), std::clamp(pct, 0, 100));
        }
    }

    const int pastCount = std::clamp(read<int>(citizen, 0x498), 0, 7);
    if (pastCount > 0) {
        const auto head = model.label(0x9d4);
        ImGui::SeparatorText(head.empty() ? "Past days demands, unsatisfied" : head.c_str());
        for (int i = 0; i < pastCount; ++i) {
            const int kind = read<int>(citizen, 0x49c + static_cast<std::size_t>(i) * sizeof(int));
            const auto* res = read<const void*>(citizen, 0x4b8 + static_cast<std::size_t>(i) * sizeof(void*));
            if (kind == 2 && res) continue;
            int nameLocale = -1;
            if (kind == 1 && res && model.host->readablePtr(res, 0x44)) nameLocale = read<int>(res, 0x40);
            else if (kind == 3) nameLocale = 0x9e4;
            else if (kind == 4) nameLocale = 0x9e3;
            else if (kind == 5) nameLocale = 0x9e2;
            else if (kind == 6) nameLocale = 0x9e5;
            else if (kind == 10) nameLocale = 0x9e6;
            if (nameLocale < 0) continue;
            const auto name = model.label(nameLocale);
            ImGui::BulletText("%s", name.empty() ? "Demand" : name.c_str());
        }
    }
}

void drawCity(const Model& model, const ObjectWindow& window)
{
    focusControl(model, window, 3);
    const auto* date = read<const void*>(window.object, 0x1b8);
    if (date && model.host->readablePtr(date, 8)) {
        const auto year = read<int>(date, 4);
        int day = read<int>(date, 0);
        if (year > 0 && day >= 0 && day < 365) {
            constexpr int days[]{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
            int month = 0;
            while (day >= days[month]) day -= days[month++];
            ImGui::Text("Established  %d.%d.%d", day + 1, month + 1, year);
        }
    }
    const auto buildings = span(model.host, window.object, 0x1a0, 100000);
    std::vector<void*> houses;
    std::size_t residents = 0, moveIn = 0;
    for (std::size_t i = 0; i < buildings.count; ++i) {
        auto* building = const_cast<void*>(buildings.pointer(i));
        if (!building || !model.host->readablePtr(building, 0x1415)) continue;
        const auto* definition = read<const void*>(building, 0x318);
        if (!definition || !model.host->readablePtr(definition, 0x370) || read<int>(definition, 0x368) != 2 ||
            read<int>(definition, 0x36c) == 1) continue;
        houses.push_back(building);
        residents += span(model.host, building, 0xbc0, 10000).count;
        if (!read<Byte>(building, 0x1414)) ++moveIn;
    }
    ImGui::Text("Buildings  %zu", buildings.count);
    ImGui::Text("Residents  %zu", residents);
    if (!houses.empty()) {
        ImGui::Text("Homes accepting residents  %zu / %zu", moveIn, houses.size());
        const bool allowAll = moveIn < houses.size();
        if (ImGui::Button(allowAll ? "Allow move-in across city" : "Block move-in across city") &&
            std::all_of(houses.begin(), houses.end(), [](const void* house) {
                return writable(static_cast<const Byte*>(house) + 0x1414, 1);
            })) {
            for (auto* house : houses) write<Byte>(house, 0x1414, allowAll ? 0 : 1);
        }
    }
    if (buildings.count && ImGui::CollapsingHeader("City buildings")) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(buildings.count));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto* building = buildings.pointer(static_cast<std::size_t>(i));
                auto name = model.buildingName(building);
                if (name.empty()) name = "Building";
                ImGui::PushID(i);
                const auto* definition = building && model.host->readablePtr(building, 0x320)
                    ? read<const void*>(building, 0x318) : nullptr;
                if (objectListName(buildingListIcon(model.host, model.game, definition), name.c_str()) && building &&
                    span(model.host, model.game, buildingsList, 1'000'000).contains(building))
                    model.open(building, 0, window);
                live_ui::itemTooltip("%s", name.c_str());
                ImGui::PopID();
            }
        }
    }
}

struct RoadZoneGraph {
    std::uint64_t metadata{};
    std::array<std::uintptr_t, 3> nodes{};
    std::array<std::uintptr_t, 3> boundaries{};
};
static_assert(sizeof(RoadZoneGraph) == 0x38 && offsetof(RoadZoneGraph, boundaries) == 0x20);

constexpr std::size_t maxZoneItems = 262144;

Span roadEnds(const TsmHost* host, const void* path)
{
    return host->readablePtr(path, 0x38) ? span(host, path, 0x28, 2) : Span{};
}

bool needsBoundarySign(const void* road, bool second)
{
    constexpr std::uint64_t unsuitable = 0x120000000001;
    const auto sign = read<Byte>(road, second ? 0x1ac : 0x1ab);
    return sign < 0x2d && ((unsuitable >> sign) & 1);
}

void readRoadZoneGraph(const TsmHost* host, RoadZoneState& state, const void* graph)
{
    const auto nodes = span(host, graph, offsetof(RoadZoneGraph, nodes), maxZoneItems);
    const auto signs = span(host, graph, offsetof(RoadZoneGraph, boundaries), maxZoneItems);
    state.ready = true;
    state.valid = true;
    state.nodes.reserve(nodes.count);
    state.boundaries.reserve(signs.count);
    std::unordered_set<const void*> interior;
    interior.reserve(nodes.count);
    for (std::size_t i = 0; i < nodes.count; ++i) {
        const auto* node = nodes.pointer(i);
        if (host->readablePtr(node, 0x10) && interior.insert(node).second) state.nodes.push_back(node);
    }
    for (std::size_t i = 0; i < signs.count; ++i) {
        const auto* road = signs.pointer(i);
        if (!host->readablePtr(road, 0x1b8) || read<int>(road, 0x14) != 5) continue;
        const auto ends = roadEnds(host, read<const void*>(road, 8));
        if (ends.count != 2) continue;
        const int orientation = (interior.count(ends.pointer(1)) ? 1 : 0) |
                                (interior.count(ends.pointer(0)) ? 2 : 0);
        state.boundaries.push_back({road, orientation});
        if (!state.computedZone && (orientation == 0 || orientation == 3 || needsBoundarySign(road, orientation == 2)))
            state.valid = false;
    }
}

void refreshRoadZone(const Model& model, const ObjectWindow& window, RoadZoneState& state)
{
    const auto* host = model.host;
    const auto* path = read<const void*>(window.object, 8);
    const auto ends = roadEnds(host, path);
    const bool second = read<int>(window.window, 0x38) == 1;
    const int sign = read<Byte>(window.object, second ? 0x1ac : 0x1ab);
    const int speed = read<int>(window.object, second ? 0x1b4 : 0x1b0);
    const std::size_t insideIndex = second ? 0 : 1;
    const auto* inside = insideIndex < ends.count ? ends.pointer(insideIndex) : nullptr;
    const bool entrance = zoneEntrance(sign);
    const void* computed = nullptr;
    if ((entrance || zoneExit(sign)) && host->readablePtr(inside, 0x338))
        computed = read<const void*>(inside, entrance ? 0x328 : 0x330);
    const int frame = ImGui::GetFrameCount();
    const double now = ImGui::GetTime();
    const bool changed = inside != state.inside || sign != state.sign || computed != state.computedZone ||
                         speed != state.speed || state.lastFrame + 1 < frame;
    state.lastFrame = frame;
    if (!changed && now < state.refreshAt) return;
    if (changed) state.nextBoundary = 0;
    state.inside = inside;
    state.computedZone = computed;
    state.sign = sign;
    state.speed = speed;
    state.refreshAt = now + .4;
    state.ready = state.valid = false;
    state.nodes.clear();
    state.boundaries.clear();
    if (host->readablePtr(computed, sizeof(RoadZoneGraph))) {
        readRoadZoneGraph(host, state, computed);
    } else if (computed == nullptr && (entrance || zoneExit(sign)) && host->readablePtr(inside, 0x338) &&
               host->readablePtr(path, 0xc0)) {
        const auto* roads = read<const void*>(model.game, 0x68);
        if (!host->readablePtr(roads, sizeof(void*))) return;
        // The game traverses the roads when a sign does not already point to a computed zone.
        // Its result uses the game's allocator. Keep ownership of the window and its cache with the game.
        RoadZoneGraph graph{};
        reinterpret_cast<void (*)(const void*, const void*, bool, RoadZoneGraph*, bool)>(
            host->exeBase + roadZoneGraphRva)(roads, path, entrance, &graph, second);
        const auto release = reinterpret_cast<void (*)(std::uintptr_t, std::size_t, std::size_t)>(
            host->exeBase + releaseRoadVectorRva);
        readRoadZoneGraph(host, state, &graph);
        for (const auto& items : {graph.nodes, graph.boundaries})
            if (items[0]) release(items[0], (items[2] - items[0]) / sizeof(void*), sizeof(void*));
    }
}

void showRoadZoneMarkers(const Model& model, const RoadZoneState& state)
{
    if (read<int>(model.game, 0x14) < 0) {
        struct NodeMarker {
            const void* node;
            int kind;
            std::array<float, 5> details{};
        };
        static_assert(sizeof(NodeMarker) == 0x20);
        const auto mark = reinterpret_cast<void (*)(void*, const NodeMarker*)>(model.host->exeBase + roadNodeMarkerRva);
        for (const auto* node : state.nodes) {
            if (!model.host->readablePtr(node, 0x10)) continue;
            const NodeMarker marker{node, state.valid ? 0 : 2};
            mark(static_cast<Byte*>(model.game) + 0x12ea8, &marker);
        }
    }
    const auto markSign = reinterpret_cast<void (*)(void*, const void*, bool, bool)>(model.host->exeBase + roadSignMarkerRva);
    for (const auto& [road, orientation] : state.boundaries) {
        if (!model.host->readablePtr(road, 0x1b8) || read<int>(road, 0x14) != 5) continue;
        if (orientation & 1) markSign(model.game, road, false, orientation == 3 || needsBoundarySign(road, false));
        if (orientation & 2) markSign(model.game, road, true, orientation == 3 || needsBoundarySign(road, true));
    }
}

bool locateRoadBoundary(const Model& model, const void* road)
{
    if (!model.host->readablePtr(road, 0x1b8) || read<int>(road, 0x14) != 5) return false;
    const auto* path = read<const void*>(road, 8);
    auto* camera = read<void*>(model.game, 0x40);
    if (!model.host->readablePtr(path, 0x10) || !model.host->readablePtr(camera, 0x10c)) return false;
    using Position = std::array<float, 3>;
    const auto pos = read<Position>(path, 4);
    if (!std::all_of(pos.begin(), pos.end(), [](float v) { return std::isfinite(v); })) return false;
    reinterpret_cast<void (*)(void*, const Position*, bool, float)>(
        model.host->exeBase + roadSignCameraRva)(camera, &pos, false, 40.f);
    return true;
}

void drawRoadZone(const Model& model, const ObjectWindow& window, RoadZoneState& state, bool front)
{
    refreshRoadZone(model, window, state);
    if (front) showRoadZoneMarkers(model, state);
    if (!state.ready) {
        ImGui::TextWrapped("This sign no longer defines a road zone.");
        return;
    }
    const bool builtUp = state.sign == 0x2a || state.speed == 60;
    ImGui::TextUnformatted(builtUp ? "Built-up area" : "Speed limit zone");
    ImGui::Separator();
    if (state.valid) {
        ImGui::TextUnformatted("Speed limit inside area");
        ImGui::Text("%d km/h", state.speed);
        char limit[40]{};
        std::snprintf(limit, sizeof(limit), "%d km/h", state.speed);
        review::nameHoverRegion(limit);
    } else {
        ImGui::TextColored({.66f, .20f, .12f, 1.f}, "The area is not defined correctly");
        review::nameHoverRegion("The area is not defined correctly");
        ImGui::TextWrapped("Check the highlighted roads for missing boundary signs.");
    }
    if (state.boundaries.empty()) return;
    ImGui::Spacing();
    ImGui::TextDisabled("%zu %s", state.boundaries.size(),
                        state.boundaries.size() == 1 ? "boundary sign" : "boundary signs");
    if (ImGui::Button("Show next road sign")) {
        const int count = static_cast<int>(state.boundaries.size());
        state.nextBoundary %= count;
        for (int tried = 0; tried < count; ++tried) {
            const auto* road = state.boundaries[state.nextBoundary].road;
            state.nextBoundary = (state.nextBoundary + 1) % count;
            if (locateRoadBoundary(model, road)) break;
        }
    }
    itemTooltip("Move the camera to the next road-sign boundary.");
}

bool stillOpen(const TsmHost* host, void* game, const ObjectWindow& selected)
{
    if (!matchesGame(host, game) || !selected.window ||
        !span(host, game, windowList, 1024).contains(selected.window)) return false;
    const auto current = readWindow(host, selected.window);
    return current.kind == selected.kind && current.object == selected.object &&
           (current.kind != ObjectKind::VehicleCompatibility || liveVehicle({host, game}, current.object));
}

void drawSiteOffices(const Model& model, const ObjectWindow& window, bool front)
{
    const auto buildings = span(model.host, model.game, buildingsList, 1'000'000);
    const auto* site = static_cast<const Byte*>(window.object);
    if (!site || !buildings.contains(site) || !model.host->readablePtr(site, 0xeb0)) {
        ImGui::TextDisabled("Target site is no longer available.");
        return;
    }
    const bool demolition = read<int>(window.window, 0x23c) == 0xe;
    const bool mayAct = front && native::frontWindow(model.game) == window.window && !read<const void*>(model.game, activeTool);

    constexpr Byte assignGuard[]{0x48, 0x8b, 0xc4, 0xf3, 0x0f, 0x11, 0x58, 0x20, 0x4c, 0x89, 0x40, 0x18, 0x48, 0x89, 0x50, 0x10};
    constexpr Byte unassignGuard[]{0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
    const bool canAssign = mayAct && bytesAt(model.host, 0x17a5e0, assignGuard);
    const bool canUnassign = mayAct && bytesAt(model.host, 0x17acb0, unassignGuard);

    using Position = std::array<float, 3>;
    using GetPosition = const Position* (*)(const void*, Position*);
    const auto getPos = read<GetPosition>(model.host->exeBase, 0x8b1858);
    const auto positionOf = [&](const Byte* building, Position& out) -> bool {
        if (!getPos || !model.host->readablePtr(reinterpret_cast<const void*>(getPos), 1) ||
            !model.host->readablePtr(building, 0x360)) return false;
        out = {};
        getPos(building + 0x320, &out);
        return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
    };

    Position sitePos{};
    const bool hasSitePos = positionOf(site, sitePos);
    const auto distanceTo = [&](const Byte* office) -> float {
        Position pos{};
        if (!hasSitePos || !positionOf(office, pos)) return 0.f;
        const float dx = pos[0] - sitePos[0];
        const float dz = pos[2] - sitePos[2];
        return std::sqrt(dx * dx + dz * dz);
    };

    const auto siteName = model.buildingName(site);
    ImGui::TextWrapped("%s", siteName.empty() ? (demolition ? "Demolition site" : "Construction site") : siteName.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("Locate site")) model.focus(site, 0);

    const auto assignedSpan = span(model.host, site, 0x880, 1000);
    std::vector<const Byte*> assigned;
    for (std::size_t i = 0; i < assignedSpan.count; ++i) {
        const auto* office = static_cast<const Byte*>(assignedSpan.pointer(i));
        if (office && buildings.contains(office) && model.host->readablePtr(office, 0xec0))
            assigned.push_back(office);
    }

    const auto assignedTitle = model.label(demolition ? 0x1100 : 0x63d);
    ImGui::SeparatorText(assignedTitle.empty()
        ? (demolition ? "Selected demolition offices" : "Selected construction offices")
        : assignedTitle.c_str());

    const void* unassignTarget = nullptr;
    constexpr auto tableFlags = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;
    if (assigned.empty()) {
        const auto none = demolition ? std::string{} : model.label(0x63e);
        ImGui::TextDisabled("%s", none.empty()
            ? (demolition ? "No demolition offices selected" : "No construction offices selected")
            : none.c_str());
    } else {
        ImGui::BeginDisabled(!canUnassign);
        if (ImGui::SmallButton("Unassign all")) {
            const auto unassignFn = reinterpret_cast<void (*)(void*, const void*, const void*)>(model.host->exeBase + 0x17acb0);
            for (const auto* office : assigned) unassignFn(model.game, office, site);
            assigned.clear();
        }
        ImGui::EndDisabled();
        const float assignedHeight = ImGui::GetFrameHeightWithSpacing() *
            (static_cast<float>(std::min<std::size_t>(assigned.size(), 6)) + 1.35f);
        if (ImGui::BeginTable("Site assigned offices", 4, tableFlags, {0, assignedHeight})) {
            ImGui::TableSetupColumn("Office", ImGuiTableColumnFlags_WidthStretch, 1.8f);
            ImGui::TableSetupColumn("Distance", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("Vehicles", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            for (const auto* office : assigned) {
                const auto* def = read<const void*>(office, 0x318);
                const auto name = model.buildingName(office);
                const float dist = distanceTo(office);
                const auto vehicles = span(model.host, office, 0xc70, 4096);
                ImGui::PushID(office);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                if (objectListName(buildingListIcon(model.host, model.game, def), name.empty() ? "Office" : name.c_str()))
                    model.focus(office, 0);
                ImGui::TableSetColumnIndex(1);
                ImGui::Text("%.0f m", double(dist));
                ImGui::TableSetColumnIndex(2);
                ImGui::Text("%zu", vehicles.count);
                ImGui::TableSetColumnIndex(3);
                ImGui::BeginDisabled(!canUnassign);
                if (ImGui::SmallButton("Unassign")) unassignTarget = office;
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }
    if (unassignTarget && canUnassign) {
        reinterpret_cast<void (*)(void*, const void*, const void*)>(model.host->exeBase + 0x17acb0)(model.game, unassignTarget, site);
        return;
    }

    struct Candidate {
        const Byte* office{};
        const void* definition{};
        std::string name;
        float distance = 0.f;
        std::size_t vehicles = 0;
        bool rail = false;
    };
    std::vector<Candidate> candidates;
    for (std::size_t i = 0; i < buildings.count; ++i) {
        const auto* office = static_cast<const Byte*>(buildings.pointer(i));
        if (!office || office == site || !model.host->readablePtr(office, 0xec0)) continue;
        if (read<const void*>(office, 0x5d0) || !(read<float>(office, 0x604) >= 1.f) || read<Byte>(office, 0xea8)) continue;
        if (std::find(assigned.begin(), assigned.end(), office) != assigned.end()) continue;
        const auto* def = read<const Byte*>(office, 0x318);
        if (!def || !model.host->readablePtr(def, 0x370)) continue;
        const int type = read<int>(def, 0x368);
        const bool match = demolition ? (type == 0x6a || type == 0x1c) : (type == 0xc || type == 0x1c);
        if (!match) continue;
        const auto vehicles = span(model.host, office, 0xc70, 4096);
        auto name = model.buildingName(office);
        if (name.empty()) name = type == 0x6a ? "Demolition office" : type == 0x1c ? "Rail construction office" : "Construction office";
        candidates.push_back({office, def, std::move(name), distanceTo(office), vehicles.count, type == 0x1c});
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.distance < b.distance;
    });

    const auto rangeTitle = model.label(demolition ? 0x1101 : 0x63f);
    ImGui::SeparatorText(rangeTitle.empty()
        ? (demolition ? "Demolition offices in range" : "Construction offices in range")
        : rangeTitle.c_str());

    static ImGuiTextFilter filter;
    static bool showDistant = false;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .58f);
    filter.Draw("##office_filter");
    review::nameItem("Filter offices");
    ImGui::SameLine();
    live_ui::checkbox("Show beyond 3000 m", &showDistant);

    const Candidate* assignTarget = nullptr;
    int shown = 0;
    const float tableHeight = std::max(ImGui::GetFrameHeightWithSpacing() * 4, ImGui::GetContentRegionAvail().y);
    if (ImGui::BeginTable("Site office candidates", 4, tableFlags, {0, tableHeight})) {
        ImGui::TableSetupColumn("Office", ImGuiTableColumnFlags_WidthStretch, 1.8f);
        ImGui::TableSetupColumn("Distance", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Vehicles", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        for (const auto& candidate : candidates) {
            if (!showDistant && candidate.distance > 3000.f) continue;
            if (!filter.PassFilter(candidate.name.c_str())) continue;
            ++shown;
            ImGui::PushID(candidate.office);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (objectListName(buildingListIcon(model.host, model.game, candidate.definition), candidate.name.c_str()))
                model.focus(candidate.office, 0);
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("%.0f m", double(candidate.distance));
            ImGui::TableSetColumnIndex(2);
            ImGui::Text("%zu", candidate.vehicles);
            ImGui::TableSetColumnIndex(3);
            ImGui::BeginDisabled(!canAssign);
            if (ImGui::SmallButton("Assign")) assignTarget = &candidate;
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (!shown) {
        const auto emptyMsg = model.label(demolition ? 0x1102 : 0x5d1);
        ImGui::TextDisabled("%s", emptyMsg.empty()
            ? (demolition ? "No demolition offices available in range" : "No construction offices in range")
            : emptyMsg.c_str());
    }
    if (assignTarget && canAssign) {
        reinterpret_cast<void (*)(void*, const void*, const void*, float, bool, bool)>(model.host->exeBase + 0x17a5e0)(
            model.game, assignTarget->office, site, assignTarget->distance, false, false);
    }
}

} // namespace

bool objectWindowSupported(const TsmHost* host, void* game, const void* window)
{
    if (!matchesGame(host, game)) return false;
    const auto selected = readWindow(host, window);
    if (selected.kind == ObjectKind::Line)
        return lineEditorAvailable(host) && liveLine({host, game}, selected.object);
    if (selected.kind == ObjectKind::Intersection) return read<Byte>(game, 0x14509) != 0;
    if (selected.kind == ObjectKind::VehicleCompatibility) return liveVehicle({host, game}, selected.object);
    if (selected.kind == ObjectKind::VehicleReplacement) return vehicleReplacementPicker(host, game, window).source;
    if (selected.kind == ObjectKind::VehiclePurchase) return vehiclePurchasePicker(host, game, window).building;
    if (selected.kind == ObjectKind::VehicleProduction) return productionPickerAvailable(host, game, selected.object);
    if (selected.kind == ObjectKind::VehicleLoadFilter) return read<int>(game, 0x13230) == -1;
    if (selected.kind == ObjectKind::SiteOffices) return span(host, game, buildingsList, 1'000'000).contains(selected.object);
    return selected.kind != ObjectKind::None;
}

ObjectWindow objectWindow(const TsmHost* host, void* game, const void* window)
{
    if (!window || !matchesGame(host, game) || !span(host, game, windowList, 1024).contains(window)) return {};
    const Model model{host, game};
    auto result = readWindow(host, window);
    switch (result.kind) {
    case ObjectKind::Vehicle:
        result.title = model.vehicleName(result.object);
        if (result.title.empty()) result.title = "Vehicle";
        break;
    case ObjectKind::VehicleCompatibility: {
        if (!liveVehicle(model, result.object)) return {};
        const auto mode = read<CompatibilityMode>(window, 0x23c);
        result.title = model.label(mode == CompatibilityMode::Carriers ? 0x178 : 0x179);
        if (result.title.empty()) result.title = compatibilityTitle(mode);
        break;
    }
    case ObjectKind::VehicleReplacement:
        if (!vehicleReplacementPicker(host, game, window).source) return {};
        result.title = model.label(0x1077);
        if (result.title.empty()) result.title = "Select type of vehicle for replacement";
        break;
    case ObjectKind::VehiclePurchase: {
        const auto picker = vehiclePurchasePicker(host, game, window);
        if (!picker.building) return {};
        result.title = model.label(picker.title);
        if (result.title.empty())
            result.title = picker.license ? "Blueprints" : picker.used ? "Purchase used vehicle" : "Purchase vehicle";
        break;
    }
    case ObjectKind::VehicleProduction:
        if (!productionPickerAvailable(host, game, result.object)) return {};
        result.title = model.label(0x7e9);
        if (result.title.empty()) result.title = "Choose production model";
        break;
    case ObjectKind::VehicleLoadFilter:
        result.title = model.label(0x10c6);
        if (result.title.empty()) result.title = "Vehicle type selection";
        break;
    case ObjectKind::Citizen:
        result.title = model.citizenName(result.object);
        if (result.title.empty()) result.title = "Citizen";
        break;
    case ObjectKind::City:
        result.title = utf8(host, reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(result.object) + 0x10), 128);
        if (result.title.empty()) result.title = "Unnamed city";
        break;
    case ObjectKind::Line:
        if (!lineEditorAvailable(host) || !liveLine(model, result.object)) return {};
        result.title = utf8(host, reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(result.object) + 0xc), 256);
        if (result.title.empty()) result.title = "Vehicle line";
        break;
    case ObjectKind::Intersection:
        if (!read<Byte>(game, 0x14509)) return {};
        result.title = traffic::title(result.object);
        if (result.title.empty()) result.title = "Intersection";
        break;
    case ObjectKind::RoadZone: result.title = "Road sign zone"; break;
    case ObjectKind::SiteOffices: {
        const bool demolition = read<int>(window, 0x23c) == 0xe;
        result.title = model.label(demolition ? 0x10fc : 0x667);
        if (result.title.empty()) result.title = demolition ? "Manage demolition offices" : "Manage construction offices";
        break;
    }
    case ObjectKind::None: break;
    }
    return result;
}

std::string liveVehicleName(const TsmHost* host, void* game, const void* vehicle)
{
    const Model model{host, game};
    if (!matchesGame(host, game) || !host->readablePtr(vehicle, 0x1750) || !liveVehicle(model, vehicle)) return {};
    if (!host->readablePtr(read<const void*>(vehicle, 0x1748), 0x2bc)) return {};
    return model.vehicleName(vehicle);
}

bool drawParkedRoadVehicleLaunch(const TsmHost* host, void* game, const void* window, const void* vehicle, bool front)
{
    const Model model{host, game};
    const auto source = roadDepartureSource(model, window, vehicle);
    if (source == RoadDepartureSource::None) return false;
    if (source == RoadDepartureSource::Vehicle) ImGui::SameLine();
    const auto label = model.label(0x6b2);
    const bool mayAct = front && native::frontWindow(game) == window && !read<const void*>(game, activeTool);
    ImGui::BeginDisabled(!mayAct);
    const bool clicked = ImGui::Button(label.empty() ? "Launch" : label.c_str());
    review::nameItem("Launch road vehicle");
    if (mayAct && source == RoadDepartureSource::Vehicle && tutorialVehicleAction(model, vehicle, "VehicleLaunch"))
        drawTutorialControlCue("Tutorial vehicle cue", "Launch the tutorial vehicle");
    ImGui::EndDisabled();
    return clicked;
}

void launchParkedRoadVehicle(const TsmHost* host, void* game, const void* window, const void* vehicle)
{
    const Model model{host, game};
    const auto source = roadDepartureSource(model, window, vehicle);
    if (source == RoadDepartureSource::None || native::frontWindow(game) != window ||
        read<const void*>(game, activeTool) || !liveVehicle(model, vehicle)) return;
    const auto* parked = read<const void*>(vehicle, 0x4f0);
    if (!span(host, game, buildingsList, 1'000'000).contains(parked)) return;
    const auto validVector = [host, vehicle](std::size_t offset, std::size_t stride) {
        return span(host, vehicle, offset, 4096, stride).first ||
               (!read<const void*>(vehicle, offset) && !read<const void*>(vehicle, offset + sizeof(void*)));
    };
    if (!validVector(vehicleStops, sizeof(void*)) || !validVector(vehicleStopRules, stopSize)) return;
    if (source == RoadDepartureSource::Depot) {
        if (!span(host, parked, 0xc70, 4096).contains(vehicle)) return;
    } else {
        if (!validVector(0x3a0, sizeof(void*))) return;
        const auto attached = span(host, vehicle, 0x3a0, 4096);
        for (std::size_t i = 0; i < attached.count; ++i)
            if (!host->readablePtr(attached.pointer(i), repairVehicleSize)) return;
        reinterpret_cast<void (*)(const void*)>(host->exeBase + roadDepartureCancelRepairRva)(vehicle);
    }
    reinterpret_cast<void (*)(void*, const void*)>(host->exeBase + roadDepartureRva)(game, vehicle);
}

void drawVehicleRepairOfficeJobs(const TsmHost* host, void* game, const void* window, const void* office, bool front)
{
    constexpr Byte officeBody[]{0x48, 0x8b, 0xc4, 0x55, 0x53, 0x56, 0x57, 0x41, 0x55, 0x41, 0x56};
    if (!matchesGame(host, game) || read<int>(game, 0x5e4) <= 0 || !bytesAt(host, 0x7e58e0, officeBody) ||
        !window || !host->readablePtr(window, 0x248) || read<const void*>(window, 0x240) != office ||
        !office || !host->readablePtr(office, 0x1028)) return;
    const auto* definition = read<const void*>(office, 0x318);
    if (!definition || !host->readablePtr(definition, 0x36c) || read<int>(definition, 0x368) != 0x6c) return;
    ObjectWindow source{};
    source.window = window;
    source.object = office;
    drawRepairOfficeJobRows({host, game}, source, span(host, office, 0xff0, 10000, repairJobSize), front);
}

bool drawVehicleLink(const TsmHost* host, void* game, const void* parent, const void* vehicle, bool actionable)
{
    const Model model{host, game};
    if (!vehicle || !matchesGame(host, game) || !host->readablePtr(vehicle, 0x1750) ||
        !liveVehicle(model, vehicle)) return false;
    const auto* definition = read<const void*>(vehicle, 0x1748);
    if (!host->readablePtr(definition, 0x8678)) return false;
    const auto name = model.vehicleName(vehicle);
    const auto* label = name.empty() ? "Vehicle" : name.c_str();
    ImGui::PushID(vehicle);
    if (objectListName(vehicleListIcon(host, definition), label, false, ImGuiSelectableFlags_AllowDoubleClick) &&
        actionable && (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) ||
                       ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_Space))) {
        model.focus(vehicle, 1);
        ObjectWindow source{};
        source.window = parent;
        model.open(vehicle, 1, source);
    }
    review::nameItem(label);
    ImGui::PopID();
    return true;
}

bool drawObjectWindow(const TsmHost* host, void* game, const ObjectWindow& window, OdometerAnimation& odometer,
                      RoadZoneState& roadZone, bool front, bool diagnostics)
{
    if (!stillOpen(host, game, window) || window.minimized) return false;
    const Model model{host, game};
    ImGui::PushID(window.window);
    switch (window.kind) {
    case ObjectKind::Vehicle: drawVehicle(model, window, odometer, front); break;
    case ObjectKind::VehicleCompatibility: drawVehicleCompatibility(model, window, front); break;
    case ObjectKind::VehicleReplacement: drawVehicleReplacementPicker(model, window, front); break;
    case ObjectKind::VehiclePurchase: drawVehiclePurchasePicker(model, window, front); break;
    case ObjectKind::VehicleProduction: drawVehicleProductionPicker(model, window, front); break;
    case ObjectKind::VehicleLoadFilter: drawVehicleStopFilter(model, window, front); break;
    case ObjectKind::Citizen: drawCitizen(model, window); break;
    case ObjectKind::City: drawCity(model, window); break;
    case ObjectKind::Line: if (liveLine(model, window.object)) drawLineSchedule(model, window); break;
    case ObjectKind::Intersection: traffic::draw(host, game, window.window, front, diagnostics); break;
    case ObjectKind::RoadZone: drawRoadZone(model, window, roadZone, front); break;
    case ObjectKind::SiteOffices: drawSiteOffices(model, window, front); break;
    case ObjectKind::None: break;
    }
    ImGui::PopID();
    return true;
}

bool lineMapToolActive(const TsmHost* host, void* game)
{
    if (!matchesGame(host, game)) return false;
    const auto* tool = read<const void*>(game, activeTool);
    const bool stops = routeToolMatches(host, tool, "line_addstop");
    if (!stops && !routeToolMatches(host, tool, "line_addstop_copy")) return false;
    const auto* window = read<const void*>(game, toolWindow);
    const auto selected = readWindow(host, window);
    if (selected.kind != ObjectKind::Line || !span(host, game, windowList, 1024).contains(window)) return false;
    const auto* target = stops ? read<const void*>(window, lineDraft) : selected.object;
    return target && target == read<const void*>(game, toolTarget);
}

bool vehicleMapToolActive(const TsmHost* host, void* game)
{
    return matchesGame(host, game) && vehicleMapPicker(host, game, nullptr) != VehicleMapPicker::None;
}

void drawVehicleMapFeedback(const TsmHost* host, void* game)
{
    const auto picker = vehicleMapPicker(host, game, nullptr);
    if (picker == VehicleMapPicker::None || !(read<float>(game, 0xf640) > 0.f)) return;
    const auto* text = reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(game) + 0xd640);
    const auto message = utf8(host, text, 0x800);
    if (message.empty()) return;

    // The map tools write the localized rejection here. The hidden HUD skips draining it.
    constexpr int stopErrors[]{0x146, 0x147, 0x6da, 0x6df, 0x6e0, 0x6ef, 0xb20, 0xb21,
                               0xb23, 0xb28, 0xb29, 0xbd1, 0xbd2, 0x4ea6, 0x4ea7};
    constexpr int copyErrors[]{0x6df, 0x7a9, 0x7aa, 0x7ac};
    constexpr int depotErrors[]{0x146, 0x147, 0x6db, 0x6dc, 0x6e3, 0x6ef, 0x6f0, 0x4229, 0x5a3e};
    const Model model{host, game};
    const auto matches = [&](int locale) { return message == model.label(locale); };
    const auto matchesAny = [&](const auto& errors) {
        return std::any_of(std::begin(errors), std::end(errors), matches);
    };
    const bool rejection = picker == VehicleMapPicker::Stop ? matchesAny(stopErrors) :
                           picker == VehicleMapPicker::Copy ? matchesAny(copyErrors) : matchesAny(depotErrors);
    if (!rejection) return;
    if (writable(static_cast<Byte*>(game) + 0xd640, sizeof(wchar_t)) &&
        writable(static_cast<Byte*>(game) + 0xf640, sizeof(float))) {
        write<wchar_t>(game, 0xd640, wchar_t{});
        write(game, 0xf640, 0.f);
    }
    if (!ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) && ImGui::BeginTooltip()) {
        ImGui::TextUnformatted(message.c_str());
        review::nameHoverRegion(message.c_str());
        ImGui::EndTooltip();
    }
}

bool cancelVehicleMapTool(const TsmHost* host, void* game, const void* owner)
{
    if (!matchesGame(host, game) || vehicleMapPicker(host, game, owner) == VehicleMapPicker::None)
        return false;
    clearRouteTool({host, game}, read<const void*>(game, toolWindow));
    return true;
}

bool keepLineDraft(const TsmHost* host, void* game, const void* window)
{
    if (!matchesGame(host, game)) return false;
    const auto selected = readWindow(host, window);
    return selected.kind == ObjectKind::Line && lineEditorAvailable(host) && liveLine({host, game}, selected.object) &&
        host->readablePtr(window, lineDraft + sizeof(void*)) && changedSchedule({host, game}, selected);
}

bool prepareLineWindowClose(const TsmHost* host, void* game, const void* window, bool confirm)
{
    if (!matchesGame(host, game)) return true;
    const auto selected = readWindow(host, window);
    if (selected.kind != ObjectKind::Line || !lineEditorAvailable(host) || !writable(window, 0x28c)) return true;
    if (confirm && liveLine({host, game}, selected.object) && changedSchedule({host, game}, selected)) {
        closeLineRequest = window;
        write<Byte>(const_cast<void*>(window), 1, 0);
        return false;
    }
    releaseLineDraft({host, game}, selected);
    // The window pump checks this field even when a confirmed close has released the draft.
    write(const_cast<void*>(window), 0x288, 1);
    return true;
}

} // namespace live_ui
