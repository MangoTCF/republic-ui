#include "building_services.h"
#include "compact_widgets.h"

#include "building_controls.h"
#include "building_logistics.h"
#include "dialog_view.h"
#include "economy_view.h"
#include "native_actions.h"
#include "native_render.h"
#include "network_view.h"
#include "object_list_icons.h"
#include "object_view.h"
#include "replacement_view.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace live_ui {
namespace {

using Byte = unsigned char;
using StorageEntry = std::array<Byte, 0xe0>;
using StorageAmount = std::array<Byte, 0x10>;
constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t windowsOffset = 0xcb60;
constexpr std::size_t buildingListOffset = 0x11bb8;
constexpr std::size_t republicCitizens = 0x12760;
constexpr std::size_t activeToolOffset = 0xd4c8;
constexpr int cargoStationType = 0;
constexpr int passengerStationType = 1;
constexpr int shipDockType = 0x2a;
constexpr int cablewaySubtype = 0x20;
constexpr int waitingStationType = 0x60;
constexpr int cinemaType = 0x16, sportsType = 0x18;
constexpr int broadcastType = 0x25, radioSubtype = 0x17, televisionSubtype = 0x18;
constexpr int rocketTestingType = 0x6e;
constexpr int missionControlType = 0x30, rocketPadType = 0x2f;
constexpr int rocketAssemblySubtype = 0x2d, largeRocketAssemblySubtype = 0x30;
constexpr std::size_t testingProgressOffset = 0xfc0;
constexpr Byte buildingPowerProblem[]{0x83, 0xb9, 0xd8, 0x05, 0, 0, 0, 0x0f, 0x84, 0x93, 0, 0, 0};
constexpr std::size_t researchOffset = 0x11818;
using ResearchRecord = std::array<Byte, 0x138>;
constexpr std::size_t researchPopupOffset = 0x13ca8, researchPopupSize = 0x94;
constexpr std::size_t researchPopupProjectRva = 0xa30770, researchPopupBodyRva = 0x41cd0;
constexpr std::size_t researchPopupResetRva = 0x3f000, researchPopupActivateRva = 0x3ec50;
constexpr std::size_t researchPopupAcceptRva = 0x3eb80, researchPopupCancelRva = 0x3eaf0;
constexpr std::size_t openWindowRva = 0x7242f0;
constexpr std::size_t queueOffset = 0x11d8;
constexpr std::size_t siteOfficeOffset = 0x880;
constexpr std::size_t officeTasksOffset = 0xf90;
constexpr std::size_t autoSearchOffset = 0xfc8;
constexpr Byte openSignature[]{0x48, 0x8b, 0xc4, 0x44, 0x89, 0x48, 0x20, 0x89, 0x50, 0x10};
using OpenWindow = void* (*)(void*, unsigned, const void*, int, unsigned, int, int, const wchar_t*, const void*);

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
    return pe <= host->exeSize - 0x58 && read<std::uint32_t>(host->exeBase, pe) == IMAGE_NT_SIGNATURE &&
           read<std::uint16_t>(host->exeBase, pe + 4) == IMAGE_FILE_MACHINE_AMD64 &&
           read<std::uint32_t>(host->exeBase, pe + 8) == 0x6b05a574 &&
           read<std::uint32_t>(host->exeBase, pe + 0x50) == host->exeSize;
}

bool writable(const void* object, std::size_t size)
{
    auto address = reinterpret_cast<std::uintptr_t>(object);
    if (!address || size > UINTPTR_MAX - address) return false;
    const auto end = address + size;
    while (address < end) {
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(reinterpret_cast<const void*>(address), &memory, sizeof memory) || memory.State != MEM_COMMIT ||
            (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
            !(memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
        const auto boundary = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
        if (boundary <= address) return false;
        address = boundary;
    }
    return true;
}

template<class T> struct Span {
    T* first = nullptr;
    std::size_t count = 0;
    bool valid = false;

    bool contains(const T& item) const
    {
        return count && std::find(first, first + count, item) != first + count;
    }
};

template<class T = const Byte*> Span<T> span(const TsmHost* host, const void* object, std::size_t offset, std::size_t max)
{
    const auto first = read<std::uintptr_t>(object, offset);
    const auto end = read<std::uintptr_t>(object, offset + sizeof(void*));
    if (end < first || (end - first) % sizeof(T) || (end - first) / sizeof(T) > max ||
        (end != first && (!first || !host->readablePtr(reinterpret_cast<const void*>(first), end - first)))) return {};
    return {reinterpret_cast<T*>(first), (end - first) / sizeof(T), true};
}

struct Model {
    const TsmHost* host = nullptr;
    void* game = nullptr;
    const Byte* window = nullptr;
    Byte* object = nullptr;
    const Byte* definition = nullptr;
    int type = -1;
    int subtype = -1;

    bool canPreview() const
    {
        const auto windows = span(host, game, windowsOffset, 1024);
        return windows.contains(window) && !window[0] && !window[1] &&
               !read<const void*>(game, activeToolOffset) &&
               span(host, game, buildingListOffset, 1'000'000).contains(object);
    }

    bool canAct() const { return native::frontWindow(game) == window && canPreview(); }

    bool liveBuilding(const Byte* building) const
    {
        return building && host->readablePtr(building, 0x5d8) &&
            span(host, game, buildingListOffset, 1'000'000).contains(building);
    }

    std::string label(int key, const char* fallback = "") const
    {
        using Translate = const wchar_t* (*)(const void*, int);
        const auto lookup = read<Translate>(host->exeBase, 0x8b1930);
        if (!lookup || key < 1) return fallback;
        const auto* text = lookup(host->exeBase + 0x9e15a0, key);
        constexpr int limit = 192;
        if (!text || !host->readablePtr(text, sizeof(wchar_t) * limit)) return fallback;
        int length = 0;
        while (length < limit && text[length]) ++length;
        char buffer[limit * 4];
        const int size = WideCharToMultiByte(CP_UTF8, 0, text, length, buffer, sizeof buffer, nullptr, nullptr);
        return size > 0 ? std::string(buffer, static_cast<std::size_t>(size)) : std::string(fallback);
    }

    void openObject(const void* target, int category, unsigned mode = 2, unsigned flags = 0, int kind = 0) const
    {
        if (bytesAt(host, openWindowRva, openSignature))
            reinterpret_cast<OpenWindow>(host->exeBase + openWindowRva)(game, mode, target, category, flags, kind, 0, nullptr, window);
    }

    std::string buildingName(const Byte* building, const char* fallback = "Building") const
    {
        constexpr Byte format[]{0x40, 0x55, 0x41, 0x56, 0x41, 0x57, 0xb8, 0x60, 0x10, 0x00, 0x00};
        if (!building || !host->readablePtr(building, 0x605) || !bytesAt(host, 0x351600, format) ||
            (!read<const Byte*>(building, 0x318) && !read<const Byte*>(building, 0x5d0))) return fallback;
        reinterpret_cast<void (*)(void*, const void*, int, bool, bool)>(host->exeBase + 0x351600)
            (game, building, 256, true, false);
        const auto* name = reinterpret_cast<const wchar_t*>(static_cast<Byte*>(game) + 0x1185c);
        int length = 0;
        while (length < 255 && name[length]) ++length;
        char buffer[1024];
        const int size = WideCharToMultiByte(CP_UTF8, 0, name, length, buffer, sizeof buffer, nullptr, nullptr);
        return size > 0 ? std::string(buffer, static_cast<std::size_t>(size)) : std::string(fallback);
    }
};

Model selected(const TsmHost* host, void* game, const native::BuildingInfo& building,
               bool completed = true, bool allowFire = false)
{
    if (!building.valid || building.minimized || !building.window || !matchesGame(host, game) ||
        !span(host, game, windowsOffset, 1024).contains(static_cast<const Byte*>(building.window))) return {};
    const auto* window = static_cast<const Byte*>(building.window);
    if (!host->readablePtr(window, 0x24c) || window[0] || window[1]) return {};
    const int kind = read<int>(window, 0x34);
    if ((kind != 0 && kind != 0x21) || read<int>(window, 0x23c) || read<int>(window, 0x248)) return {};
    auto* object = read<Byte*>(window, 0x240);
    if (!object || object != building.object || !host->readablePtr(object, 0x141c) ||
        (!allowFire && read<Byte>(object, 0x1198))) return {};
    const auto* network = read<const Byte*>(object, 0x5d0);
    if (completed && (network || read<Byte>(object, 0xea8) || !(read<float>(object, 0x604) >= 1.0f))) return {};
    const auto* definition = read<const Byte*>(object, 0x318);
    if (!completed && network && !definition) return {host, game, window, object, nullptr, -1, -1};
    if (!definition || !host->readablePtr(definition, 0xa24) || read<int>(definition, 0x368) != building.type ||
        read<int>(definition, 0x36c) != building.subtype) return {};
    return {host, game, window, object, definition, building.type, building.subtype};
}

constexpr std::size_t buildingOutlineRva = 0x42fc30;
constexpr Byte buildingOutlineSignature[]{0x40, 0x55, 0x53, 0x56, 0x48, 0x8d, 0xac, 0x24, 0xe0, 0xe5, 0xff, 0xff};

enum class BuildingOutline { Covered = 0, Focused = 2, Assigned = 3 };

void queueBuildingOutline(const Model& model, const Byte* target, BuildingOutline kind)
{
    using QueueOutline = void (*)(void*, const void*, int, int, bool);
    reinterpret_cast<QueueOutline>(model.host->exeBase + buildingOutlineRva)(model.game, target, 0, int(kind), false);
}

void previewHoveredBuilding(const Model& model, const Byte* target)
{
    if (ImGui::IsItemHovered() && bytesAt(model.host, buildingOutlineRva, buildingOutlineSignature) &&
        model.canPreview() && model.liveBuilding(target)) queueBuildingOutline(model, target, BuildingOutline::Focused);
}

constexpr std::size_t coverageOwnerOffset = 0xcc28;
constexpr std::size_t coverageBuildingsOffset = 0xcc30;
constexpr std::size_t coverageRoadsOffset = 0xcc48;
constexpr std::size_t resetCoverageRva = 0x361d40;
constexpr std::size_t roadOutlineRva = 0x42f6b0;
constexpr Byte roadOutlineSignature[]{0x48, 0x83, 0xec, 0x48, 0x83, 0x79, 0x14, 0x00, 0x7d, 0x23};
constexpr std::size_t initRoadSearchRva = 0x1051c0;
constexpr std::size_t freeRoadSearchRva = 0x105300;
constexpr std::size_t searchRoadsRva = 0x5a8900;
constexpr std::size_t seedRoadSearchRva = 0x5aa0a0;
constexpr std::size_t copySearchedRoadsRva = 0x5ab660;
constexpr std::size_t appendCoverageBuildingRva = 0x054960;
constexpr std::size_t repairAssignmentsOffset = 0x1008;
constexpr std::size_t transportLinksOffset = 0xa10;
constexpr std::size_t pendingProjectsOffset = 0x11e78;
constexpr std::size_t officeFleetOffset = 0xc70;
using TransportLink = std::array<Byte, 0x60>;
using WorldPosition = std::array<float, 3>;
using RoadSearch = std::array<Byte, 0x250>;
using RoadRequirements = std::array<Byte, 16>;

enum class CoverageKind { Service, RoadsOnly, Repair, Farm, Construction, RailConstruction, Demolition };

bool isProjectCoverage(CoverageKind kind)
{
    return kind == CoverageKind::Farm || kind == CoverageKind::Construction ||
           kind == CoverageKind::RailConstruction || kind == CoverageKind::Demolition;
}

void queueNetworkOutline(const Model& model, const void* segment, BuildingOutline kind)
{
    using QueueOutline = void (*)(void*, const void*, int);
    reinterpret_cast<QueueOutline>(model.host->exeBase + roadOutlineRva)(model.game, segment, int(kind));
}

bool buildingPosition(const Model& model, WorldPosition& position)
{
    using GetPosition = const WorldPosition* (*)(const void*, WorldPosition*);
    const auto getPosition = read<GetPosition>(model.host->exeBase, 0x8b1858);
    if (!getPosition) return false;
    const auto* location = getPosition(model.object + 0x320, &position);
    if (!location) return false;
    position = *location;
    return true;
}

bool airportTower(const Model& model) { return model.type == 0x30 && model.subtype != 0x2d; }
bool connectedTransfer(const Model& model) { return model.type == 0xb && model.subtype != 0x20; }

bool withinRunwayRange(const Model& model, const Byte* segment, const WorldPosition& tower)
{
    if (!segment || !model.host->readablePtr(segment, 0x142)) return false;
    constexpr float range = 3500.f;
    for (const std::size_t endOffset : {0x20, 0x28}) {
        const auto* end = read<const Byte*>(segment, endOffset);
        if (!end || !model.host->readablePtr(end, 0x10)) continue;
        const auto point = read<WorldPosition>(end, 4);
        const float dx = tower[0] - point[0], dy = tower[1] - point[1], dz = tower[2] - point[2];
        if (dx * dx + dy * dy + dz * dz <= range * range) return true;
    }
    return false;
}

void airportRunways(const Model& model)
{
    constexpr std::size_t runwayManagerOffset = 0xfad8;
    using Runway = std::array<Byte, 0x108>;
    const auto* manager = read<const Byte*>(model.game, runwayManagerOffset);
    if (!manager || !model.host->readablePtr(manager, 2 * sizeof(void*))) return;
    const auto runways = span<Runway>(model.host, manager, 0, 100000);
    WorldPosition tower{};
    if (!runways.valid || !buildingPosition(model, tower)) return;
    ImGui::SeparatorText("Runways");
    const bool outlines = bytesAt(model.host, roadOutlineRva, roadOutlineSignature);
    bool found = false;
    for (std::size_t i = 0; i < runways.count; ++i) {
        const auto* runway = runways.first[i].data();
        const auto segments = span(model.host, runway, 0x18, 4096);
        if (!segments.count || !withinRunwayRange(model, segments.first[0], tower)) continue;
        const int heading = read<int>(runway, 0xf4);
        const int lettering = read<int>(runway, 0xec);
        const char* firstSuffix = lettering == 1 ? "L" : lettering == 2 ? "R" : lettering == 3 ? "C" : "";
        const char* reverseSuffix = lettering == 1 ? "R" : lettering == 2 ? "L" : firstSuffix;
        std::string name = model.label(0x76f, "Runway");
        char number[28];
        if (heading >= 0 && heading <= 18)
            std::snprintf(number, sizeof number, " %02d%s / %02d%s", heading, firstSuffix, heading + 18, reverseSuffix);
        else std::snprintf(number, sizeof number, " %zu", i + 1);
        name += number;
        const bool finished = std::all_of(segments.first, segments.first + segments.count, [&model](const Byte* segment) {
            return segment && model.host->readablePtr(segment, 0x142) && read<Byte>(segment, 0x141);
        });
        const bool available = read<Byte>(runway, 0x69);
        const auto status = finished ? (available ? model.label(0x4e20, "Ready") : model.label(0x4e21, "Occupied"))
                                     : model.label(0x4e22, "Constructing");
        const float metres = read<float>(runway, 0x64);
        ImGui::PushID(static_cast<int>(i));
        if (std::isfinite(metres) && metres > 0) ImGui::Text("%s  %.0f m  ·  %s", name.c_str(), double(metres), status.c_str());
        else ImGui::Text("%s  ·  %s", name.c_str(), status.c_str());
        if (outlines) review::nameHoverRegion(name.c_str());
        if (outlines && ImGui::IsItemHovered() && model.canPreview()) {
            itemTooltip("Highlight runway on map");
            for (std::size_t j = 0; j < segments.count; ++j) {
                const auto* segment = segments.first[j];
                if (!segment || !model.host->readablePtr(segment, 0x142)) continue;
                const auto color = !read<Byte>(segment, 0x141) ? BuildingOutline::Assigned
                                 : available ? BuildingOutline::Covered : BuildingOutline::Focused;
                queueNetworkOutline(model, segment, color);
            }
        }
        ImGui::PopID();
        found = true;
    }
    if (!found) ImGui::TextDisabled("No runways within tower range");
}

void transferOutputs(const Model& model)
{
    constexpr std::uint32_t transferKinds = 0x111850;
    const auto links = span<TransportLink>(model.host, model.object, transportLinksOffset, 1024);
    if (!links.valid) return;
    ImGui::SeparatorText("Transfer connections");
    const auto output = model.label(0x4e24, "Output");
    const bool outlines = bytesAt(model.host, roadOutlineRva, roadOutlineSignature);
    int number = 0;
    for (std::size_t i = 0; i < links.count; ++i) {
        const auto* link = links.first[i].data();
        const auto type = read<unsigned>(link, 0);
        if (!read<Byte>(link, 5) || type >= 0x15 || !(transferKinds & (1u << type))) continue;
        const auto* outputSegment = read<const Byte*>(link, 0x28);
        if (!outputSegment || !model.host->readablePtr(outputSegment, 0x142)) continue;
        const auto label = output + ' ' + std::to_string(++number);
        ImGui::TextUnformatted(label.c_str());
        if (outlines) review::nameHoverRegion(label.c_str());
        if (outlines && ImGui::IsItemHovered() && model.canPreview()) {
            queueNetworkOutline(model, outputSegment, BuildingOutline::Covered);
            itemTooltip("Highlight connection on map");
        }
    }
    if (!number) ImGui::TextDisabled("No connected outputs");
}

struct CoverageCache {
    void* game = nullptr;
    const Byte* window = nullptr;
    float distance = 0;
    CoverageKind kind = CoverageKind::Service;
    bool drawn = false;
    std::vector<WorldPosition> fireContour;
} serviceCoverage;

bool coverageSupported(const TsmHost* host)
{
    constexpr Byte reset[]{0x48, 0x89, 0x91, 0x28, 0xcc, 0x00, 0x00};
    constexpr Byte init[]{0x48, 0x89, 0x4c, 0x24, 0x08, 0x53, 0x48, 0x83, 0xec, 0x30};
    constexpr Byte release[]{0x40, 0x57, 0x48, 0x83, 0xec, 0x30, 0x48, 0xc7, 0x44, 0x24, 0x20, 0xfe, 0xff, 0xff, 0xff};
    constexpr Byte search[]{0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
    constexpr Byte seed[]{0x40, 0x53, 0x55, 0x56, 0x48, 0x83, 0xec, 0x30, 0x0f, 0x29, 0x74, 0x24, 0x20, 0x0f, 0x28, 0xf2};
    constexpr Byte roads[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0xec, 0x00, 0x00, 0x00};
    constexpr Byte building[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0x41, 0x08};
    return bytesAt(host, resetCoverageRva, reset) && bytesAt(host, roadOutlineRva, roadOutlineSignature) &&
           bytesAt(host, initRoadSearchRva, init) && bytesAt(host, freeRoadSearchRva, release) &&
           bytesAt(host, searchRoadsRva, search) && bytesAt(host, seedRoadSearchRva, seed) &&
           bytesAt(host, copySearchedRoadsRva, roads) && bytesAt(host, appendCoverageBuildingRva, building) &&
           bytesAt(host, buildingOutlineRva, buildingOutlineSignature);
}

bool inServiceCoverage(const Model& model, const Byte* building)
{
    if (!building || building == model.object || !model.host->readablePtr(building, 0xea9)) return false;
    if (model.type == 0x1a) return true; // Fire engines can respond to any connected building.
    const auto* definition = read<const Byte*>(building, 0x318);
    if (!definition || !model.host->readablePtr(definition, 0xa34)) return false;
    const int type = read<int>(definition, 0x368);
    if (model.type == 0x4d) return type == 2;
    if (model.type == 0x19)
        return (type == 2 || type == 0x4a || type == 0x4c) &&
               read<float>(building, 0x604) >= 1.f && !read<Byte>(building, 0xea8);
    if (model.type == 0x6c) {
        const auto assigned = span(model.host, model.object, repairAssignmentsOffset, 100000);
        if (type == 0x6c || read<const Byte*>(building, 0x5b0) || read<int>(definition, 0x36c) == 0x20 ||
            assigned.contains(building)) return false;
        const auto links = span<TransportLink>(model.host, building, transportLinksOffset, 1024);
        if (!links.count || std::none_of(links.first, links.first + links.count, [](const TransportLink& link) {
            return read<int>(link.data(), 0) == 0;
        })) return false;
        constexpr std::uint64_t repairableTypes = 0x84000000c000;
        return (read<int>(definition, 0xa30) > 0 && type != 0x26) ||
               (type >= 0 && type < 0x30 && (repairableTypes & (std::uint64_t{1} << type)));
    }
    return type == 1 || type == 2 || read<int>(definition, 0xa1c) > 0 ||
           read<int>(definition, 0xa20) > 0 || read<int>(definition, 0xa24) > 0;
}

constexpr std::size_t nearbyBuildingsRva = 0x149e80;
constexpr Byte nearbyBuildingsSignature[]{0x4d, 0x85, 0xc9, 0x0f, 0x84, 0x9d, 0x02, 0x00, 0x00};
using BuildingSearchFilter = bool (*)(const void*);

void searchNearbyBuildings(const Model& model, const WorldPosition& origin, float distance, void* results,
                           std::size_t filterRva)
{
    const auto search = reinterpret_cast<void (*)(void*, const WorldPosition*, float, void*, BuildingSearchFilter,
                                                   void*, int)>(model.host->exeBase + nearbyBuildingsRva);
    const auto filter = reinterpret_cast<BuildingSearchFilter>(model.host->exeBase + filterRva);
    search(model.game, &origin, distance, results, filter, nullptr, -1);
}

constexpr std::size_t projectOutlineRva = 0x431930;
constexpr std::size_t fleetRequirementsRva = 0x468260;
constexpr std::size_t canApproachProjectRva = 0x148ed0;
constexpr std::size_t projectRoadTypeRva = 0x149cc0;
constexpr std::size_t projectRepairNeedsRva = 0x1622f0;
constexpr std::size_t aerialConstructionFilterRva = 0x4b6e90;
constexpr std::size_t aerialDemolitionFilterRva = 0x4b6f70;
constexpr std::size_t trainLengthRva = 0x148c40;

bool projectCoverageSupported(const TsmHost* host)
{
    constexpr Byte outline[]{0x40, 0x55, 0x56, 0x57, 0x48, 0x8d, 0xac, 0x24, 0xe0, 0xe5, 0xff, 0xff};
    constexpr Byte requirements[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x41, 0x56};
    constexpr Byte approach[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x48, 0x08, 0x55, 0x57, 0x41, 0x54};
    constexpr Byte roadType[]{0x45, 0x32, 0xc9, 0x4c, 0x8b, 0xc2, 0x48, 0x85, 0xd2, 0x0f, 0x84, 0x8e, 0x00, 0x00, 0x00};
    constexpr Byte repairNeeds[]{0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0xd2, 0x45, 0x32, 0xdb, 0x49, 0x8b, 0xd0};
    constexpr Byte aerialConstruction[]{0x48, 0x83, 0xec, 0x28, 0xf3, 0x0f, 0x10, 0x89, 0x04, 0x06, 0x00, 0x00};
    constexpr Byte aerialDemolition[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20, 0x40, 0x32, 0xff};
    constexpr Byte trainLength[]{0x48, 0x83, 0xec, 0x08, 0x0f, 0x57, 0xdb, 0x0f, 0x28, 0xcb, 0x48, 0x85, 0xd2};
    return bytesAt(host, projectOutlineRva, outline) && bytesAt(host, fleetRequirementsRva, requirements) &&
           bytesAt(host, canApproachProjectRva, approach) && bytesAt(host, projectRoadTypeRva, roadType) &&
           bytesAt(host, projectRepairNeedsRva, repairNeeds) &&
           bytesAt(host, aerialConstructionFilterRva, aerialConstruction) &&
           bytesAt(host, aerialDemolitionFilterRva, aerialDemolition) &&
           bytesAt(host, nearbyBuildingsRva, nearbyBuildingsSignature) && bytesAt(host, trainLengthRva, trainLength);
}

bool projectNeedsRepair(const Model& model, const Byte* target)
{
    if (read<int>(model.game, 0x5e4) <= 0) return false;
    using RepairNeeds = bool (*)(const void*, const void*, const void*, char*, char*);
    const auto needs = reinterpret_cast<RepairNeeds>(model.host->exeBase + projectRepairNeedsRva);
    return needs(model.game, model.object, target, nullptr, nullptr);
}

bool canSearchProject(const Model& model, CoverageKind kind, const Byte* target, const RoadRequirements& fleet)
{
    if (!target || target == model.object || !model.host->readablePtr(target, 0xec8 + sizeof(double))) return false;
    if (kind == CoverageKind::Farm) {
        const auto* definition = read<const Byte*>(target, 0x318);
        return definition && model.host->readablePtr(definition, 0x36c) && read<int>(definition, 0x368) == 8;
    }
    if (kind != CoverageKind::Construction) return true;
    if (model.subtype == 0x21)
        return read<float>(target, 0x604) < 1.f || projectNeedsRepair(model, target);
    using UsesRoads = bool (*)(const void*, const void*);
    using CanApproach = bool (*)(const void*, const void*, const void*, bool, bool, const RoadRequirements*);
    const auto usesRoads = reinterpret_cast<UsesRoads>(model.host->exeBase + projectRoadTypeRva);
    const auto canApproach = reinterpret_cast<CanApproach>(model.host->exeBase + canApproachProjectRva);
    if (!read<const Byte*>(target, 0x5d0) && usesRoads(model.game, target) &&
        !canApproach(model.game, target, model.object, true, false, &fleet)) return false;
    return read<int>(model.game, 0x5e4) <= 0 || read<float>(target, 0x604) < 1.f || projectNeedsRepair(model, target);
}

void appendSearchTargets(const Model& model, CoverageKind kind, Span<const Byte*> candidates, bool graphEntrances)
{
    auto* targets = static_cast<Byte*>(model.game) + coverageBuildingsOffset;
    const auto append = reinterpret_cast<void (*)(void*, const Byte* const*)>(
        model.host->exeBase + appendCoverageBuildingRva);
    const bool project = isProjectCoverage(kind);
    const auto pending = project ? span(model.host, model.game, pendingProjectsOffset, 100000) : Span<const Byte*>{};
    const auto assigned = project ? span(model.host, model.object, officeTasksOffset, 100000) : Span<const Byte*>{};
    alignas(16) RoadRequirements fleet{};
    if (kind == CoverageKind::Construction && model.subtype != 0x21) {
        const auto vehicles = span(model.host, model.object, officeFleetOffset, 4096);
        if (vehicles.count) {
            const auto collect = reinterpret_cast<void (*)(RoadRequirements*, const void*)>(
                model.host->exeBase + fleetRequirementsRva);
            collect(&fleet, model.object + officeFleetOffset);
        } else fleet[0] = 1;
    }
    for (std::size_t i = 0; i < candidates.count; ++i) {
        const auto* target = candidates.first[i];
        if (graphEntrances) {
            if (!target || !model.host->readablePtr(target, 0x48)) continue;
            target = read<const Byte*>(target, 0x40);
        }
        const bool include = project ? pending.contains(target) && !assigned.contains(target) &&
                                       canSearchProject(model, kind, target, fleet)
                                     : inServiceCoverage(model, target);
        if (include) append(targets, &target);
    }
}

void drawProjectOutline(const Model& model, const Byte* target)
{
    // Both colors are used by the stock auto-search hover to distinguish pending work.
    constexpr std::array<float, 4> construction{1.f, .7f, .2f, .8f};
    constexpr std::array<float, 4> demolition{1.f, 0.f, 1.f, .8f};
    using QueueOutline = void (*)(void*, const void*, int, const std::array<float, 4>*);
    reinterpret_cast<QueueOutline>(model.host->exeBase + projectOutlineRva)(
        model.game, target, 0, read<Byte>(target, 0xea8) ? &demolition : &construction);
}

constexpr std::size_t freeNativeRangeRva = 0x001a90;
constexpr Byte freeNativeRangeSignature[]{0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0xca, 0x48, 0x83, 0xc8, 0xff};

void freeBuildingSearch(const Model& model, const std::array<const Byte*, 3>& result)
{
    if (!result[0]) return;
    const auto capacity = reinterpret_cast<std::uintptr_t>(result[2]) - reinterpret_cast<std::uintptr_t>(result[0]);
    reinterpret_cast<void (*)(const void*, std::size_t, std::size_t)>(model.host->exeBase + freeNativeRangeRva)(
        result[0], capacity / sizeof(void*), sizeof(void*));
}

constexpr float fireHelicopterRange = 3000.f;
constexpr std::size_t contourMarkerRva = 0x42d350;
constexpr Byte contourMarkerSignature[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x48, 0x89, 0x78, 0x10,
                                       0x55, 0x48, 0x8d, 0x68, 0xa8};

void readFireContour(const Model& model, const WorldPosition& origin)
{
    constexpr std::size_t resetRva = 0x123d00, seedRva = 0x123dd0, traceRva = 0x5fa560;
    constexpr Byte reset[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x30, 0x33, 0xff};
    constexpr Byte seed[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8b, 0xf9};
    constexpr Byte trace[]{0x48, 0x8b, 0xc4, 0x53, 0x48, 0x81, 0xec, 0x80, 0x00, 0x00, 0x00};
    if (!bytesAt(model.host, resetRva, reset) || !bytesAt(model.host, seedRva, seed) ||
        !bytesAt(model.host, traceRva, trace) || !bytesAt(model.host, contourMarkerRva, contourMarkerSignature)) return;
    auto* workspace = read<Byte*>(model.game, 0x50);
    if (!workspace || !writable(workspace, 0xa8)) return;
    constexpr float tileSize = 50.f;
    const float tileX = (read<float>(workspace, 8) + origin[0]) / tileSize;
    const float tileY = (read<float>(workspace, 0xc) + origin[2]) / tileSize;
    if (!std::isfinite(tileX) || !std::isfinite(tileY) || tileX < 0.f || tileY < 0.f ||
        tileX >= float(read<int>(workspace, 0x10)) || tileY >= float(read<int>(workspace, 0x14))) return;

    // The game rasterizes the fire-helicopter range onto its map grid and returns contour points.
    // Keep a copy with this inspector so the shared pathfinding workspace can be cleared immediately.
    const auto clear = reinterpret_cast<void (*)(void*)>(model.host->exeBase + resetRva);
    clear(workspace);
    write(workspace, 0x64, fireHelicopterRange);
    const auto addOrigin = reinterpret_cast<void (*)(void*, const WorldPosition*, float)>(model.host->exeBase + seedRva);
    addOrigin(workspace, &origin, 0.f);
    reinterpret_cast<void (*)(void*)>(model.host->exeBase + traceRva)(workspace);
    const auto contour = span<WorldPosition>(model.host, workspace, 0x98, 100000);
    if (contour.count) serviceCoverage.fireContour.assign(contour.first, contour.first + contour.count);
    clear(workspace);
}

void drawFireContour(const Model& model)
{
    if (serviceCoverage.fireContour.empty()) return;
    constexpr std::array<float, 4> color{0.f, .5f, 1.f, 1.f};
    constexpr WorldPosition scale{1.f, 1.f, 1.f};
    using QueueMarker = void (*)(void*, const WorldPosition*, float, float, const std::array<float, 4>*, const WorldPosition*);
    const auto queue = reinterpret_cast<QueueMarker>(model.host->exeBase + contourMarkerRva);
    for (const auto& point : serviceCoverage.fireContour) {
        const WorldPosition at{point[0], 0.f, point[2]};
        queue(model.game, &at, 0.f, 4.f, &color, &scale);
    }
}

void queueAircraftCoverage(const Model& model)
{
    const bool fireStation = model.type == 0x1a;
    if ((!fireStation && model.type != 0x19) || !read<Byte>(model.object, 0xbb8)) return;
    constexpr Byte append[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x4c, 0x24, 0x08};
    constexpr Byte hospitalFilter[]{0x48, 0x8b, 0xd1, 0xe9, 0x58, 0xff, 0xff, 0xff};
    constexpr Byte fireFilter[]{0xf3, 0x0f, 0x10, 0x81, 0x04, 0x06, 0x00, 0x00, 0x0f, 0x2f, 0x05};
    constexpr std::size_t appendRva = 0x111480;
    constexpr std::size_t hospitalFilterRva = 0x76c7a0, fireFilterRva = 0x7944c0;
    if (!bytesAt(model.host, nearbyBuildingsRva, nearbyBuildingsSignature) ||
        !bytesAt(model.host, freeNativeRangeRva, freeNativeRangeSignature) ||
        !bytesAt(model.host, appendRva, append) || !bytesAt(model.host, hospitalFilterRva, hospitalFilter) ||
        !bytesAt(model.host, fireFilterRva, fireFilter)) return;
    WorldPosition origin{};
    if (!buildingPosition(model, origin)) return;
    if (fireStation) readFireContour(model, origin);
    std::array<const Byte*, 3> buildings{};
    searchNearbyBuildings(model, origin, fireHelicopterRange, buildings.data(), fireStation ? fireFilterRva : hospitalFilterRva);
    const auto found = span(model.host, buildings.data(), 0, 100000);
    auto* targets = static_cast<Byte*>(model.game) + coverageBuildingsOffset;
    const auto appendUnique = reinterpret_cast<bool (*)(const void*, void*)>(model.host->exeBase + appendRva);
    for (std::size_t i = 0; i < found.count; ++i) {
        if (found.first[i] != model.object) appendUnique(found.first[i], targets);
    }
    freeBuildingSearch(model, buildings);
}

void configureTransportSearch(const Model& model, CoverageKind kind, float distance, RoadSearch& search)
{
    search[0x05] = search[0x0a] = 1;
    write(search.data(), 0x40, distance);
    if (isProjectCoverage(kind)) {
        // The office preview uses shorter local approaches and excludes work with the wrong destination mode.
        search[0x0c] = search[0x16] = 1;
        write(search.data(), 0x24, 4);
        write(search.data(), 0x38, 4.f);
        int searchMode = 4;
        switch (kind) {
        case CoverageKind::Farm: searchMode = 3; break;
        case CoverageKind::RailConstruction: searchMode = 5; break;
        case CoverageKind::Demolition: searchMode = 0x12; break;
        default: break;
        }
        write(search.data(), 0xb8, searchMode);
        if (kind != CoverageKind::Farm) write(search.data(), 0xc0, 5);
        if (kind == CoverageKind::RailConstruction) {
            write(search.data(), 0x70, model.object);
            write(search.data(), 0xbc, 1);
            using TrainLength = float (*)(const void*, const void*, float);
            const auto length = reinterpret_cast<TrainLength>(model.host->exeBase + trainLengthRva)(
                model.definition, model.object, 0.f);
            if (length > 0) {
                search[0x1a] = read<Byte>(model.host->exeBase, 0xa33428) != 0;
                write(search.data(), 0x34, length);
            }
        } else write(search.data(), 0xbc, 0);
    } else {
        write(search.data(), 0xb8, kind == CoverageKind::RoadsOnly ? 2 : 3);
        if (kind == CoverageKind::Service) {
            search[0x10] = search[0x16] = 1;
            write(search.data(), 0xc0, model.type == 0x1a ? 3 : 5);
        }
    }
}

void rebuildCoverage(const Model& model, CoverageKind kind, float distance)
{
    auto* game = static_cast<Byte*>(model.game);
    reinterpret_cast<void (*)(void*, const void*)>(model.host->exeBase + resetCoverageRva)(game, model.window);
    if ((kind == CoverageKind::Construction || kind == CoverageKind::Demolition) && model.subtype == 0x21) {
        WorldPosition origin{};
        if (distance > 0 && buildingPosition(model, origin) &&
            bytesAt(model.host, freeNativeRangeRva, freeNativeRangeSignature)) {
            std::array<const Byte*, 3> buildings{};
            const auto filterRva = kind == CoverageKind::Demolition ? aerialDemolitionFilterRva
                                                                   : aerialConstructionFilterRva;
            searchNearbyBuildings(model, origin, distance, buildings.data(), filterRva);
            appendSearchTargets(model, kind, span(model.host, buildings.data(), 0, 100000), false);
            freeBuildingSearch(model, buildings);
        }
        return;
    }
    const auto links = span<TransportLink>(model.host, model.object, transportLinksOffset, 1024);
    if (!links.count || distance <= 0.f) {
        queueAircraftCoverage(model);
        return;
    }

    // Let the game resolve reach along the transport graph. This temporary search object uses
    // the same road, endpoint, distance and result settings as the facility's stock body.
    alignas(16) RoadSearch search{};
    reinterpret_cast<void* (*)(void*)>(model.host->exeBase + initRoadSearchRva)(search.data());
    configureTransportSearch(model, kind, distance, search);
    const auto seed = reinterpret_cast<void (*)(void*, const void*, float, bool, float)>(
        model.host->exeBase + seedRoadSearchRva);
    const bool rail = kind == CoverageKind::RailConstruction;
    for (std::size_t i = 0; i < links.count; ++i) {
        const auto* link = links.first[i].data();
        const auto* segment = read<const void*>(link, 0x30);
        if (read<int>(link, 0) == (rail ? 1 : 0) && segment && model.host->readablePtr(segment, 0xd0))
            seed(search.data(), segment, 0.f, !rail, -1.f);
    }
    reinterpret_cast<void (*)(void*)>(model.host->exeBase + searchRoadsRva)(search.data());
    reinterpret_cast<void (*)(void*, void*)>(model.host->exeBase + copySearchedRoadsRva)(
        search.data(), game + coverageRoadsOffset);
    if (kind != CoverageKind::RoadsOnly)
        appendSearchTargets(model, kind, span(model.host, search.data(), 0x1e8, 100000), true);
    reinterpret_cast<void (*)(void*)>(model.host->exeBase + freeRoadSearchRva)(search.data());
    queueAircraftCoverage(model);
}

void drawCoverage(const Model& model, CoverageKind kind, float distance)
{
    const bool project = isProjectCoverage(kind);
    if (!coverageSupported(model.host) || read<int>(model.game, 0x14) >= 0 || !model.canPreview() ||
        (project && !projectCoverageSupported(model.host))) return;
    if (serviceCoverage.window != model.window || serviceCoverage.game != model.game ||
        read<const Byte*>(model.game, coverageOwnerOffset) != model.window ||
        serviceCoverage.kind != kind || serviceCoverage.distance != distance) {
        serviceCoverage = {model.game, model.window, distance, kind, false, {}};
        rebuildCoverage(model, kind, distance);
    }
    serviceCoverage.drawn = true;
    const auto roads = span(model.host, model.game, coverageRoadsOffset, 100000);
    for (std::size_t i = 0; i < roads.count; ++i) {
        if (roads.first[i]) queueNetworkOutline(model, roads.first[i], BuildingOutline::Focused);
    }
    const auto buildings = span(model.host, model.game, coverageBuildingsOffset, 100000);
    const auto pending = project ? span(model.host, model.game, pendingProjectsOffset, 100000) : Span<const Byte*>{};
    const auto active = project ? span(model.host, model.object, officeTasksOffset, 100000) : Span<const Byte*>{};
    for (std::size_t i = 0; i < buildings.count; ++i) {
        const auto* building = buildings.first[i];
        if (!building || !model.host->readablePtr(building, 0xea9)) continue;
        if (project) {
            if (pending.contains(building) && !active.contains(building)) drawProjectOutline(model, building);
        } else queueBuildingOutline(model, building, BuildingOutline::Covered);
    }
    if (kind == CoverageKind::Repair) {
        const auto assigned = span(model.host, model.object, repairAssignmentsOffset, 100000);
        for (std::size_t i = 0; i < assigned.count; ++i) {
            const auto* building = assigned.first[i];
            if (building && model.host->readablePtr(building, 0xe69))
                queueBuildingOutline(model, building, BuildingOutline::Assigned);
        }
    }
    if (model.type == 0x1a) drawFireContour(model);
}

void previewServiceCoverage(const Model& model)
{
    constexpr int coveredTypes[]{0x19, 0x1a, 0x31, 0x49, 0x4d, 0x6c};
    if (std::find(std::begin(coveredTypes), std::end(coveredTypes), model.type) == std::end(coveredTypes) ||
        !ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) return;
    const auto kind = model.type == 0x31 ? CoverageKind::RoadsOnly :
                      model.type == 0x6c ? CoverageKind::Repair : CoverageKind::Service;
    const float distance = kind == CoverageKind::Service ? (read<Byte>(model.definition, 0x95b) ? 595.f : 1700.f)
                          : static_cast<float>(std::max(0, read<int>(model.object, autoSearchOffset)));
    drawCoverage(model, kind, distance);
}

void previewProjectCoverage(const Model& model, int radius)
{
    if (radius <= 0 || !ImGui::IsItemHovered()) return;
    switch (model.type) {
    case 9: drawCoverage(model, CoverageKind::Farm, float(radius)); break;
    case 0xc: drawCoverage(model, CoverageKind::Construction, float(radius)); break;
    case 0x1c: drawCoverage(model, CoverageKind::RailConstruction, float(radius)); break;
    case 0x6a: drawCoverage(model, CoverageKind::Demolition, float(radius)); break;
    default: return;
    }
    itemTooltip(model.type == 9 ? "Highlight reachable fields on the map" : "Highlight reachable projects on the map");
}

void finishServiceCoverage(const TsmHost* host, void* game)
{
    if (std::exchange(serviceCoverage.drawn, false) || !serviceCoverage.window) return;
    if (serviceCoverage.game == game && matchesGame(host, game) &&
        read<const Byte*>(game, coverageOwnerOffset) == serviceCoverage.window)
        reinterpret_cast<void (*)(void*, const void*)>(host->exeBase + resetCoverageRva)(game, nullptr);
    serviceCoverage = {};
}

void switchValue(const Model& model, const char* label, std::size_t offset, bool inverted = false)
{
    const auto value = read<Byte>(model.object, offset);
    if (value > 1) return;
    bool checked = (value != 0) != inverted;
    if (stockCheckbox(model.host, model.game, label, &checked) && model.canAct() && writable(model.object + offset, 1))
        write<Byte>(model.object, offset, checked != inverted);
}

void percent(const char* label, double value)
{
    if (std::isfinite(value) && value >= 0.0 && value <= 1.0)
        ImGui::Text("%s  %.0f%%", label, value * 100.0);
}

void threshold(const Model& model, const char* caption, std::size_t offset)
{
    const float value = read<float>(model.object, offset);
    if (!std::isfinite(value) || value < 0.f || value > 1.f) return;
    constexpr Byte staff[]{0xf3, 0x0f, 0x11, 0x85, 0xd8, 0x13, 0x00, 0x00};
    constexpr Byte students[]{0xf3, 0x41, 0x0f, 0x11, 0x87, 0xe0, 0x13, 0x00, 0x00};
    if (!(offset == 0x13d8 ? bytesAt(model.host, 0x774da6, staff) : bytesAt(model.host, 0x775271, students))) return;
    int minimum = static_cast<int>(std::lround(value * 100));
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .35f);
    if (ImGui::SliderInt(caption, &minimum, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp) && model.canAct() &&
        writable(model.object + offset, sizeof(float))) write<float>(model.object, offset, minimum / 100.f);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        live_ui::tooltip("Unknown loyalty does not disqualify %s.", offset == 0x13d8 ? "employees" : "students");
}

bool researchComplete(const Model& model, const char* key)
{
    if (!read<Byte>(model.game, 0x1450b)) return true;
    constexpr Byte lookup[]{0x48, 0x89, 0x5c, 0x24, 0x08};
    if (!bytesAt(model.host, 0x314140, lookup)) return false;
    const auto* research = reinterpret_cast<const Byte* (*)(void*, const char*)>(model.host->exeBase + 0x314140)
        (model.game, key);
    return !research || (model.host->readablePtr(research, 0x124) && read<float>(research, 0x120) >= 1.0f);
}

constexpr std::size_t broadcastProgramsOffset = 0xd2d0, broadcastOwnerOffset = 0x150, broadcastMixOffset = 0x138;
enum BroadcastChannel { Alcohol, Sports, Culture, Education, Propaganda, Religion, BroadcastChannelCount };
using BroadcastMix = std::array<float, BroadcastChannelCount>;

bool nativeBroadcast(const Model& model)
{
    constexpr Byte body[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56};
    constexpr Byte mixWrite[]{0xf3, 0x0f, 0x11, 0x87, 0x40, 0x01, 0x00, 0x00};
    return model.type == broadcastType && (model.subtype == radioSubtype || model.subtype == televisionSubtype) &&
           bytesAt(model.host, 0x7671c0, body) && bytesAt(model.host, 0x4e8fc1, mixWrite);
}

std::optional<Byte*> broadcastProgram(const Model& model)
{
    const auto programs = span<Byte*>(model.host, model.game, broadcastProgramsOffset, 100000);
    if (!programs.valid) return std::nullopt;
    for (std::size_t i = 0; i < programs.count; ++i) {
        auto* program = programs.first[i];
        if (!model.host->readablePtr(program, broadcastOwnerOffset + sizeof(void*))) return std::nullopt;
        if (read<const Byte*>(program, broadcastOwnerOffset) == model.object) return program;
    }
    return nullptr;
}

std::optional<bool> broadcastPropagandaLocked(const Model& model)
{
    if (!read<Byte>(model.game, 0x1450b)) return false;
    constexpr Byte lookup[]{0x48, 0x89, 0x5c, 0x24, 0x08};
    if (!bytesAt(model.host, 0x314140, lookup)) return std::nullopt;
    const char* key = model.subtype == televisionSubtype ? "tv_broadcast_influence" : "radio_broadcast_influence";
    const auto* research = reinterpret_cast<const Byte* (*)(void*, const char*)>(model.host->exeBase + 0x314140)(model.game, key);
    if (!research) return false;
    if (!model.host->readablePtr(research, 0x124)) return std::nullopt;
    const float progress = read<float>(research, 0x120);
    if (!std::isfinite(progress)) return std::nullopt;
    return progress < 1.f;
}

float broadcastRemainder(const BroadcastMix& mix, BroadcastChannel edited)
{
    float remainder = 0.f;
    for (std::size_t i = 0; i < mix.size(); ++i)
        if (i != edited) remainder += std::abs(mix[i]);
    return remainder;
}

void rebalanceBroadcastMix(BroadcastMix& mix, BroadcastChannel channel, float value)
{
    const float remainder = broadcastRemainder(mix, channel);
    if (remainder < .025f) {
        // Stock leaves an exclusive program at its previous weight until another program receives airtime.
        for (std::size_t i = 0; i < mix.size(); ++i)
            if (i != channel) mix[i] = 0.f;
        return;
    }
    const float allocation = 1.f - std::abs(value);
    for (std::size_t i = 0; i < mix.size(); ++i)
        if (i != channel) mix[i] = (mix[i] / remainder) * allocation;
    mix[channel] = value;
}

bool writeBroadcastMix(const Model& model, Byte* program, const BroadcastMix& mix)
{
    if (!model.canAct() || read<const Byte*>(model.window, 0x240) != model.object ||
        broadcastProgram(model) != program || !writable(program + broadcastMixOffset, sizeof mix)) return false;
    write(program, broadcastMixOffset, mix);
    return true;
}

struct BroadcastControl {
    BroadcastChannel channel;
    int title;
    const char* fallback;
    bool signedScale = false;
};

constexpr BroadcastControl broadcastControls[]{
    {Culture, 0xa94, "Cultural enjoyment"}, {Propaganda, 0xa97, "Soviet propaganda"},
    {Education, 0xa96, "Educational strength"}, {Alcohol, 0xa92, "Preference for alcohol", true},
    {Sports, 0xa93, "Enthusiasm for sports", true}, {Religion, 0xa9b, "Anti-religious propaganda"},
};

float broadcastControlValue(const BroadcastControl& control, const BroadcastMix& mix)
{
    return control.channel == Religion ? -mix[Religion] : mix[control.channel];
}

int broadcastControlPosition(const BroadcastControl& control, const BroadcastMix& mix)
{
    const float value = broadcastControlValue(control, mix);
    return std::clamp(static_cast<int>((control.signedScale ? value * .5f + .5f : value) * 100.f), 0, 100);
}

bool drawBroadcastControl(const BroadcastControl& control, const std::string& title,
                          BroadcastMix& mix, bool canAct, const std::string& research)
{
    const int position = broadcastControlPosition(control, mix);
    ImGui::PushID(control.title);
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(title.c_str());
    if (!research.empty()) itemTooltip("%s", research.c_str());
    ImGui::TableNextColumn();
    ImGui::BeginDisabled(!canAct || position == 0);
    const bool decrease = ImGui::SmallButton("−");
    review::nameItem(("Decrease " + title).c_str());
    ImGui::EndDisabled();
    ImGui::TableNextColumn();
    char amount[16];
    const int influence = static_cast<int>(mix[control.channel] * 100.f);
    std::snprintf(amount, sizeof amount, influence ? "%+d%%" : "%d%%", influence);
    ImGui::ProgressBar(position / 100.f, ImVec2(-1.f, 0.f), amount);
    review::nameHoverRegion((title + " " + amount).c_str());
    ImGui::TableNextColumn();
    ImGui::BeginDisabled(!canAct || position == 100);
    const bool increase = ImGui::SmallButton("+");
    review::nameItem(("Increase " + title).c_str());
    ImGui::EndDisabled();
    ImGui::PopID();
    if (!decrease && !increase) return false;

    const int next = std::clamp(position + (increase ? 5 : -5), 0, 100);
    float value = next / 100.f;
    if (control.signedScale) value = value + value - 1.f;
    rebalanceBroadcastMix(mix, control.channel, control.channel == Religion ? -value : value);
    return true;
}

void broadcastEffects(const Model& model, const Byte* program)
{
    constexpr struct Effect { std::size_t offset; const char* name; } effects[]{
        {0x11c, "Happiness"}, {0x128, "Cultural enjoyment"}, {0x130, "Government loyalty"},
        {0x12c, "Educational strength"}, {0x120, "Alcohol addiction"}, {0x124, "Sports enjoyment"},
        {0x134, "Religious sympathy"},
    };
    const float rating = read<float>(program, 0x118);
    if (std::isfinite(rating)) ImGui::Text("%s  %.2f%%", model.label(0xaa0, "Rating").c_str(), double(rating));
    ImGui::SeparatorText(model.label(0xab9, "Expected influence").c_str());
    for (const auto& effect : effects) {
        const float value = read<float>(program, effect.offset);
        if (!std::isfinite(value)) continue;
        ImGui::Text(std::abs(value) < .001f ? "%s  0%%" : "%s  %+.2f%%", effect.name, double(value * 100.f));
        itemTooltip("%s", model.label(0xaba + static_cast<int>(&effect - effects), effect.name).c_str());
    }
}

void broadcast(const Model& model)
{
    const bool television = model.subtype == televisionSubtype;
    const auto people = span(model.host, model.object, 0xbc0, 10000);
    int staffCount = 0, actorCount = 0;
    if (people.valid) {
        for (std::size_t i = 0; i < people.count; ++i) {
            const auto* person = people.first[i];
            if (!person || !model.host->readablePtr(person, 0x98)) continue;
            if (read<Byte>(person, 0x94)) ++actorCount;
            else ++staffCount;
        }
    }
    if (people.valid) {
        if (people.count == 0)
            ImGui::TextColored({.95f, .45f, .35f, 1.f}, "%s", model.label(0xab1, "Missing actors and staff").c_str());
        else {
            if (actorCount == 0)
                ImGui::TextColored({.95f, .65f, .35f, 1.f}, "%s", model.label(0xaaf, "Missing actors/moderators").c_str());
            if (staffCount == 0)
                ImGui::TextColored({.95f, .65f, .35f, 1.f}, "%s", model.label(0xab0, "Missing staff").c_str());
        }
        const int staffLimit = read<int>(model.object, 0xdec);
        const int actorLimit = read<int>(model.object, 0xdf0);
        const int staffMax = model.definition ? read<int>(model.definition, 0xa1c) : 0;
        const int actorMax = model.definition ? read<int>(model.definition, 0xa20) : 0;
        const auto maxWord = model.label(0x7d4, "max.");
        ImGui::Text("%s  %d / %d (%s %d)", model.label(0xb59, "Staff").c_str(),
                    staffCount, staffLimit, maxWord.c_str(), staffMax);
        ImGui::Text("%s  %d / %d (%s %d)", model.label(0xaaa, "Actors/Moderators").c_str(),
                    actorCount, actorLimit, maxWord.c_str(), actorMax);
    }

    const int owners = read<int>(model.game, television ? 0x116a8 : 0x116a4);
    const int population = read<int>(model.game, 0x1168c);
    const float audience = read<float>(model.object, 0xde0);
    if (owners >= 0) {
        const auto icon = managedSprite(model.host, read<const void*>(model.game, television ? 0xb280 : 0xb278));
        if (icon.image) {
            const float side = ImGui::GetTextLineHeight() * 1.4f;
            ImGui::Image(icon.image, {side, side}, icon.min, icon.max);
            ImGui::SameLine();
        }
        ImGui::Text("%s  %d", model.label(0xa98, "Potential broadcast outreach").c_str(), owners);
        ImGui::TextDisabled("%.2f%% %s", population > 0 ? 100.0 * owners / population : 0.0,
                            model.label(television ? 0xa9a : 0xa99,
                                        television ? "of population have a television" : "of population have a radio").c_str());
    }
    if (std::isfinite(audience) && audience >= 0.f && audience < float(INT_MAX))
        ImGui::Text("%s  %d %s", model.label(0xa9c, "Current audience").c_str(), static_cast<int>(audience),
                    model.label(television ? 0xa9e : 0xa9d, television ? "viewers" : "listeners").c_str());

    auto activeProgram = broadcastProgram(model);
    constexpr Byte create[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x56, 0x57};
    if (activeProgram && !*activeProgram && model.canAct() && bytesAt(model.host, 0x4e8190, create)) {
        reinterpret_cast<void (*)(void*, const void*)>(model.host->exeBase + 0x4e8190)(model.game, model.object);
        activeProgram = broadcastProgram(model);
    }
    if (!activeProgram || !*activeProgram) return;
    auto* program = *activeProgram;
    auto mix = read<BroadcastMix>(program, broadcastMixOffset);
    if (!std::all_of(mix.begin(), mix.end(), [](float weight) { return std::isfinite(weight) && std::abs(weight) <= 1.f; })) return;

    const auto locked = broadcastPropagandaLocked(model);
    if (locked.value_or(false) && static_cast<int>(mix[Propaganda] * 100.f)) {
        auto revised = mix;
        revised[Propaganda] = 0.f;
        if (broadcastRemainder(revised, Propaganda) < .025f) {
            revised.fill(0.f);
            revised[Culture] = 1.f;
        }
        rebalanceBroadcastMix(revised, Propaganda, 0.f);
        if (writeBroadcastMix(model, program, revised)) mix = revised;
    }

    const auto heading = model.label(television ? 0xa8e : 0xa8d,
                                     television ? "Intended influence of TV programming" : "Intended influence of radio broadcast");
    ImGui::SeparatorText(heading.c_str());
    review::nameHoverRegion(heading.c_str());
    const bool canAct = model.canAct() && locked.has_value();
    if (ImGui::BeginTable("Broadcast program mix", 4, ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn("Program", ImGuiTableColumnFlags_WidthStretch, 1.8f);
        ImGui::TableSetupColumn("##Decrease", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Allocation", ImGuiTableColumnFlags_WidthStretch, 1.f);
        ImGui::TableSetupColumn("##Increase", ImGuiTableColumnFlags_WidthFixed);
        for (const auto& control : broadcastControls) {
            const auto title = model.label(control.title, control.fallback);
            const bool blocked = control.channel == Propaganda && locked.value_or(true);
            const auto research = blocked && locked.has_value() ? model.label(0x2b04, "Required research") + "  " +
                model.label(television ? 11141 : 11139, television ? "TV broadcast influence" : "Radio broadcast influence") : std::string{};
            auto revised = mix;
            if (drawBroadcastControl(control, title, revised, canAct && !blocked, research) &&
                writeBroadcastMix(model, program, revised)) mix = revised;
        }
        ImGui::EndTable();
    }
    broadcastEffects(model, program);
}

std::string citizenName(const Model& model, const Byte* citizen)
{
    if (!citizen || !model.host->readablePtr(citizen, 0x74c)) return {};
    std::string result;
    for (const std::size_t offset : {8, 4, 12}) {
        const auto term = model.label(read<int>(citizen, offset));
        if (term.empty()) continue;
        if (!result.empty()) result += ' ';
        result += term;
    }
    return result;
}

std::size_t citizenTexture(const Model& model, const Byte* citizen)
{
    const auto education = read<float>(citizen, 0xa8);
    const auto origin = read<int>(citizen, 0x748);
    if (origin == 1) return education < 2.0f ? 0xb600 : 0xb608;
    if (origin == 2) return education < 2.0f ? 0xb5f0 : 0xb5f8;
    if (read<int>(citizen, 0x71c)) return 0xb5e0;

    const auto* home = read<const Byte*>(citizen, 0x20);
    const Byte* definition = nullptr;
    if (home && model.host->readablePtr(home, 0x320)) {
        definition = read<const Byte*>(home, 0x318);
        if (definition && !model.host->readablePtr(definition, 0x370)) definition = nullptr;
    }
    const int category = definition ? read<int>(definition, 0x368) : -1;
    if (read<const void*>(citizen, 0xc8) || category == 0x4a) {
        const auto age = read<float>(citizen, 0xd4);
        if (age <= 6.0f) return 0xb620;
        if (age <= 9.0f) return 0xb630;
        return age <= 15.0f ? 0xb628 : 0xb638;
    }
    if (read<float>(citizen, 0x90) >= 60.0f) return category == 0x4c ? 0xb670 : 0xb610;
    if (category == 0x4c) return education < 1.0f ? 0xb678 : 0xb668;
    if (education >= 2.0f) return 0xb658;
    if (definition && read<int>(definition, 0x36c) == 1) return 0xb648;
    return education < 1.0f ? 0xb660 : 0xb650;
}

constexpr const char* citizenNeeds[]{"Happiness", "Satiety", "Health", "Government loyalty", "Alcohol addiction",
                                     "Culture", "Sport", "Religion", "Clothing"};

bool loyaltyVisible(const Model& model)
{
    return model.type != 2 || read<float>(model.object, 0x13dc) > 0.f || read<Byte>(model.game, 9);
}

void citizenTooltip(const Model& model, const Byte* citizen)
{
    const auto name = citizenName(model, citizen);
    ImGui::TextUnformatted(name.empty() ? "Citizen" : name.c_str());
    const float age = read<float>(citizen, 0xd4);
    if (std::isfinite(age) && age >= 0.0f && age < 150.0f)
        ImGui::Text("Age  %d", static_cast<int>(age));
    const float education = read<float>(citizen, 0xa8);
    if (std::isfinite(education))
        ImGui::Text("Education  %s", education >= 2.0f ? "University" : education >= 1.0f ? "Basic" : "None");
    ImGui::Separator();
    for (std::size_t i = 0; i < std::size(citizenNeeds); ++i) {
        if (i == 3 && !loyaltyVisible(model)) continue;
        const float value = read<float>(citizen, 0xd8 + i * sizeof(float));
        if (!std::isfinite(value) || value < 0.f || value > 1.2f) continue;
        const auto icon = managedSprite(model.host, read<const void*>(model.game, 0xb298 + i * sizeof(void*)));
        const float size = ImGui::GetTextLineHeight();
        if (icon.image) {
            ImGui::Image(icon.image, {size, size}, icon.min, icon.max);
            ImGui::SameLine();
        }
        ImGui::Text("%s  %.0f%%", citizenNeeds[i], double(value) * 100.0);
    }
}

bool citizenPortrait(const Model& model, const Byte* citizen, float side)
{
    const auto icon = managedSprite(model.host, read<const void*>(model.game, citizenTexture(model, citizen)));
    ImGui::PushID(citizen);
    const bool open = icon.image ? ImGui::ImageButton("##citizen", icon.image, {side, side}, icon.min, icon.max)
                                 : ImGui::Button("•", {side, side});
    review::nameItem("Inspect citizen");
    if (live_ui::beginItemTooltip()) {
        citizenTooltip(model, citizen);
        ImGui::EndTooltip();
    }
    if (open && model.canAct()) model.openObject(citizen, 2);
    ImGui::PopID();
    return open;
}

void citizenGrid(const Model& model, const Byte* const* citizens, std::size_t count, int maxColumns = 20)
{
    if (!count) return;
    const float side = ImGui::GetTextLineHeight() * .94f;
    constexpr float spacing = 1.f;
    const int columns = std::clamp(static_cast<int>((ImGui::GetContentRegionAvail().x + spacing) /
                                                   (side + spacing)), 1, maxColumns);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0, 0, 0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2{spacing, spacing});
    ImGuiListClipper clipper;
    clipper.Begin((static_cast<int>(count) + columns - 1) / columns, side + spacing);
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            for (int i = row * columns; i < static_cast<int>(count) && i < (row + 1) * columns; ++i) {
                if (i % columns) ImGui::SameLine();
                const auto* citizen = citizens[i];
                if (!citizen || !model.host->readablePtr(citizen, 0x74c)) {
                    ImGui::Dummy({side, side});
                    continue;
                }
                citizenPortrait(model, citizen, side);
            }
        }
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

void citizenList(const Model& model, const char* title, Span<const Byte*> citizens, std::size_t begin, std::size_t end)
{
    if (begin >= end || end > citizens.count) return;
    ImGui::PushID(title);
    ImGui::TextUnformatted(title);
    citizenGrid(model, citizens.first + begin, end - begin);
    ImGui::PopID();
}

void residentPortraits(const Model& model, const std::vector<const Byte*>& people, int capacity)
{
    auto* storage = ImGui::GetStateStorage();
    const auto key = ImGui::GetID("Individual people");
    bool expanded = storage->GetBool(key);
    const float side = ImGui::GetTextLineHeight() * .94f;
    ImGui::BeginGroup();
    const auto toggle = managedSprite(model.host, read<const void*>(model.game, expanded ? 0xb508 : 0xb500));
    const char* label = expanded ? "Group people" : "Show each person";
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{1, 1});
    const bool clicked = toggle.image ? ImGui::ImageButton("##portrait scale", toggle.image, {side * .66f, side * .66f},
                                                          toggle.min, toggle.max)
                                      : ImGui::SmallButton(expanded ? "−" : "+");
    ImGui::PopStyleVar();
    review::nameItem(label);
    live_ui::itemTooltip("%s", label);
    if (clicked) {
        expanded = !expanded;
        storage->SetBool(key, expanded);
    }
    ImGui::TextDisabled("%s", expanded ? "1 = 1" : "1 = 5");
    ImGui::EndGroup();
    if (expanded ? people.empty() : people.empty() && capacity <= 0) return;
    ImGui::SameLine(0, 6.f);
    ImGui::BeginGroup();
    if (expanded) {
        citizenGrid(model, people.data(), people.size());
    } else {
        struct Portrait { const Byte* citizen; std::size_t texture; };
        std::vector<Portrait> portraits;
        portraits.reserve(people.size());
        for (const auto* citizen : people) portraits.push_back({citizen, citizenTexture(model, citizen)});
        std::stable_sort(portraits.begin(), portraits.end(), [](const Portrait& a, const Portrait& b) {
            return a.texture < b.texture;
        });
        constexpr std::size_t peoplePerIcon = 5;
        const auto slots = std::max(people.size(), static_cast<std::size_t>(std::max(capacity, 0)));
        const auto icons = (slots + peoplePerIcon - 1) / peoplePerIcon;
        const auto columns = static_cast<std::size_t>(std::max(1.f, (ImGui::GetContentRegionAvail().x + 1.f) / (side + 1.f)));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{});
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2{1, 1});
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>((icons + columns - 1) / columns), side + 1.f);
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                for (auto index = static_cast<std::size_t>(row) * columns;
                     index < icons && index < static_cast<std::size_t>(row + 1) * columns; ++index) {
                    if (index % columns) ImGui::SameLine();
                    const auto first = index * peoplePerIcon;
                    const auto represented = first < portraits.size() ? std::min(portraits.size() - first, peoplePerIcon) : 0;
                    const auto icon = managedSprite(model.host, read<const void*>(model.game,
                                                    represented ? portraits[first].texture : 0xb610));
                    if (!represented) {
                        if (icon.image) ImGui::ImageWithBg(icon.image, {side, side}, icon.min, icon.max, {}, {1, 1, 1, .3f});
                        else ImGui::Dummy({side, side});
                        if (icon.image) live_ui::itemTooltip("%zu vacant places", std::min(peoplePerIcon, slots - first));
                        continue;
                    }
                    ImGui::PushID(static_cast<int>(index));
                    const bool open = icon.image ? ImGui::ImageButton("##group", icon.image, {side, side}, icon.min, icon.max)
                                                 : ImGui::Button("•", {side, side});
                    review::nameItem("Inspect resident group");
                    if (live_ui::beginItemTooltip()) {
                        for (std::size_t i = 0; i < represented; ++i) {
                            const auto& portrait = portraits[first + i];
                            const auto image = managedSprite(model.host, read<const void*>(model.game, portrait.texture));
                            if (image.image) {
                                ImGui::Image(image.image, {side, side}, image.min, image.max);
                                ImGui::SameLine(0, 4.f);
                            }
                            const auto name = citizenName(model, portrait.citizen);
                            ImGui::TextUnformatted(name.empty() ? "Citizen" : name.c_str());
                        }
                        ImGui::EndTooltip();
                    }
                    if (open) ImGui::OpenPopup("Group residents");
                    if (ImGui::BeginPopup("Group residents")) {
                        for (std::size_t i = 0; i < represented; ++i) {
                            if (i) ImGui::SameLine(0, 3.f);
                            if (citizenPortrait(model, portraits[first + i].citizen, side)) ImGui::CloseCurrentPopup();
                        }
                        ImGui::EndPopup();
                    }
                    ImGui::PopID();
                }
            }
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
    }
    ImGui::EndGroup();
}

void residentSummary(const Model& model, const std::vector<const Byte*>& people, int category, bool dormitory)
{
    if (people.empty()) return;
    struct Mean {
        double sum = 0;
        int samples = 0;
        void add(float value, float maximum) {
            if (std::isfinite(value) && value >= 0.f && value <= maximum) {
                sum += value;
                ++samples;
            }
        }
        double value() const { return sum / samples; }
    };
    std::array<Mean, std::size(citizenNeeds)> needs{};
    Mean age, lifespan, crime;
    int education[3]{}, electronics[3]{}, cars = 0;
    const bool showCrime = read<int>(model.game, 0x608) != 0;
    constexpr Byte lifespanSignature[]{0xf3, 0x0f, 0x10, 0x05, 0xc0, 0xc4, 0x0e, 0x00};
    using Lifespan = float (*)(const void*, const void*);
    const auto estimate = bytesAt(model.host, 0x865af0, lifespanSignature)
        ? reinterpret_cast<Lifespan>(model.host->exeBase + 0x865af0) : nullptr;
    const int difficulty = read<int>(model.game, 0x5f0);
    const float lifespanFactor = difficulty == 1 ? .5f : difficulty == 2 ? .75f : 1.f;
    for (const auto* citizen : people) {
        for (std::size_t i = 0; i < needs.size(); ++i)
            needs[i].add(read<float>(citizen, 0xd8 + i * sizeof(float)), 1.2f);
        if (showCrime) crime.add(read<float>(citizen, 0x10c), 1.2f);
        if (category != 1) {
            const auto years = read<float>(citizen, 0xd4);
            age.add(years, 150.f);
            auto limit = read<float>(citizen, 0x18);
            if (limit <= 0.f && estimate) {
                limit = estimate(model.game, citizen) * lifespanFactor;
                if (limit <= years) limit = years + 5.f;
            }
            if (limit > 0.f) lifespan.add(limit, 200.f);
        }
        const auto level = read<float>(citizen, 0xa8);
        ++education[level >= 2.f ? 2 : level >= 1.f ? 1 : 0];
        const auto devices = read<float>(citizen, 0xfc);
        for (int i = 0; i < 3; ++i) if (devices >= static_cast<float>(i + 1)) ++electronics[i];
        if (read<const void*>(citizen, 0x688)) ++cars;
    }

    const float size = ImGui::GetTextLineHeight();
    constexpr float needTextScale = .83f;
    const float needSize = std::floor(size * 1.65f);
    const float needFont = ImGui::GetStyle().FontSizeBase * needTextScale;
    const float needWidth = std::max(needSize, ImGui::CalcTextSize("120%").x * needTextScale);
    const float needGap = size * .32f;
    // UVs around the visible artwork in each stock needs texture.
    constexpr ImVec4 needCrop[]{
        {.10f, .10f, .90f, .90f}, {.07f, .16f, .91f, .83f}, {.09f, .09f, .90f, .91f},
        {.02f, .02f, .98f, .94f}, {.03f, 0.f, .97f, .98f}, {.07f, .05f, .93f, .96f},
        {.02f, .19f, .98f, .87f}, {.15f, .02f, .84f, .97f}, {.03f, .05f, .96f, .94f},
        {1.f/128, 10.f/128, 1.f, 121.f/128},
    };
    const auto drawStat = [&](std::size_t texture, const char* label, const char* value, const ImVec4* crop) {
        const auto icon = managedSprite(model.host, read<const void*>(model.game, texture));
        ImGui::BeginGroup();
        if (crop && icon.image) {
            const float start = ImGui::GetCursorPosX();
            const float artWidth = crop->z - crop->x, artHeight = crop->w - crop->y;
            const float scale = needSize / std::max(artWidth, artHeight);
            const ImVec2 artSize{artWidth * scale, artHeight * scale};
            const auto pos = ImGui::GetCursorScreenPos();
            ImGui::Dummy({needWidth, needSize});
            drawTextureRegion(icon, {pos.x + (needWidth - artSize.x) * .5f, pos.y + (needSize - artSize.y) * .5f},
                              artSize, {crop->x, crop->y}, {crop->z, crop->w});
            ImGui::PushFont(nullptr, needFont);
            const float inset = std::max(0.f, (needWidth - ImGui::CalcTextSize(value).x) * .5f);
            ImGui::SetCursorPosX(start + inset);
            ImGui::TextUnformatted(value);
            ImGui::PopFont();
        } else {
            if (icon.image) {
                ImGui::Image(icon.image, {size, size}, icon.min, icon.max);
                ImGui::SameLine(0, 3.f);
            } else {
                ImGui::TextUnformatted(label);
            }
            ImGui::TextUnformatted(value);
        }
        ImGui::EndGroup();
        if (crop) review::nameHoverRegion(label);
        live_ui::itemTooltip("%s", label);
    };
    ImGui::Spacing();
    const auto statCount = needs.size() + static_cast<std::size_t>(showCrime);
    const auto columns = std::clamp(static_cast<std::size_t>(std::max(1.f, (ImGui::GetContentRegionAvail().x + needGap) /
                                                                      (needWidth + needGap))), std::size_t{1}, statCount);
    for (std::size_t i = 0; i < statCount; ++i) {
        if (i % columns) ImGui::SameLine(0, needGap);
        char value[16] = "??";
        const bool crimeStat = i == needs.size();
        const auto& mean = crimeStat ? crime : needs[i];
        if (mean.samples && (i != 3 || loyaltyVisible(model)))
            std::snprintf(value, sizeof value, "%.0f%%", mean.value() * 100);
        drawStat(crimeStat ? 0xb300 : 0xb298 + i * sizeof(void*), crimeStat ? "Criminality" : citizenNeeds[i], value, &needCrop[i]);
    }

    if (category == 1 && !dormitory) return;
    const auto counts = [&](const char* title, std::size_t first, const char* const* names, const int* values, int count) {
        ImGui::TextUnformatted(title);
        for (int i = 0; i < count; ++i) {
            ImGui::SameLine(0, 7.f);
            char value[16];
            std::snprintf(value, sizeof value, "%d", values[i]);
            drawStat(first + i * sizeof(void*), names[i], value, nullptr);
        }
    };
    const auto statistics = [&] {
        const auto quality = read<float>(model.object, 0xeb4);
        if (std::isfinite(quality) && quality >= 0.f && quality <= 1.f)
            ImGui::Text("Quality of flats  %.0f%%", double(quality) * 100);
        if (age.samples) ImGui::Text("Average age  %.2f", age.value());
        if (lifespan.samples) ImGui::Text("Average lifespan  %.2f", lifespan.value());
    };
    const bool sideBySide = ImGui::GetContentRegionAvail().x >= ImGui::CalcTextSize("University education  999   Average lifespan  999.99").x;
    ImGui::BeginGroup();
    if (!dormitory) {
        constexpr const char* labels[]{"No education", "Basic education", "University education"};
        counts("Education", 0xb260, labels, education, 3);
    }
    if (category == 0 || category == 4) {
        constexpr const char* labels[]{"Radio", "Television", "Computer"};
        counts("Electronics", 0xb278, labels, electronics, 3);
    }
    if (category == 0) {
        constexpr const char* labels[]{"Car owners"};
        counts("Car owners", 0xb290, labels, &cars, 1);
    }
    ImGui::EndGroup();
    if (sideBySide) ImGui::SameLine(0, 16.f);
    ImGui::BeginGroup();
    statistics();
    ImGui::EndGroup();
}

void residents(const Model& model, const native::BuildingInfo& building, Span<const Byte*> people)
{
    struct Group { std::size_t texture; int locale; const char* fallback; };
    constexpr Group groups[]{
        {0xb708, 0x8fd, "Productive age workers"},
        {0xb710, 0x92b, "Young children"},
        {0xb718, 0x92c, "School-age children"},
        {0xb720, 0x92d, "Adults living with parents"},
        {0xb7d0, 0x95d, "Car owners"},
    };
    constexpr Group hostel[]{
        {0xb728, 0xb94, "Students"}, {0xb730, 0xb92, "Graduated students"},
    };
    const bool dormitory = model.subtype == 1;
    const auto* tabs = dormitory ? hostel : groups;
    const int count = dormitory ? int(std::size(hostel)) : int(std::size(groups));
    auto* storage = ImGui::GetStateStorage();
    const auto groupKey = ImGui::GetID("Person category");
    int category = std::clamp(storage->GetInt(groupKey), 0, count - 1);
    const float buttonSide = std::floor(ImGui::GetTextLineHeight() * 1.55f);
    for (int i = 0; i < count; ++i) {
        if (i) ImGui::SameLine(0, 4.f);
        const auto label = model.label(tabs[i].locale, tabs[i].fallback);
        const auto icon = framedButtonFace(gameSprite(model.host, model.game, tabs[i].texture));
        ImGui::PushID(i);
        const bool clicked = framedIconButton(label.c_str(), icon, buttonSide, category == i);
        ImGui::PopID();
        if (clicked) {
            category = i;
            storage->SetInt(groupKey, i);
        }
    }

    std::vector<const Byte*> matches;
    matches.reserve(people.count);
    for (std::size_t i = 0; i < people.count; ++i) {
        const auto* citizen = people.first[i];
        if (!citizen || !model.host->readablePtr(citizen, 0x74c)) continue;
        if (dormitory) {
            const auto education = read<float>(citizen, 0xa8);
            if (category == 0 || (education >= 2.0f && education < 3.0f)) matches.push_back(citizen);
            continue;
        }
        const auto parent = read<const void*>(citizen, 0xc8);
        const auto age = read<float>(citizen, 0xd4);
        const bool inGroup = category == 0 ? !parent
            : category == 1 ? parent && age <= 6.f
            : category == 2 ? parent && age > 6.f && age < 21.f
            : category == 3 ? parent && age >= 21.f
                            : read<const void*>(citizen, 0x688) != nullptr;
        if (inGroup) matches.push_back(citizen);
    }

    const auto heading = model.label(tabs[category].locale, tabs[category].fallback);
    const int capacity = category == 0 ? building.flatCapacity : 0;
    if (capacity > 0) ImGui::Text("%s  %zu / %d", heading.c_str(), matches.size(), capacity);
    else ImGui::Text("%s  %zu", heading.c_str(), matches.size());
    if (!matches.empty() || capacity > 0) residentPortraits(model, matches, capacity);
    residentSummary(model, matches, category, dormitory);
}

void activateObjectTool(const Model& model, const char* key, bool reset = false, int sourceSlot = -1)
{
    constexpr Byte lookup[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10};
    constexpr Byte resetTool[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9};
    if (!model.canAct() || !bytesAt(model.host, 0x03d8d0, lookup) ||
        (reset && !bytesAt(model.host, 0x2cdbe0, resetTool)) ||
        (sourceSlot >= 0 && !writable(model.window + 0x278, sizeof sourceSlot))) return;
    const auto* tool = reinterpret_cast<const void* (*)(void*, const char*)>(model.host->exeBase + 0x03d8d0)(model.game, key);
    if (!tool) return;
    write(model.game, 0xd338, model.object);
    write(model.game, 0xd340, model.window);
    write(model.game, activeToolOffset, tool);
    if (sourceSlot >= 0) write<int>(const_cast<Byte*>(model.window), 0x278, sourceSlot);
    if (reset) reinterpret_cast<void (*)(void*)>(model.host->exeBase + 0x2cdbe0)(model.game);
}

std::pair<bool, bool> relocations(const Model& model)
{
    const auto residents = span(model.host, model.object, 0xbc0, 10000);
    bool any = false;
    for (std::size_t i = 0; i < residents.count; ++i) {
        const auto* citizen = residents.first[i];
        if (!citizen || !model.host->readablePtr(citizen, 0xd0) || read<const Byte*>(citizen, 0xc8)) continue;
        if (read<float>(citizen, 0xa8) >= 2.0f) return {true, true};
        any = true;
    }
    return {any, false};
}

constexpr struct {
    const char* shortName;
    const char* heading;
    int title;
    int admission;
    std::size_t destinations;
    std::size_t icon;
} citizenTrips[]{
    {"Workers", "Number of workers waiting", 0x942, 1, 0xf18, 0xb6b0},
    {"Passengers", "Number of passengers waiting", 0x943, 3, 0xf48, 0xb6c0},
    {"Students", "Number of students waiting", 0x944, 2, 0xf30, 0xb6b8},
    {"Tourists", "Tourists", 0x945, 4, 0xf60, 0xb6c8},
};

using CitizenDestination = std::array<Byte, 0x10>;

int destinationGroup(const Model& model)
{
    const int selected = model.host->readablePtr(model.window, 0x264) ? read<int>(model.window, 0x260) : 0;
    return model.type == 2 ? (selected > 0 ? 2 : 0) : std::clamp(selected, 0, 3);
}

void destinationGroups(const Model& model)
{
    for (int i = 0; i < int(std::size(citizenTrips)); ++i) {
        if (model.type == 2 && i != 0 && i != 2) continue;
        if (i) ImGui::SameLine();
        const auto& trip = citizenTrips[i];
        const bool active = destinationGroup(model) == i;
        const bool pressed = framedIconButton(trip.shortName, gameSprite(model.host, model.game, trip.icon),
                                              ImGui::GetFrameHeight(), active);
        itemTooltip("%s", trip.shortName);
        auto* selection = const_cast<Byte*>(model.window) + 0x260;
        if (pressed && !active && model.canAct() && writable(selection, sizeof(int) * 2)) {
            write(selection, 0, i);
            write(selection, sizeof(int), -1);
        }
    }
}

void editDestinationWeights(const Model& model, Span<CitizenDestination> rows)
{
    auto* state = ImGui::GetStateStorage();
    const auto listID = ImGui::GetID("Destination draft list");
    const auto countID = ImGui::GetID("Destination draft count");
    const auto draftID = ImGui::GetID("Destination draft values");
    const auto targetID = [draftID](std::size_t row) { return draftID ^ ImGuiID(2 * row); };
    const auto weightID = [targetID](std::size_t row) { return targetID(row) ^ 1u; };
    const auto readableWeight = [](const auto& entry) {
        const auto fraction = read<float>(entry.data(), 0);
        return std::isfinite(fraction) ? std::clamp(fraction * 100.f, 0.f, 100.f) : 0.f;
    };
    ImGui::BeginDisabled(!rows.count);
    const auto label = model.label(0x88bc, "Percent");
    const bool edit = ImGui::SmallButton(label.c_str());
    review::nameItem("Edit destination percentages");
    if (edit) {
        state->SetVoidPtr(listID, rows.first);
        state->SetInt(countID, static_cast<int>(rows.count));
        for (std::size_t i = 0; i < rows.count; ++i) {
            state->SetVoidPtr(targetID(i), const_cast<Byte*>(read<const Byte*>(rows.first[i].data(), 8)));
            state->SetFloat(weightID(i), ImGui::GetIO().KeyCtrl ? 0.f : readableWeight(rows.first[i]));
        }
        ImGui::OpenPopup("##destination percentages");
    }
    ImGui::EndDisabled();
    if (!ImGui::BeginPopup("##destination percentages")) return;
    bool valid = rows.count && state->GetVoidPtr(listID) == rows.first && state->GetInt(countID) == static_cast<int>(rows.count);
    std::vector<float> draft;
    float total = 0;
    const auto clear = model.label(0x88bf, "Clear all percent");
    const bool clearDraft = ImGui::SmallButton(clear.c_str());
    ImGui::BeginChild("##percentage fields", {ImGui::GetFontSize() * 22,
        ImGui::GetFrameHeightWithSpacing() * float(std::clamp<std::size_t>(rows.count, 1, 7))});
    for (std::size_t i = 0; valid && i < rows.count; ++i) {
        const auto* target = read<const Byte*>(rows.first[i].data(), 8);
        ImGui::PushID(static_cast<int>(i));
        valid = target == state->GetVoidPtr(targetID(i));
        const auto key = weightID(i);
        float weight = clearDraft ? 0.f : state->GetFloat(key);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.2f);
        ImGui::InputFloat("##percent", &weight, 0.f, 0.f, "%.2f");
        const auto name = target ? model.buildingName(target) : model.label(0x949, "Other buildings");
        review::nameItem(name.c_str());
        ImGui::SameLine();
        ImGui::TextUnformatted(name.c_str());
        weight = std::isfinite(weight) ? std::clamp(weight, 0.f, 100.f) : 0.f;
        state->SetFloat(key, weight);
        draft.push_back(weight);
        total += weight;
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::Text("%.2f%% (remaining %+.2f%%)", double(total), double(100.f - total));
    ImGui::BeginDisabled(!valid);
    if (ImGui::Button("Confirm") && valid && model.canAct() && writable(rows.first, rows.count * sizeof(CitizenDestination))) {
        for (std::size_t i = 0; i < rows.count; ++i) {
            const float fraction = total > .001f ? draft[i] / total : total == 0.f ? 1.f / float(rows.count) : 0.f;
            write(rows.first[i].data(), 0, fraction);
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void citizenDestinations(const Model& model, int group)
{
    constexpr Byte appendCode[]{0x48, 0x89, 0x4c, 0x24, 0x08, 0x53, 0x48, 0x83, 0xec, 0x40};
    constexpr Byte removeCode[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x49, 0x8b, 0x00};
    constexpr Byte adjustCode[]{0x48, 0x83, 0xec, 0x38, 0x49, 0x8b, 0x09, 0x4d, 0x8b, 0xd9};
    const auto& trip = citizenTrips[group];
    auto* vector = model.object + trip.destinations;
    const auto rows = span<CitizenDestination>(model.host, model.object, trip.destinations, 4096);
    if (!rows.valid) return;
    const auto title = model.label(trip.title, "Destinations");
    ImGui::PushID(group);
    ImGui::SeparatorText(title.c_str());
    constexpr char distributionTool[] = "building_distribution";
    const auto* active = read<const char*>(model.game, activeToolOffset);
    const bool picking = active && model.host->readablePtr(active, sizeof(distributionTool)) &&
                         !std::memcmp(active, distributionTool, sizeof(distributionTool)) &&
                         read<const void*>(model.game, 0xd340) == model.window;
    if (picking) {
        ImGui::TextDisabled("Select a destination on the map");
        review::nameHoverRegion("Select a destination on the map");
    }
    if (ImGui::SmallButton("Add destination on map") && model.canAct()) {
        activateObjectTool(model, distributionTool);
        if (read<const void*>(model.game, activeToolOffset) && read<const void*>(model.game, 0xd340) == model.window)
            write(model.game, 0xd348, group);
    }
    ImGui::SameLine();
    const auto canEdit = [&] {
        return model.canAct() && writable(vector, 0x18) &&
               (!rows.count || writable(rows.first, rows.count * sizeof(CitizenDestination)));
    };
    const bool other = rows.count && !read<const Byte*>(rows.first[rows.count - 1].data(), 8);
    ImGui::BeginDisabled(other);
    const bool addOther = framedIconButton("Add other buildings", gameSprite(model.host, model.game, 0xb478),
                                           ImGui::GetTextLineHeight());
    itemTooltip("%s", "Add other buildings");
    ImGui::EndDisabled();
    if (addOther && !other && canEdit() && bytesAt(model.host, 0x1eec60, appendCode)) {
        reinterpret_cast<void (*)(void*, const void*, void*)>(model.host->exeBase + 0x1eec60)(model.game, nullptr, vector);
        ImGui::PopID();
        return;
    }
    ImGui::SameLine();
    editDestinationWeights(model, rows);
    ImGui::SameLine();
    ImGui::BeginDisabled(!rows.count);
    if (framedIconButton("Remove all", gameSprite(model.host, model.game, 0xb370), ImGui::GetTextLineHeight()))
        ImGui::OpenPopup("Remove all connections");
    itemTooltip("%s", "Remove all connections");
    ImGui::EndDisabled();
    if (ImGui::BeginPopup("Remove all connections")) {
        const auto confirm = model.label(0x809, "Remove all connections");
        ImGui::TextUnformatted(confirm.c_str());
        if (ImGui::Button("Confirm remove all") && canEdit()) {
            write(vector, sizeof(void*), rows.first);
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            ImGui::PopID();
            return;
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (!rows.count) {
        const auto unspecified = model.label(0x952, "Unspecified - citizens deciding where they think is best");
        ImGui::TextDisabled("%s", unspecified.c_str());
        review::nameHoverRegion(unspecified.c_str());
    }
    int removed = -1;
    if (rows.count && ImGui::BeginTable("Destinations", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn("Destination", ImGuiTableColumnFlags_WidthStretch);
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        const float stepWidth = ImGui::GetTextLineHeight() + 2 * ImGui::GetStyle().FramePadding.x;
        ImGui::TableSetupColumn("Percent", ImGuiTableColumnFlags_WidthFixed,
                                ImGui::CalcTextSize("100%").x + 2 * (stepWidth + gap));
        ImGui::TableSetupColumn("Remove", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i < rows.count; ++i) {
            const auto* target = read<const Byte*>(rows.first[i].data(), 8);
            const auto name = target ? model.buildingName(target) : model.label(0x949, "Other buildings");
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextColumn();
            if (ImGui::Selectable(name.c_str()) && model.canAct() && model.liveBuilding(target)) model.openObject(target, 0);
            previewHoveredBuilding(model, target);
            ImGui::TableNextColumn();
            float delta = 0.f;
            if (ImGui::SmallButton("−")) delta = -.03f;
            review::nameItem(("Decrease " + name).c_str());
            ImGui::SameLine();
            auto fraction = read<float>(rows.first[i].data(), 0);
            if (!std::isfinite(fraction)) fraction = 0.f;
            ImGui::Text("%d%%", static_cast<int>(std::clamp(fraction, 0.f, 1.f) * 100.f));
            review::nameHoverRegion((name + " " + std::to_string(static_cast<int>(std::clamp(fraction, 0.f, 1.f) * 100.f)) + "%").c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton("+")) delta = .03f;
            review::nameItem(("Increase " + name).c_str());
            if (delta && canEdit() && bytesAt(model.host, 0x1eee80, adjustCode))
                reinterpret_cast<void (*)(void*, int, float, void*)>(model.host->exeBase + 0x1eee80)
                    (model.game, static_cast<int>(i), delta, vector);
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("Remove")) removed = static_cast<int>(i);
            review::nameItem(("Remove " + name).c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (removed >= 0 && canEdit() && bytesAt(model.host, 0x1eed70, removeCode))
        reinterpret_cast<void (*)(void*, int, void*)>(model.host->exeBase + 0x1eed70)(model.game, removed, vector);
    ImGui::PopID();
}

float passengerStationCapacity(const Model& model)
{
    const auto* space = read<const Byte*>(model.definition, 0x3a8);
    if (!space || space == read<const Byte*>(model.definition, 0x3b0) || !model.host->readablePtr(space, 0x90)) return 0.f;
    const float capacity = read<float>(space, 0x8c);
    return std::isfinite(capacity) && capacity > 0.f && capacity <= 100000.f ? capacity : 0.f;
}

bool isCablewayStation(const Model& model)
{
    return model.type >= 0 && model.type <= passengerStationType && model.subtype == cablewaySubtype;
}

bool isCablewayPole(const Model& model)
{
    return model.type == 0xb && model.subtype == cablewaySubtype;
}

bool cablewayPoleDisconnected(const Model& model)
{
    using Connection = std::array<Byte, 0x60>;
    const auto connections = span<Connection>(model.host, model.object, 0xa10, 128);
    return connections.valid && (connections.count < 2 ||
        std::count_if(connections.first, connections.first + connections.count, [](const auto& connection) {
            return read<int>(connection.data(), 0) == 9 && read<const void*>(connection.data(), 0x30);
        }) < 2);
}

const Byte* cablewayPeer(const Model& model)
{
    const auto* peer = read<const Byte*>(model.object, 0xd08);
    if (!peer || peer == model.object || !model.host->readablePtr(peer, 0xd30) || read<const Byte*>(peer, 0xd08) != model.object) return nullptr;
    return peer;
}

bool reachablePassengerStation(const Model& model)
{
    using Connection = std::array<Byte, 0xf0>;
    const auto connections = span<Connection>(model.host, model.object, 0xca8, 65536);
    for (std::size_t i = 0; i < connections.count; ++i) {
        const auto* building = read<const Byte*>(connections.first[i].data(), 8);
        if (!building || !model.host->readablePtr(building, 0x320)) continue;
        const auto* definition = read<const Byte*>(building, 0x318);
        if (!definition || !model.host->readablePtr(definition, 0xa20)) continue;
        const int type = read<int>(definition, 0x368);
        if (type == 1 || type == 2 || read<int>(definition, 0xa1c) > 0) return true;
    }
    return false;
}

bool hasAirplaneParking(const Model& model, const Byte* building)
{
    using VehicleSlot = std::array<Byte, 0x20>;
    const auto slots = span<VehicleSlot>(model.host, building, 0xa40, 4096);
    return slots.count && std::any_of(slots.first, slots.first + slots.count, [](const auto& slot) {
        return read<unsigned>(slot.data(), 0x1c) - 0x1fu < 5;
    });
}

bool passengerStationAirplaneParking(const Model& model)
{
    if (hasAirplaneParking(model, model.object)) return true;
    const auto attachments = span(model.host, model.object, 0x5b8, 4096);
    return attachments.count && std::any_of(attachments.first, attachments.first + attachments.count,
        [&model](const Byte* building) {
            return building && model.host->readablePtr(building, 0xa50) && hasAirplaneParking(model, building);
        });
}

bool stationNeedsFuel(const Model& model)
{
    const int slot = read<int>(model.definition, 0x3c0);
    const auto stores = span<StorageEntry>(model.host, model.object, 0x970, 128);
    if (slot < 0 || static_cast<std::size_t>(slot) >= stores.count) return false;
    const auto* fuel = read<const void*>(model.game, 0xc380);
    const auto amounts = span<StorageAmount>(model.host, stores.first[slot].data(), 0, 256);
    for (std::size_t i = 0; i < amounts.count; ++i) {
        const auto* row = amounts.first[i].data();
        if (read<const void*>(row, 0) == fuel && read<float>(row, 8) > .2f) return false;
    }
    return true;
}

bool stationConnectedFuel(const Model& model)
{
    constexpr Byte querySignature[]{0x48, 0x8b, 0xc4, 0x4c, 0x89, 0x40, 0x18, 0x48, 0x89, 0x50, 0x10};
    if (!bytesAt(model.host, 0x4485f0, querySignature)) return false;
    ImGui::PushID(model.object);
    const auto refresh = ImGui::GetID("Connected station fuel refresh");
    const auto cached = ImGui::GetID("Connected station fuel");
    ImGui::PopID();
    auto* state = ImGui::GetStateStorage();
    const auto time = static_cast<float>(ImGui::GetTime());
    if (state->GetFloat(refresh) > time) return state->GetBool(cached);

    using Query = void (*)(void*, const void*, const void*, float, bool, bool, bool);
    reinterpret_cast<Query>(model.host->exeBase + 0x4485f0)(model.game, model.object, nullptr, 0.f, false, false, false);
    using ConnectedStorage = std::array<Byte, 0x68>;
    const auto connections = span<ConnectedStorage>(model.host, model.game, 0x14560, 65536);
    const auto* fuel = read<const void*>(model.game, 0xc380);
    bool available = false;
    for (std::size_t i = 0; i < connections.count && !available; ++i) {
        const auto* connection = connections.first[i].data();
        const auto* building = read<const Byte*>(connection, 0x30);
        if (!building || building == model.object || !model.host->readablePtr(building, 0x320)) continue;
        const auto* definition = read<const Byte*>(building, 0x318);
        if (definition && model.host->readablePtr(definition, 0x36c)) {
            const int type = read<int>(definition, 0x368);
            if (type == 0 || type == 0xb) continue;
        }
        const auto amounts = span(model.host, connection, 0, 256);
        for (std::size_t j = 0; j < amounts.count; ++j) {
            const auto* row = amounts.first[j];
            if (row && model.host->readablePtr(row, sizeof(StorageAmount)) &&
                read<const void*>(row, 0) == fuel && read<float>(row, 8) > 2.f) {
                available = true;
                break;
            }
        }
    }
    state->SetFloat(refresh, time + 1.f);
    state->SetBool(cached, available);
    return available;
}

void appendWarning(std::string& warnings, const std::string& message)
{
    if (message.empty()) return;
    if (!warnings.empty()) warnings += '\n';
    warnings += message;
}

void stationFuelWarnings(const Model& model, std::string& warnings)
{
    if (!stationNeedsFuel(model)) return;
    appendWarning(warnings, model.label(0x719, "Not enough fuel for refueling"));
    if (stationConnectedFuel(model))
        appendWarning(warnings, model.label(0x71a, "Use pipe pumping station to get fuel into building!"));
}

std::string cargoStationConnectionWarning(const Model& model)
{
    constexpr Byte signature[]{0x44, 0x88, 0x4c, 0x24, 0x20, 0x44, 0x89, 0x44, 0x24, 0x18};
    if (!bytesAt(model.host, 0x446df0, signature)) return {};
    ImGui::PushID(model.object);
    const auto refresh = ImGui::GetID("Cargo connections refresh");
    const auto cached = ImGui::GetID("Cargo connection warning");
    ImGui::PopID();
    auto* state = ImGui::GetStateStorage();
    const auto now = static_cast<float>(ImGui::GetTime());
    if (state->GetFloat(refresh) <= now) {
        using Query = void (*)(void*, const void*, int, int, int, int, bool);
        reinterpret_cast<Query>(model.host->exeBase + 0x446df0)(model.game, model.object, -1, 0, 0, 2, false);
        const auto connected = span(model.host, model.game, 0x14530, 65536);
        const auto stores = span<StorageEntry>(model.host, model.object, 0x970, 128);
        const bool pipeline = stores.count && read<unsigned>(stores.first[0].data(), 0x90) - 0xfu < 2;
        state->SetInt(cached, connected.valid && !connected.count ? (pipeline ? 0x71e : 0x712) : 0);
        state->SetFloat(refresh, now + 1.f);
    }
    const int warning = state->GetInt(cached);
    if (warning == 0x71e) return model.label(warning, "This building has no pipeline connections");
    if (warning == 0x712) return model.label(warning, "This building has no connection to warehouses or factories!");
    return {};
}

void unpatrolledCrimeWarning(const Model& model, std::string& warnings)
{
    if (read<int>(model.game, 0x608)) {
        const float carryover = 1.f - std::min(static_cast<float>(read<int>(model.game, 0x5b8)) / 364.f, 1.f);
        const int previous = read<short>(model.object, 0x13fa) + read<short>(model.object, 0x13fe) + read<short>(model.object, 0x1402);
        const int current = read<short>(model.object, 0x13f8) + read<short>(model.object, 0x13fc) + read<short>(model.object, 0x1400);
        const int crime = static_cast<int>(carryover * static_cast<float>(previous) + static_cast<float>(current));
        if (crime > 0) appendWarning(warnings, std::to_string(crime) + " " + model.label(0x70da, "reported crimes that were not patrolled"));
    }
}

void coldBuildingWarning(const Model& model, std::string& warnings)
{
    if (read<int>(model.game, 0x5d8) > 0 && read<int>(model.game, 0x5e8) &&
        read<const void*>(model.object, 0x1060) && read<float>(model.object, 0x1084) < 15.f)
        appendWarning(warnings, model.label(0xe299, "Temperature in building is too low"));
}

void passengerStationWarnings(const Model& model, std::string& warnings)
{
    unpatrolledCrimeWarning(model, warnings);
    if (model.subtype == 0x21) {
        if (!passengerStationAirplaneParking(model))
            appendWarning(warnings, model.label(0xb11, "Building doesn't have any airplane parking"));
    } else if (!reachablePassengerStation(model)) {
        appendWarning(warnings, model.label(0x713, "No residential building or factory can reach this station"));
    }
    coldBuildingWarning(model, warnings);
    stationFuelWarnings(model, warnings);
    const float capacity = passengerStationCapacity(model);
    const auto waiting = span(model.host, model.object, 0xbc0, 100000);
    const auto arriving = span(model.host, model.object, 0xc08, 100000);
    if (capacity > 0 && waiting.count + arriving.count > static_cast<std::size_t>(capacity * .95f))
        appendWarning(warnings, model.label(0x718, "Platform/terminal is full!"));
}

int passengerGroup(const Model& model, const Byte* person)
{
    if (read<int>(person, 0x71c)) return 3;
    if (isCablewayStation(model) && read<int>(person, 0x748)) return 0;
    const float priority = read<float>(person, 0x90);
    const auto* lodging = read<const Byte*>(person, 0x20);
    if (priority < 60.f && lodging && model.host->readablePtr(lodging, 0x320)) {
        const auto* descriptor = read<const Byte*>(lodging, 0x318);
        if (descriptor && model.host->readablePtr(descriptor, 0x370) &&
            (read<int>(descriptor, 0x36c) == 1 || read<int>(descriptor, 0x368) == 0x4a)) return 2;
    }
    if (read<const void*>(person, 0xc8)) return 2;
    if (priority >= 60.f) return 1;
    return read<float>(person, 0xa8) < 1.f ? 2 : 0;
}

void passengerStation(const Model& model)
{
    const auto people = span(model.host, model.object, 0xbc0, 100000);
    if (!people.valid) return;
    if (read<int>(model.definition, 0xa1c) > 0) {
        const auto heading = model.label(0x7d3, "Current number of workers");
        ImGui::SeparatorText(heading.c_str());
        const auto count = std::to_string(people.count) + " / " +
            std::to_string(read<int>(model.definition, 0xa1c)) + " (" + model.label(0x7d4, "max.") +
            ": " + std::to_string(read<int>(model.object, 0xdec)) + ")";
        ImGui::TextUnformatted(count.c_str());
        review::nameHoverRegion(count.c_str());
        citizenGrid(model, people.first, people.count);
        return;
    }
    std::array<std::vector<const Byte*>, std::size(citizenTrips)> groups;
    for (std::size_t i = 0; i < people.count; ++i) {
        const auto* person = people.first[i];
        if (person && model.host->readablePtr(person, isCablewayStation(model) ? 0x74c : 0x720))
            groups[passengerGroup(model, person)].push_back(person);
    }
    const auto arrivals = span(model.host, model.object, 0xc08, 100000);
    const float capacity = passengerStationCapacity(model);
    if (capacity > 0 && !isCablewayStation(model)) {
        const auto occupancy = std::to_string(people.count + arrivals.count) + " / " +
            std::to_string(static_cast<int>(capacity)) + " platform spaces";
        ImGui::TextUnformatted(occupancy.c_str());
        review::nameHoverRegion(occupancy.c_str());
    }
    constexpr std::size_t admitOffset = 0x11bc;
    std::array<Byte, 5> admission = read<std::array<Byte, 5>>(model.object, admitOffset);
    if (!admission[0]) admission.fill(1);
    bool admissionChanged = false;
    for (int i = 0; i < int(std::size(citizenTrips)); ++i) {
        const auto& trip = citizenTrips[i];
        const auto title = model.label(i == 3 ? 0x927c : 0x70f + i, trip.heading);
        const auto label = std::string("Allow ") + trip.shortName;
        const auto count = title + ": " + std::to_string(groups[i].size());
        ImGui::PushID(i);
        bool allowed = admission[trip.admission] != 0;
        if (stockCheckbox(model.host, model.game, count.c_str(), &allowed)) {
            admission[trip.admission] = allowed;
            admissionChanged = true;
        }
        review::nameItem(label.c_str());
        review::nameHoverRegion(count.c_str());
        itemTooltip("%s", label.c_str());
        if (!groups[i].empty())
            citizenGrid(model, groups[i].data(), groups[i].size());
        ImGui::PopID();
    }
    if (admissionChanged && model.canAct() && writable(model.object + admitOffset, admission.size())) {
        if (std::all_of(admission.begin() + 1, admission.end(), [](Byte allowed) { return allowed == 1; })) admission.fill(0);
        write(model.object, admitOffset, admission);
    }
    ImGui::SeparatorText("Destinations");
    destinationGroups(model);
    citizenDestinations(model, destinationGroup(model));
}

void housing(const Model& model)
{
    if (model.subtype == 1) {
        if (researchComplete(model, "party_member_education")) threshold(model, "Student loyalty above", 0x13e0);
    } else {
        constexpr Byte eligibility[]{0x48, 0x8d, 0x86, 0x15, 0x14, 0x00, 0x00, 0x48, 0x89, 0x45, 0x38};
        if (bytesAt(model.host, 0x7a0552, eligibility)) {
            ImGui::TextUnformatted("Who can move in");
            constexpr const char* education[]{"No education", "Basic education", "University education"};
            constexpr const char* loyalty[]{"Below 25%", "25–49%", "50–74%", "75% or higher"};
            for (std::size_t i = 0; i < std::size(education); ++i) switchValue(model, education[i], 0x1415 + i, true);
            ImGui::TextUnformatted("Government loyalty");
            for (std::size_t i = 0; i < std::size(loyalty); ++i) switchValue(model, loyalty[i], 0x1418 + i, true);
        }
    }
    const auto [any, higher] = relocations(model);
    if (any && ImGui::Button("Relocate residents")) activateObjectTool(model, "worker_relocate");
    if (higher) {
        ImGui::SameLine();
        if (ImGui::Button("Relocate graduates")) activateObjectTool(model, "worker_relocate_educated");
    }
    ImGui::SeparatorText("Destinations");
    destinationGroups(model);
    citizenDestinations(model, destinationGroup(model));
}

struct Facility {
    int type;
    const char* current;
    const char* queue;
    const char* vehicles;
};

constexpr Facility facilities[]{
    {0x03, "Current number of shoppers", "Number of shoppers in front of the shop", nullptr},
    {0x04, "Students in classrooms", "Students in schoolyard", nullptr},
    {0x0a, "Children in kindergarten", nullptr, nullptr},
    {0x15, "Worshippers", "Waiting for worship", nullptr},
    {0x16, "Current visitors", "Waiting visitors", nullptr},
    {0x17, "Current guests", "Guests waiting for service", nullptr},
    {0x18, "Current visitors", "Waiting visitors", nullptr},
    {0x19, "Treated patients", "Patients waiting for treatment", "Emergency ambulances"},
    {0x1a, nullptr, nullptr, "Fire trucks"},
    {0x1b, "Students in auditorium", "Students waiting for professors", nullptr},
    {0x32, "Accommodated tourists", "Guests without service", nullptr},
    {0x33, "Current visitors", "Waiting visitors", nullptr},
    {0x4a, "Children in care", "Children without appropriate upbringing", nullptr},
    {0x4d, nullptr, nullptr, "Duty vehicles"},
};

const Facility* serviceByType(int type)
{
    const auto result = std::find_if(std::begin(facilities), std::end(facilities),
                                     [type](const Facility& facility) { return facility.type == type; });
    return result != std::end(facilities) ? result : nullptr;
}

bool isCinemaOrSports(int type) { return type == cinemaType || type == sportsType; }

bool nativeVisitorBody(const Model& model)
{
    constexpr Byte body[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
    return isCinemaOrSports(model.type) && bytesAt(model.host, model.type == cinemaType ? 0x75eed0 : 0x7600f0, body);
}

void wasteStorageWarning(const Model& model, Span<StorageEntry> storages, std::string& warnings)
{
    constexpr Byte wasteCode[]{0x40, 0x53, 0x55, 0x56, 0x48, 0x83, 0xec, 0x30, 0x41, 0x8b, 0xe9};
    if (!storages.valid || read<int>(model.game, 0x5e0) <= 0 || !bytesAt(model.host, 0x44d280, wasteCode)) return;
    for (std::size_t i = 0; i < storages.count; ++i) {
        const auto* entry = storages.first[i].data();
        if (read<int>(entry, 0x90) != 0x11 || read<float>(entry, 0x8c) < .0001f) continue;
        const auto amounts = span<StorageAmount>(model.host, entry, 0, 256);
        if (!amounts.valid) return;
        for (std::size_t j = 0; j < amounts.count; ++j) {
            const auto* resource = read<const void*>(amounts.first[j].data(), 0);
            if (!resource || !model.host->readablePtr(resource, 0x2f0)) return;
        }
    }
    if (reinterpret_cast<bool (*)(void*, const void*, Byte*, int)>(model.host->exeBase + 0x44d280)(
            model.game, model.object, nullptr, 0x11))
        appendWarning(warnings, model.label(0x100f, "Garbage container is overfilled - health risk"));
}

void utilityStorageWarnings(const Model& model, std::string& warnings, bool includeWaste)
{
    const auto storages = span<StorageEntry>(model.host, model.object, 0x970, 256);
    if (!storages.valid) return;
    constexpr Byte fillCode[]{0x8b, 0x82, 0x90, 0x00, 0x00, 0x00, 0x83, 0xe8, 0x0f, 0x83, 0xf8, 0x01};
    constexpr Byte purityCode[]{0x44, 0x8b, 0x8a, 0x90, 0x00, 0x00, 0x00, 0x41, 0x8d, 0x41, 0xf1};
    using StorageLevel = float (*)(void*, const void*);
    if (read<int>(model.game, 0x5dc) > 0 && model.host->readablePtr(model.definition, 0xa50) &&
        bytesAt(model.host, 0x1a7b50, fillCode) && bytesAt(model.host, 0x1a7bb0, purityCode)) {
        const auto level = reinterpret_cast<StorageLevel>(model.host->exeBase + 0x1a7b50);
        const auto purity = reinterpret_cast<StorageLevel>(model.host->exeBase + 0x1a7bb0);
        const auto waterStorage = [&](std::size_t offset) -> const Byte* {
            const auto index = static_cast<unsigned>(read<int>(model.definition, offset));
            if (index >= storages.count) return nullptr;
            const auto* entry = storages.first[index].data();
            return span<StorageAmount>(model.host, entry, 0, 256).valid ? entry : nullptr;
        };
        if (const auto* water = waterStorage(0xa48)) {
            const auto fill = level(model.game, water);
            if (fill < .01f) appendWarning(warnings, model.label(0x9667, "Building is without drinking water"));
            if (fill > .01f && purity(model.game, water) < .97f)
                appendWarning(warnings, model.label(0x9665, "Drinking water is of poor quality"));
        }
        if (const auto* sewage = waterStorage(0xa4c); sewage && level(model.game, sewage) > 1.07f)
            appendWarning(warnings, model.label(0x9666, "Sewage tank is overflowing - health risk"));
    }
    if (includeWaste) wasteStorageWarning(model, storages, warnings);
}

void visitorWarnings(const Model& model, std::string& warnings)
{
    if (read<Byte>(model.object, 0x108c)) {
        appendWarning(warnings, model.label(0xe2a5, "Building closed due to bad weather"));
    } else {
        const auto staff = span(model.host, model.object, 0xbc0, 10000);
        const auto visitors = span(model.host, model.object, 0xbd8, 10000);
        const float capacity = read<float>(model.object, 0xddc);
        if (staff.valid && !staff.count) appendWarning(warnings, model.label(0xa5f, "Missing staff"));
        else if (staff.valid && visitors.valid && std::isfinite(capacity) && capacity >= 0.f && capacity <= 10000.f &&
                 visitors.count > static_cast<std::size_t>(capacity))
            appendWarning(warnings, model.label(0xa3b, "Some guests are without service"));
    }
    utilityStorageWarnings(model, warnings, true);
    coldBuildingWarning(model, warnings);
    unpatrolledCrimeWarning(model, warnings);
}

void visitorAttraction(const Model& model)
{
    constexpr Byte priceBody[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x68, 0x18, 0x48, 0x89, 0x70, 0x20};
    constexpr Byte refresh[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x50, 0x48, 0x8b, 0xd9};
    if (!model.host->readablePtr(model.definition, 0x854) || !(read<float>(model.definition, 0x850) > 0.f) ||
        !bytesAt(model.host, 0x761320, priceBody) || !bytesAt(model.host, 0x450180, refresh)) return;
    const auto rating = read<float>(model.object, 0x1224), price = read<float>(model.object, 0x1218);
    if (!std::isfinite(rating) || !std::isfinite(price)) return;

    ImGui::SeparatorText("Tourism");
    const auto ratingLabel = model.label(0x92d1, "Expected rating");
    char ratingValue[24]{};
    std::snprintf(ratingValue, sizeof ratingValue, "%.1f / 5", double(rating));
    ImGui::TextUnformatted(ratingLabel.c_str());
    ImGui::ProgressBar(std::clamp(rating / 5.f, 0.f, 1.f), {-1.f, 0.f}, ratingValue);
    review::nameHoverRegion((ratingLabel + "  " + ratingValue).c_str());

    const auto priceLabel = model.label(0x92d2, "Price level");
    constexpr float step = .05f;
    constexpr int minPrice = 1, maxPrice = 100, buttonStep = 5;
    const int initial = static_cast<int>(std::lround(std::clamp(price, step, maxPrice * step) / step));
    int ticks = initial;
    float draft = initial * step;
    const bool editable = model.canAct() && writable(model.object + 0x1218, 0x18);
    ImGui::BeginDisabled(!editable);
    if (ImGui::SmallButton("−##visitor price")) ticks -= buttonStep;
    review::nameItem("Decrease price level");
    itemTooltip("Decrease price level");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .56f);
    if (ImGui::SliderFloat("##visitor price level", &draft, step, maxPrice * step, "%.2f", ImGuiSliderFlags_AlwaysClamp))
        ticks = static_cast<int>(std::lround(draft / step));
    review::nameItem(priceLabel.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("+##visitor price")) ticks += buttonStep;
    review::nameItem("Increase price level");
    itemTooltip("Increase price level");
    ImGui::SameLine();
    ImGui::TextUnformatted(priceLabel.c_str());
    ImGui::EndDisabled();
    ticks = std::clamp(ticks, minPrice, maxPrice);
    if (editable && ticks != initial) {
        write(model.object, 0x1218, static_cast<float>(ticks * 5) / 100.f);
        reinterpret_cast<void (*)(void*, void*)>(model.host->exeBase + 0x450180)(model.game, model.object);
    }
}

bool isParkedHere(const Byte* vehicle, const Model& model)
{
    return vehicle && model.host->readablePtr(vehicle, 0x500) &&
        !read<const void*>(vehicle, 0x398) && read<const void*>(vehicle, 0x4f8) == model.object;
}

enum class FleetFilter { All, AssignedHere, LeadVehicles };

bool fleetVehicle(const Model& model, const Byte* vehicle, FleetFilter filter)
{
    if (!vehicle || !model.host->readablePtr(vehicle, 0x1750)) return false;
    if (filter == FleetFilter::AssignedHere) return isParkedHere(vehicle, model);
    if (filter == FleetFilter::LeadVehicles) return !read<const void*>(vehicle, 0x398);
    return true;
}

void fleetRows(const Model& model, Span<const Byte*> vehicles, FleetFilter filter)
{
    if (ImGui::BeginTable("Service fleet", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn("Vehicle", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Movement", ImGuiTableColumnFlags_WidthFixed,
                                2 * ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemInnerSpacing.x);
        for (std::size_t i = 0; i < vehicles.count; ++i) {
            const auto* vehicle = vehicles.first[i];
            if (!fleetVehicle(model, vehicle, filter)) continue;
            const auto* definition = read<const Byte*>(vehicle, 0x1748);
            if (!definition || !model.host->readablePtr(definition, 0x284)) continue;
            const auto title = model.label(read<int>(definition, 0x280), "Vehicle");
            ImGui::PushID(vehicle);
            ImGui::TableNextColumn();
            const bool activated = objectListName(vehicleListIcon(model.host, definition, read<int>(vehicle, 0x1738)), title.c_str());
            review::nameItem(title.c_str());
            if (activated && model.canAct() &&
                span(model.host, model.game, 0x128c8, 1'000'000).contains(vehicle))
                model.openObject(vehicle, 1);
            ImGui::TableNextColumn();
            drawVehicleMovementIndicators(model.host, model.game, vehicle);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

void serviceVehicles(const Model& model, const char* label, std::size_t offset = 0xc70, const char* list = "Fleet",
                     FleetFilter filter = FleetFilter::All)
{
    const auto vehicles = span(model.host, model.object, offset, 4096);
    if (!vehicles.valid) return;
    std::size_t count = vehicles.count;
    if (filter != FleetFilter::All && count)
        count = static_cast<std::size_t>(std::count_if(vehicles.first, vehicles.first + count,
            [&](const Byte* vehicle) { return fleetVehicle(model, vehicle, filter); }));
    ImGui::Text("%s  %zu", label, count);
    if (!count) return;
    ImGui::PushID(list);
    fleetRows(model, vehicles, filter);
    ImGui::PopID();
}

bool nativeRocketTesting(const Model& model)
{
    constexpr Byte body[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55,
                          0x41, 0x56, 0x41, 0x57, 0x48, 0x8d, 0xa8, 0x38, 0xf5, 0xff, 0xff};
    constexpr Byte progress[]{0xf3, 0x0f, 0x10, 0x8e, 0xc0, 0x0f, 0x00, 0x00, 0xf3, 0x41, 0x0f, 0x5e, 0xca};
    return model.type == rocketTestingType && bytesAt(model.host, 0x7776e0, body) &&
           bytesAt(model.host, 0x778a44, progress);
}

int staffEducationRole(const Model& model, const Byte* citizen)
{
    if (!citizen || !model.host->readablePtr(citizen, 0x95)) return -1;
    return read<Byte>(citizen, 0x94) != 0;
}

void rocketTestingStaffWarning(const Model& model, std::string& warnings)
{
    const auto staff = span(model.host, model.object, 0xbc0, 10000);
    if (!staff.valid) return;
    if (!staff.count || read<Byte>(model.game, 0xcc78)) {
        appendWarning(warnings, model.label(0x7e7, "No engineers or workers"));
        return;
    }
    std::array<bool, 2> roles{};
    for (std::size_t i = 0; i < staff.count; ++i) {
        const auto role = staffEducationRole(model, staff.first[i]);
        if (role < 0) return;
        roles[role] = true;
    }
    if (!roles[1] && read<int>(model.definition, 0xa20) > 0)
        appendWarning(warnings, model.label(0x7e8, "No engineers"));
    else if (!roles[0])
        appendWarning(warnings, model.label(0x7d8, "No workers!"));
}

void rocketTestingParts(const Model& model)
{
    const auto parts = span(model.host, model.object, 0xc70, 4096);
    if (!parts.valid) return;
    const auto stored = model.label(0x10a79, "Stored rocket parts");
    const auto headline = stored + "  " + std::to_string(parts.count);
    ImGui::SeparatorText(headline.c_str());
    review::nameHoverRegion(headline.c_str());
    if (!parts.count || !ImGui::BeginTable("Stored parts", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH))
        return;
    ImGui::TableSetupColumn(model.label(0x10a6a, "Rocket part").c_str());
    ImGui::TableSetupColumn(model.label(0x10a75, "Testing status").c_str(), ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn(model.label(0x10a74, "Expected failure").c_str(), ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableHeadersRow();
    constexpr const char* statusNames[]{"Untested", "In progress", "Passed"};
    for (std::size_t i = 0; i < parts.count; ++i) {
        const auto* part = parts.first[i];
        if (!part || !model.host->readablePtr(part, 0x1b94)) continue;
        const auto* definition = read<const Byte*>(part, 0x1748);
        if (!definition || !model.host->readablePtr(definition, 0x2bc)) continue;
        const auto name = model.label(read<int>(definition, 0x280), "Rocket part");
        ImGui::PushID(part);
        ImGui::TableNextColumn();
        const bool open = objectListName(vehicleListIcon(model.host, definition, read<int>(part, 0x1738)), name.c_str());
        review::nameItem(name.c_str());
        if (open && model.canAct() && span(model.host, model.game, 0x128c8, 1'000'000).contains(part))
            model.openObject(part, 1);
        const bool testable = read<int>(definition, 0x2b8) == 9 && read<int>(definition, 0x29c) == 0 &&
            (read<Byte>(definition, 0x296) || read<Byte>(definition, 0x298));
        const auto status = static_cast<unsigned>(read<int>(part, 0x1b90));
        ImGui::TableNextColumn();
        if (testable && status < std::size(statusNames)) {
            const auto text = model.label(0x10a76 + int(status), statusNames[status]);
            ImGui::TextUnformatted(text.c_str());
            review::nameHoverRegion(text.c_str());
        }
        const float risk = read<float>(part, 0x1b88);
        ImGui::TableNextColumn();
        if (testable && std::isfinite(risk) && risk >= 0.f && risk <= 100.f)
            ImGui::Text("%.1f%%", double(risk));
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void rocketTesting(const Model& model)
{
    const auto staff = span(model.host, model.object, 0xbc0, 10000);
    if (staff.valid) {
        std::array<std::vector<const Byte*>, 2> rosters;
        for (std::size_t i = 0; i < staff.count; ++i) {
            const auto role = staffEducationRole(model, staff.first[i]);
            if (role >= 0) rosters[role].push_back(staff.first[i]);
        }
        constexpr int keys[]{0x7d3, 0x7e6};
        constexpr const char* titles[]{"Workers", "University-educated workers"};
        constexpr const char* labels[]{"Workers", "University-educated workers"};
        for (std::size_t role = 0; role < rosters.size(); ++role) {
            const auto capacity = read<int>(model.definition, 0xa1c + role * sizeof(int));
            const auto limit = read<int>(model.object, 0xdec + role * sizeof(int));
            if (capacity < 0 || limit < 0 || (role == 1 && !capacity)) continue;
            auto& citizens = rosters[role];
            const auto label = model.label(keys[role], titles[role]);
            const auto counts = label + "  " + std::to_string(citizens.size()) + " / " + std::to_string(limit);
            ImGui::Text("%s (%s %d)", counts.c_str(), model.label(0x7d4, "max.").c_str(), capacity);
            review::nameHoverRegion(counts.c_str());
            citizenList(model, labels[role], {citizens.data(), citizens.size(), true}, 0, citizens.size());
        }
    }
    const float timer = read<float>(model.object, testingProgressOffset);
    if (std::isfinite(timer)) {
        const auto title = model.label(0x10a72, "Testing progress");
        ImGui::SeparatorText(title.c_str());
        const float progress = std::clamp(timer / 30.f, 0.f, 1.f);
        char percentage[24]{};
        std::snprintf(percentage, sizeof percentage, read<Byte>(model.game, 9) ? "%.2f %%" : "%.0f %%",
                      double(progress * 100.f));
        ImGui::ProgressBar(progress, {-1.f, 0.f}, percentage);
        review::nameHoverRegion((title + "  " + percentage).c_str());
    }
    rocketTestingParts(model);
}

bool nativeMissionControl(const Model& model)
{
    constexpr Byte dispatch[]{0x83, 0xb8, 0x6c, 0x03, 0x00, 0x00, 0x2d, 0x75, 0x0a, 0xe8, 0x39, 0xc9, 0x06, 0x00};
    constexpr Byte body[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55,
                          0x41, 0x56, 0x41, 0x57, 0x48, 0x8d, 0xa8, 0xe8, 0xf0, 0xff, 0xff};
    return model.type == missionControlType && model.subtype == rocketAssemblySubtype &&
           bytesAt(model.host, 0x721229, dispatch) && bytesAt(model.host, 0x78db70, body);
}

bool lowMissionStaff(const Model& model)
{
    return read<float>(model.object, 0x11a8) < read<int>(model.definition, 0xa20) * .5f;
}

void missionControlWarnings(const Model& model, std::string& warnings)
{
    wasteStorageWarning(model, span<StorageEntry>(model.host, model.object, 0x970, 256), warnings);
    coldBuildingWarning(model, warnings);
    unpatrolledCrimeWarning(model, warnings);
    const auto staff = span(model.host, model.object, 0xbc0, 10000);
    if ((staff.valid && !staff.count) || read<Byte>(model.game, 0xcc78))
        appendWarning(warnings, model.label(0x7d8, "No workers!"));
    if (lowMissionStaff(model) || read<Byte>(model.game, 0xcc78))
        appendWarning(warnings, model.label(0xb17, "Not enough workers in control tower"));
}

void missionReadout(const std::string& line)
{
    ImGui::TextWrapped("%s", line.c_str());
    review::nameHoverRegion(line.c_str());
}

void missionMetric(const std::string& label, float value, const char* unit, int decimals = 0)
{
    if (!std::isfinite(value)) return;
    char amount[32]{};
    std::snprintf(amount, sizeof amount, "%.*f%s", decimals, double(value), unit);
    missionReadout(label + "  " + amount);
}

using OrbitRecord = std::array<Byte, 0x60>;

const Byte* rocketDefinition(const Model& model, const Byte* vehicle)
{
    if (!vehicle || !model.host->readablePtr(vehicle, 0x1a70)) return nullptr;
    const auto* definition = read<const Byte*>(vehicle, 0x1748);
    return definition && model.host->readablePtr(definition, 0x2b8) && read<Byte>(definition, 0x294)
        ? definition : nullptr;
}

std::optional<bool> freeMissionOrbit(const Model& model, const Byte* definition)
{
    using AssemblyPart = std::array<Byte, 0x2a8>;
    if (!model.host->readablePtr(definition, 0x9f70)) return std::nullopt;
    const auto parts = span<AssemblyPart>(model.host, definition, 0x9f60, 128);
    if (!parts.valid) return std::nullopt;
    const Byte* firstPayload = nullptr;
    for (std::size_t i = 0; i < parts.count; ++i) {
        const auto* payload = read<const Byte*>(parts.first[i].data(), 0x100);
        if (!payload) continue;
        if (!model.host->readablePtr(payload, 0x2a0)) return std::nullopt;
        if (!read<Byte>(payload, 0x298) && !read<Byte>(payload, 0x299)) continue;
        if (!model.host->readablePtr(payload, 0xa020)) return std::nullopt;
        if (!firstPayload) firstPayload = payload;
        const auto modules = span<std::array<Byte, 12>>(model.host, payload, 0xa010, 4096);
        if (!modules.valid) return std::nullopt;
        if (modules.count) return read<int>(payload, 0x29c) == 0;
    }
    return !firstPayload || read<int>(firstPayload, 0x29c) == 0;
}

constexpr std::size_t orbitModeOffset = 0xcd8, orbitAnglesOffset = 0xe34, orbitTargetOffset = 0x4a0;
constexpr float orbitPi = 3.1415927f, orbitTurn = 6.2831855f, orbitDegrees = 57.29578f;
constexpr float orbitHeightOffset = 200.f, orbitHeightCurve = 49800.f, orbitGeoHeight = 35786.f;
constexpr const char* orbitNames[]{"Circular", "Elliptical", "Geosynchronous"};
enum OrbitMode { Circular, Elliptical, Geosynchronous };
enum class OrbitField { Mode, Inclination, Node, Altitude, Apogee };

struct OrbitPlan {
    int mode;
    float inclination, node, altitude, apogee;
};

struct OrbitLimits {
    float minInclination = 0.f, maxInclination = orbitPi;
    float nodeCenter = 0.f, nodeHalfRangeDegrees = 0.f;
    float maxAltitude = orbitHeightCurve;
    bool geosynchronous = true;
};

struct OrbitEdit {
    OrbitField field;
    int value;
};

bool missionPad(const Model& model, const Byte* pad)
{
    if (!pad || !model.host->readablePtr(pad, 0xe44)) return false;
    const auto* definition = read<const Byte*>(pad, 0x318);
    if (!definition || !model.host->readablePtr(definition, 0x370) || read<int>(definition, 0x368) != rocketPadType) return false;
    const int subtype = read<int>(definition, 0x36c);
    return subtype == rocketAssemblySubtype || subtype == largeRocketAssemblySubtype;
}

bool missionPadAt(const Model& model, const Byte* pad, std::size_t index)
{
    const auto buildings = span(model.host, model.game, buildingListOffset, 1'000'000);
    for (std::size_t i = 0; i < buildings.count; ++i) {
        const auto* current = buildings.first[i];
        if (missionPad(model, current) && index-- == 0) return current == pad;
    }
    return false;
}

OrbitPlan readMissionOrbitPlan(const Byte* pad)
{
    return {read<int>(pad, orbitModeOffset), read<float>(pad, orbitAnglesOffset), read<float>(pad, orbitAnglesOffset + 4),
            read<float>(pad, orbitAnglesOffset + 8), read<float>(pad, orbitAnglesOffset + 12)};
}

std::optional<OrbitLimits> missionOrbitLimits(const Model& model, const Byte* definition)
{
    OrbitLimits limits;
    if (!definition) return limits;
    constexpr float radians = 0.017453292f;
    const float inclination = read<float>(definition, 0x2ac), altitude = read<float>(definition, 0x2b0);
    const float node = read<float>(definition, 0x2b4);
    if (!std::isfinite(inclination) || !std::isfinite(node) || !std::isfinite(altitude)) return std::nullopt;
    if (altitude > 0.f) {
        limits.maxAltitude = std::clamp(altitude - orbitHeightOffset, 0.f, orbitHeightCurve);
        limits.geosynchronous = altitude >= orbitGeoHeight;
    }
    if (inclination <= 0.f && node <= 0.f) return limits;
    constexpr Byte orientation[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x57, 0x48, 0x81, 0xec, 0x80,
                                 0, 0, 0, 0xf3, 0x0f, 0x10, 0x05, 0x8d, 0xf0, 0x5b, 0};
    if (!bytesAt(model.host, 0x41d030, orientation)) return std::nullopt;
    float inclinationCenter = 0.f;
    reinterpret_cast<void (*)(float*, float*)>(model.host->exeBase + 0x41d030)(&inclinationCenter, &limits.nodeCenter);
    if (!std::isfinite(inclinationCenter) || !std::isfinite(limits.nodeCenter) ||
        inclinationCenter < 0.f || inclinationCenter > orbitPi || limits.nodeCenter < 0.f || limits.nodeCenter > orbitTurn)
        return std::nullopt;
    if (inclination > 0.f) {
        const float halfRange = std::min(inclination, 180.f) * radians;
        limits.minInclination = std::max(0.f, inclinationCenter - halfRange);
        limits.maxInclination = std::min(orbitPi, inclinationCenter + halfRange);
    }
    limits.nodeHalfRangeDegrees = std::clamp(node, 0.f, 360.f);
    return limits;
}

bool validOrbitPlan(const OrbitPlan& plan)
{
    return plan.mode >= Circular && plan.mode <= Geosynchronous &&
        std::isfinite(plan.inclination) && std::isfinite(plan.node) &&
        std::isfinite(plan.altitude) && std::isfinite(plan.apogee);
}

OrbitPlan normalizedOrbitPlan(OrbitPlan plan, const OrbitLimits& limits)
{
    if (plan.mode == Geosynchronous && !limits.geosynchronous) plan.mode = Circular;
    plan.inclination = std::clamp(plan.inclination, limits.minInclination, limits.maxInclination);
    plan.node = std::clamp(plan.node, 0.f, orbitTurn);
    if (limits.nodeHalfRangeDegrees > 0.f) {
        const float difference = std::fmod(plan.node - limits.nodeCenter + 15.707964f, orbitTurn) - orbitPi;
        const float halfRange = limits.nodeHalfRangeDegrees * 0.017453292f;
        if (std::abs(difference) > halfRange) {
            plan.node = std::fmod(limits.nodeCenter + std::copysign(halfRange, difference), orbitTurn);
            if (plan.node < 0.f) plan.node += orbitTurn;
        } else if (plan.node == orbitTurn) {
            plan.node = 0.f;
        }
    }
    plan.altitude = plan.mode == Geosynchronous ? orbitGeoHeight - orbitHeightOffset :
        std::clamp(plan.altitude, 0.f, limits.maxAltitude);
    plan.apogee = std::clamp(plan.apogee, plan.mode == Elliptical ? plan.altitude : 0.f, limits.maxAltitude);
    return plan;
}

bool missionOrbitEditable(const Model& model, const Byte* pad, std::size_t index,
                          const Byte* rocket, const Byte* definition)
{
    if (!model.canAct() || read<const Byte*>(model.window, 0x240) != model.object ||
        !model.host->readablePtr(pad, 0x1199) || !(read<float>(pad, 0x604) >= 1.f) ||
        read<Byte>(pad, 0xea8) || read<Byte>(pad, 0x1198)) return false;
    const auto stock = span(model.host, pad, 0xc70, 4096);
    if (!stock.valid || (stock.count ? stock.first[0] != rocket : rocket != nullptr)) return false;
    if (stock.count && (!definition || !rocket || rocketDefinition(model, rocket) != definition ||
                        read<const Byte*>(rocket, 0x4f0) != pad)) return false;
    if (index >= 64) return true;
    const auto offset = orbitTargetOffset + index * sizeof(int);
    if (!model.host->readablePtr(model.window, offset + sizeof(int))) return false;
    return read<int>(model.window, offset) < 0 || (definition && !freeMissionOrbit(model, definition).value_or(true));
}

float orbitHeightForTick(int tick)
{
    const float fraction = tick / 100.f;
    return fraction * fraction * orbitHeightCurve;
}

std::optional<OrbitPlan> editedOrbitPlan(OrbitPlan plan, const OrbitLimits& limits, OrbitEdit edit)
{
    const int tick = edit.value;
    if (tick < 0 || tick > 100) return std::nullopt;
    switch (edit.field) {
    case OrbitField::Mode:
        if (edit.value == plan.mode || edit.value > Geosynchronous ||
            (edit.value == Geosynchronous && !limits.geosynchronous)) return std::nullopt;
        if (edit.value == Elliptical && (plan.apogee <= plan.altitude || plan.apogee < .01f))
            plan.apogee = 2.f * plan.altitude + 150.f;
        plan.mode = edit.value;
        break;
    case OrbitField::Inclination:
        plan.inclination = tick * orbitPi / 100.f;
        break;
    case OrbitField::Node:
        plan.node = tick * orbitTurn / 100.f;
        break;
    case OrbitField::Altitude:
        if (plan.mode == Geosynchronous) return std::nullopt;
        plan.altitude = orbitHeightForTick(tick);
        break;
    case OrbitField::Apogee:
        if (plan.mode != Elliptical) return std::nullopt;
        plan.apogee = orbitHeightForTick(tick);
        break;
    }
    return normalizedOrbitPlan(plan, limits);
}

void applyMissionOrbitEdit(const Model& model, const Byte* pad, std::size_t index, const Byte* rocket,
                           const Byte* definition, OrbitEdit edit)
{
    if (!nativeMissionControl(model) || !missionOrbitEditable(model, pad, index, rocket, definition) ||
        !missionPadAt(model, pad, index)) return;
    const auto limits = missionOrbitLimits(model, definition);
    const auto before = readMissionOrbitPlan(pad);
    if (!limits || !validOrbitPlan(before)) return;
    const auto after = editedOrbitPlan(normalizedOrbitPlan(before, *limits), *limits, edit);
    if (!after || !writable(pad + orbitModeOffset, sizeof(int)) || !writable(pad + orbitAnglesOffset, 4 * sizeof(float))) return;
    auto* owner = const_cast<Byte*>(pad);
    if (after->mode != before.mode) write(owner, orbitModeOffset, after->mode);
    if (after->inclination != before.inclination) write(owner, orbitAnglesOffset, after->inclination);
    if (after->node != before.node) write(owner, orbitAnglesOffset + 4, after->node);
    if (after->altitude != before.altitude) write(owner, orbitAnglesOffset + 8, after->altitude);
    if (after->apogee != before.apogee) write(owner, orbitAnglesOffset + 12, after->apogee);
}

void missionOrbitSlider(std::optional<OrbitEdit>& edit, OrbitField field, const std::string& label,
                        float displayValue, bool angle, float tick, float lower, float upper)
{
    const int minTick = std::clamp(static_cast<int>(std::floor(lower + .5f)), 0, 100);
    const int maxTick = std::clamp(static_cast<int>(std::floor(upper + .5f)), minTick, 100);
    // A native tick can round-trip just below its integer after the float conversion.
    const int initial = std::clamp(static_cast<int>(tick + .00002f), minTick, maxTick);
    int value = initial;
    const int step = angle ? 5 : 1;
    char amount[32]{};
    std::snprintf(amount, sizeof amount, angle ? "%.2f°" : "%.0f km", double(displayValue));
    ImGui::PushID(static_cast<int>(field));
    ImGui::TextUnformatted(label.c_str());
    ImGui::BeginDisabled(minTick == maxTick);
    if (ImGui::SmallButton("−")) value -= step;
    review::nameItem(("Decrease " + label).c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .72f);
    ImGui::SliderInt("##orbit", &value, minTick, maxTick, amount, ImGuiSliderFlags_NoInput | ImGuiSliderFlags_AlwaysClamp);
    review::nameItem(("Adjust " + label).c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("+")) value += step;
    review::nameItem(("Increase " + label).c_str());
    ImGui::EndDisabled();
    ImGui::PopID();
    value = std::clamp(value, minTick, maxTick);
    if (value != initial) edit = OrbitEdit{field, value};
}

void missionOrbitEditor(const Model& model, const Byte* pad, std::size_t index, const Byte* rocket,
                        const Byte* definition, const OrbitPlan& before)
{
    if (!ImGui::TreeNode("Edit orbit")) return;
    const auto limits = missionOrbitEditable(model, pad, index, rocket, definition) ? missionOrbitLimits(model, definition) : std::nullopt;
    if (limits && validOrbitPlan(before)) {
        const OrbitPlan plan = normalizedOrbitPlan(before, *limits);
        std::optional<OrbitEdit> edit;
        const auto modeName = model.label(0x4847 + plan.mode, orbitNames[plan.mode]);
        const bool choosingMode = ImGui::BeginCombo("Orbit type", modeName.c_str());
        review::nameItem("Orbit type");
        if (choosingMode) {
            const int last = limits->geosynchronous ? Geosynchronous : Elliptical;
            for (int mode = Circular; mode <= last; ++mode) {
                const auto name = model.label(0x4847 + mode, orbitNames[mode]);
                if (ImGui::Selectable(name.c_str(), plan.mode == mode)) edit = OrbitEdit{OrbitField::Mode, mode};
            }
            ImGui::EndCombo();
        }
        const auto inclination = model.label(0x4845, "Inclination");
        const auto node = model.label(0x4846, "Longitude of asc. node");
        missionOrbitSlider(edit, OrbitField::Inclination, inclination, plan.inclination * orbitDegrees, true,
                           plan.inclination / orbitPi * 100.f, limits->minInclination / orbitPi * 100.f,
                           limits->maxInclination / orbitPi * 100.f);
        const float center = limits->nodeCenter / orbitTurn * 100.f;
        const float halfRange = limits->nodeHalfRangeDegrees / 360.f * 100.f;
        missionOrbitSlider(edit, OrbitField::Node, node, plan.node * orbitDegrees, true, plan.node / orbitTurn * 100.f,
                           halfRange > 0.f ? center - halfRange : 0.f, halfRange > 0.f ? center + halfRange : 100.f);
        if (plan.mode != Geosynchronous) {
            const bool elliptical = plan.mode == Elliptical;
            const auto altitude = elliptical ? model.label(0x484c, "Perigee") : model.label(0x484b, "Altitude above surface");
            const float maxHeightTick = std::sqrt(limits->maxAltitude / orbitHeightCurve) * 100.f;
            missionOrbitSlider(edit, OrbitField::Altitude, altitude, std::trunc(plan.altitude + orbitHeightOffset), false,
                               std::sqrt(plan.altitude / orbitHeightCurve) * 100.f, 0.f, maxHeightTick);
            if (elliptical)
                missionOrbitSlider(edit, OrbitField::Apogee, model.label(0x484d, "Apogee"), std::trunc(plan.apogee + orbitHeightOffset),
                                   false, std::sqrt(plan.apogee / orbitHeightCurve) * 100.f, 0.f, maxHeightTick);
        }
        if (edit) applyMissionOrbitEdit(model, pad, index, rocket, definition, *edit);
    } else {
        missionReadout("Orbit editing is unavailable for this launch pad");
    }
    ImGui::TreePop();
}

void missionPadNavigation(const Model& model, const Byte* pad, const Byte* rocket)
{
    ImGui::BeginDisabled(!model.canAct());
    const bool viewPad = ImGui::Button(model.label(0x4862, "View launch site").c_str());
    const bool openRocket = rocket &&
        ImGui::Button(model.label(0x4863, "Open window of the rocket on the launch site").c_str());
    ImGui::EndDisabled();
    if ((!viewPad && !openRocket) || !nativeMissionControl(model) || !model.canAct() ||
        read<const Byte*>(model.window, 0x240) != model.object || !model.liveBuilding(pad) || !missionPad(model, pad)) return;

    const auto parked = span(model.host, pad, 0xc70, 4096);
    if (!parked.count) return;
    if (viewPad) {
        constexpr Byte focus[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x55, 0x56, 0x57, 0x48, 0x8b, 0xec};
        const auto* bounds = read<const void*>(pad, 0x5d8);
        const auto* camera = read<const void*>(model.game, 0x40);
        if (writable(camera, 0x110) && (!bounds || model.host->readablePtr(bounds, 0x8c)) &&
            bytesAt(model.host, 0x3f67a0, focus))
            reinterpret_cast<void (*)(void*, const void*, int)>(model.host->exeBase + 0x3f67a0)(model.game, pad, 0);
    } else if (parked.first[0] == rocket && span(model.host, model.game, 0x128c8, 1'000'000).contains(rocket) &&
               model.host->readablePtr(rocket, 0x1bc4) && read<const void*>(rocket, 0x4f0) == pad) {
        const auto* definition = rocketDefinition(model, rocket);
        if (definition && model.host->readablePtr(definition, 0x8678)) model.openObject(rocket, 1);
    }
}

struct MissionLaunch {
    const Byte* pad;
    const Byte* rocket;
    std::size_t index;
};

std::optional<int> missionLaunchWarning(const Model& model, const Byte* pad, const Byte* rocket,
                                        const Byte* definition)
{
    if (!bytesAt(model.host, 0x1d5130, buildingPowerProblem)) return std::nullopt;
    const int energyRule = read<int>(model.game, 0x5d8);
    const auto noPower = reinterpret_cast<bool (*)(void*, const void*)>(model.host->exeBase + 0x1d5130);
    for (const auto* building : {pad, static_cast<const Byte*>(model.object)}) {
        if (!model.host->readablePtr(building, 0x1104)) return std::nullopt;
        const auto* supply = read<const void*>(building, 0x10e8);
        const auto* capacity = read<const void*>(building, 0x10f8);
        if (energyRule && supply && (!model.host->readablePtr(supply, sizeof(float)) ||
                                    !capacity || !model.host->readablePtr(capacity, sizeof(float)))) return std::nullopt;
        if (noPower(model.game, building)) return building == pad ? 0x485d : 0x485f;
    }
    if (!std::isfinite(read<float>(model.object, 0x11a8))) return std::nullopt;
    if (lowMissionStaff(model)) return 0xb17;
    if (energyRule == 2) {
        if (!model.host->readablePtr(definition, 0x86d8)) return std::nullopt;
        const float fuel = read<float>(rocket, 0x5f0), capacity = read<float>(definition, 0x86d4);
        if (!std::isfinite(fuel) || !std::isfinite(capacity)) return std::nullopt;
        if (fuel < capacity * .99f) return 0x485e;
    }
    return 0;
}

bool nativeMissionLaunch(const Model& model)
{
    constexpr Byte call[]{0x48, 0x8b, 0x09, 0xe8, 0x30, 0x88, 0xf0, 0xff};
    constexpr Byte launch[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x18, 0x48, 0x89, 0x70, 0x20, 0x55, 0x57};
    return nativeMissionControl(model) && bytesAt(model.host, 0x78fee8, call) &&
        bytesAt(model.host, 0x698720, launch);
}

void applyMissionLaunch(const Model& model, const MissionLaunch& action)
{
    const auto [pad, rocket, index] = action;
    if (!nativeMissionLaunch(model) || !model.canAct() || read<const Byte*>(model.window, 0x240) != model.object ||
        !missionPadAt(model, pad, index)) return;
    const auto roster = span(model.host, pad, 0xc70, 4096);
    if (!roster.count || roster.first[0] != rocket || !span(model.host, model.game, 0x128c8, 1'000'000).contains(rocket))
        return;
    const auto* definition = rocketDefinition(model, rocket);
    if (!definition || read<const Byte*>(rocket, 0x4f0) != pad || read<const void*>(rocket, 0x398) ||
        missionLaunchWarning(model, pad, rocket, definition) != 0) return;

    int target = -1;
    auto* window = const_cast<Byte*>(model.window);
    const auto targetOffset = orbitTargetOffset + index * sizeof(int);
    if (index < 64) {
        if (!model.host->readablePtr(window, targetOffset + sizeof(int))) return;
        const int chosen = read<int>(window, targetOffset);
        if (chosen >= 0) {
            const auto freeOrbit = freeMissionOrbit(model, definition);
            if (!freeOrbit) return;
            if (*freeOrbit) {
                if (!writable(window + targetOffset, sizeof(int))) return;
                target = chosen;
            }
        }
    }
    const auto saved = readMissionOrbitPlan(pad);
    const auto limits = missionOrbitLimits(model, definition);
    if (!limits || !validOrbitPlan(saved) || !writable(pad + orbitModeOffset, sizeof(int)) ||
        !writable(pad + orbitAnglesOffset, 4 * sizeof(float))) return;
    const auto plan = normalizedOrbitPlan(saved, *limits);
    auto* owner = const_cast<Byte*>(pad);
    write(owner, orbitModeOffset, plan.mode);
    write(owner, orbitAnglesOffset, std::array<float, 4>{plan.inclination, plan.node, plan.altitude, plan.apogee});

    // Stock dispatches directly and only then clears the chosen orbit slot.
    reinterpret_cast<void (*)(const void*, int)>(model.host->exeBase + 0x698720)(rocket, target);
    if (target >= 0) write(window, targetOffset, -1);
}

std::optional<MissionLaunch> missionLaunchPad(const Model& model, const Byte* pad, std::size_t index, Span<OrbitRecord> orbits)
{
    const float completion = read<float>(pad, 0x604);
    if (completion < 1.f) missionMetric("Construction", completion * 100.f, "%");
    const auto stock = span(model.host, pad, 0xc70, 4096);
    const auto* rocket = stock.count ? stock.first[0] : nullptr;
    const auto* definition = rocketDefinition(model, rocket);
    if (stock.valid && !stock.count) missionReadout("No rocket on the launch pad");
    if (definition) missionReadout(model.label(read<int>(definition, 0x280), "Rocket"));

    const auto plan = readMissionOrbitPlan(pad);
    if (plan.mode >= Circular && plan.mode <= Geosynchronous) {
        missionReadout(model.label(0x4847 + plan.mode, orbitNames[plan.mode]));
        missionMetric(model.label(0x4845, "Inclination"), plan.inclination * orbitDegrees, "°", 2);
        missionMetric(model.label(0x4846, "Longitude of asc. node"), plan.node * orbitDegrees, "°", 2);
        const float altitude = plan.mode == Geosynchronous ? orbitGeoHeight : std::trunc(plan.altitude + orbitHeightOffset);
        missionMetric(plan.mode == Elliptical ? model.label(0x484c, "Perigee") : model.label(0x484b, "Altitude above surface"), altitude, " km");
        if (plan.mode == Elliptical) missionMetric(model.label(0x484d, "Apogee"), std::trunc(plan.apogee + orbitHeightOffset), " km");
    }
    missionOrbitEditor(model, pad, index, rocket, definition, plan);
    const bool docked = definition && read<const Byte*>(rocket, 0x4f0) == pad;
    if (stock.count) missionPadNavigation(model, pad, docked ? rocket : nullptr);
    if (!docked) return std::nullopt;

    if (orbits.count && freeMissionOrbit(model, definition).value_or(false)) {
        const std::size_t choiceOffset = orbitTargetOffset + index * sizeof(int);
        if (index < 64 && model.host->readablePtr(model.window, choiceOffset + sizeof(int))) {
            const auto target = static_cast<unsigned>(read<int>(model.window, choiceOffset));
            if (target < orbits.count) {
                const auto* orbit = orbits.first[target].data();
                missionMetric(model.label(0x484f, "Launch to Existing Spacecraft Orbit"), read<float>(orbit, 4), " km", 2);
                constexpr Byte reaches[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x40, 0x48, 0x8b, 0xfa};
                if (bytesAt(model.host, 0x78d9d0, reaches) &&
                    !reinterpret_cast<bool (*)(const void*, const void*)>(model.host->exeBase + 0x78d9d0)(definition, orbit))
                    missionReadout(model.label(0x10a89, "This rocket cannot reach this orbit"));
            }
        }
        if (!researchComplete(model, "space_orbital_rendezvous"))
            missionReadout(model.label(0x2b04, "Required research") + "  " + model.label(18570, "Orbital Rendezvous"));
    }
    if (read<int>(model.game, 0x5d8) == 2 && model.host->readablePtr(definition, 0x86d8)) {
        const float fuel = read<float>(rocket, 0x5f0), capacity = read<float>(definition, 0x86d4);
        if (std::isfinite(fuel) && std::isfinite(capacity) && capacity > 0.f)
            missionMetric("Fuel and oxidizer", fuel / capacity * 100.f, "%", 1);
    }
    const auto warning = missionLaunchWarning(model, pad, rocket, definition);
    ImGui::BeginDisabled(warning != 0 || !nativeMissionLaunch(model) || !model.canAct());
    const bool launch = ImGui::Button(model.label(0x484e, "Launch rocket").c_str());
    ImGui::EndDisabled();
    if (warning && *warning) {
        const char* fallback = "Rocket is not fully filled with fuel and oxidizer";
        if (*warning == 0x485d) fallback = "Need electricity at launch pad to launch rocket";
        if (*warning == 0x485f) fallback = "Need electricity to launch rocket";
        if (*warning == 0xb17) fallback = "Not enough workers in control tower";
        missionReadout(model.label(*warning, fallback));
    }
    if (launch) return MissionLaunch{pad, rocket, index};
    return std::nullopt;
}

void missionSatellites(const Model& model, Span<OrbitRecord> orbits)
{
    constexpr Byte speedCode[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x40, 0x83, 0xb9, 0x6c, 0x1a, 0x00, 0x00, 0x01};
    constexpr Byte altitudeCode[]{0x48, 0x83, 0xec, 0x48, 0x83, 0xb9, 0x6c, 0x1a, 0x00, 0x00, 0x01};
    const bool telemetry = orbits.valid && bytesAt(model.host, 0x6951d0, speedCode) &&
                           bytesAt(model.host, 0x695370, altitudeCode);
    const auto vehicles = span(model.host, model.game, 0x128c8, 1'000'000);
    if (!vehicles.valid) return;
    std::vector<std::pair<const Byte*, const Byte*>> satellites;
    for (std::size_t i = 0; i < vehicles.count; ++i) {
        const auto* vehicle = vehicles.first[i];
        const auto* definition = rocketDefinition(model, vehicle);
        if (definition && !read<const void*>(vehicle, 0x4f0) && !read<const void*>(vehicle, 0x398))
            satellites.emplace_back(vehicle, definition);
    }
    const auto heading = model.label(0x4850, "Satellites") + "  " + std::to_string(satellites.size());
    ImGui::SeparatorText(heading.c_str());
    review::nameHoverRegion(heading.c_str());
    for (const auto& satellite : satellites) {
        const auto* vehicle = satellite.first;
        const auto name = model.label(read<int>(satellite.second, 0x280), "Spacecraft");
        ImGui::PushID(vehicle);
        const bool open = ImGui::CollapsingHeader(name.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        if (open && telemetry && static_cast<unsigned>(read<int>(vehicle, 0x175c)) < orbits.count) {
            using Measure = float (*)(const void*);
            const float speed = reinterpret_cast<Measure>(model.host->exeBase + 0x6951d0)(vehicle);
            const float altitude = reinterpret_cast<Measure>(model.host->exeBase + 0x695370)(vehicle);
            missionMetric(model.label(0x1f50, "Speed"), speed / 3.6f, " m/s", 2);
            missionMetric(model.label(0x484a, "Altitude"), altitude, " km", 2);
        }
        ImGui::PopID();
    }
}

void missionControl(const Model& model)
{
    if (const auto staff = span(model.host, model.object, 0xbc0, 10000); staff.valid) {
        std::vector<const Byte*> dispatchers;
        for (std::size_t i = 0; i < staff.count; ++i) {
            if (staffEducationRole(model, staff.first[i]) == 1) dispatchers.push_back(staff.first[i]);
        }
        const auto heading = model.label(0xb18, "Dispatchers");
        missionReadout(heading + "  " + std::to_string(dispatchers.size()) + " / " +
                       std::to_string(read<int>(model.object, 0xdf0)));
        const float minimum = read<int>(model.definition, 0xa20) * .5f;
        const float effective = read<float>(model.object, 0x11a8);
        if (minimum > 0.f && std::isfinite(effective)) {
            char requirement[64]{};
            std::snprintf(requirement, sizeof requirement, "Effective dispatchers  %.1f / %.1f required", double(effective), double(minimum));
            missionReadout(requirement);
        }
        citizenList(model, "Dispatchers on duty", {dispatchers.data(), dispatchers.size(), true}, 0, dispatchers.size());
    }
    const auto orbits = span<OrbitRecord>(model.host, model.game, 0x20, 4096);
    const auto buildings = span(model.host, model.game, buildingListOffset, 1'000'000);
    std::vector<const Byte*> pads;
    std::optional<MissionLaunch> launch;
    for (std::size_t i = 0; i < buildings.count; ++i) {
        const auto* pad = buildings.first[i];
        if (missionPad(model, pad)) pads.push_back(pad);
    }
    if (buildings.valid) {
        const auto heading = model.label(0x10a08, "Launch pads") + "  " + std::to_string(pads.size());
        ImGui::SeparatorText(heading.c_str());
        review::nameHoverRegion(heading.c_str());
        for (std::size_t i = 0; i < pads.size(); ++i) {
            ImGui::PushID(pads[i]);
            const auto name = model.buildingName(pads[i], "Launch pad");
            if (ImGui::CollapsingHeader(name.c_str(), pads.size() == 1 ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None)) {
                if (auto requested = missionLaunchPad(model, pads[i], i, orbits)) launch = requested;
            }
            ImGui::PopID();
        }
    }
    missionSatellites(model, orbits);
    if (launch) applyMissionLaunch(model, *launch);
}

bool cablewaySection(const Model& model, const std::string& title, std::size_t offset)
{
    auto* fold = const_cast<Byte*>(model.window) + offset;
    const bool known = model.host->readablePtr(fold, 1);
    const bool wasOpen = known && !read<Byte>(fold, 0);
    if (known) ImGui::SetNextItemOpen(wasOpen, ImGuiCond_Always);
    const bool open = ImGui::CollapsingHeader(title.c_str());
    if (known && wasOpen != open && model.canAct() && writable(fold, 1)) write<Byte>(fold, 0, !open);
    return open;
}

void cablewayStation(const Model& model)
{
    const auto* peer = cablewayPeer(model);
    const auto heading = peer ? model.label(0xaf9, "Cableway") : model.label(0xaf8, "Station not working");
    if (cablewaySection(model, heading, 0x308) && peer) {
        const bool running = read<Byte>(model.object, 0xd11);
        constexpr Byte achievementSignature[]{0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55};
        const auto action = running ? model.label(0xb06, "Stop cableway engine") : model.label(0xb05, "Start cableway engine");
        auto* otherEngine = const_cast<Byte*>(peer) + 0xd11;
        auto* achievement = read<void*>(model.game, 0xd450);
        const bool canStart = achievement && model.host->readablePtr(achievement, 0x88) &&
            bytesAt(model.host, 0x53860, achievementSignature);
        ImGui::BeginDisabled(!model.canAct() || !model.liveBuilding(peer) || (!running && !canStart));
        if (ImGui::SmallButton(action.c_str()) && writable(model.object + 0xd11, 1) && writable(otherEngine, 1)) {
            write<Byte>(model.object, 0xd11, !running);
            write<Byte>(otherEngine, 0, !running);
            if (!running) reinterpret_cast<void (*)(void*, int)>(model.host->exeBase + 0x53860)(achievement, 8);
        }
        ImGui::EndDisabled();
        const auto metric = [](const char* format, auto... values) {
            char text[256];
            std::snprintf(text, sizeof text, format, values...);
            ImGui::TextUnformatted(text);
            review::nameHoverRegion(text);
        };
        const auto* otherDefinition = read<const Byte*>(peer, 0x318);
        if (otherDefinition && model.host->readablePtr(otherDefinition, 0xa2c) && model.host->readablePtr(model.definition, 0xa2c)) {
            const auto power = model.label(0xaf1, "Engine power");
            metric("%s: %.2f + %.2f MW", power.c_str(), double(read<float>(model.definition, 0xa28)),
                   double(read<float>(otherDefinition, 0xa28)));
        }
        using ConfigInt = int (*)(const void*, const char*);
        const auto config = read<ConfigInt>(model.host->exeBase, 0x8b10c8);
        const bool imperial = config && config(model.host->exeBase + 0xa07fd0, "UNITS_METRIC_IMPERIAL");
        const auto* track = read<Byte>(model.object, 0xd10) ? peer : model.object;
        const auto length = model.label(0xaf2, "Cable length");
        const auto weight = model.label(0xaf3, "Weight of system");
        const auto speed = model.label(0xaf4, "Cabin speed");
        const auto cars = model.label(0xaf5, "Number of cabins on track");
        const auto maximum = model.label(0xaf7, "max.");
        const auto speedUnit = imperial ? model.label(0x3612, "ft/s") : model.label(0x3611, "m/s");
        metric("%s: %.0f %s", length.c_str(), double(read<float>(track, 0xd1c) * (imperial ? 3.2808f : 1.f)), imperial ? "ft" : "m");
        metric("%s: %.2f %s", weight.c_str(), double(read<float>(track, 0xd24) / (imperial ? 1.0160469f : 1.f)),
               model.label(0x24e, "t").c_str());
        metric("%s: %.2f %s", speed.c_str(), double(read<float>(track, 0xd2c) * .28f / (imperial ? .3048f : 1.f)), speedUnit.c_str());
        metric("%s: %d (%s: %d)", cars.c_str(), read<int>(track, 0xd18), maximum.c_str(), read<int>(track, 0xd14));
    }
    const auto cabins = span(model.host, model.object, 0xc70, 4096);
    const auto title = model.label(0xaf6, "Cabins in station") + ": " + std::to_string(cabins.count);
    ImGui::TextUnformatted(title.c_str());
    review::nameHoverRegion(title.c_str());
    if (cabins.count) fleetRows(model, cabins, FleetFilter::LeadVehicles);
}

void cablewayStationDescription(const Model& model)
{
    const auto description = model.label(0xafb, "Station description");
    if (cablewaySection(model, description, 0x30c))
        drawCablewayTransferPolicies(model.host, model.game, model.window, model.canAct());
}

void waitingStation(const Model& model)
{
    constexpr std::size_t gapOffset = 0xdd8, presetOffset = 0x264;
    constexpr int defaultSeconds = 30, maximumSeconds = 600;
    constexpr Byte fixedGapCode[]{0xf3, 0x41, 0x0f, 0x10, 0x97, 0xd8, 0x0d, 0x00, 0x00};
    const auto mode = model.label(0xfd8, "Time gap mode");
    ImGui::SeparatorText(mode.c_str());
    const auto variableMode = model.label(0xfd9, "Variable time");
    const auto fixedMode = model.label(0xfda, "Fixed time");
    const auto gapLabel = model.label(0xfdb, "Time");
    const auto editLabel = model.label(0xfdc, "Set static time gap");
    const auto update = [&](float gap) {
        if (!bytesAt(model.host, 0x755c10, fixedGapCode) || !model.canAct() ||
            !writable(model.object + gapOffset, sizeof(float))) return false;
        write(model.object, gapOffset, gap);
        return true;
    };
    auto* windowPreset = const_cast<Byte*>(model.window) + presetOffset;
    const bool readablePreset = model.host->readablePtr(windowPreset, sizeof(int));
    const int preset = readablePreset ? read<int>(windowPreset, 0) : 0;
    const int remembered = preset > 0 ? std::min(preset, maximumSeconds) : defaultSeconds;
    float gap = read<float>(model.object, gapOffset);
    if (!std::isfinite(gap)) gap = 0;
    bool variable = gap <= 0;
    if (stockCheckbox(model.host, model.game, variableMode.c_str(), &variable) && variable && gap > 0 && update(0.f))
        gap = 0.f;
    bool fixed = gap > 0;
    if (stockCheckbox(model.host, model.game, fixedMode.c_str(), &fixed) && fixed && gap <= 0 && update(float(remembered)))
        gap = float(remembered);
    fixed = gap > 0;
    const int shown = fixed ? static_cast<int>(std::min(gap, float(maximumSeconds))) : remembered;
    ImGui::Text("%s: %d s", gapLabel.c_str(), shown);
    review::nameHoverRegion((gapLabel + ": " + std::to_string(shown) + " s").c_str());
    ImGui::SameLine();
    auto* state = ImGui::GetStateStorage();
    const auto editId = ImGui::GetID("Waiting station seconds");
    ImGui::BeginDisabled(!fixed);
    if (ImGui::SmallButton(editLabel.c_str())) {
        state->SetInt(editId, shown);
        ImGui::OpenPopup("##station gap");
    }
    ImGui::EndDisabled();
    if (ImGui::BeginPopup("##station gap")) {
        int seconds = state->GetInt(editId, shown);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7);
        if (ImGui::InputInt("Seconds", &seconds, 1, 10)) state->SetInt(editId, seconds);
        const bool enter = ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter, false);
        ImGui::BeginDisabled(!fixed);
        if (ImGui::Button("Apply") || (fixed && enter)) {
            seconds = std::clamp(seconds, 0, maximumSeconds);
            // Stock resolves a zero draft from the current interval before applying it.
            const int effective = seconds ? seconds : shown;
            if (readablePreset && writable(windowPreset, sizeof(int)) && update(effective ? float(effective) : .1f)) {
                write(windowPreset, 0, seconds);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    const auto vehicles = span(model.host, model.object, 0xc70, 4096);
    if (!vehicles.valid) return;
    const auto caption = model.label(0xfdd, "Vehicles inside building");
    auto* fold = const_cast<Byte*>(model.window) + 0x30a;
    const bool hasFold = model.host->readablePtr(fold, 1);
    const bool wasOpen = hasFold && !read<Byte>(fold, 0);
    if (hasFold) ImGui::SetNextItemOpen(wasOpen, ImGuiCond_Always);
    const bool open = ImGui::CollapsingHeader(caption.c_str());
    if (hasFold && wasOpen != open && model.canAct() && writable(fold, 1)) write<Byte>(fold, 0, !open);
    if (!open) return;
    if (vehicles.count && std::any_of(vehicles.first, vehicles.first + vehicles.count,
            [&](const Byte* vehicle) { return fleetVehicle(model, vehicle, FleetFilter::LeadVehicles); })) {
        fleetRows(model, vehicles, FleetFilter::LeadVehicles);
    } else {
        const auto empty = model.label(0xfde, "No vehicles inside building");
        ImGui::TextDisabled("%s", empty.c_str());
        review::nameHoverRegion(empty.c_str());
    }
}

bool alcoholBelowServiceMinimum(const Model& model)
{
    constexpr Byte warning[]{0x39, 0x70, 0x44, 0x7c, 0x08, 0x41, 0x0f, 0x2f, 0x74, 0xc9, 0x08};
    if (!bytesAt(model.host, 0x75a897, warning) || !model.host->readablePtr(model.definition, 0xa50)) return false;
    const auto storages = span<StorageEntry>(model.host, model.object, 0x970, 256);
    const auto firstExcluded = static_cast<unsigned>(read<int>(model.definition, 0xa48));
    const auto secondExcluded = static_cast<unsigned>(read<int>(model.definition, 0xa4c));
    for (std::size_t i = 0; i < storages.count; ++i) {
        const auto* entry = storages.first[i].data();
        if (i == firstExcluded || i == secondExcluded || read<int>(entry, 0x90) == 0x11) continue;
        const auto amounts = span<StorageAmount>(model.host, entry, 0, 256);
        for (std::size_t j = 0; j < amounts.count; ++j) {
            const auto* amount = amounts.first[j].data();
            const auto* resource = read<const Byte*>(amount, 0);
            if (resource && model.host->readablePtr(resource, 0x48) && read<int>(resource, 0x44) >= 0 &&
                read<float>(amount, 8) < .01f) return true;
        }
    }
    return false;
}

void hospitality(const Model& model, Span<const Byte*> guests)
{
    const bool shop = model.type == 0x03;
    const bool hotel = model.type == 0x32;
    const auto staff = span(model.host, model.object, 0xbc0, 10000);
    const int limit = read<int>(model.object, 0xdec);
    if (staff.valid && limit >= 0 && limit <= 10000) {
        const auto staffLabel = hotel ? std::string("Hotel staff")
            : shop ? model.label(model.subtype == 0x22 ? 0xa39 : 0xa28, "Number of sellers")
                   : std::string("Bar staff");
        ImGui::Text("%s  %zu / %d", staffLabel.c_str(), staff.count, limit);
    }
    constexpr Byte notify[]{0x41, 0x88, 0x86, 0x6d, 0x12, 0x00, 0x00};
    if (bytesAt(model.host, hotel ? 0x75cce3 : 0x75aced, notify)) {
        const auto title = model.label(0x3a8f, "Notify if goods are missing");
        switchValue(model, title.c_str(), 0x126d);
    }
    if (model.type == 0x17) {
        if (alcoholBelowServiceMinimum(model)) {
            const auto warning = model.label(0xa35, "No alcohol");
            ImGui::TextDisabled("%s", warning.c_str());
        }
        return;
    }
    if (!hotel) return;

    constexpr Byte ratingRecord[]{0x0f, 0xb6, 0x81, 0x21, 0x07, 0x00, 0x00};
    if (!bytesAt(model.host, 0x75d2d9, ratingRecord)) return;
    double sum = 0;
    std::size_t reviews = 0;
    for (std::size_t i = 0; i < guests.count; ++i) {
        const auto* guest = guests.first[i];
        if (!guest || !model.host->readablePtr(guest, 0x73c)) continue;
        const auto days = read<signed char>(guest, 0x721);
        const float total = read<float>(guest, 0x738);
        if (!days || !std::isfinite(total)) continue;
        sum += total / days;
        ++reviews;
    }
    if (reviews) ImGui::Text("Average trip rating  %.1f", sum / static_cast<double>(reviews));
}

void service(const Model& model, const Facility& facility)
{
    ImGui::SeparatorText("Service");
    const bool visitor = nativeVisitorBody(model);
    if (visitor) {
        const auto staff = span(model.host, model.object, 0xbc0, 10000);
        const auto title = model.label(0xa5a, "Number of staff");
        const int limit = read<int>(model.object, 0xdec), maximum = read<int>(model.definition, 0xa1c);
        if (staff.valid && limit >= 0 && maximum >= 0) {
            const auto maximumLabel = model.label(0x7d4, "max.");
            ImGui::Text("%s  %zu / %d (%s %d)", title.c_str(), staff.count, limit, maximumLabel.c_str(), maximum);
            review::nameHoverRegion((title + "  " + std::to_string(staff.count) + " / " + std::to_string(limit)).c_str());
            citizenList(model, "Staff on duty", staff, 0, staff.count);
        }
    }
    if (facility.current) {
        const auto citizens = span(model.host, model.object, 0xbd8, 10000);
        const float capacity = read<float>(model.object, 0xddc);
        if (citizens.valid && std::isfinite(capacity) && capacity >= 0.f && capacity <= 10000.f) {
            const auto limit = static_cast<std::size_t>(capacity);
            const auto active = std::min(citizens.count, limit);
            const bool worship = model.type == 0x15;
            const auto current = worship || visitor ? model.label(0xa5b, facility.current) : std::string(facility.current);
            ImGui::Text("%s  %zu / %zu", current.c_str(), model.type == 0x4a ? citizens.count : active, limit);
            if (worship || visitor)
                review::nameHoverRegion((current + "  " + std::to_string(active) + " / " + std::to_string(limit)).c_str());
            if (worship && model.definition) {
                const int workerCap = read<int>(model.definition, 0xa1c);
                const int engineerCap = read<int>(model.definition, 0xa20);
                const int maxCap = workerCap > 0 ? workerCap : engineerCap;
                const std::size_t off = workerCap > 0 ? 0xdec : 0xdf0;
                if (maxCap > 0 && writable(const_cast<Byte*>(model.object) + off, sizeof(int))) {
                    int visitorLimit = std::clamp(read<int>(model.object, off), 0, maxCap);
                    ImGui::SetNextItemWidth(162.f);
                    if (ImGui::SliderInt("##VisitorLimit", &visitorLimit, 0, maxCap, "%d", ImGuiSliderFlags_AlwaysClamp)) {
                        write(model.object, off, visitorLimit);
                        if (workerCap > 0 && engineerCap > 0)
                            write(model.object, 0xdf0, int(float(engineerCap) * (float(visitorLimit) / float(workerCap))));
                    }
                }
            }
            citizenList(model, "Inside", citizens, 0, active);
            if (facility.queue && (!worship || citizens.count > active)) {
                const int key = worship ? 0xa62 : visitor ? 0xa5c : 0;
                const char* fallback = model.type == 0x1b && model.subtype == 0x16 ?
                    "Students waiting for party officials" : facility.queue;
                const auto queue = key ? model.label(key, fallback) : std::string(fallback);
                ImGui::Text("%s  %zu", queue.c_str(), citizens.count - active);
                if (worship || visitor) review::nameHoverRegion((queue + "  " + std::to_string(citizens.count - active)).c_str());
                citizenList(model, "Waiting", citizens, active, citizens.count);
            }
        }
        if (model.type == 0x03 || model.type == 0x17 || model.type == 0x32) hospitality(model, citizens);
    }
    if (visitor) visitorAttraction(model);
    if (facility.vehicles) serviceVehicles(model, facility.vehicles);
    if (model.type == 4 || model.type == 0x1b) {
        constexpr Byte prefer[]{0x41, 0x88, 0x86, 0xbe, 0x11, 0x00, 0x00};
        if (bytesAt(model.host, 0x766cad, prefer)) switchValue(model, "Prefer students according to education", 0x11be);
        threshold(model, "Staff loyalty above", 0x13d8);
        if (model.type == 0x1b && researchComplete(model, "party_member_education")) threshold(model, "Student loyalty above", 0x13e0);
    }
    if (model.type == 0x4a) {
        constexpr Byte goods[]{0x41, 0x88, 0x86, 0x6d, 0x12, 0x00, 0x00};
        constexpr Byte tutors[]{0x41, 0x88, 0x86, 0x70, 0x12, 0x00, 0x00};
        if (bytesAt(model.host, 0x76f02b, goods)) switchValue(model, "Notify if goods are missing", 0x126d);
        if (bytesAt(model.host, 0x76f0da, tutors)) switchValue(model, "Notify when there are not enough tutors", 0x1270);
        threshold(model, "Tutor loyalty above", 0x13d8);
    }
}

void carOwnershipRules(const Model& model)
{
    constexpr Byte rulesSignature[]{0x48, 0x8b, 0xc4, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54};
    if (!bytesAt(model.host, 0x7df4f0, rulesSignature)) return;
    struct Choice {
        int key;
        const char* text;
    };
    struct Rule {
        std::size_t offset;
        Choice name;
        std::array<Choice, 4> choices;
        int count;
    };
    constexpr Rule rules[]{
        {0xcdc, {0x90a, "Education"}, {{{0x75f, "Prefer university education"},
          {0x760, "Only university education"}, {0x751, "Basic or higher"}, {}}}, 3},
        {0xcd8, {0x9c4, "Age"}, {{{0x762, "Prefer younger"}, {0x763, "Only under 30"},
          {0x764, "Only under 40"}, {0x76a, "Any"}}}, 4},
        {0xce0, {0x995, "Government loyalty"}, {{{0x750, "Prefer higher"}, {0x74e, "Above 75%"},
          {0x74f, "Above 50%"}, {0x76a, "Any"}}}, 4},
    };
    const auto title = model.label(0x75b, "Car ownership eligibility");
    ImGui::SeparatorText(title.c_str());
    for (const Rule& rule : rules) {
        const int value = read<int>(model.object, rule.offset);
        const bool locked = rule.offset == 0xce0 && !researchComplete(model, "party_member_car");
        const int selected = locked ? 3 : value;
        std::string preview = "Choose a rule";
        if (selected >= 0 && selected < rule.count) {
            const auto& choice = rule.choices[selected];
            preview = model.label(choice.key, choice.text);
        }
        const auto name = model.label(rule.name.key, rule.name.text);
        ImGui::PushID(static_cast<int>(rule.offset));
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .45f);
        ImGui::BeginDisabled(locked);
        const bool opened = live_ui::beginCombo(name.c_str(), preview.c_str());
        review::nameItem(name.c_str());
        if (opened) {
            for (int index = 0; index < rule.count; ++index) {
                const auto& option = rule.choices[index];
                const auto label = model.label(option.key, option.text);
                if (ImGui::Selectable(label.c_str(), selected == index) && model.canAct() &&
                    writable(model.object + rule.offset, sizeof(int)))
                    write<int>(model.object, rule.offset, index);
                if (selected == index) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }
}

void parking(const Model& model)
{
    ImGui::SeparatorText("Parking");
    const auto parked = model.label(0x758, "Parked cars");
    const auto arriving = model.label(0x768, "Cars heading here");
    serviceVehicles(model, parked.c_str(), 0xc70, "Parked cars", FleetFilter::AssignedHere);
    serviceVehicles(model, arriving.c_str(), 0xc88, "Arriving cars");
    carOwnershipRules(model);
}

int worldBiome(const Model& model)
{
    const auto* engineRoot = read<const Byte*>(model.host->exeBase, 0x9ddc88);
    if (!engineRoot || !model.host->readablePtr(engineRoot, 0xf80)) return 0;
    const auto* terrain = read<const Byte*>(engineRoot, 0xf78);
    if (!terrain || !model.host->readablePtr(terrain, 0x8f0)) return 0;
    return read<int>(terrain, 0x8ec);
}

bool usesImperialUnits(const Model& model)
{
    using ConfigInt = int (*)(const void*, const char*);
    const auto config = read<ConfigInt>(model.host->exeBase, 0x8b10c8);
    return config && config(model.host->exeBase + 0xa07fd0, "UNITS_METRIC_IMPERIAL") != 0;
}

bool hasLoyaltyInfluence(const Model& model)
{
    if (model.type != 0x21 || !model.host->readablePtr(model.definition, 0x9f8)) return false;
    return read<float>(model.definition, 0x9d0) > 0.f ||
           read<float>(model.definition, 0x9e0) > 0.f ||
           read<float>(model.definition, 0x9f0) > 0.f;
}

void loyaltyInfluence(const Model& model)
{
    constexpr Byte monumentSignature[]{0x4c, 0x8b, 0xdc, 0x55, 0x56, 0x57, 0x41, 0x57, 0x49, 0x8d};
    if (!bytesAt(model.host, 0x762930, monumentSignature) || !model.host->readablePtr(model.definition, 0x9f8)) return;
    struct Effect {
        std::size_t radiusOffset;
        std::size_t valueOffset;
        int key;
        const char* fallback;
    };
    constexpr Effect effects[]{
        {0x9d0, 0x9d4, 0x9302, "Government loyalty influence"},
        {0x9e0, 0x9e4, 0x9304, "Alcohol addiction influence"},
        {0x9f0, 0x9f4, 0x9306, "Kid's sport enjoyment influence"},
    };
    const bool imperial = usesImperialUnits(model);
    const auto unit = model.label(imperial ? 0x3607 : 0x254, imperial ? "ft" : "m");
    bool drew = false;
    for (const auto& effect : effects) {
        const float radius = read<float>(model.definition, effect.radiusOffset);
        if (!(radius > 0.f)) continue;
        if (!drew) {
            ImGui::SeparatorText("Influence");
            drew = true;
        }
        const float value = read<float>(model.definition, effect.valueOffset);
        const char sign = value < 0.f ? '-' : '+';
        const auto label = model.label(effect.key, effect.fallback);
        ImGui::Text("%s  %c%.1f%% (%.0f%s)", label.c_str(), sign, double(std::fabs(value)),
                    double(radius * (imperial ? 3.2808f : 1.f)), unit.c_str());
    }
}

std::string vehicleDisplayName(const Model& model, const Byte* vehicle);

void carDealer(const Model& model)
{
    constexpr Byte dealerSignature[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55};
    if (!bytesAt(model.host, 0x7d0870, dealerSignature)) return;
    ImGui::SeparatorText("Car dealer");
    const auto buyers = span(model.host, model.game, 0x11fa0, 10000);
    if (buyers.valid && buyers.count > 0) {
        const auto label = model.label(0x800, "Buyers in queue");
        ImGui::Text("%s  %zu", label.c_str(), buyers.count);
    }
    const auto progressLabel = model.label(0x7ff, "Progress of selling next car");
    ImGui::TextUnformatted(progressLabel.c_str());
    const float saleProgress = std::clamp(read<float>(model.object, 0xfc0), 0.f, 1.f);
    ImGui::ProgressBar(saleProgress, {-1.f, 0.f});

    carOwnershipRules(model);

    const auto vehicles = span(model.host, model.object, 0xc70, 4096);
    if (!vehicles.valid) return;
    const int showroomSlots = read<int>(model.definition, 0xa30);
    std::vector<const Byte*> ready, stored;
    for (std::size_t i = 0; i < vehicles.count; ++i) {
        const auto* vehicle = vehicles.first[i];
        if (!vehicle || !model.host->readablePtr(vehicle, 0x1830)) continue;
        const int slot = read<int>(vehicle, 0x510);
        if (read<int>(vehicle, 0x182c) == 0 && slot >= 0 && slot < showroomSlots) ready.push_back(vehicle);
        else stored.push_back(vehicle);
    }
    const auto drawList = [&](const char* id, int key, const char* fallback, const std::vector<const Byte*>& list) {
        const auto title = model.label(key, fallback);
        ImGui::Text("%s  %zu", title.c_str(), list.size());
        if (list.empty() || !ImGui::TreeNode(id, "%s##%s", title.c_str(), id)) return;
        for (std::size_t i = 0; i < list.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::SmallButton(vehicleDisplayName(model, list[i]).c_str()) && model.canAct())
                model.openObject(list[i], 1);
            ImGui::PopID();
        }
        ImGui::TreePop();
    };
    drawList("ready_cars", 0x7fd, "Cars ready to sell", ready);
    drawList("stored_cars", 0x7fe, "Cars in storage", stored);
}

void fieldStatus(const Model& model)
{
    constexpr Byte fieldSignature[]{0x4c, 0x8b, 0xdc, 0x55, 0x56, 0x41, 0x55, 0x41, 0x56, 0x41};
    constexpr Byte nutrientSignature[]{0x44, 0x88, 0x44, 0x24, 0x18, 0x53, 0x48, 0x83, 0xec, 0x20};
    constexpr Byte fertilitySignature[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x48, 0x08, 0x48, 0x81, 0xec};
    if (!bytesAt(model.host, 0x7dbed0, fieldSignature)) return;
    ImGui::SeparatorText("Field");
    const bool imperial = usesImperialUnits(model);
    const float hectares = read<float>(model.object, 0xe30) / 100.f;
    const float area = imperial ? hectares * 2.471052f : hectares;
    const auto sizeLabel = model.label(0x977, "Field size");
    const auto areaUnit = model.label(imperial ? 0x3613 : 0x35ef, imperial ? "ac" : "Ha");
    ImGui::Text("%s  %.2f %s", sizeLabel.c_str(), double(area), areaUnit.c_str());

    const int biome = worldBiome(model);
    if (biome == 1 || biome == 4) {
        const auto humidityLabel = model.label(0x4efe, "Humidity of field");
        ImGui::Text("%s  %.0f%%", humidityLabel.c_str(), double(read<float>(model.object, 0xdf8) * 100.f));
    }
    const float growth = read<float>(model.object, 0xe38);
    if (bytesAt(model.host, 0x13a820, fertilitySignature)) {
        using FertilityFn = float (*)(void*, const void*, bool);
        const float fertility = reinterpret_cast<FertilityFn>(model.host->exeBase + 0x13a820)(
            nullptr, model.object, growth < 1.0f);
        const auto fertilityLabel = model.label(0x101a, "Fertility");
        ImGui::Text("%s  %.2f %%", fertilityLabel.c_str(), double(fertility * 100.f));
    }

    const auto bar = [&](int key, const char* fallback, float value) {
        const auto label = model.label(key, fallback);
        ImGui::TextUnformatted(label.c_str());
        ImGui::ProgressBar(std::clamp(value, 0.f, 1.f), {-1.f, 0.f});
    };
    bar(0x962, "Sowing progress", read<float>(model.object, 0xe34) + read<float>(model.object, 0xe44));
    bar(0x963, "Growing progress", growth);
    bar(0x965, "Harvesting progress", read<float>(model.object, 0xe3c) + read<float>(model.object, 0xe48));
    if (bytesAt(model.host, 0x13a790, nutrientSignature)) {
        using NutrientFn = float (*)(void*, const void*, bool);
        const float nutrients = reinterpret_cast<NutrientFn>(model.host->exeBase + 0x13a790)(
            nullptr, model.object, false);
        bar(0x1019, "Actual nutrient level", nutrients);
    }

    const auto stores = span<std::array<Byte, 0xe0>>(model.host, model.object, 0x970, 64);
    if (stores.valid && stores.count > 0) {
        const auto* cargo = read<const Byte*>(stores.first[0].data(), 0);
        if (cargo && model.host->readablePtr(cargo, 0x10)) {
            const float crops = read<float>(cargo, 8) / (imperial ? 1.0160469f : 1.f);
            const auto cropsLabel = model.label(0x975, "Harvested crops ready to transport");
            const auto tonUnit = model.label(0x244, "tons");
            ImGui::Text("%s  %.2f %s", cropsLabel.c_str(), double(crops), tonUnit.c_str());
        }
    }

    const auto farms = span(model.host, model.object, 0x880, 64);
    if (farms.valid && farms.count > 0) {
        const auto farmLabel = model.label(0x985, "Assigned farm");
        ImGui::SeparatorText(farmLabel.c_str());
        for (std::size_t i = 0; i < farms.count; ++i) {
            const auto* farm = farms.first[i];
            if (!farm || !model.liveBuilding(farm)) continue;
            ImGui::PushID(static_cast<int>(i));
            const auto name = model.buildingName(farm, "Farm");
            if (ImGui::SmallButton(name.c_str()) && model.canAct()) model.openObject(farm, 0);
            previewHoveredBuilding(model, farm);
            ImGui::PopID();
        }
    }
}

void industrySource(const Model& model)
{
    constexpr Byte sourceSignature[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55};
    if (!bytesAt(model.host, 0x7c4190, sourceSignature)) return;
    const bool imperial = usesImperialUnits(model);
    const int sourceKind = read<int>(model.definition, 0x370);
    if (sourceKind == 4) {
        ImGui::SeparatorText("Forestry");
        const auto trees = span<std::array<Byte, 0x1c>>(model.host, model.object, 0xe90, 65536);
        float standing = 0.f, felled = 0.f;
        if (trees.valid) {
            for (std::size_t i = 0; i < trees.count; ++i) {
                const auto* entry = trees.first[i].data();
                const float wood = read<float>(entry, 0x0c) * 7.0f;
                if (read<float>(entry, 0x14) < 1.0f) standing += wood;
                else felled += wood;
            }
        }
        const float divisor = imperial ? 1.0160469f : 1.f;
        const auto tonUnit = model.label(0x244, "tons");
        const auto standingLabel = model.label(0xc86, "Amount of wood in forest");
        const auto felledLabel = model.label(0xc87, "Felled trees ready to transport from forest");
        ImGui::Text("%s  %.2f %s", standingLabel.c_str(), double(standing / divisor), tonUnit.c_str());
        ImGui::Text("%s  %.2f %s", felledLabel.c_str(), double(felled / divisor), tonUnit.c_str());
        return;
    }

    ImGui::SeparatorText("Resource source");
    const bool waterKind = sourceKind == 8 || sourceKind == 9;
    const auto qualityLabel = model.label(waterKind ? 0x223 : 0xc82,
                                          waterKind ? "Water quality" : "Quality of source");
    ImGui::Text("%s  %d %%", qualityLabel.c_str(), static_cast<int>(read<float>(model.object, 0xdf8) * 100.f));
    if (waterKind && model.type == 0x5c) {
        const int biome = worldBiome(model);
        if (biome == 1 || biome == 4) {
            const auto waterAmountLabel = model.label(0x4f00, "Water amount in area");
            ImGui::Text("%s  %d %%", waterAmountLabel.c_str(),
                        static_cast<int>(read<float>(model.object, 0xe30) * 100.f));
        }
    }
    const auto rateLabel = model.label(0xc83, "Current production per workday");
    const float daily = read<float>(model.object, 0xde0);
    std::string resourceName;
    const auto outputs = span(model.host, model.definition, 0x8c8, 32);
    if (outputs.valid && outputs.count > 0 && outputs.first[0] && model.host->readablePtr(outputs.first[0], 0x48))
        resourceName = model.label(read<int>(outputs.first[0], 0x40), "");
    if (waterKind) {
        const auto unit = model.label(imperial ? 0x360f : 0x35fe, imperial ? "gal" : "m³");
        const float amount = imperial ? daily * 264.17206f : daily;
        ImGui::Text("%s  %.2f %s %s", rateLabel.c_str(), double(amount), unit.c_str(), resourceName.c_str());
    } else {
        const auto unit = model.label(0x245, "tons of");
        const float amount = imperial ? daily / 1.0160469f : daily;
        ImGui::Text("%s  %.2f %s %s", rateLabel.c_str(), double(amount), unit.c_str(), resourceName.c_str());
    }
}

void coolingTower(const Model& model)
{
    constexpr Byte traceSignature[]{0x48, 0x89, 0x5c, 0x24, 0x20, 0x44, 0x89, 0x44, 0x24, 0x18};
    using Connection = std::array<Byte, 0x60>;
    if (!bytesAt(model.host, 0x1d1a30, traceSignature) ||
        !span<Connection>(model.host, model.object, 0xa10, 1024).valid) return;
    reinterpret_cast<void (*)(void*, const void*, int)>(model.host->exeBase + 0x1d1a30)(model.game, model.object, 0x11);
    const auto connected = span(model.host, model.game, 0x11f08, 1024);
    const auto inlet = span(model.host, model.game, 0x11f20, 1024);
    const auto outlet = span(model.host, model.game, 0x11f38, 1024);
    if (!connected.valid || !inlet.valid || !outlet.valid) return;
    ImGui::SeparatorText("Cooling circuit");
    if (connected.count == 1) {
        const auto* plant = connected.first[0];
        if (!model.liveBuilding(plant)) return;
        const auto name = model.buildingName(plant, "Power plant");
        const bool open = ImGui::Selectable(name.c_str());
        previewHoveredBuilding(model, plant);
        if (open && model.canAct()) model.openObject(plant, 0);
    } else {
        auto warning = model.label(0x81b, "Connect the cooling tower to a power plant");
        if (connected.count > 1) warning = model.label(0x81a, "Connect only one power plant");
        else if (inlet.count || outlet.count) warning = model.label(0x81c, "Complete both connections to the same power plant");
        ImGui::TextWrapped("%s", warning.c_str());
    }
}

struct QueueEntry {
    const Byte* definition;
    int variant;
    int quantity;
};

static_assert(sizeof(QueueEntry) == 0x10);

void chooseProduction(const Model& model)
{
    constexpr Byte prepare[]{0x4c, 0x8b, 0xdc, 0x4d, 0x89, 0x43, 0x18, 0x89, 0x54, 0x24, 0x10};
    if (!model.canAct() || !bytesAt(model.host, openWindowRva, openSignature) ||
        !bytesAt(model.host, 0x3fcc20, prepare)) return;
    const auto open = reinterpret_cast<OpenWindow>(model.host->exeBase + openWindowRva);
    if (model.subtype == 0x21 && !span(model.host, model.object, 0x5b8, 10000).count) {
        open(model.game, 1, model.object, 0, 0, 1, 0x826, nullptr, model.window);
        return;
    }
    write<int>(model.game, 0x129c8, -1);
    reinterpret_cast<void (*)(void*, unsigned, const void*, float, bool)>(model.host->exeBase + 0x3fcc20)
        (model.game, 7, model.object, 0.0f, false);
    open(model.game, 3, model.object, 0, 7, 0, 0, nullptr, model.window);
}

void chooseBlueprints(const Model& model, bool usd)
{
    constexpr Byte prepare[]{0x4c, 0x8b, 0xdc, 0x4d, 0x89, 0x43, 0x18, 0x89, 0x54, 0x24, 0x10};
    if (!model.canAct() || !bytesAt(model.host, openWindowRva, openSignature) ||
        !bytesAt(model.host, 0x3fcc20, prepare)) return;
    const auto open = reinterpret_cast<OpenWindow>(model.host->exeBase + openWindowRva);
    if (!read<Byte>(model.game, usd ? 0x13730 : 0x13728)) {
        open(model.game, 1, model.object, 0, 0, 1, 0x908e, nullptr, model.window);
        return;
    }
    if (model.subtype == 0x21 && !span(model.host, model.object, 0x5b8, 10000).count) {
        open(model.game, 1, model.object, 0, 0, 1, 0x826, nullptr, model.window);
        return;
    }
    const unsigned mode = usd ? 5u : 6u;
    write<int>(model.game, 0x129c8, -1);
    reinterpret_cast<void (*)(void*, unsigned, const void*, float, bool)>(model.host->exeBase + 0x3fcc20)
        (model.game, mode, model.object, 0.0f, false);
    open(model.game, 3, model.object, 0, mode, 0, 0, nullptr, model.window);
}

void productionQueue(const Model& model)
{
    ImGui::SeparatorText("Production queue");
    const auto* current = read<const Byte*>(model.object, 0x11c8);
    if (current && model.host->readablePtr(current, 0x284)) {
        const auto name = model.label(read<int>(current, 0x280), "Vehicle");
        ImGui::TextWrapped("In production  %s", name.c_str());
        const float progress = read<float>(model.object, 0xfc0);
        if (std::isfinite(progress) && progress >= 0.0f) ImGui::ProgressBar(std::min(progress, 1.0f));
    } else ImGui::TextDisabled("Production is idle");
    if (model.subtype != 0x1a && model.subtype != 0x2b) {
        if (ImGui::Button("Add vehicle to production")) chooseProduction(model);
        review::nameItem("Add vehicle to production");
        if (ImGui::Button("Buy blueprints (RUB)")) chooseBlueprints(model, false);
        review::nameItem("Buy blueprints (RUB)");
        ImGui::SameLine();
        if (ImGui::Button("Buy blueprints (USD)")) chooseBlueprints(model, true);
        review::nameItem("Buy blueprints (USD)");
    }

    const auto queue = span<QueueEntry>(model.host, model.object, queueOffset, 4096);
    if (!queue.valid || !queue.count) return;
    int row = -1, direction = 0;
    constexpr auto tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH;
    if (ImGui::BeginTable("Queued models", 2, tableFlags)) {
        ImGui::TableSetupColumn("Model", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(queue.count));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto& item = queue.first[i];
                const bool valid = item.definition && model.host->readablePtr(item.definition, 0x284);
                const auto name = valid ? model.label(read<int>(item.definition, 0x280), "Vehicle") : "Unknown vehicle";
                ImGui::PushID(i);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%d × %s", item.quantity, name.c_str());
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(i == 0);
                if (ImGui::SmallButton("Up")) { row = i; direction = -1; }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(i + 1 == static_cast<int>(queue.count));
                if (ImGui::SmallButton("Down")) { row = i; direction = 1; }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove")) { row = i; direction = 0; }
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }
    constexpr Byte erase[]{0x49, 0x83, 0x86, 0xe0, 0x11, 0x00, 0x00, 0xf0};
    if (row < 0 || !model.canAct() || !bytesAt(model.host, 0x7d6977, erase) ||
        !writable(queue.first, queue.count * sizeof(QueueEntry)) ||
        !writable(model.object + queueOffset + sizeof(void*), sizeof(void*))) return;
    if (direction) {
        std::swap(queue.first[row], queue.first[row + direction]);
    } else {
        auto* entry = queue.first + row;
        const auto remaining = queue.count - static_cast<std::size_t>(row) - 1;
        std::memmove(entry, entry + 1, remaining * sizeof(QueueEntry));
        write(model.object, queueOffset + sizeof(void*), queue.first + queue.count - 1);
    }
}

constexpr std::size_t justiceCasesOffset = 0x1388;
constexpr std::size_t selectedCaseOffset = 0x288, collapsedCasesOffset = 0x2fb;

struct JusticeNavigation {
    const void* game = nullptr;
    const Byte* owner = nullptr;
    const Byte* caseRecord = nullptr;
    const Byte* locationWindow = nullptr;
    const Byte* accusedWindow = nullptr;
    int row = -1;
};

JusticeNavigation justiceNavigation;

bool nativeJusticeCases(const Model& model)
{
    constexpr Byte court[]{0xe8, 0x16, 0x6a, 0x03, 0x00};
    constexpr Byte police[]{0xe8, 0x89, 0x05, 0x03, 0x00};
    constexpr Byte body[]{0x4c, 0x8b, 0xdc, 0x4d, 0x89, 0x4b, 0x20, 0x4d, 0x89, 0x43, 0x18, 0x49, 0x89,
                          0x53, 0x10, 0x55, 0x53, 0x41, 0x55};
    return ((model.type == 0x4b && bytesAt(model.host, 0x76e305, court)) ||
            (model.type == 0x49 && bytesAt(model.host, 0x774792, police))) &&
           bytesAt(model.host, 0x7a4d20, body) && model.host->readablePtr(model.window, collapsedCasesOffset + 1);
}

bool justiceCaseActionAllowed(const Model& model)
{
    return nativeJusticeCases(model) && model.canAct() && read<const void*>(model.window, 0x240) == model.object;
}

bool currentJusticeCase(const Model& model, int row, const Byte* record)
{
    if (!justiceCaseActionAllowed(model)) return false;
    const auto cases = span(model.host, model.object, justiceCasesOffset, 10000);
    return row >= 0 && static_cast<std::size_t>(row) < cases.count && cases.first[row] == record &&
        (cases.count == 1 || !read<Byte>(model.window, collapsedCasesOffset)) &&
        span(model.host, model.game, 0xd308, 1'000'000).contains(record) && model.host->readablePtr(record, 0x74);
}

const Byte* matchingJusticeWindow(const TsmHost* host, const Byte* window, const Byte* target, int family)
{
    return target && window && host->readablePtr(window, 0x24c) && !window[0] && !window[1] &&
           read<const Byte*>(window, 0x240) == target && read<int>(window, 0x248) == family &&
           !read<int>(window, 0x34) && !read<int>(window, 0x23c) ? window : nullptr;
}

void playJusticeClick(const Model& model)
{
    constexpr Byte sound[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x57};
    if (read<const void*>(model.game, 0xfda8) && bytesAt(model.host, 0x422e60, sound))
        reinterpret_cast<void (*)(void*, const char*, bool)>(model.host->exeBase + 0x422e60)(model.game, "gui_click", true);
}

void applyJusticeCaseClick(const Model& model, int row, const Byte* record)
{
    constexpr Byte select[]{0x89, 0x87, 0x88, 0x02, 0x00, 0x00};
    constexpr Byte navigate[]{0xe8, 0x1c, 0xed, 0xf7, 0xff};
    constexpr Byte accusedCall[]{0xe8, 0xd6, 0xec, 0xf7, 0xff};
    if (!currentJusticeCase(model, row, record) ||
        !bytesAt(model.host, 0x7a561c, select) || !bytesAt(model.host, 0x7a55cf, navigate) ||
        !bytesAt(model.host, 0x7a5615, accusedCall) || !bytesAt(model.host, openWindowRva, openSignature)) return;

    playJusticeClick(model);
    auto* window = const_cast<Byte*>(model.window);
    const auto* location = read<const Byte*>(record, 8);
    if (read<int>(window, selectedCaseOffset) != row || !location) {
        justiceNavigation = {};
        if (writable(window + selectedCaseOffset, sizeof(int))) write(window, selectedCaseOffset, row);
        return;
    }
    if (read<int>(record, 0x10) || !model.liveBuilding(location)) return;
    const auto* accused = read<const Byte*>(record, 0x18);
    const bool openAccused = (model.type == 0x4b || read<Byte>(model.game, 9)) && read<int>(record, 0x20) == 2 &&
        span(model.host, model.game, republicCitizens, 1'000'000).contains(accused) &&
        model.host->readablePtr(accused, 0x74c);
    const auto front = [&] { return static_cast<const Byte*>(native::frontWindow(model.game)); };

    model.openObject(location, 0);
    const auto* locationWindow = matchingJusticeWindow(model.host, front(), location, 0);
    const Byte* accusedWindow = nullptr;
    if (openAccused) {
        model.openObject(accused, 2);
        accusedWindow = matchingJusticeWindow(model.host, front(), accused, 2);
    }
    if (locationWindow)
        justiceNavigation = {model.game, model.window, record, locationWindow, accusedWindow, row};
}

bool nativeJusticeCancellation(const Model& model)
{
    constexpr Byte calls[]{0xe8, 0xa0, 0xc7, 0xac, 0xff, 0x49, 0x8b, 0xd4, 0x49, 0x8b, 0xcd, 0xe8,
                           0x85, 0xd6, 0xac, 0xff};
    constexpr Byte sourceCount[]{0x66, 0x41, 0xff, 0x84, 0x8e, 0xf8, 0x13, 0x00, 0x00};
    constexpr Byte effects[]{0x48, 0x89, 0x54, 0x24, 0x10, 0x41, 0x56, 0x48, 0x81, 0xec, 0x00, 0x01, 0x00, 0x00};
    constexpr Byte removal[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7c, 0x24, 0x20};
    return bytesAt(model.host, 0x7a5b9b, calls) && bytesAt(model.host, 0x7a5bc5, sourceCount) &&
        bytesAt(model.host, 0x272340, effects) && bytesAt(model.host, 0x273230, removal);
}

bool liveJusticeAssignments(const Model& model, const Byte* record)
{
    const auto assignments = span(model.host, record, 0x28, 10000);
    const auto families = span<int>(model.host, record, 0x40, 10000);
    if (!assignments.valid || !families.valid || assignments.count != families.count) return false;
    const auto vehicles = span(model.host, model.game, 0x128c8, 1'000'000);
    bool sourceAssigned = false;
    for (std::size_t i = 0; i < assignments.count; ++i) {
        const auto* assignment = assignments.first[i];
        if (families.first[i] == 0) {
            if (!model.liveBuilding(assignment) || !model.host->readablePtr(assignment, justiceCasesOffset + 16) ||
                !span(model.host, assignment, justiceCasesOffset, 10000).contains(record)) return false;
            sourceAssigned |= assignment == model.object;
        } else if (families.first[i] == 1 && (!vehicles.contains(assignment) ||
                   !model.host->readablePtr(assignment, 0x183c))) return false;
    }
    return sourceAssigned;
}

void cancelJusticeCase(const Model& model, int row, Byte* record)
{
    if (!currentJusticeCase(model, row, record) || !nativeJusticeCancellation(model) ||
        !liveJusticeAssignments(model, record)) return;
    const int severity = read<int>(record, 4), state = read<int>(record, 0x70);
    if (severity < 3 || severity > 5) return;
    auto* sourceCount = model.object + 0x13f8 + (severity - 3) * sizeof(std::uint32_t);
    if (!writable(sourceCount, sizeof(std::uint16_t))) return;
    const auto* location = read<const Byte*>(record, 8);
    if (location && (read<int>(record, 0x10) != 0 || !model.liveBuilding(location) ||
        !model.host->readablePtr(location, 0xbe0))) return;
    const auto* accused = read<const Byte*>(record, 0x18);
    const int accusedFamily = read<int>(record, 0x20);
    if (accusedFamily == 2 && (!span(model.host, model.game, republicCitizens, 1'000'000).contains(accused) ||
        !model.host->readablePtr(accused, 0x74c))) return;
    if (accused && accusedFamily == 0 && (!model.liveBuilding(accused) ||
        !model.host->readablePtr(accused, 0x1168))) return;

    Byte* cityCount = nullptr;
    Byte* worldCount = nullptr;
    if (state == 0 || state == 2 || state == 3) {
        const std::size_t counter = (state ? state - 1 : 0) * sizeof(std::uint32_t);
        worldCount = static_cast<Byte*>(model.game) + 0x116f8 + counter;
        if (!writable(worldCount, sizeof(std::uint32_t))) return;
        if (location) {
            const auto* city = read<const Byte*>(location, 0x108);
            if (city) {
                if (!model.host->readablePtr(city, 0x1c0)) return;
                auto* ledger = read<Byte*>(city, 0x1b8);
                if (!ledger || !writable(ledger + 0x330 + counter, sizeof(std::uint32_t))) return;
                cityCount = ledger + 0x330 + counter;
            }
        }
    }

    playJusticeClick(model);
    if (cityCount) write<std::uint32_t>(cityCount, 0, read<std::uint32_t>(cityCount, 0) + 1);
    if (worldCount) write<std::uint32_t>(worldCount, 0, read<std::uint32_t>(worldCount, 0) + 1);
    if (justiceNavigation.caseRecord == record) justiceNavigation = {};
    using ApplyEffects = void (*)(void*, Byte*, float);
    using RemoveCase = void (*)(void*, Byte*);
    reinterpret_cast<ApplyEffects>(model.host->exeBase + 0x272340)(model.game, record, 0.f);
    reinterpret_cast<RemoveCase>(model.host->exeBase + 0x273230)(model.game, record);
    // The native removal frees the record. The severity slot was resolved before dispatch.
    write<std::uint16_t>(sourceCount, 0, static_cast<std::uint16_t>(read<std::uint16_t>(sourceCount, 0) + 1u));
}

void justiceCases(const Model& model)
{
    const bool court = model.type == 0x4b;
    const auto cases = span(model.host, model.object, justiceCasesOffset, 10000);
    if (!cases.valid) return;
    ImGui::Text("Crime cases  %zu", cases.count);
    if (!cases.count) return;
    const bool nativeCases = nativeJusticeCases(model);
    auto* fold = const_cast<Byte*>(model.window) + collapsedCasesOffset;
    if (nativeCases && cases.count > 1) {
        const bool wasOpen = !*fold;
        ImGui::SetNextItemOpen(wasOpen, ImGuiCond_Always);
        const bool open = ImGui::CollapsingHeader("Case list");
        if (open != wasOpen && justiceCaseActionAllowed(model) && writable(fold, 1)) {
            write<Byte>(fold, 0, !open);
            playJusticeClick(model);
        }
    }
    if (nativeCases && cases.count > 1 && *fold) return;
    const int selected = nativeCases ? read<int>(model.window, selectedCaseOffset) : -1;
    const bool mayCancel = nativeCases && nativeJusticeCancellation(model) && model.canAct();
    const auto cancel = model.label(0x986, "Cancel assignment");
    const float cancelWidth = ImGui::CalcTextSize("×").x + 2.f * ImGui::GetStyle().FramePadding.x;
    int clickedRow = -1;
    const Byte* clickedCase = nullptr;
    int canceledRow = -1;
    Byte* canceledCase = nullptr;
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(cases.count));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const auto* record = cases.first[i];
            if (!record || !model.host->readablePtr(record, 0x74)) {
                ImGui::TextDisabled("Case unavailable");
                continue;
            }
            const auto* citizen = read<const Byte*>(record, 0x18);
            const auto* location = read<const Byte*>(record, 8);
            const int type = read<int>(record, 4);
            const int state = read<int>(record, 0x70);
            const int pending = court ? 3 : 2;
            const float progress = state < pending ? 0.f : state > pending ? 1.f : read<float>(record, 0x64);
            const int key = type >= 3 && type <= 5 ? 0x93c6 + (type - 3) * 5 : 0x93b4;
            auto caption = court ? citizenName(model, citizen) : model.label(key, "Crime case");
            if (caption.empty()) caption = model.label(key, "Crime case");
            if (std::isfinite(progress) && progress >= 0.f)
                caption += "   " + std::to_string(static_cast<int>(std::min(progress, 1.f) * 100.f)) + "%";
            caption += "###crime-case";
            ImGui::PushID(record);
            const float rowWidth = std::max(1.f, ImGui::GetContentRegionAvail().x -
                                           cancelWidth - ImGui::GetStyle().ItemSpacing.x);
            if (ImGui::Selectable(caption.c_str(), i == selected, 0, {rowWidth, 0.f})) {
                clickedRow = i;
                clickedCase = record;
            }
            if (!court) previewHoveredBuilding(model, location);
            if (live_ui::beginItemTooltip()) {
                if (!location) {
                    const auto missing = model.label(0x70db, "Location of the crime no longer exists");
                    ImGui::TextUnformatted(missing.c_str());
                } else if (model.liveBuilding(location)) {
                    const auto name = model.buildingName(location);
                    ImGui::Text("Location of crime  %s", name.c_str());
                }
                constexpr float limits[]{1800.f, 4200.f, 7200.f};
                const float age = read<float>(record, 0x5c);
                if (type >= 3 && type <= 5 && std::isfinite(age) && age >= 0.0f)
                    percent("Time limit elapsed", std::min(age / limits[type - 3], 1.f));
                ImGui::EndTooltip();
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(!mayCancel || type < 3 || type > 5);
            if (ImGui::SmallButton("×")) {
                canceledRow = i;
                canceledCase = const_cast<Byte*>(record);
            }
            ImGui::EndDisabled();
            review::nameItem(cancel.c_str());
            if (live_ui::beginItemTooltip()) {
                ImGui::TextUnformatted(cancel.c_str());
                ImGui::EndTooltip();
            }
            ImGui::PopID();
        }
    }
    if (canceledCase) cancelJusticeCase(model, canceledRow, canceledCase);
    else if (clickedCase) applyJusticeCaseClick(model, clickedRow, clickedCase);
}

void lawEnforcement(const Model& model)
{
    const bool court = model.type == 0x4b;
    ImGui::SeparatorText(court ? "Courthouse" : "Police station");
    constexpr Byte courtNotify[]{0x41, 0x88, 0x86, 0x70, 0x12, 0x00, 0x00};
    constexpr Byte policeNotify[]{0x41, 0x88, 0x87, 0x70, 0x12, 0x00, 0x00};
    if (court && bytesAt(model.host, 0x76da10, courtNotify))
        switchValue(model, "Notify when caseload is excessive", 0x1270);
    if (!court) {
        if (bytesAt(model.host, 0x7741f1, policeNotify))
            switchValue(model, "Notify when uninvestigated cases are excessive", 0x1270);
        serviceVehicles(model, "Police cars", 0xc70, "Parked police cars", FleetFilter::AssignedHere);
    }
    justiceCases(model);
}

void prison(const Model& model)
{
    ImGui::SeparatorText("Prison");
    constexpr Byte security[]{0xf3, 0x41, 0x0f, 0x10, 0x87, 0xd4, 0x13, 0x00, 0x00};
    if (bytesAt(model.host, 0x770e4e, security)) percent("Prison security", read<float>(model.object, 0x13d4));
    const auto inmates = span(model.host, model.object, 0xbd8, 10000);
    if (inmates.valid && model.host->readablePtr(model.definition, 0xa28)) {
        const auto capacity = std::int64_t(read<int>(model.definition, 0xa24)) * read<int>(model.definition, 0xa1c);
        if (capacity >= 0 && capacity <= 100000) ImGui::Text("Prisoners  %zu / %lld", inmates.count,
                                                            static_cast<long long>(capacity));
        citizenList(model, "Prisoner list", inmates, 0, inmates.count);
    }
    const int escapes = read<std::int16_t>(model.object, 0x13f8);
    const int previousEscapes = read<std::int16_t>(model.object, 0x13fa);
    if (escapes >= 0 && previousEscapes >= 0)
        ImGui::Text("Escapes this year / last year  %d / %d", escapes, previousEscapes);
    constexpr Byte goods[]{0x41, 0x88, 0x87, 0x6d, 0x12, 0x00, 0x00};
    constexpr Byte wardens[]{0x41, 0x88, 0x87, 0x70, 0x12, 0x00, 0x00};
    if (bytesAt(model.host, 0x770a7c, goods)) switchValue(model, "Notify if goods are missing", 0x126d);
    if (bytesAt(model.host, 0x770b22, wardens)) switchValue(model, "Notify when there are not enough wardens", 0x1270);
    threshold(model, "Warden loyalty above", 0x13d8);
}

void removeOfficeAssignment(const Model& model, const Byte* office, const Byte* site)
{
    constexpr Byte remove[]{0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
    if (!model.canAct() || !model.liveBuilding(office) || !model.liveBuilding(site) ||
        !model.host->readablePtr(office, officeTasksOffset + 16) ||
        !model.host->readablePtr(site, siteOfficeOffset + 16) ||
        !span(model.host, office, officeTasksOffset, 100000).contains(site) ||
        !span(model.host, site, siteOfficeOffset, 1000).contains(office) ||
        !bytesAt(model.host, 0x17acb0, remove)) return;
    reinterpret_cast<void (*)(void*, const void*, const void*)>(model.host->exeBase + 0x17acb0)(model.game, office, site);
}

const Byte* assignmentList(const Model& model, Span<const Byte*> assignments, const char* heading,
                           const char* targetName, const char* empty, Span<std::uint32_t> order = {},
                           bool mayRemove = true)
{
    ImGui::SeparatorText(heading);
    if (!assignments.valid) return nullptr;
    if (!assignments.count) {
        ImGui::TextDisabled("%s", empty);
        return nullptr;
    }
    ImGui::Text("%zu assigned", assignments.count);
    const Byte* remove = nullptr;
    int from = -1, to = -1;
    const bool mayReorder = order.count == assignments.count && order.valid;
    const bool actions = mayRemove || mayReorder;
    const auto& style = ImGui::GetStyle();
    const auto buttonWidth = [&](const char* label) { return ImGui::CalcTextSize(label).x + style.FramePadding.x * 2; };
    const float gap = style.ItemSpacing.x;
    const float actionWidth = (mayRemove ? buttonWidth("Unassign") : 0.f) +
                              (mayReorder ? buttonWidth("Up") + gap + buttonWidth("Down") : 0.f) +
                              (mayRemove && mayReorder ? gap : 0.f);
    auto stripe = style.Colors[ImGuiCol_Text];
    stripe.w = .15f;
    ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, stripe);
    ImGui::PushStyleVarY(ImGuiStyleVar_FramePadding, 0.f);
    if (ImGui::BeginTable(heading, actions ? 2 : 1, ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        if (actions) ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed, actionWidth);

        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(assignments.count));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto* target = assignments.first[i];
                const auto name = model.buildingName(target, targetName);
                ImGui::PushID(i);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const float idealWidth = buttonWidth(name.c_str());
                const float nameWidth = std::clamp(ImGui::GetContentRegionAvail().x, 1.f, std::max(1.f, idealWidth));
                const bool open = ImGui::Button(name.c_str(), {nameWidth, 0.f});
                previewHoveredBuilding(model, target);
                if (nameWidth < idealWidth) live_ui::itemTooltip("%s", name.c_str());
                if (open && model.canAct() && model.liveBuilding(target)) model.openObject(target, 0);
                if (actions) ImGui::TableNextColumn();
                if (mayReorder) {
                    ImGui::BeginDisabled(i == 0);
                    if (ImGui::Button("Up")) { from = i; to = i - 1; }
                    ImGui::EndDisabled();
                    ImGui::SameLine(0, gap);
                    ImGui::BeginDisabled(i + 1 == static_cast<int>(assignments.count));
                    if (ImGui::Button("Down")) { from = i; to = i + 1; }
                    ImGui::EndDisabled();
                    if (mayRemove) ImGui::SameLine(0, gap);
                }
                if (mayRemove && ImGui::Button("Unassign")) remove = target;
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (from >= 0 && to >= 0 && to < static_cast<int>(assignments.count) && model.canAct() &&
        writable(assignments.first, assignments.count * sizeof(void*)) &&
        writable(order.first, order.count * sizeof(std::uint32_t))) {
        std::swap(assignments.first[from], assignments.first[to]);
        std::swap(order.first[from], order.first[to]);
    }
    return remove;
}

void officeRadius(const Model& model, std::array<int, 4> distances)
{
    const int radius = read<int>(model.object, autoSearchOffset);
    if (radius < -1 || radius > 10000) return;
    std::string current = radius == -1 ? "Off" : std::to_string(radius) + " m";
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .35f);
    if (!live_ui::beginCombo("Auto-search distance", current.c_str())) {
        review::nameItem("Auto-search distance");
        previewProjectCoverage(model, radius);
        return;
    }
    const auto select = [&](int value, const char* name) {
        if (ImGui::Selectable(name, value == radius) && model.canAct() &&
            writable(model.object + autoSearchOffset, sizeof(int))) {
            write<int>(model.object, autoSearchOffset, value);
            write<const void*>(model.game, 0xcc28, nullptr);
        }
    };
    select(-1, "Off");
    for (const int distance : distances) {
        const auto label = std::to_string(distance) + " m";
        select(distance, label.c_str());
    }
    ImGui::EndCombo();
}

struct OfficeSource {
    const Byte* building;
    int role;
    int reserved;
};

static_assert(sizeof(OfficeSource) == 0x10);

int sourceRoleKey(int role)
{
    switch (role) {
    case 0x14: return 0x21f;
    case 0x15: return 0xc1d;
    case 0x16: return 0x22f;
    case 0x17: return 0x22a;
    case 0x18: return 0x22b;
    case 0x19: return 0x22c;
    case 0x1a: return 0x229;
    case 0x1b: return 0x22e;
    case 0x1c: return 0x100e;
    case 0x1d: return 0x233;
    default: return role >= 0 && role < 0x14 ? role + (role > 6 ? 0x603 : 0x604) : 0;
    }
}

void officeSources(const Model& model)
{
    const auto entries = span<OfficeSource>(model.host, model.object, 0xf78, 64);
    if (!entries.count) return;
    ImGui::SeparatorText("Source buildings");
    bool hasSource = false;
    for (std::size_t i = 0; i < entries.count; ++i) {
        auto& source = entries.first[i];
        hasSource = hasSource || source.building;
        const auto role = model.label(sourceRoleKey(source.role), "Source");
        ImGui::PushID(static_cast<int>(i));
        ImGui::TextUnformatted(role.c_str());
        if (source.building) {
            const auto name = model.buildingName(source.building, "Assigned source");
            const bool open = ImGui::SmallButton(name.c_str());
            previewHoveredBuilding(model, source.building);
            if (open && model.canAct() && model.liveBuilding(source.building))
                model.openObject(source.building, 0);
        }
        if (source.building) ImGui::SameLine();
        if (ImGui::SmallButton(source.building ? "Replace" : "Assign on map"))
            activateObjectTool(model, "building_addsource", false, static_cast<int>(i));
        if (source.building) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear") && model.canAct() && writable(&source.building, sizeof source.building))
                source.building = nullptr;
        }
        ImGui::PopID();
    }
    if (hasSource && ImGui::Button("Copy sources to another office"))
        activateObjectTool(model, "building_copysource", true);
}

void projectOffice(const Model& model)
{
    const bool farm = model.type == 9;
    const bool demolition = model.type == 0x6a;
    const bool rail = model.type == 0x1c;
    if (farm) {
        const float fertility = read<float>(model.object, 0xd70) - 1.f;
        constexpr Byte apply[]{0xf3, 0x0f, 0x11, 0x02, 0xe9, 0x7c, 0x6e, 0x86, 0xff};
        if (std::isfinite(fertility) && fertility >= 0.f && fertility <= 1.491f && bytesAt(model.host, 0x7deb5b, apply)) {
            int minimum = static_cast<int>(std::lround(fertility * 100));
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .35f);
            if (ImGui::SliderInt("Minimum fertility", &minimum, 0, 149, "%d%%", ImGuiSliderFlags_AlwaysClamp) &&
                model.canAct() && writable(model.object + 0xd70, sizeof(float)))
                write<float>(model.object, 0xd70, 1.f + minimum / 100.f);
        }
    } else {
        constexpr Byte haul[]{0x88, 0x86, 0x11, 0x0e, 0x00, 0x00};
        if ((model.type == 0xc || demolition) && bytesAt(model.host, 0x7b7823, haul))
            switchValue(model, "Deliver mechanisms only with trucks", 0xe11);
    }
    officeRadius(model, farm ? std::array{500, 1000, 1500, 2000} :
        rail ? std::array{1500, 3000, 4500, 5000} : std::array{1000, 2000, 3000, 3500});
    if (!farm) officeSources(model);
    serviceVehicles(model, farm ? "Farm mechanisms" : "Office vehicles");

    const auto projects = span(model.host, model.object, officeTasksOffset, 100000);
    const char* add = farm ? "Assign field on map" : demolition ? "Assign demolition on map" : "Assign construction on map";
    const char* key = farm ? "building_addfield" : demolition ? "building_adddemolition" : "building_addconstruction";
    if (ImGui::Button(add)) activateObjectTool(model, key, true);
    if (rail && read<int>(model.game, 0x5e0) >= 2 && ImGui::Button("Assign demolition on map"))
        activateObjectTool(model, "building_adddemolition", true);
    if (projects.count && ImGui::Button(farm ? "Copy fields to another farm" : "Copy assignments to another office"))
        activateObjectTool(model, "building_copyconstruction", true);
    const auto* site = assignmentList(model, projects, farm ? "Fields" : "Assigned projects",
                                     farm ? "Field" : "Project", "No assignments",
                                     span<std::uint32_t>(model.host, model.object, 0xfa8, 100000));
    if (site) removeOfficeAssignment(model, model.object, site);
}

void technicalServices(const Model& model)
{
    serviceVehicles(model, "Service vehicles");
    officeSources(model);
    constexpr Byte priorities[]{0xf3, 0x0f, 0x11, 0x86, 0xf4, 0x11, 0x00, 0x00};
    if (!bytesAt(model.host, 0x786e25, priorities)) return;
    ImGui::SeparatorText("Winter maintenance priority");
    constexpr struct { std::size_t offset; int key; const char* fallback; } roads[]{
        {0x11f4, 0x467, "Mud roads"}, {0x11f8, 0x468, "Gravel roads"}, {0x1210, 0x471, "Panel roads"},
        {0x11fc, 0x469, "Asphalt roads"}, {0x1200, 0x46a, "Asphalt roads with lamps"},
        {0x1204, 0x46b, "Trolley roads"}, {0x1214, 0x46f, "Roads with tram tracks"},
        {0x1208, 0x46c, "Bridges"}, {0x120c, 0x46d, "One-way roads"},
    };
    for (const auto& road : roads) {
        const float fraction = read<float>(model.object, road.offset);
        if (!std::isfinite(fraction) || fraction < 0.f || fraction > 1.f) continue;
        int value = static_cast<int>(std::lround(fraction * 100));
        const auto label = model.label(road.key, road.fallback);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .35f);
        if (ImGui::SliderInt(label.c_str(), &value, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp) && model.canAct() &&
            writable(model.object + road.offset, sizeof(float))) write<float>(model.object, road.offset, value / 100.f);
    }
    if (ImGui::Button("Copy priorities to another office")) activateObjectTool(model, "building_copyweights", true);
}

void repairOffice(const Model& model)
{
    serviceVehicles(model, "Repair vehicles");
    drawVehicleRepairOfficeJobs(model.host, model.game, model.window, model.object, model.canAct());
    officeRadius(model, {1000, 2000, 3000, 3500});
    const auto destinations = span(model.host, model.object, 0x1008, 100000);
    assignmentList(model, destinations, "Buildings covered", "Building", "No buildings covered", {}, false);

    constexpr Byte apply[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0xda, 0x00, 0x00, 0x00, 0x53};
    using RepairJob = std::array<Byte, 0x48>;
    const int maximum = read<int>(model.definition, 0xa1c);
    int workers = read<int>(model.object, 0xdf0);
    if (maximum > 0 && maximum <= 32767 && workers >= 0 && workers <= maximum &&
        bytesAt(model.host, 0x1c53e0, apply) && span<RepairJob>(model.host, model.object, 0xff0, 10000).valid) {
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .35f);
        if (ImGui::SliderInt("Workers per repair vehicle", &workers, 0, maximum, "%d", ImGuiSliderFlags_AlwaysClamp) &&
            model.canAct() && writable(model.object + 0xdf0, sizeof(int))) {
            write<int>(model.object, 0xdf0, workers);
            reinterpret_cast<void (*)(void*, void*)>(model.host->exeBase + 0x1c53e0)(model.game, model.object);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) live_ui::tooltip("0 uses each vehicle's capacity.");
    }

    constexpr Byte toggle[]{0x4c, 0x8b, 0xd2, 0x48, 0x85, 0xd2, 0x0f, 0x84, 0xdc, 0x00, 0x00, 0x00};
    constexpr Byte enforce[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0xf0, 0x00, 0x00, 0x00};
    if (read<Byte>(model.definition, 0x95b) || !bytesAt(model.host, 0x1c72b0, toggle) ||
        !bytesAt(model.host, 0x1c7470, enforce)) return;
    ImGui::SeparatorText("Allowed vehicle types");
    constexpr int classes[]{0x6a4, 0x6a5, 0x6a7, 0x6a8, 0x6e8, 0x9d21, 0x9d2a, 0x9b70};
    for (unsigned index = 0; index < std::size(classes); ++index) {
        const auto label = model.label(classes[index]);
        if (label.empty()) continue;
        bool allowed = !(read<Byte>(model.object, 0x11bd) & (1u << index));
        if (stockCheckbox(model.host, model.game, label.c_str(), &allowed) && model.canAct() && writable(model.object + 0x11bd, 1)) {
            reinterpret_cast<void (*)(void*, void*, unsigned, bool)>(model.host->exeBase + 0x1c72b0)
                (model.game, model.object, index, allowed);
            reinterpret_cast<void (*)(void*, void*, unsigned)>(model.host->exeBase + 0x1c7470)(model.game, model.object, index);
        }
    }
}

bool maintenanceAvailable(const Model& model)
{
    return read<int>(model.game, 0x5e4) > 0 && read<Byte>(model.object, 0xeb2);
}

bool activeRepair(const Model& model)
{
    constexpr Byte runningSignature[]{0x83, 0xb9, 0xe4, 0x05, 0x00, 0x00, 0x00, 0x4c, 0x8b, 0xc2, 0x7e, 0x5f};
    using Phase = std::array<Byte, 0x21b8>;
    return maintenanceAvailable(model) && span<Phase>(model.host, model.object, 0x610, 4096).valid &&
        bytesAt(model.host, 0x1c2a40, runningSignature) &&
        reinterpret_cast<bool (*)(void*, const void*)>(model.host->exeBase + 0x1c2a40)(model.game, model.object);
}

void maintenance(const Model& model)
{
    ImGui::SeparatorText("Wear and tear");
    const double wear = read<double>(model.object, 0xec8);
    percent("Building wear", wear);
    constexpr Byte machineWearSignature[]{0x0f, 0x57, 0xdb, 0x48, 0x85, 0xd2, 0x74, 0x5f, 0x48, 0x8b, 0x82};
    float machineWear = -1;
    if (read<Byte>(model.definition, 0xa01) && read<float>(model.definition, 0xa08) > 0 &&
        bytesAt(model.host, 0x1c31b0, machineWearSignature)) {
        machineWear = reinterpret_cast<float (*)(void*, const void*)>(model.host->exeBase + 0x1c31b0)(model.game, model.object);
        percent("Machine wear", machineWear);
    }
    constexpr Byte startSignature[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x50, 0x10, 0x48, 0x89, 0x48, 0x08};
    if (!bytesAt(model.host, 0x1c1a50, startSignature)) return;
    if (activeRepair(model)) {
        if (ImGui::Button("Open reconstruction window") && model.canAct())
            model.openObject(model.object, 0, 2, 0, 0x21);
        return;
    }
    using Start = void (*)(void*, void*, unsigned, bool);
    const auto start = reinterpret_cast<Start>(model.host->exeBase + 0x1c1a50);
    ImGui::BeginDisabled(!std::isfinite(wear) || wear <= .2 || wear > 1.0);
    if (ImGui::Button("Start reconstruction") && model.canAct()) start(model.game, model.object, 0, true);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled) &&
        std::isfinite(wear) && wear <= .2) tooltip("Reconstruction is available above 20%% building wear.");
    ImGui::EndDisabled();
    if (machineWear > .2f && machineWear <= 1.0f) {
        ImGui::SameLine();
        if (ImGui::Button("Replace machines") && model.canAct()) start(model.game, model.object, 1, true);
    }
}

bool projectOfficeType(int type)
{
    return type == 9 || type == 0xc || type == 0x1c || type == 0x6a;
}

bool demolitionSite(const Model& model)
{
    return model.object && read<Byte>(model.object, 0xea8) && read<int>(model.game, 0x5e0) >= 2;
}

bool siteAssignments(const Model& model)
{
    if (!model.object) return false;
    const auto* network = read<const Byte*>(model.object, 0x5d0);
    if (network && (!model.host->readablePtr(network, 0x130) || read<unsigned>(network, 0x12c) - 1u < 2)) return false;
    const bool demolition = demolitionSite(model);
    const float progress = read<float>(model.object, 0x604);
    if (!demolition && (read<Byte>(model.object, 0xea8) || (!network && !(progress < 1.f) && !activeRepair(model)))) return false;

    constexpr Byte openAssignment[]{0x4c, 0x8b, 0x86, 0x40, 0x02, 0x00, 0x00, 0x45, 0x33, 0xc9};
    if (bytesAt(model.host, 0x7a451f, openAssignment) &&
        ImGui::Button(demolition ? "Manage demolition offices" : "Manage construction offices") && model.canAct())
        model.openObject(model.object, 0, 4, demolition ? 0xe : 8);

    const auto offices = span(model.host, model.object, siteOfficeOffset, 1000);
    const auto* office = assignmentList(model, offices, demolition ? "Assigned demolition offices" : "Assigned construction offices",
                                        "Office", "No offices assigned");
    if (office) removeOfficeAssignment(model, office, model.object);
    return true;
}

bool hasPowerConnectionPriorities(const Model& model)
{
    return model.type == 0x13 && model.subtype == 0x28;
}

bool foreignPowerAvailable(const Model& model)
{
    constexpr Byte body[]{0x4c, 0x8b, 0xdc, 0x55, 0x56, 0x41, 0x56, 0x41, 0x57, 0x49, 0x8d, 0xab, 0x98, 0xf7};
    return (model.type == 0x1f || model.type == 0x20) && bytesAt(model.host, 0x74f410, body) &&
           bytesAt(model.host, 0x1d5130, buildingPowerProblem) &&
           model.host->readablePtr(model.object, 0x9f0);
}

void foreignPowerConnection(const Model& model)
{
    using StorageSlot = std::array<Byte, 0xe0>;
    const auto storages = span<StorageSlot>(model.host, model.object, 0x970, 64);
    if (!storages.valid || !storages.count) return;
    auto* compartment = storages.first[0].data();
    const int exportMode = read<int>(model.object, 0x9ec);
    const int importMode = read<int>(model.object, 0x9e8);
    const bool importing = importMode != 0;
    const bool exporting = exportMode != 0;
    const float fraction = std::clamp(read<float>(compartment, 0x80), 0.f, 1.f);
    const float maxWattage = read<float>(compartment, 0x8c);

    ImGui::SeparatorText("Foreign power connection");
    const bool noPower = exporting &&
        reinterpret_cast<bool (*)(void*, const void*)>(model.host->exeBase + 0x1d5130)(model.game, model.object);
    if (noPower) {
        const auto text = model.label(0x95a, "Building is without power supply");
        ImGui::TextColored({.74f, .18f, .13f, 1.f}, "%s", text.c_str());
        review::nameHoverRegion(text.c_str());
    }
    if (fraction <= 0.f) {
        const auto text = model.label(importing ? 0x864 : 0x863,
                                      importing ? "Max. amount of energy to purchase is set to 0 MW"
                                                : "Max. amount of energy to sell is set to 0 MW");
        ImGui::TextColored({.74f, .18f, .13f, 1.f}, "%s", text.c_str());
        review::nameHoverRegion(text.c_str());
    }

    const int tutorialStep = read<int>(model.game, 0x13230);
    const auto* tutorialActor = read<const void*>(model.game, 0x133f0);
    const auto* tutorialTask = static_cast<const char*>(model.game) + 0x13400;
    const bool tutorialExport = tutorialStep >= 0 && tutorialActor == model.object &&
                                std::strncmp(tutorialTask, "ExportEnergy", 13) == 0;
    const bool tutorialImport = tutorialStep >= 0 && tutorialActor == model.object &&
                                std::strncmp(tutorialTask, "ImportEnergy", 13) == 0;

    const auto modeButton = [&](const char* label, bool active, bool allowed) {
        ImGui::BeginDisabled(!model.canAct() || !allowed);
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        const bool clicked = ImGui::Button(label);
        if (active) ImGui::PopStyleColor();
        review::nameItem(label);
        ImGui::EndDisabled();
        return clicked;
    };
    const auto exportLabel = model.label(0x49b, "Export (sell) mode");
    const auto importLabel = model.label(0x49a, "Import (purchase) mode");
    if (modeButton(exportLabel.c_str(), exporting, (tutorialStep < 0 || tutorialExport) && (exporting || importing))) {
        if (!exporting && writable(model.object + 0x9e8, 2 * sizeof(int))) {
            write(model.object, 0x9ec, importMode);
            write(model.object, 0x9e8, 0);
            if (tutorialExport && fraction > 0.75f && writable(static_cast<Byte*>(model.game) + 0x13709, 1))
                write<Byte>(model.game, 0x13709, 1);
        }
    }
    ImGui::SameLine();
    if (modeButton(importLabel.c_str(), importing, (tutorialStep < 0 || tutorialImport) && (exporting || importing))) {
        if (!importing && writable(model.object + 0x9e8, 2 * sizeof(int))) {
            write(model.object, 0x9e8, exportMode);
            write(model.object, 0x9ec, 0);
            if (tutorialImport && fraction > 0.75f && writable(static_cast<Byte*>(model.game) + 0x13709, 1))
                write<Byte>(model.game, 0x13709, 1);
        }
    }

    const auto* electricity = read<const Byte*>(model.game, 0xc370);
    if (electricity && model.host->readablePtr(electricity, 0x68)) {
        const bool rub = importing ? (importMode == 4) : (exportMode == 4);
        const float price = importing ? read<float>(electricity, rub ? 0x5c : 0x58)
                                      : read<float>(electricity, rub ? 0x64 : 0x60);
        if (std::isfinite(price)) {
            const auto priceLabel = model.label(importing ? 0x860 : 0x85f,
                                                importing ? "purchase price per 1 MWh" : "selling price per 1 MWh");
            ImGui::TextWrapped("%s: %.2f %s", priceLabel.c_str(), double(price), rub ? "RUB" : "USD");
        }
    }

    const auto amountLabel = model.label(importing ? 0x862 : 0x861,
                                         importing ? "Max. amount (wattage) of energy to purchase"
                                                   : "Max. amount (wattage) of energy to sell");
    const int percent = static_cast<int>(std::lround(fraction * 100.f));
    const float currentMw = std::isfinite(maxWattage) ? maxWattage * fraction : 0.f;
    ImGui::TextWrapped("%s: %d%% (%.2f MW)", amountLabel.c_str(), percent, double(currentMw));

    const bool canDecrease = model.canAct() && tutorialStep < 0 && fraction > 0.f && writable(compartment + 0x80, sizeof(float));
    const bool canIncrease = model.canAct() && (tutorialStep < 0 || tutorialExport || tutorialImport) &&
                             fraction < 1.f && writable(compartment + 0x80, sizeof(float));
    ImGui::BeginDisabled(!canDecrease);
    if (ImGui::Button("-10%##power-step")) {
        float next = fraction - 0.1f;
        if (next < 0.1f) next = 0.f;
        write(compartment, 0x80, next);
    }
    review::nameItem("Decrease power transfer limit");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!canIncrease);
    if (ImGui::Button("+10%##power-step")) {
        float next = fraction + 0.1f;
        if (next > 0.9f) next = 1.f;
        write(compartment, 0x80, next);
        if (next > 0.75f && ((tutorialExport && !importing) || (tutorialImport && !exporting)) &&
            writable(static_cast<Byte*>(model.game) + 0x13709, 1))
            write<Byte>(model.game, 0x13709, 1);
    }
    review::nameItem("Increase power transfer limit");
    ImGui::EndDisabled();
}

bool foreignPipelineAvailable(const Model& model)
{
    constexpr Byte body[]{0x4c, 0x8b, 0xdc, 0x55, 0x56, 0x57, 0x41, 0x56, 0x48, 0x8d, 0x6c, 0x24, 0x98, 0x48};
    constexpr Byte toExport[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7c, 0x24};
    constexpr Byte toImport[]{0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x8b, 0x8a};
    constexpr Byte lookup[]{0x40, 0x55, 0x57, 0x41, 0x56, 0x48, 0x8b, 0xec, 0x48, 0x83, 0xec, 0x40, 0x48, 0xc7};
    return model.type == 0x6b && bytesAt(model.host, 0x750990, body) &&
           bytesAt(model.host, 0x1d0c40, toExport) && bytesAt(model.host, 0x1d0d50, toImport) &&
           bytesAt(model.host, 0x2c6380, lookup) && model.host->readablePtr(model.object, 0x133d);
}

void foreignPipelineConnection(const Model& model)
{
    const int exportMode = read<int>(model.object, 0x9ec);
    const int importMode = read<int>(model.object, 0x9e8);
    const bool importing = importMode != 0;
    const bool exporting = exportMode != 0;
    const auto selected = std::min<unsigned>(read<Byte>(model.object, 0x133c), 3u);

    using Lookup = const Byte* (*)(void*, const char*);
    const auto lookup = reinterpret_cast<Lookup>(model.host->exeBase + 0x2c6380);
    const std::array<const Byte*, 4> resources{
        lookup(model.game, "oil"),
        lookup(model.game, "bitumen"),
        read<const Byte*>(model.game, 0xc380),
        read<const Byte*>(model.game, 0xc3d0),
    };
    using Refresh = void (*)(void*, void*);
    const auto refreshExport = reinterpret_cast<Refresh>(model.host->exeBase + 0x1d0c40);
    const auto refreshImport = reinterpret_cast<Refresh>(model.host->exeBase + 0x1d0d50);

    ImGui::SeparatorText("Foreign pipeline connection");
    const auto modeButton = [&](const char* label, bool active) {
        ImGui::BeginDisabled(!model.canAct() || (!exporting && !importing));
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        const bool clicked = ImGui::Button(label);
        if (active) ImGui::PopStyleColor();
        review::nameItem(label);
        ImGui::EndDisabled();
        return clicked;
    };
    const auto exportLabel = model.label(0x49b, "Export (sell) mode");
    const auto importLabel = model.label(0x49a, "Import (purchase) mode");
    if (modeButton(exportLabel.c_str(), exporting) && !exporting && writable(model.object + 0x9e8, 2 * sizeof(int))) {
        write(model.object, 0x9ec, importMode);
        write(model.object, 0x9e8, 0);
        refreshExport(model.game, model.object);
    }
    ImGui::SameLine();
    if (modeButton(importLabel.c_str(), importing) && !importing && writable(model.object + 0x9e8, 2 * sizeof(int))) {
        write(model.object, 0x9e8, exportMode);
        write(model.object, 0x9ec, 0);
        refreshImport(model.game, model.object);
    }

    const Byte* activeResource = resources[selected];
    if (!importing) {
        using StorageSlot = std::array<Byte, 0xe0>;
        const auto storages = span<StorageSlot>(model.host, model.object, 0x970, 64);
        const Byte* detected = nullptr;
        for (std::size_t i = storages.count; !detected && i-- > 0;) {
            using CargoRow = std::array<Byte, 0x10>;
            const auto cargo = span<CargoRow>(model.host, storages.first[i].data(), 0, 256);
            for (std::size_t j = cargo.count; !detected && j-- > 0;) {
                const float amount = read<float>(cargo.first[j].data(), 8);
                const auto* res = read<const Byte*>(cargo.first[j].data(), 0);
                if (std::isfinite(amount) && amount > 0.f && res && model.host->readablePtr(res, 0x68))
                    detected = res;
            }
        }
        if (detected) activeResource = detected;
    }
    if (activeResource && model.host->readablePtr(activeResource, 0x68)) {
        const bool rub = importing ? (importMode == 4) : (exportMode == 4);
        const float price = importing ? read<float>(activeResource, rub ? 0x5c : 0x58)
                                      : read<float>(activeResource, rub ? 0x64 : 0x60);
        const auto resourceName = model.label(read<int>(activeResource, 0x40), "Resource");
        const auto priceLabel = model.label(0x851, "price per 1t");
        if (std::isfinite(price))
            ImGui::TextWrapped("%s  ·  %s: %.2f %s", resourceName.c_str(), priceLabel.c_str(),
                               double(price), rub ? "RUB" : "USD");
    }

    if (importing) {
        ImGui::Spacing();
        const float iconSize = ImGui::GetTextLineHeight();
        for (unsigned i = 0; i < 3; ++i) {
            const auto* res = resources[i];
            if (!res || !model.host->readablePtr(res, 0x50)) continue;
            if (i) ImGui::SameLine();
            ImGui::PushID(static_cast<int>(i));
            const auto name = model.label(read<int>(res, 0x40), i == 0 ? "Oil" : i == 1 ? "Bitumen" : "Fuel");
            const bool active = selected == i;
            ImGui::BeginDisabled(!model.canAct());
            if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            const auto icon = managedSprite(model.host, read<const void*>(res, 0x48));
            bool clicked = false;
            if (icon.image) {
                clicked = ImGui::ImageButton("##pipe-res", icon.image, {iconSize, iconSize}, icon.min, icon.max);
                itemTooltip("%s", name.c_str());
            } else {
                clicked = ImGui::Button(name.c_str());
            }
            if (active) ImGui::PopStyleColor();
            review::nameItem(name.c_str());
            ImGui::EndDisabled();
            if (clicked && writable(model.object + 0x133c, 1)) {
                write<Byte>(model.object, 0x133c, static_cast<Byte>(i));
                if (exporting) refreshExport(model.game, model.object);
                else if (importing) refreshImport(model.game, model.object);
            }
            ImGui::PopID();
        }
    }
}

bool pollutionStationAvailable(const Model& model)
{
    constexpr Byte body[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d};
    return model.type == 0x24 && model.host->readablePtr(model.object, 0x1364) &&
           bytesAt(model.host, 0x756380, body) && bytesAt(model.host, 0x1d5130, buildingPowerProblem);
}

void pollutionStation(const Model& model)
{
    constexpr Byte lookupTool[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7c, 0x24, 0x18, 0x4c};
    using BuildingProblem = bool (*)(void*, const void*);
    using ToolLookup = void* (*)(void*, const char*);
    const bool noPower = reinterpret_cast<BuildingProblem>(model.host->exeBase + 0x1d5130)(model.game, model.object);
    const auto viewLabel = model.label(0x18a8, "View actual pollution");
    const auto powerWarning = model.label(0x95a, "Building is without power supply");

    ImGui::SeparatorText(model.label(0x52d0, "Pollution statistics").c_str());
    ImGui::BeginDisabled(noPower);
    ImGui::Button(viewLabel.c_str());
    review::nameItem(viewLabel.c_str());
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (noPower) {
            itemTooltip("%s", powerWarning.c_str());
        } else if (model.canAct() && writable(static_cast<Byte*>(model.game) + 0x12180, sizeof(void*))) {
            write<const void*>(model.game, 0x12180, model.object);
        }
    }

    if (read<int>(model.game, 0x5d8) > 0 && bytesAt(model.host, 0x03d8d0, lookupTool)) {
        ImGui::SameLine();
        const auto dosimeterLabel = model.label(0x18b8, "Dosimeter");
        const auto icon = managedSprite(model.host, read<const void*>(model.game, 0xbd00));
        const float side = ImGui::GetFrameHeight();
        ImGui::BeginDisabled(!model.canAct());
        const bool clicked = icon.image
            ? ImGui::ImageButton("##dosimeter", icon.image, {side, side}, icon.min, icon.max)
            : ImGui::Button(dosimeterLabel.c_str());
        review::nameItem(dosimeterLabel.c_str());
        itemTooltip("%s", dosimeterLabel.c_str());
        ImGui::EndDisabled();
        if (clicked && writable(static_cast<Byte*>(model.game) + activeToolOffset, sizeof(void*))) {
            if (void* tool = reinterpret_cast<ToolLookup>(model.host->exeBase + 0x03d8d0)(model.game, "dozimeter"))
                write<void*>(model.game, activeToolOffset, tool);
        }
    }

    bool notify = read<Byte>(model.object, 0xdfc) != 0;
    const auto notifyLabel = model.label(0x52d6, "Notify if above");
    ImGui::BeginDisabled(!model.canAct());
    if (stockCheckbox(model.host, model.game, notifyLabel.c_str(), &notify) && writable(model.object + 0xdfc, 1))
        write<Byte>(model.object, 0xdfc, Byte(notify));
    ImGui::EndDisabled();

    const auto unit = model.label(0x52d7, "Sv/h");
    const auto thresholdRow = [&](const char* id, const std::string& label, float current, const char* suffix,
                                  std::size_t thresholdOffset) {
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label.c_str());
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        if (std::isfinite(current)) ImGui::Text("%.0f%s", double(current), suffix);
        else ImGui::TextUnformatted("—");
        ImGui::TableNextColumn();
        float limit = read<float>(model.object, thresholdOffset);
        if (!std::isfinite(limit)) limit = 0.f;
        ImGui::PushID(id);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        ImGui::BeginDisabled(!model.canAct());
        if (ImGui::InputFloat("##limit", &limit, 0.f, 0.f, "%.0f") && writable(model.object + thresholdOffset, sizeof(float))) {
            limit = std::max(0.f, limit);
            write<float>(model.object, thresholdOffset, limit);
        }
        review::nameItem((label + " threshold").c_str());
        ImGui::EndDisabled();
        ImGui::SameLine(0, 4);
        ImGui::TextUnformatted(suffix);
        ImGui::PopID();
    };

    if (ImGui::BeginTable("pollution-readings", 3, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Metric", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Current", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Notify", ImGuiTableColumnFlags_WidthFixed);
        thresholdRow("max-pol", model.label(0x52d1, "Maximum pollution"), read<float>(model.object, 0x1354), "%", 0xe30);
        thresholdRow("avg-pol", model.label(0x52d2, "Average pollution"), read<float>(model.object, 0x1358), "%", 0xe34);
        ImGui::EndTable();
    }

    ImGui::SeparatorText(model.label(0x52d3, "Radiation statistics").c_str());
    const std::string radSuffix = " " + unit;
    if (ImGui::BeginTable("radiation-readings", 3, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Metric", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Current", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Notify", ImGuiTableColumnFlags_WidthFixed);
        thresholdRow("max-rad", model.label(0x52d4, "Maximum radiation"), read<float>(model.object, 0x135c),
                     radSuffix.c_str(), 0xe38);
        thresholdRow("avg-rad", model.label(0x52d5, "Average radiation"), read<float>(model.object, 0x1360),
                     radSuffix.c_str(), 0xe3c);
        ImGui::EndTable();
    }
}

constexpr Byte storedVehicleCountCode[]{0x48, 0x83, 0xec, 0x08, 0x45, 0x33, 0xc0, 0x4c, 0x8b, 0xca, 0x48, 0x85, 0xd2, 0x0f};

bool customsHouseAvailable(const Model& model)
{
    constexpr Byte body[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
    return model.type == 0x14 && model.definition && model.host->readablePtr(model.definition, 0x3b8) &&
           bytesAt(model.host, 0x751860, body);
}

void customsHouseWarnings(const Model& model, std::string& warnings)
{
    constexpr Byte warningFn[]{0x48, 0x89, 0x5c, 0x24, 0x18, 0x56, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x60};
    using CustomsCheck = void (*)(void*, const void*, float*, float*);
    const int side = read<int>(model.object, 0x9ec);
    const bool usd = side == 3;
    float epidemic = -1.f;
    float tripRating = -1.f;
    if (bytesAt(model.host, 0x19ddb0, warningFn))
        reinterpret_cast<CustomsCheck>(model.host->exeBase + 0x19ddb0)(model.game, model.object, &epidemic, &tripRating);

    bool needsVisa = false;
    if (read<Byte>(model.game, 0x1450b)) {
        if ((side == 4 && !read<Byte>(model.game, 0x11808)) || (usd && !read<Byte>(model.game, 0x11807)))
            needsVisa = true;
    }
    if (needsVisa) appendWarning(warnings, model.label(0x9303, "Need research to issue visa for tourists"));
    if (tripRating >= 0.f && !needsVisa) {
        char buf[128]{};
        std::snprintf(buf, sizeof buf, "%s (%.1f %s)",
                      model.label(0x92fe, "Small amount of tourists due to low trip rating").c_str(),
                      double(tripRating), model.label(0x9300, "stars").c_str());
        appendWarning(warnings, buf);
    }
    if (epidemic >= 0.f) appendWarning(warnings, model.label(0x92ff, "Small amount of tourists due to epidemic"));
    if ((!usd && !read<Byte>(model.game, 0x13739)) || (usd && !read<Byte>(model.game, 0x13741)))
        appendWarning(warnings, model.label(0x9093, "You can't purchase resources now"));
}

bool customsResourceVisible(const Model& model, const Byte* res)
{
    if (!res || !model.host->readablePtr(res, 0xd0)) return false;
    const int kind = read<int>(res, 0x44);
    if (((static_cast<unsigned>(kind + 4) & 0xfffffffcu) == 0) && kind != -2) return false;
    if (read<Byte>(res, 0xc9) == 1 && !read<Byte>(model.host->exeBase, 0x9e083c)) return false;
    const auto* game = static_cast<const Byte*>(model.game);
    if ((res == read<const Byte*>(game, 0xc430) || res == read<const Byte*>(game, 0xc428)) &&
        read<int>(game, 0x5dc) == 0)
        return false;
    if (read<int>(game, 0x5e0) == 0) {
        constexpr std::size_t wasteOffsets[]{0xc458, 0xc488, 0xc490, 0xc4a0};
        for (const auto off : wasteOffsets) {
            if (res == read<const Byte*>(game, off)) return false;
        }
    }
    return true;
}

void customsHouse(const Model& model)
{
    const int side = read<int>(model.object, 0x9ec);
    const bool usd = side == 3;
    const auto flag = managedSprite(model.host, read<const void*>(model.game, usd ? 0xb320 : 0xb328));
    const auto notice = usd ? model.label(0x857, "All resources delivered to this customs house will be sold for dollars")
                            : model.label(0x858, "All resources delivered to this customs house will be sold for rubles");
    ImGui::SeparatorText(usd ? "NATO border (USD)" : "Soviet border (RUB)");
    if (flag.image) {
        const float iconSide = ImGui::GetTextLineHeight() * 2.0f;
        ImGui::Image(flag.image, {iconSide, iconSide}, flag.min, flag.max);
        ImGui::SameLine();
    }
    ImGui::TextWrapped("%s", notice.c_str());

    if (bytesAt(model.host, 0x1628e0, storedVehicleCountCode)) {
        using VehicleCount = int (*)(void*, const void*);
        const int purchased = reinterpret_cast<VehicleCount>(model.host->exeBase + 0x1628e0)(model.game, model.object);
        ImGui::Text("%s: %d", model.label(0x4e2d, "Purchased vehicles").c_str(), purchased);
    }

    // Collect deduplicated tradable resources from definition storage slots (def+0x3a8, stride 0xe0).
    const auto defStoresBegin = read<std::uintptr_t>(model.definition, 0x3a8);
    const auto defStoresEnd = read<std::uintptr_t>(model.definition, 0x3b0);
    if (defStoresBegin && defStoresEnd > defStoresBegin && (defStoresEnd - defStoresBegin) % 0xe0 == 0 &&
        (defStoresEnd - defStoresBegin) / 0xe0 <= 128) {
        std::vector<const Byte*> resources;
        const std::size_t storeCount = (defStoresEnd - defStoresBegin) / 0xe0;
        for (std::size_t i = 0; i < storeCount; ++i) {
            const auto* slot = reinterpret_cast<const Byte*>(defStoresBegin + i * 0xe0);
            if (!model.host->readablePtr(slot, 0x10)) break;
            const auto itemsBegin = read<std::uintptr_t>(slot, 0);
            const auto itemsEnd = read<std::uintptr_t>(slot, 8);
            if (!itemsBegin || itemsEnd <= itemsBegin || (itemsEnd - itemsBegin) % 0x10 != 0 ||
                (itemsEnd - itemsBegin) / 0x10 > 256) continue;
            const std::size_t itemCount = (itemsEnd - itemsBegin) / 0x10;
            for (std::size_t j = 0; j < itemCount; ++j) {
                const auto* entry = reinterpret_cast<const Byte*>(itemsBegin + j * 0x10);
                if (!model.host->readablePtr(entry, 0x10)) break;
                const auto* res = read<const Byte*>(entry, 0);
                if (!customsResourceVisible(model, res)) continue;
                if (std::find(resources.begin(), resources.end(), res) == resources.end())
                    resources.push_back(res);
            }
        }
        if (!resources.empty() && ImGui::CollapsingHeader("Border trade prices (per 1t)")) {
            const char* cur = usd ? "USD" : "RUB";
            if (ImGui::BeginTable("customs-prices", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("Resource", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn(model.label(0x7e0, "Export").c_str(), ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn(model.label(0x7df, "Import").c_str(), ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableHeadersRow();
                const float iconSide = ImGui::GetTextLineHeight();
                for (const auto* res : resources) {
                    const auto name = model.label(read<int>(res, 0x40), "Resource");
                    const float sellPrice = read<float>(res, usd ? 0x60 : 0x64);
                    const float buyPrice = read<float>(res, usd ? 0x58 : 0x5c);
                    ImGui::TableNextColumn();
                    const auto icon = managedSprite(model.host, read<const void*>(res, 0x48));
                    if (icon.image) {
                        ImGui::Image(icon.image, {iconSide, iconSide}, icon.min, icon.max);
                        ImGui::SameLine(0, 4);
                    }
                    ImGui::TextUnformatted(name.c_str());
                    ImGui::TableNextColumn();
                    if (std::isfinite(sellPrice)) ImGui::Text("%.2f %s", double(sellPrice), cur);
                    else ImGui::TextUnformatted("—");
                    ImGui::TableNextColumn();
                    if (std::isfinite(buyPrice)) ImGui::Text("%.2f %s", double(buyPrice), cur);
                    else ImGui::TextUnformatted("—");
                }
                ImGui::EndTable();
            }
        }
    }
}

bool animalVehicleStorageAvailable(const Model& model)
{
    constexpr Byte body[]{0x4c, 0x8b, 0xdc, 0x55, 0x56, 0x41, 0x55, 0x41, 0x57, 0x49, 0x8d, 0xab, 0xc8, 0xf7};
    return model.type == 5 && model.subtype == 0x1d && model.definition &&
           model.host->readablePtr(model.definition, 0x95c) &&
           bytesAt(model.host, 0x752e20, body) &&
           bytesAt(model.host, 0x1628e0, storedVehicleCountCode);
}

void animalVehicleStorage(const Model& model)
{
    constexpr Byte capacityCode[]{0x4c, 0x89, 0x44, 0x24, 0x18, 0x55, 0x41, 0x55, 0x48, 0x81, 0xec, 0x88, 0x00, 0x00};
    using VehicleCount = int (*)(void*, const void*);
    using PastureCapacity = int (*)(void*, const void*, int*);
    const bool pasture = read<Byte>(model.definition, 0x95b) != 0;
    const int count = reinterpret_cast<VehicleCount>(model.host->exeBase + 0x1628e0)(model.game, model.object);
    if (pasture && bytesAt(model.host, 0x2c7110, capacityCode)) {
        int unused = 0;
        const int cap = reinterpret_cast<PastureCapacity>(model.host->exeBase + 0x2c7110)(model.game, model.object, &unused);
        ImGui::Text("%s: %d / %d", model.label(0x5a44, "Horses in pasture").c_str(), count, cap);
    } else {
        ImGui::Text("%s: %d", model.label(0x10cb, "Vehicles in storage").c_str(), count);
    }
}

bool pipeValveAvailable(const Model& model)
{
    constexpr Byte body[]{0x4c, 0x8b, 0xdc, 0x55, 0x41, 0x55, 0x41, 0x57, 0x49, 0x8d, 0xab, 0xb8, 0xf7, 0xff};
    return model.type == 0x5a && model.subtype != 0x23 && model.definition &&
           model.host->readablePtr(model.definition, 0xa2c) &&
           bytesAt(model.host, 0x7c68d0, body);
}

bool pipeValveTargetFull(const Model& model, float flow)
{
    if (flow >= 0.0001f) return false;
    const auto links = span<TransportLink>(model.host, model.object, transportLinksOffset, 256);
    const auto pressures = span<float>(model.host, model.object, 0x1320, 256);
    if (!links.valid || !pressures.valid || links.count == 0 || links.count != pressures.count) return false;
    for (std::size_t idx = links.count; idx > 0; --idx) {
        const Byte* link = links.first[idx - 1].data();
        if (!read<Byte>(link, 5) || read<int>(link, 0) != 0x13) continue;
        const auto* node = read<const Byte*>(link, 0x30);
        const auto* segment = read<const Byte*>(link, 0x28);
        if (!node || !segment || !model.host->readablePtr(node, 0x80) ||
            !model.host->readablePtr(segment, 0x142)) continue;
        if (read<Byte>(segment, 0x141)) {
            for (int step = 0; step < 512; ++step) {
                const auto segsBegin = read<std::uintptr_t>(node, 0x28);
                const auto segsEnd = read<std::uintptr_t>(node, 0x30);
                const std::size_t deg = (segsEnd >= segsBegin) ? (segsEnd - segsBegin) : 0;
                const Byte* nextNode = nullptr;
                if ((deg & ~std::size_t{7}) == 8) {
                    const auto* n0 = read<const Byte*>(segment, 0x20);
                    const auto* n1 = read<const Byte*>(segment, 0x28);
                    nextNode = (n0 == node) ? n1 : n0;
                } else if ((deg & ~std::size_t{7}) == 0x10) {
                    const auto nodesBegin = read<std::uintptr_t>(node, 0x10);
                    if (!segsBegin || !nodesBegin ||
                        !model.host->readablePtr(reinterpret_cast<const void*>(segsBegin), 16) ||
                        !model.host->readablePtr(reinterpret_cast<const void*>(nodesBegin), 16)) break;
                    const auto* s0 = read<const Byte*>(reinterpret_cast<const void*>(segsBegin), 0);
                    const auto* s1 = read<const Byte*>(reinterpret_cast<const void*>(segsBegin), 8);
                    const auto* n0 = read<const Byte*>(reinterpret_cast<const void*>(nodesBegin), 0);
                    const auto* n1 = read<const Byte*>(reinterpret_cast<const void*>(nodesBegin), 8);
                    const bool takeSecond = (segment == s0);
                    segment = takeSecond ? s1 : s0;
                    nextNode = takeSecond ? n1 : n0;
                } else {
                    break;
                }
                if (!nextNode || !segment || !model.host->readablePtr(nextNode, 0x80) ||
                    !model.host->readablePtr(segment, 0x142)) break;
                node = nextNode;
                const auto nextDeg = read<std::uintptr_t>(node, 0x30) - read<std::uintptr_t>(node, 0x28);
                if ((nextDeg & ~std::size_t{7}) == 8 || !read<Byte>(segment, 0x141)) break;
            }
        }
        const auto bldgBegin = read<std::uintptr_t>(node, 0x70);
        const auto bldgEnd = read<std::uintptr_t>(node, 0x78);
        if (bldgBegin && bldgEnd > bldgBegin && read<Byte>(segment, 0x141) &&
            model.host->readablePtr(reinterpret_cast<const void*>(bldgBegin), sizeof(void*))) {
            const auto* target = read<const Byte*>(reinterpret_cast<const void*>(bldgBegin), 0);
            if (target && model.host->readablePtr(target, 0x608) && read<float>(target, 0x604) >= 1.0f)
                return true;
        }
    }
    return false;
}

void pipeValveStatus(const Model& model)
{
    constexpr Byte storageFillCode[]{0x8b, 0x82, 0x90, 0x00, 0x00, 0x00, 0x83, 0xe8, 0x0f, 0x83, 0xf8, 0x01, 0x77, 0x3a};
    using StorageFill = float (*)(void*, const void*);
    const float flow = read<float>(model.object, 0x1310);
    std::string issue;
    if (flow == 0.0f) {
        if (!read<Byte>(model.object, 0x133c)) {
            const bool pump = read<float>(model.definition, 0xa28) > 0.f;
            issue = pump ? model.label(0x55f2, "Engine is turned off")
                         : model.label(0x55f1, "Valve is closed");
        } else {
            bool hasSourceWater = false;
            const auto storesBegin = read<std::uintptr_t>(model.object, 0x970);
            const auto storesEnd = read<std::uintptr_t>(model.object, 0x978);
            if (storesBegin && storesEnd > storesBegin && (storesEnd - storesBegin) % 0xe0 == 0 &&
                (storesEnd - storesBegin) / 0xe0 <= 64 && bytesAt(model.host, 0x1a7b00, storageFillCode)) {
                const auto fillOf = reinterpret_cast<StorageFill>(model.host->exeBase + 0x1a7b00);
                const std::size_t count = (storesEnd - storesBegin) / 0xe0;
                for (std::size_t i = count; i > 0; --i) {
                    const auto* store = reinterpret_cast<const Byte*>(storesBegin + (i - 1) * 0xe0);
                    if (!model.host->readablePtr(store, 0x94)) break;
                    if (read<int>(store, 0x90) == 0xf) {
                        hasSourceWater = fillOf(model.game, store) != 0.0f;
                        break;
                    }
                }
            }
            if (!hasSourceWater) issue = model.label(0x4e5, "The source is not sending resource");
            else if (pipeValveTargetFull(model, flow)) issue = model.label(0x55f3, "Target storages are full");
        }
    }
    if (!issue.empty()) ImGui::TextColored({.85f, .32f, .26f, 1.f}, "%s", issue.c_str());
    else ImGui::TextColored({.26f, .72f, .34f, 1.f}, "%s", model.label(0x7db, "Operating without issues").c_str());
}

bool networkThroughputAvailable(const Model& model)
{
    constexpr Byte body[]{0x4c, 0x8b, 0xdc, 0x55, 0x41, 0x55, 0x41, 0x57, 0x49, 0x8d, 0xab, 0xd8, 0xf7, 0xff};
    return model.type == 0x5a && model.subtype == 0x23 && bytesAt(model.host, 0x7c74e0, body);
}

void networkThroughput(const Model& model)
{
    const float active = read<float>(model.object, 0x1308);
    if (active == 0.0f) {
        ImGui::TextColored({.85f, .32f, .26f, 1.f}, "%s",
                           model.label(0x4e5, "The source is not sending resource").c_str());
    } else {
        ImGui::TextColored({.26f, .72f, .34f, 1.f}, "%s",
                           model.label(0x7db, "Operating without issues").c_str());
    }
    const float rate = read<float>(model.object, 0xddc);
    const auto heading = model.label(0x4e7, "Amount of material transported per second");
    const auto unit = model.label(0x244, "tons");
    ImGui::TextUnformatted(heading.c_str());
    if (std::isfinite(rate))
        ImGui::Text(rate == 0.0f ? "%.2f %s" : "%.3f %s", double(rate), unit.c_str());
    else
        ImGui::TextUnformatted("—");
}

bool accountingOfficeAvailable(const Model& model)
{
    constexpr Byte body[]{0x4c, 0x8b, 0xdc, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x57, 0x49, 0x8d, 0xab, 0x98};
    return model.type == 0x27 && bytesAt(model.host, 0x7640c0, body) &&
           bytesAt(model.host, 0x1d5130, buildingPowerProblem);
}

void accountingOfficeWarnings(const Model& model, std::string& warnings)
{
    const auto staff = span(model.host, model.object, 0xbc0, 10000);
    const bool debugAll = read<Byte>(model.game, 0xcc78) != 0;
    if ((staff.valid && staff.count == 0) || debugAll) {
        appendWarning(warnings, model.label(0x34bf, "No accountants"));
        if (debugAll) appendWarning(warnings, model.label(0x34be, "Not enough accountants to show stats"));
    } else if (read<float>(model.object, 0xde0) < 0.5f) {
        appendWarning(warnings, model.label(0x34be, "Not enough accountants to show stats"));
    }
}

void accountingOffice(const Model& model)
{
    constexpr Byte refreshCode[]{0x48, 0x81, 0xec, 0x88, 0x00, 0x00, 0x00, 0x45, 0x33, 0xd2, 0x48, 0x89, 0x9c, 0x24};
    using BuildingProblem = bool (*)(void*, const void*);
    using RefreshCityPop = void (*)(void*, void*, const void*);

    const auto* city = read<const Byte*>(model.object, 0x108);
    if (city && model.host->readablePtr(city, 0x1c0)) {
        char cityName[256]{};
        const auto* wideName = reinterpret_cast<const wchar_t*>(city + 0x10);
        if (std::wmemchr(wideName, L'\0', 128) && *wideName)
            WideCharToMultiByte(CP_UTF8, 0, wideName, -1, cityName, static_cast<int>(sizeof cityName), nullptr, nullptr);
        ImGui::Text("City: %s", cityName[0] ? cityName : "Unnamed city");
        ImGui::SameLine();
        if (ImGui::SmallButton("Open city") && model.canAct())
            model.openObject(const_cast<Byte*>(city), 3, 2);
    }

    const float efficiency = read<float>(model.object, 0xde0);
    const bool noPower = reinterpret_cast<BuildingProblem>(model.host->exeBase + 0x1d5130)(model.game, model.object);
    if (efficiency <= 0.33f || noPower) {
        ImGui::Spacing();
        ImGui::TextDisabled("%s", model.label(0x34c0, "No data available at the moment!").c_str());
        return;
    }

    if (ImGui::BeginTabBar("AccountingTabs", ImGuiTabBarFlags_FittingPolicyScroll)) {
        if (ImGui::BeginTabItem(model.label(0x4b0, "Population statistics").c_str())) {
            void* record = city && model.host->readablePtr(city, 0x1c0) ? read<void*>(city, 0x1b8) : nullptr;
            if (record && model.host->readablePtr(record, 0x400)) {
                if (bytesAt(model.host, 0x31b870, refreshCode) && writable(record, 0x400))
                    reinterpret_cast<RefreshCityPop>(model.host->exeBase + 0x31b870)(model.game, record, city);
                const int young = read<int>(record, 0xae * 4);
                const int school = read<int>(record, 0xaf * 4);
                const int atHome = read<int>(record, 0xb0 * 4);
                const int adults = read<int>(record, 0xb1 * 4);
                const int total = young + school + atHome + adults;
                const int unemployed = read<int>(record, 0xb2 * 4);
                const int noEdu = read<int>(record, 0xb3 * 4);
                const int basicEdu = read<int>(record, 0xb4 * 4);
                const int higherEdu = read<int>(record, 0xb5 * 4);
                ImGui::Text("Population: %d  (Workers: %d, Unemployed: %d)", total, adults, unemployed);
                ImGui::Text("Children: %d (0-5) / %d (6-20) / %d (21+ at home)", young, school, atHome);
                ImGui::Text("Education: %d none / %d basic / %d higher", noEdu, basicEdu, higherEdu);
                ImGui::Text("Happiness: %.0f%%  Health: %.0f%%  Loyalty: %.0f%%",
                            double(read<float>(record, 0x97 * 4) * 100.f),
                            double(read<float>(record, 0x99 * 4) * 100.f),
                            double(read<float>(record, 0x9a * 4) * 100.f));
                ImGui::Text("Avg productivity: %.0f%%  Avg lifespan: %.1f",
                            double(read<float>(record, 0xab * 4) * 100.f),
                            double(read<float>(record, 0xac * 4)));
            } else {
                ImGui::TextDisabled("City population record unavailable.");
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(model.label(0x514, "Resource status").c_str())) {
            drawStorage(model.host, model.game);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(model.label(0x5e1, "Import of resources").c_str())) {
            drawTrade(model.host, model.game);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

void powerConnectionPriorities(const Model& model)
{
    constexpr Byte priorityWrite[]{0x42, 0x88, 0x84, 0x37, 0x22, 0x0e, 0x00, 0x00};
    constexpr std::size_t priorityOffset = 0xe22;
    constexpr std::size_t prioritySlots = 12;
    const auto links = span<TransportLink>(model.host, model.object, transportLinksOffset, 1024);
    if (!links.valid || !links.count) return;

    const auto heading = model.label(0x4eb7, "Connections");
    const auto inputName = model.label(0x4eb5, "Input connection");
    const auto outputName = model.label(0x4eb6, "Output connection");
    const auto disconnected = model.label(0x4eb8, "Not connected");
    const auto priorityName = model.label(0x4eab, "Priority");
    const std::array priorities{model.label(0x4eac, "Low priority"), model.label(0x4ead, "Medium priority"),
                                model.label(0x4eae, "High priority")};
    const auto priorityColumn = ImGui::GetContentRegionAvail().x * .52f;
    const bool outlines = bytesAt(model.host, roadOutlineRva, roadOutlineSignature);
    ImGui::SeparatorText(heading.c_str());
    for (std::size_t i = 0; i < links.count; ++i) {
        const auto* link = links.first[i].data();
        const auto type = read<unsigned>(link, 0);
        if (type != 7 && type != 8) break;
        const auto input = read<Byte>(link, 4);
        const auto output = read<Byte>(link, 5);
        if (!((input == 1 && output == 0) || (input == 0 && output == 1))) continue;
        const auto name = (input ? inputName : outputName) + " #" + std::to_string(i + 1);
        const auto* segment = read<const Byte*>(link, 0x28);
        const bool connected = segment && model.host->readablePtr(segment, 0x142);
        ImGui::PushID(static_cast<int>(i));
        ImGui::BeginGroup();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(name.c_str());
        ImGui::SameLine(priorityColumn);
        if (!connected) {
            ImGui::TextDisabled("%s", disconnected.c_str());
        } else if (i < prioritySlots) {
            const auto offset = priorityOffset + i;
            const auto selected = read<Byte>(model.object, offset);
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool opened = live_ui::beginCombo("##Connection priority",
                selected < priorities.size() ? priorities[selected].c_str() : priorityName.c_str());
            review::nameItem(name.c_str());
            if (opened) {
                for (std::size_t value = 0; value < priorities.size(); ++value) {
                    if (ImGui::Selectable(priorities[value].c_str(), value == selected) &&
                        bytesAt(model.host, 0x759467, priorityWrite) && model.canAct() &&
                        writable(model.object + offset, sizeof(Byte)))
                        write<Byte>(model.object, offset, static_cast<Byte>(value));
                    if (value == selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        }
        ImGui::EndGroup();
        if (connected && outlines && ImGui::IsItemHovered() && model.canPreview()) {
            queueNetworkOutline(model, segment, BuildingOutline::Focused);
            itemTooltip("Highlight connection on map");
        }
        ImGui::PopID();
    }
}

std::string vehicleDisplayName(const Model& model, const Byte* vehicle)
{
    if (!vehicle || !model.host->readablePtr(vehicle, 0x1750)) return "Vehicle";
    const auto* def = read<const Byte*>(vehicle, 0x1748);
    if (!def || !model.host->readablePtr(def, 0x284)) return "Vehicle";
    return model.label(read<int>(def, 0x280), "Vehicle");
}

bool fireIncidentAvailable(const Model& model)
{
    return model.object && read<Byte>(model.object, 0x1198) != 0 &&
           model.host->readablePtr(model.object, 0x11a8) &&
           read<const Byte*>(model.object, 0x1160) != nullptr;
}

void fireIncident(const Model& model)
{
    const auto* fire = read<const Byte*>(model.object, 0x1160);
    if (!fire || !model.host->readablePtr(fire, 0x50)) return;
    ImGui::SeparatorText(model.label(0xb8b, "Progress of fire").c_str());

    float progress = 0.f;
    const auto flamesFirst = read<std::uintptr_t>(model.object, 0x1180);
    const auto flamesEnd = read<std::uintptr_t>(model.object, 0x1188);
    if (flamesFirst && flamesEnd > flamesFirst && (flamesEnd - flamesFirst) % 0x10 == 0) {
        const std::size_t count = std::min<std::size_t>((flamesEnd - flamesFirst) / 0x10, 4096);
        float sum = 0.f;
        for (std::size_t i = 0; i < count; ++i) {
            const auto* entry = reinterpret_cast<const Byte*>(flamesFirst + i * 0x10);
            if (!model.host->readablePtr(entry, 4)) break;
            const float v = read<float>(entry, 0);
            if (std::isfinite(v) && v >= 0.f) sum += v;
        }
        if (count > 0) progress = std::clamp(sum / static_cast<float>(count), 0.f, 1.f);
    }
    ImGui::ProgressBar(progress);

    const auto dispatched = span(model.host, fire, 0x28, 4096);
    const auto dispatchKinds = span<int>(model.host, fire, 0x40, 4096);
    const auto parked = span(model.host, model.object, 0xc70, 4096);
    std::vector<const Byte*> activeVehicles;
    std::vector<const Byte*> activeFirefighters;
    std::vector<const Byte*> enRouteVehicles;
    int maxFirefighters = 0;
    bool missingCrew = false;
    if (dispatched.valid) {
        for (std::size_t i = 0; i < dispatched.count; ++i) {
            const auto* veh = dispatched.first[i];
            if (!veh || !model.host->readablePtr(veh, 0x1750)) continue;
            enRouteVehicles.push_back(veh);
            if (dispatchKinds.valid && i < dispatchKinds.count && dispatchKinds.first[i] != 1) continue;
            const auto* def = read<const Byte*>(veh, 0x1748);
            if (!def || !model.host->readablePtr(def, 0x8640)) continue;
            const auto rolesFirst = read<std::uintptr_t>(def, 0x8630);
            const auto rolesEnd = read<std::uintptr_t>(def, 0x8638);
            if (!rolesFirst || rolesEnd <= rolesFirst || !model.host->readablePtr(reinterpret_cast<const void*>(rolesFirst), 8))
                continue;
            const int role = read<int>(reinterpret_cast<const Byte*>(rolesFirst), 0);
            if (role != 0x1f && role != 0x20) continue;
            bool arrived = false;
            if (parked.valid) {
                for (std::size_t j = 0; j < parked.count; ++j) {
                    if (parked.first[j] == veh) { arrived = true; break; }
                }
            }
            if (!arrived) continue;
            activeVehicles.push_back(veh);
            const float cap = read<float>(reinterpret_cast<const Byte*>(rolesFirst), 4);
            if (std::isfinite(cap) && cap > 0.f) maxFirefighters += static_cast<int>(cap);
            const auto crew = span(model.host, veh, 0x4c8, 1024);
            if (!crew.valid || crew.count == 0) missingCrew = true;
            else {
                for (std::size_t j = 0; j < crew.count; ++j) activeFirefighters.push_back(crew.first[j]);
            }
        }
    }

    if (enRouteVehicles.empty())
        ImGui::TextColored({.95f, .35f, .25f, 1.f}, "%s", model.label(0xb8c, "No fire trucks coming to deal with fire").c_str());
    else if (missingCrew)
        ImGui::TextColored({.95f, .65f, .3f, 1.f}, "%s", model.label(0xb7e, "Not enough firefighters for all vehicles").c_str());

    const auto people = span(model.host, model.object, 0xbc0, 10000);
    std::vector<const Byte*> injured;
    if (people.valid) {
        for (std::size_t i = 0; i < people.count; ++i) {
            const auto* p = people.first[i];
            if (p && model.host->readablePtr(p, 0xe4) && read<float>(p, 0xe0) < 0.2f) injured.push_back(p);
        }
    }
    if (!injured.empty()) {
        ImGui::TextColored({.95f, .45f, .3f, 1.f}, "%s: %zu",
                           model.label(0xb89, "Injured citizens awaiting ambulance").c_str(), injured.size());
        ImGui::PushID("FireInjured");
        citizenGrid(model, injured.data(), injured.size());
        ImGui::PopID();
    }
    const int killed = read<int>(model.object, 0x11a0);
    if (killed > 0)
        ImGui::TextColored({.95f, .25f, .25f, 1.f}, "%s: %d", model.label(0xb8a, "Citizens killed in fire").c_str(), killed);

    if (activeVehicles.empty() && !enRouteVehicles.empty()) {
        ImGui::SeparatorText(model.label(0xb8d, "Fire truck was called and is headed to fire").c_str());
        for (std::size_t i = 0; i < enRouteVehicles.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::SmallButton(vehicleDisplayName(model, enRouteVehicles[i]).c_str()) && model.canAct())
                model.openObject(enRouteVehicles[i], 1);
            ImGui::PopID();
        }
    }
    if (maxFirefighters > 0) {
        ImGui::Text("%s: %zu / %d %s", model.label(0xb87, "Active firefighters").c_str(),
                    activeFirefighters.size(), maxFirefighters, model.label(0x7d4, "max.").c_str());
        if (!activeFirefighters.empty()) {
            ImGui::PushID("ActiveFirefighters");
            citizenGrid(model, activeFirefighters.data(), activeFirefighters.size());
            ImGui::PopID();
        }
    }
    if (!activeVehicles.empty()) {
        ImGui::Text("%s: %zu", model.label(0xb88, "Active vehicles").c_str(), activeVehicles.size());
        for (std::size_t i = 0; i < activeVehicles.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::SmallButton(vehicleDisplayName(model, activeVehicles[i]).c_str()) && model.canAct())
                model.openObject(activeVehicles[i], 1);
            ImGui::PopID();
        }
    }
}

void containerLoader(const Model& model)
{
    if (!model.definition || !model.host->readablePtr(model.definition, 0xc5c)) return;
    const bool loader = read<int>(model.definition, 0xc58) >= 0;
    const float raw = read<float>(model.object, 0xfc0);
    const auto* containerDef = read<const Byte*>(model.object, 0x11c8);
    ImGui::SeparatorText(model.label(loader ? 0x886 : 0x887,
                                     loader ? "Container loading progress" : "Container unloading progress").c_str());
    if (loader) {
        if (containerDef && model.host->readablePtr(containerDef, 0x284)) {
            ImGui::Text("%s: %s", model.label(0x88b, "Set container type").c_str(),
                        model.label(read<int>(containerDef, 0x280), "Container").c_str());
        } else {
            ImGui::TextColored({.95f, .65f, .3f, 1.f}, "%s", model.label(0x88c, "No container type selected").c_str());
        }
        if (std::isfinite(raw) && raw > 1.05f && containerDef)
            ImGui::TextColored({.95f, .55f, .3f, 1.f}, "%s", model.label(0x884, "No space for container").c_str());
    } else if (std::isfinite(raw) && raw > 1.05f) {
        ImGui::TextColored({.95f, .55f, .3f, 1.f}, "%s", model.label(0x885, "No space for resources from container").c_str());
    }
    const float progress = std::isfinite(raw) ? std::clamp(raw, 0.f, 1.f) : 0.f;
    ImGui::ProgressBar(progress);
}

void vehicleScrapping(const Model& model)
{
    constexpr Byte scrapProgressSig[]{0x0f, 0x57, 0xc0, 0xf3, 0x0f, 0x11, 0x44, 0x24, 0x10, 0x48, 0x85, 0xd2, 0x74, 0x7b, 0x48, 0x83};
    constexpr Byte scrapRecalcSig[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x43, 0x07, 0x00, 0x00, 0x48, 0x8b, 0xc4, 0x4c, 0x89, 0x40, 0x18};
    ImGui::SeparatorText(model.label(0x109e, "Current scrapped vehicle").c_str());
    if (model.host->readablePtr(model.object, 0x1274)) {
        bool collect = read<Byte>(model.object, 0x1272) != 0;
        const auto toggleLbl = model.label(0x10a1, "Collect resources from vehicles");
        if (stockCheckbox(model.host, model.game, toggleLbl.c_str(), &collect) && model.canAct() &&
            writable(const_cast<Byte*>(model.object) + 0x1272, 1)) {
            write<Byte>(const_cast<Byte*>(model.object), 0x1272, collect ? 1 : 0);
            const auto* cur = read<const Byte*>(model.object, 0x11c8);
            if (cur && model.host->readablePtr(cur, 0x2bc) &&
                (read<int>(cur, 0x2b8) != 9 || read<Byte>(cur, 0x296) || read<Byte>(cur, 0x297) || read<Byte>(cur, 0x298)) &&
                bytesAt(model.host, 0x1c9590, scrapProgressSig) && bytesAt(model.host, 0x1c7aa0, scrapRecalcSig)) {
                const float ratio = reinterpret_cast<float (*)(void*, const void*)>(model.host->exeBase + 0x1c9590)
                    (model.game, model.object);
                reinterpret_cast<void (*)(void*, const void*, const void*, float, float)>(model.host->exeBase + 0x1c7aa0)
                    (model.game, model.object, cur, read<float>(model.object, 0xdf8), ratio);
            }
        }
    }

    const auto* currentDef = read<const Byte*>(model.object, 0x11c8);
    if (currentDef && model.host->readablePtr(currentDef, 0x284)) {
        ImGui::Text("%s", model.label(read<int>(currentDef, 0x280), "Vehicle").c_str());
        float progress = 0.f;
        const auto* workMarker = read<const void*>(model.game, 0xc368);
        const auto first = read<std::uintptr_t>(model.object, 0xee0);
        const auto end = read<std::uintptr_t>(model.object, 0xee8);
        struct YieldRow { const Byte* resource; float obtained; float total; };
        std::vector<YieldRow> yields;
        if (first && end > first && (end - first) % 0x10 == 0) {
            const std::size_t count = std::min<std::size_t>((end - first) / 0x10, 64);
            for (std::size_t i = 0; i < count; ++i) {
                const auto* row = reinterpret_cast<const Byte*>(first + i * 0x10);
                if (!model.host->readablePtr(row, 0x10)) break;
                const auto* res = read<const Byte*>(row, 0);
                const float obtained = read<float>(row, 8);
                const float total = read<float>(row, 0xc);
                if (res == workMarker) {
                    if (std::isfinite(obtained) && std::isfinite(total) && total > 0.f)
                        progress = std::clamp(obtained / total, 0.f, 1.f);
                } else if (res && model.host->readablePtr(res, 0x50) && std::isfinite(total) && total > 0.f) {
                    yields.push_back({res, std::isfinite(obtained) ? obtained : 0.f, total});
                }
            }
        }
        ImGui::ProgressBar(progress);
        if (!yields.empty()) {
            ImGui::TextDisabled("%s", model.label(0x109f, "Resources obtained from scrapped vehicle").c_str());
            for (const auto& y : yields) {
                const auto icon = managedSprite(model.host, read<const void*>(y.resource, 0x48));
                if (icon.image) {
                    const float h = ImGui::GetTextLineHeight();
                    ImGui::Image(icon.image, {h, h}, icon.min, icon.max);
                    ImGui::SameLine();
                }
                ImGui::Text("%s  %.2f / %.2f t", model.label(read<int>(y.resource, 0x40), "Resource").c_str(),
                            double(y.obtained), double(y.total));
            }
        }
    } else {
        ImGui::TextDisabled("%s", model.label(0x10a0, "No vehicle is scrapped").c_str());
    }

    const auto queued = span(model.host, model.object, 0xc70, 4096);
    ImGui::SeparatorText(model.label(0x109d, "Vehicle for scrapping").c_str());
    if (!queued.valid || queued.count == 0) {
        ImGui::TextDisabled("%s", model.label(0xfde, "No vehicles inside building").c_str());
    } else {
        for (std::size_t i = 0; i < queued.count; ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::SmallButton(vehicleDisplayName(model, queued.first[i]).c_str()) && model.canAct())
                model.openObject(queued.first[i], 1);
            ImGui::PopID();
        }
    }
}

bool hasServices(const Model& model)
{
    if (!model.object || read<int>(model.window, 0x34) == 0x21) return false;
    return fireIncidentAvailable(model) ||
           model.type == 2 || serviceByType(model.type) || model.type == 7 || model.type == 8 ||
           hasLoyaltyInfluence(model) || model.type == 0x26 || model.type == 0x28 || model.type == 0x29 || model.type == 0x2c || model.type == 0x3c ||
           model.type == 0x47 || model.type == 0x48 || model.type == 0x49 || model.type == 0x4b || model.type == 0x4c ||
           model.type == 0x5b || model.type == 0x5c || model.type == 0x6d ||
           projectOfficeType(model.type) || model.type == 0x31 || model.type == 0x6c ||
           nativeRocketTesting(model) || nativeMissionControl(model) || nativeBroadcast(model) ||
           model.type == waitingStationType || model.type == passengerStationType ||
           airportTower(model) || isCablewayStation(model) || connectedTransfer(model) ||
           hasPowerConnectionPriorities(model) || foreignPowerAvailable(model) ||
           foreignPipelineAvailable(model) || pollutionStationAvailable(model) ||
           customsHouseAvailable(model) || animalVehicleStorageAvailable(model) ||
           pipeValveAvailable(model) || networkThroughputAvailable(model) ||
           accountingOfficeAvailable(model);
}

std::string waitingStationRailWarning(const Model& model)
{
    constexpr Byte signalsGuard[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x4c, 0x8b, 0xca, 0x48, 0x85, 0xd2};
    constexpr Byte electrifiedGuard[]{0x48, 0x8b, 0xc4, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56};
    using BuildingFlag = bool (*)(void*, const void*);
    const auto links = span<TransportLink>(model.host, model.object, 0xa10, 4096);
    const bool usesRail = model.subtype != 0x25 && links.count && std::any_of(links.first, links.first + links.count,
        [](const auto& link) { return read<int>(link.data(), 0) == 1; });
    const auto vehicles = span(model.host, model.object, 0xc70, 4096);
    const bool electric = vehicles.count && std::any_of(vehicles.first, vehicles.first + vehicles.count,
        [&](const Byte* vehicle) {
            if (!vehicle || !model.host->readablePtr(vehicle, 0x1750)) return false;
            const auto* definition = read<const Byte*>(vehicle, 0x1748);
            return definition && model.host->readablePtr(definition, 0x86d8) &&
                   read<int>(definition, 0x2b8) == 4 && read<float>(definition, 0x86d4) <= 0.f;
        });
    const bool trackWarning = read<Byte>(model.game, 0xcc78);
    std::string warning;
    if (trackWarning || (electric && bytesAt(model.host, 0x4468d0, electrifiedGuard) &&
        reinterpret_cast<BuildingFlag>(model.host->exeBase + 0x4468d0)(model.game, model.object)))
        warning = model.label(0x5d8, "Need electric rails for electric trains");
    if (trackWarning || (usesRail && bytesAt(model.host, 0x1f9c80, signalsGuard) &&
        !reinterpret_cast<BuildingFlag>(model.host->exeBase + 0x1f9c80)(model.game, model.object))) {
        if (!warning.empty()) warning += '\n';
        warning += model.label(0x38be, "Railway needs to have rail signals");
    }
    return warning;
}

std::string researchName(const Model& model, const Byte* record)
{
    const auto* key = reinterpret_cast<const char*>(record);
    const auto fallback = std::memchr(record, 0, 0x40) ? key : "Research";
    return model.label(read<int>(record, 0x60), fallback);
}

constexpr struct ResearchUnlockGroup { std::size_t list; const char* heading; bool building; } researchUnlockGroups[]{
    {0x68, "Buildings unlocked", true}, {0x80, "Buildings with alternative prerequisites", true},
    {0xc8, "Tools unlocked", false},
};

std::string researchUnlockLink;

bool researchPopupAvailable(const TsmHost* host, const void* game)
{
    constexpr Byte body[]{0x48, 0x85, 0xc9};
    constexpr Byte owner[]{0x48, 0x8d, 0x0d, 0xe2, 0xb7, 0x80, 0xff, 0x48, 0x8b, 0x05, 0xd3, 0xc6, 0x1f, 0x00};
    return matchesGame(host, game) && read<Byte>(game, 0x1450b) && !read<Byte>(host->exeBase, 0x9dec9a) &&
           !read<const void*>(game, activeToolOffset) && bytesAt(host, researchPopupBodyRva, body) &&
           bytesAt(host, 0x8364e7, owner);
}

bool researchPopupParent(const TsmHost* host, void* game, const void* parent)
{
    return parent && native::frontWindow(game) == parent && host->readablePtr(parent, 0x24c) &&
           !read<Byte>(parent, 0) && !read<Byte>(parent, 1) && read<int>(parent, 0x34) == 0x22 &&
           !read<int>(parent, 0x38) && !read<int>(parent, 0x23c) && read<int>(parent, 0x248) == 4;
}

bool liveResearchProject(const TsmHost* host, void* game, const void* project)
{
    const auto records = span<const ResearchRecord>(host, game, researchOffset, 2048);
    const auto first = reinterpret_cast<std::uintptr_t>(records.first);
    const auto address = reinterpret_cast<std::uintptr_t>(project);
    return records.valid && address >= first && (address - first) % sizeof(ResearchRecord) == 0 &&
           (address - first) / sizeof(ResearchRecord) < records.count;
}

bool researchHasUnlocks(const TsmHost* host, const void* project)
{
    return std::any_of(std::begin(researchUnlockGroups), std::end(researchUnlockGroups), [&](const auto& group) {
        return span(host, project, group.list, 8192).count != 0;
    });
}

bool openResearchUnlockCard(const TsmHost* host, void* game, const void* parent, const void* project)
{
    constexpr Byte reset[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20, 0x33, 0xff};
    constexpr Byte activate[]{0x41, 0x57, 0x48, 0x83, 0xec, 0x60, 0x48, 0x89, 0xbc, 0x24, 0x88, 0x00, 0x00, 0x00};
    constexpr Byte title[]{0x40, 0x57, 0x48, 0x83, 0xec, 0x40, 0x48, 0xc7, 0x44, 0x24, 0x20};
    if (!researchPopupAvailable(host, game) || !researchPopupParent(host, game, parent) ||
        !liveResearchProject(host, game, project) || !researchHasUnlocks(host, project) ||
        !bytesAt(host, researchPopupResetRva, reset) || !bytesAt(host, researchPopupActivateRva, activate) ||
        !bytesAt(host, 0x627e50, title)) return false;
    auto* popup = read<Byte*>(game, researchPopupOffset);
    auto* target = const_cast<Byte*>(host->exeBase) + researchPopupProjectRva;
    if (!writable(popup, researchPopupSize) || read<Byte>(popup, 0x14) || !writable(target, sizeof(void*))) return false;
    using Translate = const wchar_t* (*)(const void*, int);
    const auto translate = read<Translate>(host->exeBase, 0x8b1930);
    const auto* caption = translate ? translate(host->exeBase + 0x9e15a0, 0x2ca3) : nullptr;
    if (!caption || !host->readablePtr(caption, sizeof(wchar_t))) return false;

    const auto mouse = ImGui::GetIO().MousePos;
    const auto display = ImGui::GetIO().DisplaySize;
    const float scale = ImGui::GetStyle().FontScaleMain;
    const float width = std::min(display.x, 560.f * scale), height = std::min(display.y, 480.f * scale);
    const float x = ImGui::IsMousePosValid() ? std::max(0.f, mouse.x) : (display.x - width) / 2;
    const float y = ImGui::IsMousePosValid() ? std::max(0.f, mouse.y) : (display.y - height) / 2;
    reinterpret_cast<void (*)(void*)>(host->exeBase + researchPopupResetRva)(popup);
    write(popup, 0, x);
    write(popup, 4, y);
    write(popup, 8, width);
    write(popup, 0xc, height);
    write(popup, 0x10, 80.f * scale);
    write<Byte>(popup, 0x16, 1);
    write(target, 0, project);
    reinterpret_cast<void (*)(void*, const wchar_t*)>(host->exeBase + 0x627e50)(popup, caption);
    write<const void*>(popup, 0x80, host->exeBase + researchPopupBodyRva);
    reinterpret_cast<void (*)(void*, const void*)>(host->exeBase + researchPopupActivateRva)(popup, nullptr);
    write(popup, 0x8c, 1.f);
    write(popup, 0x90, 1.f);
    return read<Byte>(popup, 0x14) != 0;
}

std::string_view researchUnlockKey(const TsmHost* host, const void* item)
{
    const auto* key = static_cast<const char*>(item);
    const auto* end = key && host->readablePtr(key, 0x40) ? static_cast<const char*>(std::memchr(key, 0, 0x40)) : nullptr;
    return end ? std::string_view(key, end - key) : std::string_view{};
}

bool matchingBuildingUnlock(std::string_view candidate, std::string_view prior)
{
    if (candidate.find("MIRROR") != std::string_view::npos || candidate.find(prior) != std::string_view::npos ||
        prior.find(candidate) != std::string_view::npos) return true;
    const auto shared = std::min(prior.size(), candidate.size());
    auto changes = prior.size() - shared;
    for (std::size_t i = 0; i < shared && changes < 5; ++i)
        if (candidate[i] != prior[i]) ++changes;
    return changes < 5;
}

bool findResearchUnlockTool(const Model& model, const void* item, bool building, construction::GuideLink& link)
{
    construction::Tool tool;
    const auto key = researchUnlockKey(model.host, item);
    if (key.empty() || !construction::readGuideTool(model.game, key, tool, link) || link.category < 0) return false;
    if (!building) return tool.record == item;
    return tool.building && model.host->readablePtr(tool.record, 0x50) && read<const void*>(tool.record, 0x48) == item;
}

struct ResearchSelection {
    const void* window{};
    int project = -1;
} researchSelection;

void researchProgress(const Byte* record)
{
    const float progress = read<float>(record, 0x120);
    if (std::isfinite(progress)) ImGui::ProgressBar(std::clamp(progress, 0.f, 1.f));
}

void universityResearch(const Model& model)
{
    if (!read<Byte>(model.game, 0x1450b) || !model.host->readablePtr(model.object, 0x11ac)) return;
    constexpr Byte candidatesCode[]{0x40, 0x53, 0x55, 0x56, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8d, 0x99};
    const auto records = span<const ResearchRecord>(model.host, model.game, researchOffset, 2048);
    if (!records.valid || !bytesAt(model.host, 0x315a50, candidatesCode)) return;
    ImGui::SeparatorText("Research");
    const auto label = model.label(0x4a67, "Research tree");
    if (ImGui::Button(label.c_str()) && model.canAct()) openResearchTree(model.host, model.game);
    for (std::size_t i = 0; i < records.count; ++i) {
        const auto* record = records.first[i].data();
        if (read<const void*>(record, 0x128) != model.object) continue;
        const auto name = researchName(model, record);
        ImGui::TextWrapped("%s", name.c_str());
        researchProgress(record);
        const float allocation = read<float>(model.object, 0x11a8);
        if (std::isfinite(allocation)) {
            int researchers = static_cast<int>(std::lround(std::clamp(allocation, 0.f, 1.f) * 10.f));
            if (ImGui::SliderInt("Researchers allocated", &researchers, 0, 10, "%d / 10",
                                 ImGuiSliderFlags_AlwaysClamp) && model.canAct() && writable(model.object + 0x11a8, 4))
                write(model.object, 0x11a8, static_cast<float>(researchers) / 10.f);
        }
        if (ImGui::Button("Suspend research") && model.canAct() && writable(record + 0x128, sizeof(void*)))
            write<const void*>(const_cast<Byte*>(record), 0x128, nullptr);
        return;
    }
    reinterpret_cast<void (*)(void*, void*)>(model.host->exeBase + 0x315a50)(model.game, model.object);
    const auto candidates = span(model.host, model.game, 0x11830, 2048);
    if (!candidates.count) {
        ImGui::TextDisabled("%s", model.label(0x2aff, "No research is currently available.").c_str());
        return;
    }
    for (std::size_t i = 0; i < candidates.count; ++i) {
        const auto* record = candidates.first[i];
        if (!model.host->readablePtr(record, 0x130)) continue;
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Selectable(researchName(model, record).c_str()) && model.canAct() &&
            writable(record + 0x128, sizeof(void*)) && writable(model.object + 0x11a8, sizeof(float))) {
            write(const_cast<Byte*>(record), 0x128, model.object);
            write(model.object, 0x11a8, .5f);
        }
        ImGui::PopID();
    }
}

enum class RibbonAction {
    None, Demolish, CancelDemolition, SendVehiclesToDepot, DispatchFireTruck, ChangeSkin,
    SetContainerType, EditBuildingBanner, CallVehiclesHome,
    Relocate, RelocateGraduates, RelocateInmates,
    RunConstruction, FundRubles, FundDollars, CancelFunding, FewerWorkers, MoreWorkers, FewerVisitors, MoreVisitors,
    BuyResourcesRubles, BuyResourcesDollars, BuyVehiclesRubles, BuyVehiclesDollars,
    BuyUsedVehicles, SellAllVehicles, ChooseProduction, ManageOffices, InviteResidents,
};

constexpr Byte lookupToolSignature[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10};
constexpr Byte canCancelDemolitionSignature[]{0x48, 0x85, 0xd2, 0x74, 0x5f, 0xf3, 0x0f, 0x10, 0x82, 0x04, 0x06, 0x00, 0x00};
constexpr Byte demolitionClearSignature[]{0x48, 0x83, 0xec, 0x08, 0x4c, 0x8b, 0xd2, 0x48, 0x85, 0xd2, 0x0f, 0x84, 0x2c, 0x01, 0x00, 0x00};
constexpr Byte buildingWorkRatioSignature[]{0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0xca, 0x4c, 0x8b, 0xd1, 0x48, 0x85, 0xd2, 0x74, 0x2f, 0x83};
constexpr Byte buildingRecallBlockedSignature[]{0x4d, 0x8b, 0xd0, 0x48, 0x85, 0xd2, 0x75, 0x03, 0x32, 0xc0, 0xc3, 0x48, 0x8b, 0x82, 0xb0, 0x05};
constexpr Byte recallVehicleSignature[]{0x48, 0x8b, 0xc4, 0x44, 0x88, 0x48, 0x20, 0x48, 0x89, 0x50, 0x10, 0x48, 0x89, 0x48, 0x08, 0x55};
constexpr Byte collectRailCoVehiclesSignature[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x53, 0x01, 0x00, 0x00, 0x55, 0x41, 0x56, 0x48, 0x83, 0xec, 0x38};
constexpr Byte railCoSlotSignature[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48};
constexpr Byte cablewayRecallSignature[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x50, 0x10, 0x48, 0x89, 0x48, 0x08, 0x53, 0x41, 0x54, 0x48, 0x83};
constexpr Byte ptrVecReserveSignature[]{0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0x51, 0x10, 0x4c, 0x8b, 0xc9, 0x4c, 0x8b, 0x41, 0x08, 0x49};
constexpr Byte ptrVecFreeSignature[]{0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0xca, 0x48, 0x83, 0xc8, 0xff, 0x33, 0xd2, 0x49, 0xf7, 0xf0};

const Byte* buildingTypeRecord(const Model& model)
{
    if (!model.definition || !model.host->readablePtr(model.definition, 0x420)) return nullptr;
    const auto* engineRoot = read<const Byte*>(model.host->exeBase, 0x9ddc88);
    if (!engineRoot || !model.host->readablePtr(engineRoot, 0x10a0)) return nullptr;
    const auto* buildingSystem = read<const void*>(engineRoot, 0x1098);
    const auto getType = read<const Byte* (*)(const void*, int)>(model.host->exeBase, 0x8b20a8);
    if (!buildingSystem || !getType) return nullptr;
    const auto* record = getType(buildingSystem, read<int>(model.definition, 0x418));
    return record && model.host->readablePtr(record, 0x2c8) ? record : nullptr;
}

bool buildingHasAlternateSkins(const Model& model)
{
    const auto* record = buildingTypeRecord(model);
    return record && read<int>(record, 0x2a8) > 1;
}

void cycleBuildingSkin(const Model& model)
{
    const auto* record = buildingTypeRecord(model);
    if (!record) return;
    const int skinCount = read<int>(record, 0x2a8);
    if (skinCount <= 1) return;
    const auto instanceIndex = read<int>(model.object, 0x5f4);
    auto* instances = read<Byte*>(record, 0x2c0);
    if (instanceIndex < 0 || !instances) return;
    auto* skinSlot = instances + std::size_t(instanceIndex) * 0x118 + 0x4e;
    if (!writable(skinSlot, 1)) return;
    const auto getNumSubMaterials = read<unsigned (*)(const void*)>(model.host->exeBase, 0x8b26d8);
    int next = static_cast<int>(static_cast<signed char>(*skinSlot)) + 1;
    if (next < 0 || next >= skinCount) {
        next = 0;
    } else {
        const auto* mat = read<const void*>(record, 0xa8 + std::size_t(next) * sizeof(void*));
        if (!mat || !getNumSubMaterials || getNumSubMaterials(mat) == 0) next = 0;
    }
    *skinSlot = static_cast<Byte>(next);
    if (const auto* top = read<const Byte* const*>(model.game, 0xcb60);
        top && model.host->readablePtr(top, sizeof(void*)) && *top && writable(const_cast<Byte*>(*top) + 0x5a4, 4))
        write<int>(const_cast<Byte*>(*top), 0x5a4, 0x23);
}

float buildingWorkRatio(const Model& model)
{
    if (!bytesAt(model.host, 0x1c2d80, buildingWorkRatioSignature))
        return read<float>(model.object, 0x604);
    return reinterpret_cast<float (*)(void*, const void*)>(model.host->exeBase + 0x1c2d80)(model.game, model.object);
}

bool buildingCanCallVehiclesHome(const Model& model, bool completed)
{
    if (!model.definition || !model.host->readablePtr(model.definition, 0xa34)) return false;
    if (read<int>(model.definition, 0xa30) <= 0) return false;
    const bool ready = buildingWorkRatio(model) >= 1.f || (completed && read<int>(model.window, 0x34) != 0x21);
    if (!ready) return false;
    if (bytesAt(model.host, 0x3da6a0, buildingRecallBlockedSignature)) {
        if (reinterpret_cast<Byte (*)(void*, const void*, const void*, Byte)>(model.host->exeBase + 0x3da6a0)
                (model.game, model.object, nullptr, 0))
            return false;
    }
    return true;
}

void callBuildingVehiclesHome(const Model& model)
{
    if (!model.canAct()) return;
    const bool cablewayRecall = model.definition && model.subtype == 0x20 &&
        static_cast<unsigned>(model.type) <= 1u;
    if (!cablewayRecall) {
        if (!bytesAt(model.host, 0x41f0f0, recallVehicleSignature)) return;
        const auto recall = reinterpret_cast<void (*)(void*, void*, Byte, Byte, Byte, Byte)>(model.host->exeBase + 0x41f0f0);
        const Byte isType6a = model.type == 0x6a ? 1 : 0;
        const auto vehicles = span(model.host, model.object, 0xc70, 10000);
        if (vehicles.valid) {
            for (std::size_t i = vehicles.count; i-- > 0;) {
                auto* vehicle = const_cast<Byte*>(vehicles.first[i]);
                if (vehicle && model.host->readablePtr(vehicle, 0x500) &&
                    read<const void*>(vehicle, 0x4f8) == model.object)
                    recall(model.game, vehicle, 0, isType6a, 1, 1);
            }
        }
        if (model.type == 0x34 && bytesAt(model.host, 0x419d60, collectRailCoVehiclesSignature) &&
            bytesAt(model.host, 0x6cca80, railCoSlotSignature) &&
            bytesAt(model.host, 0x001a90, ptrVecFreeSignature)) {
            struct PtrVec { Byte** first; Byte** last; Byte** end; };
            PtrVec list{nullptr, nullptr, nullptr};
            reinterpret_cast<void (*)(void*, const void*, PtrVec*)>(model.host->exeBase + 0x419d60)
                (model.game, model.object, &list);
            const auto slotFn = reinterpret_cast<int (*)(const void*)>(model.host->exeBase + 0x6cca80);
            if (list.first && list.last >= list.first) {
                const auto count = static_cast<std::size_t>(list.last - list.first);
                for (std::size_t i = 0; i < count; ++i) {
                    auto* vehicle = list.first[i];
                    if (!vehicle || !writable(vehicle + 0x182c, sizeof(int))) continue;
                    const int state = read<int>(vehicle, 0x182c);
                    if (state > -10) {
                        const int slot = slotFn(vehicle);
                        if (slot >= 0) write<int>(vehicle, 0x182c, state == 1 ? slot + 2 : -10 - slot);
                    }
                }
            }
            if (list.first) {
                reinterpret_cast<void (*)(void*, std::size_t)>(model.host->exeBase + 0x001a90)
                    (list.first, static_cast<std::size_t>(list.end - list.first));
            }
        }
        return;
    }

    auto* peer = read<Byte*>(model.object, 0xd08);
    if (!peer || !model.host->readablePtr(peer, 0xd10)) return;
    if (bytesAt(model.host, 0x54a280, cablewayRecallSignature)) {
        auto* manager = read<void*>(model.game, 0xfae0);
        const auto recallCable = reinterpret_cast<void (*)(void*, void*, const void*)>(model.host->exeBase + 0x54a280);
        const auto recallSide = [&](const Byte* station) {
            const auto first = read<std::uintptr_t>(station, 0xa10);
            const auto end = read<std::uintptr_t>(station, 0xa18);
            if (!first || end < first || (end - first) % 0x60) return;
            const std::size_t count = (end - first) / 0x60;
            for (std::size_t i = 0; i < count; ++i) {
                const auto* conn = reinterpret_cast<const Byte*>(first + i * 0x60);
                if (!model.host->readablePtr(conn, 0x60)) break;
                if (read<int>(conn, 0) == 9) {
                    if (auto* link = read<void*>(conn, 0x30)) recallCable(manager, link, model.object);
                }
            }
        };
        if (manager) {
            recallSide(model.object);
            recallSide(peer);
        }
    }
    const auto own = span(model.host, model.object, 0xc70, 10000);
    if (own.valid) {
        for (std::size_t i = 0; i < own.count; ++i) {
            auto* vehicle = const_cast<Byte*>(own.first[i]);
            if (vehicle && writable(vehicle + 0x4f8, sizeof(void*))) write(vehicle, 0x4f8, model.object);
        }
    }
    if (!bytesAt(model.host, 0x054b60, ptrVecReserveSignature)) return;
    const auto reserve = reinterpret_cast<void (*)(void*, std::size_t)>(model.host->exeBase + 0x054b60);
    auto* ownVec = const_cast<Byte*>(model.object) + 0xc70;
    auto* peerVec = peer + 0xc70;
    if (!writable(ownVec, 0x18) || !writable(peerVec, 0x18)) return;
    for (int guard = 0; guard < 1024; ++guard) {
        auto* pFirst = read<Byte**>(peerVec, 0);
        auto* pLast = read<Byte**>(peerVec, 8);
        if (!pFirst || pLast <= pFirst) break;
        auto* vehicle = *pFirst;
        if (vehicle && writable(vehicle + 0x4f0, 0x10)) {
            write(vehicle, 0x4f0, model.object);
            write(vehicle, 0x4f8, model.object);
        }
        auto* oLast = read<Byte**>(ownVec, 8);
        auto* oEnd = read<Byte**>(ownVec, 0x10);
        if (oLast == oEnd) {
            reserve(ownVec, 1);
            oLast = read<Byte**>(ownVec, 8);
        }
        if (oLast && writable(oLast, sizeof(void*))) *oLast = vehicle;
        write(ownVec, 8, oLast + 1);
        const std::size_t remain = static_cast<std::size_t>(pLast - (pFirst + 1));
        if (remain) std::memmove(pFirst, pFirst + 1, remain * sizeof(void*));
        write(peerVec, 8, pLast - 1);
    }
}

void editBuildingBanner(const Model& model)
{
    if (!model.canAct() || !model.definition || !bytesAt(model.host, openWindowRva, openSignature)) return;
    if (!model.host->readablePtr(model.object, 0x5de) || !writable(static_cast<Byte*>(model.game) + 0x820, 0x200)) return;
    const auto* src = reinterpret_cast<const wchar_t*>(model.object + 0x3de);
    auto* dst = reinterpret_cast<wchar_t*>(static_cast<Byte*>(model.game) + 0x820);
    std::size_t i = 0;
    for (; i + 1 < 0x100 && src[i]; ++i) dst[i] = src[i];
    dst[i] = L'\0';
    reinterpret_cast<OpenWindow>(model.host->exeBase + openWindowRva)
        (model.game, 1, model.object, read<int>(model.window, 0x248), 0, 0x0c, 0x162, nullptr, model.window);
    if (const auto* top = read<const Byte* const*>(model.game, 0xcb60);
        top && model.host->readablePtr(top, sizeof(void*)) && *top && writable(const_cast<Byte*>(*top) + 0x5a4, 4))
        write<int>(const_cast<Byte*>(*top), 0x5a4, 0x23);
}

void openContainerTypePicker(const Model& model)
{
    constexpr Byte prepare[]{0x4c, 0x8b, 0xdc, 0x4d, 0x89, 0x43, 0x18, 0x89, 0x54, 0x24, 0x10};
    if (!model.canAct() || !bytesAt(model.host, openWindowRva, openSignature) ||
        !bytesAt(model.host, 0x3fcc20, prepare)) return;
    write<int>(model.game, 0x129c8, -1);
    reinterpret_cast<void (*)(void*, unsigned, const void*, float, bool)>(model.host->exeBase + 0x3fcc20)
        (model.game, 7, model.object, 0.0f, false);
    reinterpret_cast<OpenWindow>(model.host->exeBase + openWindowRva)
        (model.game, 3, model.object, 0, 7, 0, 0, nullptr, model.window);
}

const void* toolTexture(const Model& model, const char* key, int* labelLocale = nullptr)
{
    if (!bytesAt(model.host, 0x03d8d0, lookupToolSignature)) return nullptr;
    const auto* tool = reinterpret_cast<const Byte* (*)(void*, const char*)>(model.host->exeBase + 0x03d8d0)(model.game, key);
    if (!tool || !model.host->readablePtr(tool, 0x60)) return nullptr;
    if (labelLocale) *labelLocale = read<int>(tool, 0x40);
    return read<const void*>(tool, 0x58);
}

struct ResidenceInvitation {
    std::size_t texture;
    int locale;
    const char* label;
    bool dollars;
    int limit;
    float feeMultiplier;
};

constexpr ResidenceInvitation residenceInvitations[]{
    {0xb680, 0x916, "Invite 10 immigrants from the third world", true, 10, 1.f},
    {0xb688, 0x915, "Invite 10 immigrants from the Soviet bloc", false, 10, 1.f},
    {0xb690, 0x917, "Invite 5 immigrants (experts) from the Soviet bloc", false, 5, 2.5f},
};

struct ImmigrationMarket {
    std::size_t wallet, price, permission, modifier, averagePrice;
    std::size_t count, total, cityCount, cityTotal;
    int closedNotice;
};

constexpr ImmigrationMarket immigrationMarket(bool dollars)
{
    return dollars ? ImmigrationMarket{0x5a8, 0xeac, 0x13750, 0x13754, 0x11600, 0x11620, 0x11608, 0x258, 0x240, 0x908d}
                   : ImmigrationMarket{0x5b0, 0xeb0, 0x13748, 0x1374c, 0x11604, 0x1161c, 0x1160c, 0x254, 0x244, 0x908c};
}

constexpr std::size_t immigrantCreatorRva = 0x864b80;
constexpr std::size_t houseResidents = 0xbc0;
constexpr Byte immigrantCreatorSignature[]{0x48, 0x8b, 0xc4, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57,
                                            0x48, 0x81, 0xec, 0xd0, 0, 0, 0};

std::optional<int> residenceVacancy(const Model& model)
{
    if (model.type != 2 || model.subtype == 1 || !model.definition || read<Byte>(model.object, 0xea8) ||
        read<const void*>(model.object, 0x5d0) || !(read<float>(model.object, 0x604) >= 1.f) ||
        !bytesAt(model.host, immigrantCreatorRva, immigrantCreatorSignature)) return std::nullopt;
    const auto* flats = read<const Byte*>(model.definition, 0x3a8);
    if (!flats || !model.host->readablePtr(flats, 0x90)) return std::nullopt;
    const float capacity = read<float>(flats, 0x8c);
    const auto people = span(model.host, model.object, houseResidents, 100000);
    if (!people.valid || !std::isfinite(capacity) || capacity < 0.f || capacity > 100000.f) return std::nullopt;
    int occupied = 0;
    for (std::size_t i = 0; i < people.count; ++i) {
        const auto* citizen = people.first[i];
        if (!citizen || !model.host->readablePtr(citizen, 0xd0)) return std::nullopt;
        if (!read<const void*>(citizen, 0xc8)) ++occupied;
    }
    return std::max(0, static_cast<int>(capacity) - occupied);
}

struct ImmigrationQuote {
    int adults = 0;
    int notice = 0;
    float fee = 0.f;
    float ledgerFee = 0.f;
};

ImmigrationQuote residenceInvitationQuote(const Model& model, const ResidenceInvitation& invitation, int vacancies)
{
    const auto market = immigrationMarket(invitation.dollars);
    auto balance = read<double>(model.game, market.wallet);
    const float basePrice = read<float>(model.game, market.price);
    if (!vacancies || read<Byte>(model.game, 0x10c0) || !std::isfinite(balance) ||
        !std::isfinite(basePrice) || basePrice < 0.f || balance <= basePrice) return {};
    const bool tutorial = !invitation.dollars && invitation.limit == 10 && read<int>(model.game, 0x13230) != -1;
    float modifier = 1.f;
    if (tutorial) {
        constexpr char command[] = "InviteMigrants";
        const auto* game = static_cast<const Byte*>(model.game);
        if (std::memcmp(game + 0x13400, command, sizeof command) || read<const void*>(game, 0x133f0) != model.object ||
            read<Byte>(game, 0x1336c)) return {0, 0x983e};
    } else {
        if (!read<Byte>(model.game, market.permission)) return {0, market.closedNotice};
        modifier = read<float>(model.game, market.modifier);
    }
    const float fee = basePrice * invitation.feeMultiplier * modifier;
    const float ledger = read<float>(model.game, market.averagePrice) * invitation.feeMultiplier * modifier;
    if (!std::isfinite(fee) || fee < 0.f || !std::isfinite(ledger) || ledger < 0.f) return {};
    int adults = 0;
    while (adults < std::min(vacancies, invitation.limit) && balance > fee) {
        balance -= fee;
        ++adults;
    }
    return {adults, 0, fee, ledger};
}

Span<Byte*> immigrantRoster(const Model& model, void* owner, std::size_t offset, std::size_t max)
{
    const auto roster = span<Byte*>(model.host, owner, offset, max);
    const auto first = read<std::uintptr_t>(owner, offset);
    const auto end = read<std::uintptr_t>(owner, offset + 8);
    const auto capacity = read<std::uintptr_t>(owner, offset + 16);
    if (!roster.valid || !writable(static_cast<Byte*>(owner) + offset, 24) ||
        capacity < end || (capacity - first) % sizeof(void*) || (capacity - first) / sizeof(void*) > 2 * max ||
        (capacity != first && !writable(reinterpret_cast<const void*>(first), capacity - first))) return {};
    return roster;
}

Byte* createResidenceImmigrant(const Model& model, bool dollars, bool child)
{
    const auto world = immigrantRoster(model, model.game, republicCitizens, 1'000'000);
    const auto home = immigrantRoster(model, model.object, houseResidents, 100000);
    if (!world.valid || !home.valid) return nullptr;
    using Create = void (*)(void*, void*, bool, bool, bool, bool);
    reinterpret_cast<Create>(model.host->exeBase + immigrantCreatorRva)(model.game, model.object, child, !dollars, dollars, false);
    const auto worldAfter = span<Byte*>(model.host, model.game, republicCitizens, 1'000'000);
    const auto homeAfter = span<Byte*>(model.host, model.object, houseResidents, 100000);
    if (worldAfter.count != world.count + 1 || homeAfter.count != home.count + 1) return nullptr;
    auto* citizen = worldAfter.first[world.count];
    return citizen && citizen == homeAfter.first[home.count] && model.host->readablePtr(citizen, 0xd0) &&
        read<const void*>(citizen, 0x20) == model.object ? citizen : nullptr;
}

void inviteResidenceImmigrants(const Model& model, const ResidenceInvitation& invitation)
{
    const auto vacancies = residenceVacancy(model);
    if (!vacancies || !model.canAct()) return;
    const auto quote = residenceInvitationQuote(model, invitation, *vacancies);
    if (quote.notice) {
        if (bytesAt(model.host, openWindowRva, openSignature))
            reinterpret_cast<OpenWindow>(model.host->exeBase + openWindowRva)
                (model.game, 1, nullptr, 4, 0, 1, quote.notice, nullptr, model.window);
        return;
    }
    if (!quote.adults) return;

    const auto market = immigrationMarket(invitation.dollars);
    const auto* city = read<const Byte*>(model.object, 0x108);
    auto* ledger = city && model.host->readablePtr(city, 0x1c0) ? read<Byte*>(city, 0x1b8) : nullptr;
    auto* game = static_cast<Byte*>(model.game);
    if (!writable(game + market.wallet, sizeof(double)) || !writable(game + 0x11608, 0x1c) ||
        !ledger || !writable(ledger + 0x240, 0x1c) || !std::isfinite(read<float>(game, market.total)) ||
        !std::isfinite(read<float>(ledger, market.cityTotal)) ||
        read<int>(game, market.count) > INT32_MAX - quote.adults ||
        read<int>(ledger, market.cityCount) > INT32_MAX - quote.adults) return;
    const auto random = read<int (*)()>(model.host->exeBase, 0x8b30e8);
    const auto education = read<float (*)(float, float)>(model.host->exeBase, 0x8b1ad8);
    const bool expert = invitation.limit == 5;
    if (!random || (expert && !education)) return;

    constexpr Byte sound[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x57};
    for (int i = 0; i < quote.adults; ++i) {
        const auto balance = read<double>(game, market.wallet);
        if (!std::isfinite(balance) || balance <= quote.fee) break;
        auto* adult = createResidenceImmigrant(model, invitation.dollars, false);
        if (!adult) break;
        if (expert && writable(adult + 0xa8, sizeof(float))) write(adult, 0xa8, education(2.05f, 2.3f));
        write(game, market.wallet, balance - quote.fee);
        write(game, market.count, read<int>(game, market.count) + 1);
        write(game, market.total, read<float>(game, market.total) + quote.ledgerFee);
        write(ledger, market.cityCount, read<int>(ledger, market.cityCount) + 1);
        write(ledger, market.cityTotal, read<float>(ledger, market.cityTotal) + quote.ledgerFee);
        if (random() % (invitation.dollars ? 3 : 2) == 0) {
            if (auto* child = createResidenceImmigrant(model, invitation.dollars, true);
                child && writable(child + 0xc8, sizeof(void*)) && writable(adult + 0xb0, sizeof(void*))) {
                write(child, 0xc8, adult);
                write(adult, 0xb0, child);
            }
        }
        if (i == 0 && bytesAt(model.host, 0x422e60, sound))
            reinterpret_cast<void (*)(void*, const char*, bool)>(model.host->exeBase + 0x422e60)
                (game, invitation.dollars ? "building_invite_imigrant_usd" : "building_invite_imigrant_rub", true);
    }
}

struct RibbonRequest {
    void* game = nullptr;
    const Byte* window = nullptr;
    const Byte* object = nullptr;
    int frame = -1;
    RibbonAction action = RibbonAction::None;
    int value = 0;
};

struct PreviewRequest {
    void* game = nullptr;
    const Byte* window = nullptr;
    const Byte* object = nullptr;
    int frame = -1;
    std::uint64_t mode = 0;
};

RibbonRequest ribbonRequest;
PreviewRequest previewRequest;
PreviewRequest activePreview;
constexpr std::size_t previewOffset = 0x130d0;
constexpr Byte previewDrawSignature[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x54};
constexpr Byte walkInitSignature[]{0x48, 0x8b, 0xc4, 0x55, 0x57, 0x41, 0x54, 0x41, 0x56};

} // namespace

bool keepJusticeCaseInspector(const TsmHost* host, void* game, const void* window)
{
    const auto& group = justiceNavigation;
    if (!group.owner) return false;
    const auto validGroup = [&] {
        if (group.game != game || !matchesGame(host, game)) return false;
        const auto windows = span(host, game, windowsOffset, 1024);
        const auto* front = native::frontWindow(game);
        if (!front || (front != group.owner && front != group.locationWindow && front != group.accusedWindow) ||
            !windows.contains(group.owner) || !windows.contains(group.locationWindow) ||
            !host->readablePtr(group.owner, selectedCaseOffset + sizeof(int)) ||
            group.owner[0] || group.owner[1] || read<int>(group.owner, selectedCaseOffset) != group.row) return false;
        const auto* building = read<const Byte*>(group.owner, 0x240);
        if (!building || !host->readablePtr(building, justiceCasesOffset + 16) ||
            !span(host, game, buildingListOffset, 1'000'000).contains(building)) return false;
        const auto cases = span(host, building, justiceCasesOffset, 10000);
        if (group.row < 0 || static_cast<std::size_t>(group.row) >= cases.count ||
            cases.first[group.row] != group.caseRecord || !host->readablePtr(group.caseRecord, 0x24) ||
            !span(host, game, 0xd308, 1'000'000).contains(group.caseRecord) ||
            !matchingJusticeWindow(host, group.locationWindow, read<const Byte*>(group.caseRecord, 8), 0)) return false;
        return !group.accusedWindow || (windows.contains(group.accusedWindow) &&
            matchingJusticeWindow(host, group.accusedWindow, read<const Byte*>(group.caseRecord, 0x18), 2));
    };
    if (!validGroup()) {
        justiceNavigation = {};
        return false;
    }
    return window == group.owner || window == group.locationWindow || window == group.accusedWindow;
}

BuildingThumbnailStatus drawBuildingThumbnailStatus(const TsmHost* host, void* game,
                                                     const native::BuildingInfo& building,
                                                     ImVec2 min, ImVec2 max, bool hasCornerBadge)
{
    const auto model = selected(host, game, building, true, true);
    constexpr Byte warningFunction[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10,
                                     0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xec, 0x30};
    using BuildingWarnings = bool (*)(void*, const void*, wchar_t*);
    if (!model.object || !bytesAt(host, 0x7a7e30, warningFunction)) {
        itemTooltip("%s", building.name);
        return {};
    }

    // Stock's shared warning collector writes localized maintenance and machine condition text.
    alignas(4) wchar_t message[4096]{};
    const auto collect = reinterpret_cast<BuildingWarnings>(host->exeBase + 0x7a7e30);
    constexpr std::size_t burningOffset = 0x1198;
    const bool burning = read<Byte>(model.object, burningOffset);
    using BuildingProblem = bool (*)(void*, const void*);
    constexpr Byte roadWarning[]{0x48, 0x83, 0xec, 0x08, 0x48, 0x8b, 0x8a, 0x18, 0x03, 0, 0};
    const bool canCheckPower = bytesAt(host, 0x1d5130, buildingPowerProblem);
    const bool canCheckRoad = host->readablePtr(model.definition, 0xb58) && bytesAt(host, 0x1d4ea0, roadWarning);
    const bool cablewayPole = isCablewayPole(model);
    const bool cargoStation = model.type == cargoStationType && !isCablewayStation(model);
    const bool visitor = !burning && nativeVisitorBody(model);
    const bool testing = !burning && nativeRocketTesting(model);
    const bool mission = !burning && nativeMissionControl(model);
    const bool stopped = (visitor || testing || mission) && !read<int>(model.object, 0xdec) &&
        (model.type == cinemaType || read<int>(model.definition, 0xa1c) != 0);
    const bool noPower = !burning && !cablewayPole && canCheckPower &&
        (reinterpret_cast<BuildingProblem>(host->exeBase + 0x1d5130)(game, model.object) ||
         ((testing || mission) && read<Byte>(game, 0xcc78)));
    const bool noEmergencyRoad = !burning && !cablewayPole && (!noPower || model.type == waitingStationType ||
        model.type == passengerStationType || cargoStation || isCablewayStation(model) || testing ||
        model.type == 0x24) &&
        canCheckRoad &&
        reinterpret_cast<BuildingProblem>(host->exeBase + 0x1d4ea0)(game, model.object);
    const bool maintenance = !burning && collect(game, model.object, message);
    const auto railway = !burning && model.type == waitingStationType ? waitingStationRailWarning(model) : std::string{};
    std::string details;
    if (testing) rocketTestingStaffWarning(model, details);
    if (!burning && model.type == 0x14) customsHouseWarnings(model, details);
    if (!burning && model.type == 0x27) accountingOfficeWarnings(model, details);
    if (burning) details = model.label(0x36b0, "The building is on fire!");
    if (noPower) appendWarning(details, model.label(0x95a, "No electricity"));
    if (!burning && cargoStation) appendWarning(details, cargoStationConnectionWarning(model));
    appendWarning(details, railway);
    if (noEmergencyRoad) appendWarning(details, model.label(0x954, "Emergency vehicles need a road connection"));
    if (maintenance) {
        char text[1024]{};
        WideCharToMultiByte(CP_UTF8, 0, message, -1, text, sizeof text, nullptr, nullptr);
        appendWarning(details, text);
    }
    if (!burning && model.type == broadcastType) {
        const auto staff = span(host, model.object, 0xbc0, 10000);
        if (staff.valid) {
            int actors = 0, tech = 0;
            for (std::size_t i = 0; i < staff.count; ++i) {
                const auto* p = staff.first[i];
                if (!p || !host->readablePtr(p, 0x98)) continue;
                if (read<Byte>(p, 0x94)) ++actors;
                else ++tech;
            }
            if (staff.count == 0) appendWarning(details, model.label(0xab1, "Missing actors and staff"));
            else {
                if (actors == 0) appendWarning(details, model.label(0xaaf, "Missing actors/moderators"));
                if (tech == 0) appendWarning(details, model.label(0xab0, "Missing staff"));
            }
        }
    }
    if (!burning && model.type == 0x2c && model.definition && host->readablePtr(model.definition, 0xc5c)) {
        const bool loader = read<int>(model.definition, 0xc58) >= 0;
        const float raw = read<float>(model.object, 0xfc0);
        if (loader) {
            if (!read<const void*>(model.object, 0x11c8))
                appendWarning(details, model.label(0x88c, "No container type selected"));
            else if (std::isfinite(raw) && raw > 1.05f)
                appendWarning(details, model.label(0x884, "No space for container"));
        } else if (std::isfinite(raw) && raw > 1.05f) {
            appendWarning(details, model.label(0x885, "No space for resources from container"));
        }
    }
    if (!burning && model.type == 0x6d && !read<const void*>(model.object, 0x11c8))
        appendWarning(details, model.label(0x10a0, "No vehicle is scrapped"));
    if (!burning && model.type == 0x69) appendWarning(details, buildingWasteStandWarnings(host, game, building.window));
    if (!burning && cablewayPole) {
        if (cablewayPoleDisconnected(model))
            appendWarning(details, model.label(0xaff, "Cableway pole is not connected"));
    } else if (!burning && isCablewayStation(model)) {
        if (const auto* peer = cablewayPeer(model)) {
            if (canCheckPower &&
                reinterpret_cast<BuildingProblem>(host->exeBase + 0x1d5130)(game, peer))
                appendWarning(details, model.label(0xafc, "Second station is without power supply"));
            if (!read<Byte>(model.object, 0xd11))
                appendWarning(details, model.label(0xb01, "Cableway engine is turned Off"));
        } else {
            appendWarning(details, model.label(0xaf0, "Cableway not connected"));
        }
    } else if (!burning && model.type == passengerStationType) {
        passengerStationWarnings(model, details);
    } else if (!burning && cargoStation) {
        stationFuelWarnings(model, details);
    } else if (visitor) {
        visitorWarnings(model, details);
    } else if (testing) {
        utilityStorageWarnings(model, details, false);
        coldBuildingWarning(model, details);
        unpatrolledCrimeWarning(model, details);
        if (read<float>(model.object, testingProgressOffset) == 0.f)
            appendWarning(details, model.label(0x10a73, "No rocket part or spacecraft for testing"));
    } else if (mission) {
        missionControlWarnings(model, details);
    }
    const auto first = details.find_first_not_of("\r\n");
    const float side = (max.x - min.x) * .52f;
    const float x = hasCornerBadge ? min.x : max.x - side;
    if (first == std::string::npos) {
        itemTooltip("%s", building.name);
        if (stopped) drawSpriteOverlay(gameSprite(host, game, 0x12bd8), {x, max.y - side}, {x + side, max.y});
        if ((testing || mission) && canCheckPower && canCheckRoad) {
            if (!stopped) drawSpriteOverlay(gameSprite(host, game, 0xb580), {x, max.y - side}, {x + side, max.y});
            return {model.label(0x7db, "Operating without issues")};
        }
        if (model.type == shipDockType && canCheckPower && canCheckRoad) {
            drawSpriteOverlay(gameSprite(host, game, 0xb580), {x, max.y - side}, {x + side, max.y});
            return {model.label(0x87f1, "Ship dock is working properly")};
        }
        return {};
    }
    details.erase(0, first);
    constexpr std::size_t collapseWearOffset = 0xec8;
    const bool critical = burning || (read<int>(game, 0x5e4) > 0 && read<double>(model.object, collapseWearOffset) > .85);
    const auto icon = gameSprite(host, game, stopped ? 0x12bd8 : critical ? 0xb598 : 0xb568);
    drawSpriteOverlay(icon, {x, max.y - side}, {x + side, max.y});
    review::nameHoverRegion("Building warnings");
    if (beginItemTooltip()) {
        ImGui::Text("%s\n%s", building.name, critical ? "Error" : "Warning");
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28);
        for (std::size_t start = 0; start < details.size();) {
            const auto end = details.find_first_of("\r\n", start);
            const auto line = details.substr(start, end - start);
            ImGui::TextUnformatted(line.c_str());
            review::nameHoverRegion(line.c_str());
            if (end == std::string::npos) break;
            start = details.find_first_not_of("\r\n", end);
        }
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    return {std::move(details), true};
}

void drawBuildingRibbon(const TsmHost* host, void* game, const native::BuildingInfo& building,
                        const native::BuildingControls& controls)
{
    const auto model = selected(host, game, building, false);
    if (!model.object) return;
    using Action = RibbonAction;
    struct Item {
        std::size_t texture;
        const char* label;
        Action action;
        int value = 0;
        std::uint64_t preview = 0;
        Art fallback = Art::count;
        int disabledNotice = 0;
        const char* tooltip = nullptr;
        const void* directTexture = nullptr;
    };
    std::vector<Item> items;
    items.reserve(24);
    std::array<std::string, std::size(residenceInvitations)> immigrationLabels, immigrationTooltips;
    std::string visitorDecLabel, visitorIncLabel, cancelDemoLabel, batchDepotLabel, fireDispatchLabel, skinLabel, containerLabel, bannerLabel, callHomeLabel;
    const bool demolition = read<Byte>(model.object, 0xea8);
    const bool completed = !demolition && read<float>(model.object, 0x604) >= 1.f;
    if (completed) previewServiceCoverage(model);
    if (!demolition && model.definition && read<int>(game, 0x13230) < 0)
        items.push_back({0xb748, "Demolish building", Action::Demolish});
    if (demolition && bytesAt(host, 0x1b8d00, canCancelDemolitionSignature) &&
        !(read<Byte>(model.object, 0x1198) && read<int>(game, 0x5e0) > 1) &&
        reinterpret_cast<Byte (*)(const void*, const void*)>(host->exeBase + 0x1b8d00)(nullptr, model.object)) {
        const bool canCancel = !bytesAt(host, 0x1b8bb0, demolitionClearSignature) ||
            reinterpret_cast<Byte (*)(const void*, const void*)>(host->exeBase + 0x1b8bb0)(nullptr, model.object);
        cancelDemoLabel = model.label(0x13f, "Cancel demolition");
        items.push_back({0xb750, cancelDemoLabel.c_str(), Action::CancelDemolition, 0, 0, Art::count,
                         canCancel ? 0 : 0x10e7});
    }
    if (!demolition && model.definition && read<Byte>(model.object, 0x1198) &&
        model.type != 0x60 &&
        (static_cast<unsigned>(model.type) > 0x34u ||
         ((0x10000010008000ULL >> static_cast<unsigned>(model.type)) & 1ULL) == 0) &&
        buildingWorkRatio(model) >= 1.f && span(host, model.object, 0xc70, 10000).count > 0) {
        int depotLocale = 0;
        const void* tex = toolTexture(model, "vehicle_godepo_batch", &depotLocale);
        batchDepotLabel = depotLocale > 0 ? model.label(depotLocale, "Send all vehicles to depot")
                                          : std::string("Send all vehicles to depot");
        items.push_back({0, batchDepotLabel.c_str(), Action::SendVehiclesToDepot, 0, 0, Art::cars, 0, nullptr, tex});
    }
    const auto& construction = controls.construction;
    if (construction.canSetRunning)
        items.push_back({construction.running ? 0xb758u : 0xb760u,
                         construction.runningAction.empty() ? (construction.running ? "Suspend construction" : "Resume construction")
                                                            : construction.runningAction.c_str(),
                         Action::RunConstruction, !construction.running});
    if (construction.canFund) {
        items.push_back({0, "Fund construction (RUB)", Action::FundRubles, 0, 0, Art::ruble});
        items.push_back({0, "Fund construction (USD)", Action::FundDollars, 0, 0, Art::dollar});
    }
    if (construction.canCancelFunding)
        items.push_back({construction.funding == native::BuildingFunding::Dollars ? 0xb770u : 0xb768u,
                         "Cancel construction funding", Action::CancelFunding});
    if (construction.available || demolitionSite(model))
        items.push_back({0, demolition ? "Manage demolition offices" : "Manage construction offices",
                         Action::ManageOffices, 0, 0, Art::offices});
    if (completed && model.type == 0x1a) {
        fireDispatchLabel = model.label(0xc19, "Manually send fire truck to fire");
        items.push_back({0, fireDispatchLabel.c_str(), Action::DispatchFireTruck, 0, 0, Art::building, 0, nullptr,
                         toolTexture(model, "firestation_addfire")});
    }
    if (completed && buildingHasAlternateSkins(model)) {
        skinLabel = model.label(0x7be, "Change color/skin");
        items.push_back({0xb010, skinLabel.c_str(), Action::ChangeSkin});
    }
    if (model.definition && host->readablePtr(model.definition, 0xc04) &&
        (read<float>(model.definition, 0xbf8) != 0.f || read<float>(model.definition, 0xbfc) != 0.f ||
         read<float>(model.definition, 0xc00) != 0.f)) {
        bannerLabel = model.label(0x95f, "Building transparent");
        items.push_back({0xb3d0, bannerLabel.c_str(), Action::EditBuildingBanner});
    }
    if (buildingCanCallVehiclesHome(model, completed)) {
        callHomeLabel = model.label(0x4e2a, "Call all vehicles home");
        items.push_back({0xb020, callHomeLabel.c_str(), Action::CallVehiclesHome});
    }
    std::string sellAllLabel;
    if (buildingCanRequestSellAll(host, game, model.window, model.object)) {
        sellAllLabel = model.label(0x4e29, "Sell all vehicles");
        items.push_back({0, sellAllLabel.c_str(), Action::SellAllVehicles, 0, 0, Art::cars});
    }
    if (completed) {
        const auto& workforce = controls.workforce;
        if (workforce.editable) {
            const int capacity = workforce.workerCapacity ? workforce.workerCapacity : workforce.engineerCapacity;
            const int limit = workforce.workerCapacity ? workforce.workerLimit : workforce.engineerLimit;
            const int step = capacity > 200 ? 30 : capacity > 120 ? 20 : capacity > 20 ? 5 : 1;
            items.push_back({0xb740, "Decrease worker limit", Action::FewerWorkers, std::max(0, limit - step),
                             0, Art::count, limit > 0 ? 0 : -1});
            items.push_back({0xb738, "Increase worker limit", Action::MoreWorkers, std::min(capacity, limit + step),
                             0, Art::count, limit < capacity ? 0 : -1});
        } else if (model.definition && (read<int>(model.definition, 0xa1c) > 0 || read<int>(model.definition, 0xa20) > 0)) {
            const int workerCap = read<int>(model.definition, 0xa1c);
            const int engineerCap = read<int>(model.definition, 0xa20);
            const int capacity = workerCap > 0 ? workerCap : engineerCap;
            const std::size_t off = workerCap > 0 ? 0xdec : 0xdf0;
            const int limit = std::clamp(read<int>(model.object, off), 0, capacity);
            const int step = capacity > 200 ? 30 : capacity > 120 ? 20 : capacity > 20 ? 5 : 1;
            visitorDecLabel = model.type == 0x15 ? model.label(0xa64, "Decrease visitor limit")
                                                 : model.label(0x142, "Decrease worker limit");
            visitorIncLabel = model.type == 0x15 ? model.label(0xa63, "Increase visitor limit")
                                                 : model.label(0x141, "Increase worker limit");
            items.push_back({0xb740, visitorDecLabel.c_str(), Action::FewerVisitors, std::max(0, limit - step),
                             0, Art::count, limit > 0 ? 0 : -1});
            items.push_back({0xb738, visitorIncLabel.c_str(), Action::MoreVisitors, std::min(capacity, limit + step),
                             0, Art::count, limit < capacity ? 0 : -1});
        }
        const auto purchases = buildingPurchases(host, game, building.window);
        if (purchases.resources) {
            items.push_back({0xb328, "Buy resources (RUB)", Action::BuyResourcesRubles});
            items.push_back({0xb320, "Buy resources (USD)", Action::BuyResourcesDollars});
        }
        if (purchases.vehicles) {
            if (purchases.rubleVehicleNotice >= 0)
                items.push_back({0xb350, "Buy vehicles (RUB)", Action::BuyVehiclesRubles, 0, 0, Art::count, purchases.rubleVehicleNotice});
            if (purchases.dollarVehicleNotice >= 0)
                items.push_back({0xb348, "Buy vehicles (USD)", Action::BuyVehiclesDollars, 0, 0, Art::count, purchases.dollarVehicleNotice});
        }
        for (const int currency : {2, 1}) {
            const int notice = usedVehiclePurchaseNotice(host, game, building.object, currency);
            if (!notice) continue;
            const auto texture = currency == 2 ? 0xb360u : 0xb358u;
            const auto* label = currency == 2 ? "Purchase used vehicle (RUB)" : "Purchase used vehicle (USD)";
            items.push_back({texture, label, Action::BuyUsedVehicles, currency, 0, Art::count, notice == 0x10d3 ? 0 : notice});
        }
        if (model.type == 0x28 && model.subtype != 0x1a && model.subtype != 0x2b)
            items.push_back({0, "Add vehicle to production", Action::ChooseProduction, 0, 0, Art::building});
        if (model.definition && host->readablePtr(model.definition, 0xc5c) &&
            read<int>(model.definition, 0xc58) >= 0) {
            containerLabel = model.label(0x88b, "Set container type");
            items.push_back({0xb058, containerLabel.c_str(), Action::SetContainerType});
        }
        if (model.type == 2) {
            const auto [residents, graduates] = relocations(model);
            items.push_back({0xb6a0, "Relocate residents", Action::Relocate, 0, 0, Art::count, residents ? 0 : -1});
            items.push_back({0xb6a8, "Relocate graduates", Action::RelocateGraduates, 0, 0, Art::count, graduates ? 0 : -1});
            if (const auto vacant = residenceVacancy(model)) {
                for (std::size_t i = 0; i < std::size(residenceInvitations); ++i) {
                    const auto& invitation = residenceInvitations[i];
                    const auto quote = residenceInvitationQuote(model, invitation, *vacant);
                    auto& label = immigrationLabels[i];
                    auto& tip = immigrationTooltips[i];
                    label = model.label(invitation.locale, invitation.label);
                    tip = label;
                    if (quote.adults) {
                        char price[128];
                        const auto* currency = invitation.dollars ? "USD" : "RUB";
                        std::snprintf(price, sizeof price, "%d adults  %.2f %s\n%.2f %s per adult", quote.adults,
                                      double(quote.fee) * quote.adults, currency, double(quote.fee), currency);
                        tip += "\n" + std::string(price);
                    } else if (quote.notice) {
                        tip += "\n" + model.label(quote.notice);
                    } else {
                        tip += *vacant ? "\nInvitation unavailable" : "\nNo vacant flats";
                    }
                    items.push_back({invitation.texture, label.c_str(), Action::InviteResidents, static_cast<int>(i),
                                     0, Art::count, quote.adults || quote.notice ? 0 : -1, tip.c_str()});
                }
            }
        } else if (model.type == 0x4a || model.type == 0x4c) {
            items.push_back({0xb6a0, "Relocate inmates", Action::RelocateInmates, 0, 0, Art::count,
                             span(host, model.object, 0xbd8, 10000).count ? 0 : -1});
        }
    }
    if (model.definition && !demolition && bytesAt(host, 0x467480, previewDrawSignature)) {
        const auto addPreview = [&items](std::size_t texture, const char* label, std::uint64_t mode) {
            items.push_back({texture, label, Action::None, 0, mode});
        };
        using Available = bool (*)(const void*, const void*);
        constexpr Byte walking[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x4c, 0x8b, 0xca, 0x48, 0x85, 0xd2};
        if (bytesAt(host, 0x147290, walking) && bytesAt(host, 0x146f50, walkInitSignature) &&
            !(completed && model.type == 0x69) &&
            reinterpret_cast<Available>(host->exeBase + 0x147290)(game, model.object))
            addPreview(0xb7c8, "Walking distance", 1);
        if (model.type == 0x26 || model.type == 0x29) addPreview(0xb7d0, "Driving distance", 0x10);
        const auto* definition = model.definition;
        if (read<int>(game, 0x5d8) > 0) {
            if (read<float>(definition, 0x990) > 0 || read<float>(definition, 0x98c) > 0)
                addPreview(0xb788, "Electric connections", 0x100);
            if (read<int>(game, 0x5e8) && (read<float>(definition, 0x9bc) > 0 || read<float>(definition, 0x9b8) > 0))
                addPreview(0xb790, "Heating connections", 0x1000);
        }
        if (read<int>(game, 0x5dc) && host->readablePtr(definition, 0xa50)) {
            if (model.type == 0x5b || (model.type != 0x61 && read<int>(definition, 0xa48) >= 0))
                addPreview(0xb798, "Water connections", 0x10000);
            if (model.type == 0x5e || (model.type != 0x62 && read<int>(definition, 0xa4c) >= 0))
                addPreview(0xb7a0, "Sewage connections", 0x100000);
        }
        constexpr Byte waste[]{0x48, 0x83, 0xec, 0x28, 0x48, 0x85, 0xd2, 0x74, 0x17};
        if (completed && read<int>(game, 0x5e0) > 0 && model.type != 0x14 &&
            (model.type == 0x69 || (bytesAt(host, 0x1a9220, waste) &&
             reinterpret_cast<Available>(host->exeBase + 0x1a9220)(game, model.object))))
            addPreview(0xb7a8, "Waste collection", 0x1000000);
    }
    if (items.empty()) return;

    ImGui::PushID(model.object);
    const float side = std::floor(ImGui::GetTextLineHeight() * 1.65f);
    const float gap = 2.f;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2{gap, 3});
    ImGui::PushStyleColor(ImGuiCol_Button, {0, 0, 0, 0});
    const auto columns = static_cast<std::size_t>(std::max(1.f, (ImGui::GetContentRegionAvail().x + gap) / (side + gap)));
    const auto slots = columns * 2;
    const bool overflow = items.size() > slots;
    const auto inlineCount = overflow ? slots - 1 : items.size();
    const auto draw = [&](const Item& item, bool inMenu) {
        auto icon = item.directTexture ? managedSprite(host, item.directTexture)
            : item.texture ? managedSprite(host, read<const void*>(game, item.texture))
                           : sprite(item.fallback);
        if (!icon.image && item.fallback != Art::count) icon = sprite(item.fallback);
        if (item.action == Action::SellAllVehicles) {
            ImVec2 dimensions;
            if (const auto art = artworkSprite("editor/buildingtab_sellall.png", dimensions); art.image)
                icon = art;
        }
        ImGui::PushID(item.label);
        ImGui::BeginDisabled(item.disabledNotice != 0);
        const bool framed = !inMenu && icon.image;
        const bool pressed = framed ? framedIconButton(item.label, icon, side) : icon.image
            ? ImGui::ImageButton("##action", icon.image, {side, side}, icon.min, icon.max)
            : inMenu ? ImGui::Button(item.label) : ImGui::Button("?", {side, side});
        if (!framed) review::nameItem(item.label);
        const bool hover = ImGui::IsItemHovered();
        if (item.preview && hover) previewRequest = {game, model.window, model.object, ImGui::GetFrameCount(), item.preview};
        if (pressed && item.action != Action::None)
            ribbonRequest = {game, model.window, model.object, ImGui::GetFrameCount(), item.action, item.value};
        if (item.tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
            live_ui::tooltip("%s", item.tooltip);
        } else if (item.disabledNotice > 0 && beginItemTooltip(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
            const auto* fallback = item.disabledNotice == 0x10e4 ? "No compatible used vehicle"
                : item.disabledNotice == 0x10e7 ? "Too much waste on demolition." : "No used vehicle to sell";
            const auto label = model.label(item.disabledNotice, fallback);
            ImGui::TextUnformatted(label.c_str());
            ImGui::EndTooltip();
        }
        ImGui::EndDisabled();
        if (!inMenu && !framed && !item.tooltip) live_ui::itemTooltip("%s", item.label);
        else if (inMenu && icon.image) {
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(item.label);
        }
        ImGui::PopID();
    };
    for (std::size_t i = 0; i < inlineCount; ++i) {
        if (i % columns) ImGui::SameLine();
        draw(items[i], false);
    }
    if (overflow) {
        if (inlineCount % columns) ImGui::SameLine();
        if (ImGui::Button("…##building actions", {side, side})) ImGui::OpenPopup("Building actions");
        review::nameItem("More building actions");
        live_ui::itemTooltip("More building actions");
        if (ImGui::BeginPopup("Building actions")) {
            for (std::size_t i = inlineCount; i < items.size(); ++i) draw(items[i], true);
            if (ribbonRequest.frame == ImGui::GetFrameCount()) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    ImGui::PopID();
}

void applyBuildingRibbon(const TsmHost* host, void* game)
{
    const auto request = std::exchange(ribbonRequest, {});
    if (request.game != game || request.frame != ImGui::GetFrameCount()) return;
    const auto model = selected(host, game, native::buildingInfo(game, request.window), false);
    if (!model.object || model.window != request.window || model.object != request.object || !model.canAct()) return;
    using Action = RibbonAction;
    using Control = native::BuildingControl;
    using Funding = native::BuildingFunding;
    switch (request.action) {
    case Action::None: break;
    case Action::Demolish:
        if (read<int>(game, 0x13230) < 0 && !read<Byte>(model.object, 0xea8) && bytesAt(host, openWindowRva, openSignature))
            reinterpret_cast<OpenWindow>(host->exeBase + openWindowRva)(game, 1, model.object, 0, 0, 3, 0x424, nullptr, model.window);
        break;
    case Action::CancelDemolition:
        if (read<Byte>(model.object, 0xea8) && writable(const_cast<Byte*>(model.object) + 0xeb0, 1))
            write<Byte>(const_cast<Byte*>(model.object), 0xeb0, 1);
        break;
    case Action::SendVehiclesToDepot: activateObjectTool(model, "vehicle_godepo_batch"); break;
    case Action::DispatchFireTruck:
        if (bytesAt(host, 0x03d8d0, lookupToolSignature)) {
            const auto* tool = reinterpret_cast<const void* (*)(void*, const char*)>(host->exeBase + 0x03d8d0)
                (game, "firestation_addfire");
            if (tool && read<const void*>(game, activeToolOffset) == tool) write<const void*>(game, activeToolOffset, nullptr);
            else activateObjectTool(model, "firestation_addfire");
        }
        break;
    case Action::ChangeSkin: cycleBuildingSkin(model); break;
    case Action::SetContainerType: openContainerTypePicker(model); break;
    case Action::EditBuildingBanner: editBuildingBanner(model); break;
    case Action::CallVehiclesHome: callBuildingVehiclesHome(model); break;
    case Action::Relocate: activateObjectTool(model, "worker_relocate"); break;
    case Action::RelocateGraduates: activateObjectTool(model, "worker_relocate_educated"); break;
    case Action::RelocateInmates: activateObjectTool(model, "worker_relocate_inmate"); break;
    case Action::InviteResidents:
        if (request.value >= 0 && std::size_t(request.value) < std::size(residenceInvitations))
            inviteResidenceImmigrants(model, residenceInvitations[request.value]);
        break;
    case Action::RunConstruction: native::setBuildingControl(host, game, model.window, Control::ConstructionRunning, request.value); break;
    case Action::FundRubles: native::setBuildingControl(host, game, model.window, Control::ConstructionFunding, int(Funding::Rubles)); break;
    case Action::FundDollars: native::setBuildingControl(host, game, model.window, Control::ConstructionFunding, int(Funding::Dollars)); break;
    case Action::CancelFunding: native::setBuildingControl(host, game, model.window, Control::ConstructionFunding, int(Funding::AssignedOffices)); break;
    case Action::FewerWorkers:
    case Action::MoreWorkers: native::setBuildingControl(host, game, model.window, Control::WorkerLimit, request.value); break;
    case Action::FewerVisitors:
    case Action::MoreVisitors:
        if (model.definition) {
            const int workerCap = read<int>(model.definition, 0xa1c);
            const int engineerCap = read<int>(model.definition, 0xa20);
            const std::size_t off = workerCap > 0 ? 0xdec : 0xdf0;
            if (writable(const_cast<Byte*>(model.object) + off, sizeof(int))) {
                write(model.object, off, request.value);
                if (workerCap > 0 && engineerCap > 0)
                    write(model.object, 0xdf0, int(float(engineerCap) * (float(request.value) / float(workerCap))));
            }
        }
        break;
    case Action::BuyResourcesRubles: openBuildingPurchase(host, game, model.window, false, false); break;
    case Action::BuyResourcesDollars: openBuildingPurchase(host, game, model.window, false, true); break;
    case Action::BuyVehiclesRubles: openBuildingPurchase(host, game, model.window, true, false); break;
    case Action::BuyVehiclesDollars: openBuildingPurchase(host, game, model.window, true, true); break;
    case Action::BuyUsedVehicles: openUsedVehiclePurchase(host, game, model.object, model.window, request.value); break;
    case Action::SellAllVehicles: requestSellAllVehicles(host, game, model.window); break;
    case Action::ChooseProduction: chooseProduction(model); break;
    case Action::ManageOffices: model.openObject(model.object, 0, 4, demolitionSite(model) ? 0xe : 8); break;
    }
}

void renderBuildingPreview(const TsmHost* host, void* game)
{
    finishServiceCoverage(host, game);
    const auto request = std::exchange(previewRequest, {});
    if ((!request.mode && !activePreview.mode) || !matchesGame(host, game)) return;
    auto* preview = static_cast<Byte*>(game) + previewOffset;
    const auto model = request.mode && request.game == game && request.frame == ImGui::GetFrameCount()
        ? selected(host, game, native::buildingInfo(game, request.window), false) : Model{};
    if (!model.object || model.window != request.window || model.object != request.object || !model.canPreview()) {
        if (activePreview.game == game && read<const void*>(preview, 0x18) == activePreview.object &&
            read<std::uint64_t>(preview, 8) == activePreview.mode) {
            write<Byte>(preview, 0, 0);
            write<std::uint64_t>(preview, 8, 0);
        }
        activePreview = {};
        return;
    }

    if (request.mode == 1 && read<Byte>(model.object, 0xca0))
        reinterpret_cast<void (*)(void*, void*)>(host->exeBase + 0x146f50)(game, model.object);
    const bool ready = read<Byte>(preview, 0) && read<const void*>(preview, 0x18) == model.object &&
        read<std::uint64_t>(preview, 0x10) == request.mode;
    write<Byte>(preview, 0, static_cast<Byte>(ready));
    write<Byte>(preview, 1, 0);
    write<std::uint64_t>(preview, 8, request.mode);
    write(preview, 0x18, model.object);
    write<std::uint64_t>(preview, 0x20, 0);
    write<std::uint64_t>(preview, 0x28, 0);
    write(preview, 0x48, read<const void*>(preview, 0x40));
    activePreview = request;

    // Draw the game's world markers behind the ImGui inspector using its world projection.
    const auto begin = read<void (*)(void*, const char*, bool)>(host->exeBase, 0x8b19b8);
    const auto end = read<void (*)(void*)>(host->exeBase, 0x8b1998);
    const auto print = read<void (*)(void*, char*)>(host->exeBase, 0x8b1910);
    if (!begin || !end || !print) return;
    constexpr std::size_t scales[]{0xa0e7ac, 0xa34d80, 0xa9f304};
    std::array<float, std::size(scales)> oldScale;
    for (std::size_t i = 0; i < oldScale.size(); ++i) {
        oldScale[i] = read<float>(host->exeBase, scales[i]);
        write(host->exeBase, scales[i], 1.f);
    }
    auto* panel = host->exeBase + 0xa08070;
    begin(panel, nullptr, false);
    reinterpret_cast<void (*)(void*)>(host->exeBase + 0x467480)(preview);
    end(panel);
    char fontPass[] = "Basic";
    print(host->exeBase + 0x9e0fc0, fontPass);
    for (std::size_t i = 0; i < oldScale.size(); ++i) write(host->exeBase, scales[i], oldScale[i]);
}

bool buildingHasServices(const TsmHost* host, void* game, const native::BuildingInfo& building)
{
    return hasServices(selected(host, game, building, true, true)) ||
           demolitionSite(selected(host, game, building, false));
}

void previewWaterConnection(const TsmHost* host, void* game, const native::BuildingInfo& building, int port)
{
    const auto model = selected(host, game, building, false, true);
    if (port < 0 || !model.definition || !model.canPreview() || !bytesAt(host, roadOutlineRva, roadOutlineSignature)) return;
    constexpr std::size_t stride = 0x60;
    const auto first = read<std::uintptr_t>(model.object, 0xa10);
    const auto end = read<std::uintptr_t>(model.object, 0xa18);
    if (!first || end < first || (end - first) % stride || std::size_t(port) >= (end - first) / stride) return;
    const auto* connection = reinterpret_cast<const Byte*>(first + std::size_t(port) * stride);
    if (!host->readablePtr(connection, stride) || read<int>(connection, 0) != 0x13) return;
    const auto* segment = read<const Byte*>(connection, 0x28);
    if (segment && host->readablePtr(segment, 0x142)) queueNetworkOutline(model, segment, BuildingOutline::Focused);
}

void drawBuildingPeople(const TsmHost* host, void* game, const native::BuildingInfo& building)
{
    const auto model = selected(host, game, building);
    if (!model.object) return;
    const auto people = span(model.host, model.object, 0xbc0, 10000);
    if (!people.valid) return;
    ImGui::PushID(model.object);
    if (model.type == 2) {
        residents(model, building, people);
        ImGui::PopID();
        return;
    }
    if (model.type == 0x14) {
        std::vector<const Byte*> tourists;
        std::vector<const Byte*> foreignWorkers;
        for (std::size_t i = 0; i < people.count; ++i) {
            const auto* person = people.first[i];
            if (!person || !model.host->readablePtr(person, 0x74c)) continue;
            if (read<int>(person, 0x748) == 0) tourists.push_back(person);
            else foreignWorkers.push_back(person);
        }
        ImGui::Text("%s: %zu", model.label(0x927c, "Tourists").c_str(), tourists.size());
        if (!tourists.empty()) {
            ImGui::PushID("Tourists");
            citizenGrid(model, tourists.data(), tourists.size());
            ImGui::PopID();
        }
        ImGui::Text("%s: %zu", model.label(0xdf16, "Foreign workers").c_str(), foreignWorkers.size());
        if (!foreignWorkers.empty()) {
            ImGui::PushID("ForeignWorkers");
            citizenGrid(model, foreignWorkers.data(), foreignWorkers.size());
            ImGui::PopID();
        }
        ImGui::PopID();
        return;
    }
    if (model.type == broadcastType) {
        std::vector<const Byte*> staff, actors;
        for (std::size_t i = 0; i < people.count; ++i) {
            const auto* person = people.first[i];
            if (!person || !model.host->readablePtr(person, 0x98)) continue;
            if (read<Byte>(person, 0x94)) actors.push_back(person);
            else staff.push_back(person);
        }
        const int staffLimit = read<int>(model.object, 0xdec);
        const int actorLimit = read<int>(model.object, 0xdf0);
        const int staffMax = model.definition ? read<int>(model.definition, 0xa1c) : 0;
        const int actorMax = model.definition ? read<int>(model.definition, 0xa20) : 0;
        const auto maxWord = model.label(0x7d4, "max.");
        ImGui::Text("%s: %zu / %d (%s %d)", model.label(0xb59, "Staff").c_str(),
                    staff.size(), staffLimit, maxWord.c_str(), staffMax);
        if (!staff.empty()) {
            ImGui::PushID("BroadcastStaff");
            citizenGrid(model, staff.data(), staff.size());
            ImGui::PopID();
        }
        ImGui::Text("%s: %zu / %d (%s %d)", model.label(0xaaa, "Actors/Moderators").c_str(),
                    actors.size(), actorLimit, maxWord.c_str(), actorMax);
        if (!actors.empty()) {
            ImGui::PushID("BroadcastActors");
            citizenGrid(model, actors.data(), actors.size());
            ImGui::PopID();
        }
        ImGui::PopID();
        return;
    }
    const int workerCap = model.definition ? read<int>(model.definition, 0xa1c) : 0;
    const int engineerCap = model.definition ? read<int>(model.definition, 0xa20) : 0;
    if (workerCap > 0 || engineerCap > 0) {
        std::vector<const Byte*> basic, educated;
        for (std::size_t i = 0; i < people.count; ++i) {
            const auto* person = people.first[i];
            if (!person || !model.host->readablePtr(person, 0x95)) continue;
            if (read<Byte>(person, 0x94)) educated.push_back(person);
            else basic.push_back(person);
        }
        const auto maxWord = model.label(0x7d4, "max.");
        const auto drawClass = [&](int key, const char* fallback, const std::vector<const Byte*>& roster,
                                   int limit, int cap, const char* id) {
            if (cap <= 0) return;
            const auto label = model.label(key, fallback);
            ImGui::Text("%s  %zu / %d (%s %d)", label.c_str(), roster.size(), limit, maxWord.c_str(), cap);
            if (!roster.empty()) {
                ImGui::PushID(id);
                citizenGrid(model, roster.data(), roster.size());
                ImGui::PopID();
            }
        };
        drawClass(0x7d3, "Workers", basic, read<int>(model.object, 0xdec), workerCap, "BasicWorkers");
        drawClass(0x7e6, "University-educated workers", educated, read<int>(model.object, 0xdf0), engineerCap,
                  "EducatedWorkers");
    } else {
        const char* heading = "Staff on duty";
        if (model.type == 0x4a) heading = "Tutors on duty";
        else if (model.type == 0x4c) heading = "Wardens on duty";
        citizenList(model, heading, people, 0, people.count);
    }
    ImGui::PopID();
}

bool drawBuildingServices(const TsmHost* host, void* game, const native::BuildingInfo& building)
{
    const auto model = selected(host, game, building, true, true);
    if (!hasServices(model)) {
        const auto site = selected(host, game, building, false);
        if (!demolitionSite(site)) return false;
        return siteAssignments(site);
    }
    ImGui::PushID(model.object);
    if (fireIncidentAvailable(model)) {
        fireIncident(model);
        ImGui::PopID();
        return true;
    }
    const bool cableway = isCablewayStation(model);
    if (cableway) cablewayStation(model);
    if (model.type == passengerStationType) {
        if (!cableway || cablewaySection(model, model.label(0xafa, "Passengers"), 0x30b)) passengerStation(model);
        drawPassengerStationFuel(host, game, model.window);
    }
    if (cableway) cablewayStationDescription(model);
    if (model.type == 2) housing(model);
    if (const auto* facility = serviceByType(model.type)) service(model, *facility);
    if (model.type == 0x1b) universityResearch(model);
    if (model.type == 7 || model.type == 0x5c) industrySource(model);
    if (model.type == 8) fieldStatus(model);
    if (model.type == 0x21) loyaltyInfluence(model);
    if (model.type == 0x26) parking(model);
    if (model.type == 0x28) productionQueue(model);
    if (model.type == 0x29) carDealer(model);
    if (model.type == 0x2c) containerLoader(model);
    if (model.type == 0x6d) vehicleScrapping(model);
    if (nativeBroadcast(model)) broadcast(model);
    if (nativeRocketTesting(model)) rocketTesting(model);
    if (nativeMissionControl(model)) missionControl(model);
    if (model.type == 0x3c) coolingTower(model);
    if (hasPowerConnectionPriorities(model)) powerConnectionPriorities(model);
    if (foreignPowerAvailable(model)) foreignPowerConnection(model);
    if (foreignPipelineAvailable(model)) foreignPipelineConnection(model);
    if (pollutionStationAvailable(model)) pollutionStation(model);
    if (customsHouseAvailable(model)) customsHouse(model);
    if (animalVehicleStorageAvailable(model)) animalVehicleStorage(model);
    if (pipeValveAvailable(model)) pipeValveStatus(model);
    if (networkThroughputAvailable(model)) networkThroughput(model);
    if (accountingOfficeAvailable(model)) accountingOffice(model);
    if (model.type == 0x47 || model.type == 0x48 || model.type == 0x5b) {
        constexpr Byte heatPriority[]{0x4c, 0x8d, 0x8e, 0x4c, 0x13, 0x00, 0x00};
        constexpr Byte waterSwitchBody[]{0x48, 0x8b, 0xc4, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec, 0xe8, 0x00, 0x00, 0x00};
        const int value = read<int>(model.object, 0x134c);
        const bool verified = model.type == 0x5b ? bytesAt(model.host, 0x7c7d30, waterSwitchBody)
                                                 : bytesAt(model.host, 0x759d22, heatPriority);
        if (value >= 0 && value <= 1 && verified) {
            const auto title = model.label(0x847, "Higher priority");
            ImGui::SeparatorText(model.type == 0x5b ? "Water switch" : "Heating");
            bool higher = value != 0;
            if (stockCheckbox(model.host, model.game, title.c_str(), &higher) && model.canAct() &&
                writable(model.object + 0x134c, sizeof(int)))
                write<int>(model.object, 0x134c, int(higher));
        }
    }
    if (model.type == 0x49 || model.type == 0x4b) lawEnforcement(model);
    if (model.type == 0x4c) prison(model);
    if (projectOfficeType(model.type)) projectOffice(model);
    if (model.type == 0x31) technicalServices(model);
    if (model.type == waitingStationType) waitingStation(model);
    if (model.type == 0x6c) repairOffice(model);
    if (airportTower(model)) airportRunways(model);
    if (connectedTransfer(model)) transferOutputs(model);
    ImGui::PopID();
    return true;
}

bool openResearchTree(const TsmHost* host, void* game, const void* project)
{
    if (!matchesGame(host, game) || !read<Byte>(game, 0x1450b) || read<const void*>(game, 0xd4c8) ||
        !bytesAt(host, openWindowRva, openSignature)) return false;
    const auto records = span<const ResearchRecord>(host, game, researchOffset, 2048);
    if (!records.valid || !records.count) return false;
    int selection = -1;
    if (project) {
        for (std::size_t i = 0; i < records.count; ++i) {
            if (records.first[i].data() == project) {
                selection = static_cast<int>(i);
                break;
            }
        }
        if (selection < 0) return false;
    }
    write<const void*>(game, 0x11850, nullptr);
    const auto open = reinterpret_cast<OpenWindow>(host->exeBase + openWindowRva);
    const auto* window = open(game, 4, nullptr, 4, 0, 0x22, 0, nullptr, nullptr);
    if (!window) return false;
    researchSelection = {window, selection};
    return true;
}

void drawResearchTree(const TsmHost* host, void* game, const void* window)
{
    const Model model{host, game};
    const auto records = span<const ResearchRecord>(host, game, researchOffset, 2048);
    if (!records.valid || !records.count) return;
    constexpr int faculties[]{0x1777, 0x177d, 0x4a66, 0x10b3f};
    constexpr const char* names[]{"Medical university", "Technical university", "Party Headquarters", "Space university"};
    static int faculty = 0;
    static int selection = -1;
    const bool reveal = researchSelection.window == window && researchSelection.project >= 0 &&
                        static_cast<std::size_t>(researchSelection.project) < records.count;
    if (researchSelection.window == window) {
        selection = reveal ? researchSelection.project : -1;
        faculty = 0;
        researchSelection = {};
    }
    const bool facultyOpen = beginCombo("Faculty", faculty ? model.label(faculties[faculty - 1], names[faculty - 1]).c_str()
                                                           : "All faculties");
    review::nameItem("Faculty");
    if (facultyOpen) {
        if (ImGui::Selectable("All faculties", !faculty)) faculty = 0;
        for (int i = 0; i < 4; ++i) {
            if (ImGui::Selectable(model.label(faculties[i], names[i]).c_str(), faculty == i + 1)) faculty = i + 1;
        }
        ImGui::EndCombo();
    }
    if (ImGui::BeginTable("Research browser", 2, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable,
                          {0, ImGui::GetContentRegionAvail().y})) {
        ImGui::TableNextColumn();
        if (ImGui::BeginChild("Projects", {0, 0})) {
            for (std::size_t i = 0; i < records.count; ++i) {
                const auto* record = records.first[i].data();
                if (faculty && read<int>(record, 0x40) != faculty) continue;
                ImGui::PushID(static_cast<int>(i));
                const auto image = managedSprite(host, read<const void*>(record, 0x48));
                if (image.image) {
                    const auto size = ImGui::GetTextLineHeight() * 1.5f;
                    ImGui::Image(image.image, {size, size}, image.min, image.max);
                    ImGui::SameLine();
                }
                const auto title = researchName(model, record);
                if (ImGui::Selectable(title.c_str(), static_cast<int>(i) == selection))
                    selection = static_cast<int>(i);
                if (reveal && static_cast<int>(i) == selection) ImGui::SetScrollHereY(.35f);
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::TableNextColumn();
        if (ImGui::BeginChild("Research details", {0, 0})) {
            if (selection < 0 || static_cast<std::size_t>(selection) >= records.count) {
                ImGui::TextDisabled("Select a research project.");
            } else {
                const auto* record = records.first[selection].data();
                const auto title = researchName(model, record);
                ImGui::SeparatorText(title.c_str());
                review::nameHoverRegion(title.c_str());
                const int category = read<int>(record, 0x40);
                if (category >= 1 && category <= 4)
                    ImGui::TextUnformatted(model.label(faculties[category - 1], names[category - 1]).c_str());
                researchProgress(record);
                const int year = read<int>(record, 0x118);
                if (year > 0) ImGui::Text("Available from %d", year);
                if (const auto* campus = read<const Byte*>(record, 0x128); model.liveBuilding(campus))
                    ImGui::TextWrapped("Research running at %s", model.buildingName(campus).c_str());
                if (researchHasUnlocks(host, record) && ImGui::Button("View research unlocks"))
                    openResearchUnlockCard(host, game, window, record);
                ImGui::SeparatorText("Prerequisites");
                using ResearchKey = std::array<Byte, 0x43>;
                bool found = false;
                for (std::size_t i = 0; i < records.count; ++i) {
                    const auto* prerequisite = records.first[i].data();
                    const auto links = span<const ResearchKey>(host, prerequisite, 0x98, 2048);
                    const auto key = reinterpret_cast<const char*>(record);
                    if (!links.count || !std::memchr(key, 0, 0x40)) continue;
                    const auto end = links.first + links.count;
                    const auto match = std::find_if(links.first, end, [key](const auto& link) {
                        return std::memchr(link.data(), 0, link.size()) &&
                               std::strcmp(key, reinterpret_cast<const char*>(link.data())) == 0;
                    });
                    if (match == end) continue;
                    found = true;
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(researchName(model, prerequisite).c_str())) selection = static_cast<int>(i);
                    ImGui::PopID();
                }
                if (!found) ImGui::TextDisabled("None listed");
            }
        }
        ImGui::EndChild();
        ImGui::EndTable();
    }
}

const void* activeResearchUnlockProject(const TsmHost* host, void* game, const void* popup, const void* parent)
{
    if (!researchPopupAvailable(host, game) || !researchPopupParent(host, game, parent) ||
        !popup || popup != read<const void*>(game, researchPopupOffset) || !host->readablePtr(popup, researchPopupSize) ||
        !read<Byte>(popup, 0x14) || read<Byte>(popup, 0x18) || read<const void*>(popup, 0x68) ||
        read<const void*>(popup, 0x70) || read<const void*>(popup, 0x78) ||
        read<const void*>(popup, 0x80) != host->exeBase + researchPopupBodyRva) return nullptr;
    const auto* project = read<const void*>(host->exeBase, researchPopupProjectRva);
    return liveResearchProject(host, game, project) ? project : nullptr;
}

const void* drawResearchUnlockCard(const TsmHost* host, void* game, const void* project)
{
    if (!researchPopupAvailable(host, game) || !liveResearchProject(host, game, project)) return nullptr;
    const Model model{host, game};
    const auto label = researchName(model, static_cast<const Byte*>(project));
    const auto icon = managedSprite(host, read<const void*>(project, 0x48));
    if (icon.image) {
        const float side = ImGui::GetTextLineHeight() * 1.5f;
        ImGui::Image(icon.image, {side, side}, icon.min, icon.max);
        ImGui::SameLine();
    }
    ImGui::TextUnformatted(label.c_str());
    review::nameHoverRegion(label.c_str());
    researchProgress(static_cast<const Byte*>(project));
    const void* selected = nullptr;
    for (const auto& group : researchUnlockGroups) {
        const auto items = span(host, project, group.list, 8192);
        if (!items.count) continue;
        ImGui::PushID(group.heading);
        ImGui::SeparatorText(group.heading);
        review::nameHoverRegion(group.heading);
        std::vector<std::string_view> prior;
        for (std::size_t i = 0; i < items.count; ++i) {
            const auto* item = items.first[i];
            const std::size_t nameOffset = group.building ? 0x200 : 0x40;
            const std::size_t iconOffset = group.building ? 0x290 : 0x58;
            const auto key = researchUnlockKey(host, item);
            if (key.empty() || !host->readablePtr(item, iconOffset + sizeof(void*))) continue;
            if (group.building) {
                if (std::any_of(prior.begin(), prior.end(), [&](auto entry) { return matchingBuildingUnlock(key, entry); }))
                    continue;
                prior.push_back(key);
            }
            const auto name = model.label(read<int>(item, nameOffset), key.data());
            const auto preview = managedSprite(host, read<const void*>(item, iconOffset));
            construction::GuideLink link;
            const bool canReveal = findResearchUnlockTool(model, item, group.building, link);
            ImGui::PushID(item);
            if (canReveal) {
                if (objectListName(preview, name.c_str())) selected = item;
                review::nameItem(name.c_str());
                if (beginItemTooltip()) {
                    ImGui::TextUnformatted("Show in construction");
                    review::nameHoverRegion("Show in construction");
                    ImGui::EndTooltip();
                }
            } else {
                objectListIcon(preview);
                ImGui::TextUnformatted(name.c_str());
                review::nameHoverRegion(name.c_str());
            }
            ImGui::PopID();
        }
        ImGui::PopID();
    }
    return selected;
}

bool finishResearchUnlockCard(const TsmHost* host, void* game, const void* popup, const void* parent,
                              const void* project, bool accept, const void* item)
{
    constexpr Byte acceptCode[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x70, 0x48, 0xc7, 0x44, 0x24, 0x30};
    constexpr Byte cancelCode[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x80, 0x79, 0x18, 0x00};
    if (!project || activeResearchUnlockProject(host, game, popup, parent) != project ||
        !writable(popup, researchPopupSize) || !bytesAt(host, researchPopupAcceptRva, acceptCode) ||
        !bytesAt(host, researchPopupCancelRva, cancelCode)) return false;
    std::string navigation;
    if (item) {
        const Model model{host, game};
        for (const auto& group : researchUnlockGroups) {
            construction::GuideLink link;
            if (span(host, project, group.list, 8192).contains(static_cast<const Byte*>(item)) &&
                findResearchUnlockTool(model, item, group.building, link)) {
                navigation = researchUnlockKey(host, item);
                break;
            }
        }
        if (navigation.empty()) return false;
    }
    const auto close = accept ? researchPopupAcceptRva : researchPopupCancelRva;
    reinterpret_cast<void (*)(void*)>(host->exeBase + close)(const_cast<void*>(popup));
    if (read<Byte>(popup, 0x14)) return false;
    if (!navigation.empty()) researchUnlockLink = std::move(navigation);
    return true;
}

void takeResearchUnlockLink(void* game, int& category, int& group, int& tool)
{
    if (researchUnlockLink.empty()) return;
    construction::GuideLink link;
    construction::Tool definition;
    if (construction::readGuideTool(game, researchUnlockLink, definition, link) && link.category >= 0) {
        category = link.category;
        group = link.group;
        tool = link.tool;
    }
    researchUnlockLink.clear();
}

void drawBuildingMaintenance(const TsmHost* host, void* game, const native::BuildingInfo& building)
{
    const auto model = selected(host, game, building);
    if (!model.object || !maintenanceAvailable(model)) return;
    ImGui::PushID(model.object);
    maintenance(model);
    ImGui::PopID();
}

bool buildingHasMaintenance(const TsmHost* host, void* game, const native::BuildingInfo& building)
{
    const auto model = selected(host, game, building);
    return model.object && maintenanceAvailable(model);
}

void drawBuildingDebug(const TsmHost* host, void* game, const native::BuildingInfo& building,
                       const native::BuildingControls& controls)
{
    ImGui::SeparatorText("Native records");
    ImGui::Text("Window   %p", building.window);
    ImGui::Text("Instance   %p", building.object);
    ImGui::Text("Definition   %p", building.definition);
    if (building.type >= 0)
        ImGui::Text("Type / subtype   0x%02X / 0x%02X", unsigned(building.type), unsigned(building.subtype));
    ImGui::Text("Window   %s%s", building.pinned ? "Pinned" : "Auto-closing",
                native::frontWindow(game) == building.window ? " · Frontmost" : "");

    const auto model = selected(host, game, building, false, true);
    if (!model.object || !model.definition) return;
    const auto* key = reinterpret_cast<const char*>(model.definition);
    if (host->readablePtr(key, 64)) {
        const auto* end = std::find(key, key + 64, '\0');
        if (end != key && end != key + 64) ImGui::Text("Template   %.*s", int(end - key), key);
    }
    WorldPosition position{};
    if (buildingPosition(model, position))
        ImGui::Text("World position   %.1f / %.1f / %.1f", double(position[0]), double(position[1]), double(position[2]));
    ImGui::SeparatorText("Simulation");
    percent("Construction progress", read<float>(model.object, 0x604));
    percent("Building wear", read<double>(model.object, 0xec8));
    ImGui::Text("Flags   demolition %u / fire %u",
                unsigned(read<Byte>(model.object, 0xea8)), unsigned(read<Byte>(model.object, 0x1198)));
    const auto& workers = controls.workforce;
    if (workers.workerCapacity > 0) ImGui::Text("Worker limit / capacity   %d / %d", workers.workerLimit, workers.workerCapacity);
    const auto storage = span<StorageEntry>(host, model.object, 0x970, 256);
    const auto ports = span<TransportLink>(host, model.object, transportLinksOffset, 1024);
    if (storage.valid) ImGui::Text("Storage records   %zu", storage.count);
    if (ports.valid) ImGui::Text("Connection records   %zu", ports.count);
    if (controls.water.available) {
        ImGui::Text("Water pressure readouts   %zu", controls.water.connections.size());
        if (controls.water.sewageFill >= 0)
            ImGui::Text("Sewage fill / pollution   %.3f / %.3f",
                        double(controls.water.sewageFill), double(controls.water.sewagePollution));
    }
}

bool drawBuildingSiteAssignments(const TsmHost* host, void* game, const native::BuildingInfo& building)
{
    const auto model = selected(host, game, building, false);
    if (!model.object) return false;
    ImGui::PushID(model.object);
    const bool drawn = siteAssignments(model);
    ImGui::PopID();
    return drawn;
}

} // namespace live_ui
