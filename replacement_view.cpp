#include "replacement_view.h"
#include "compact_widgets.h"

#include "imgui.h"
#include "native_actions.h"
#include "native_render.h"
#include "object_list_icons.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace live_ui {
namespace {

using Byte = unsigned char;
constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t worldLoadedRva = 0x9dec98;
constexpr std::size_t languageRva = 0x9e15a0;
constexpr std::size_t languageStringIatRva = 0x8b1930;
constexpr std::size_t catalogueRva = 0xa31818;
constexpr std::size_t definitionSize = 0xa0c8;
constexpr std::size_t definitionNameOffset = 0x280;
constexpr std::size_t maintenanceOffset = 0x5e4;
constexpr std::size_t managerOffset = 0xd4e0;
constexpr std::size_t policySize = 0x48;
constexpr std::size_t iconOffset = 0x10;
constexpr std::size_t enabledOffset = 0x18;
constexpr std::size_t wearOffset = 0x20;
constexpr std::size_t ageOffset = 0x28;
constexpr std::size_t modelsOffset = 0x30;
constexpr std::size_t modelSize = 0x70;
constexpr std::size_t candidatesOffset = 0x58;
constexpr std::size_t pickerRva = 0x62df50;
constexpr std::size_t applyReplacementRva = 0x63c410;
constexpr std::size_t vehiclePickerCandidatesOffset = 0x12910;
constexpr std::size_t purchaseVehicleRva = 0x404ac0;
constexpr std::size_t vehicleQuoteRva = 0x418e90;
constexpr std::size_t purchaseSpaceRva = 0x4033a0;
constexpr std::size_t vehicleLengthRva = 0x2773d0;
constexpr std::size_t tutorialStepOffset = 0x13230, tutorialTextOffset = 0x13238, tutorialModelOffset = 0x1336c;
constexpr std::size_t tutorialActorOffset = 0x133f0, tutorialActionOffset = 0x13400, tutorialPurchaseAckOffset = 0x13709;
constexpr std::size_t tutorialRejectRva = 0x64fa50, tutorialPurchaseCheckRva = 0x64f930;
constexpr Byte tutorialRejectGuard[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10};
constexpr Byte tutorialPurchaseCheckGuard[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x20};
struct TutorialPurchaseOffer {
    int step;
    int caption;
    std::string_view model;
    std::array<std::string_view, 2> sections;
    bool reverseLast;
};
constexpr TutorialPurchaseOffer metroTrainset{1323, 0x9b79, "russian_metro_717_5",
    {{"russian_metro_717_5_vagon", "russian_metro_717_5"}}, true};
constexpr TutorialPurchaseOffer metroBoringMachine{1346, 0x9b7d, "russian_service_tbm_kt1_56",
    {{"russian_service_tbm_kt1_platform", "russian_service_tbm_kt1_loco"}}, false};
constexpr TutorialPurchaseOffer metroTrackBuilder{1347, 0x9b7e, "russian_service_agmu",
    {{"russian_service_agmu_vagon", {}}}, false};
constexpr TutorialPurchaseOffer railwaysTrackBuilder{555, 0x9a82, metroTrackBuilder.model,
    metroTrackBuilder.sections, metroTrackBuilder.reverseLast};
constexpr int railwaysPurchaseCompleteStep = 556;
constexpr std::size_t shipBerthFitRva = 0x3c2890;
constexpr std::size_t aircraftParkingFitRva = 0x402fe0;
constexpr Byte aircraftParkingFit[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x30, 0x49, 0x8b, 0xd8};
constexpr unsigned roadDepotType = 0xe, railDepotType = 0xf, vehicleStorageType = 0x14;
constexpr unsigned railConstructionOfficeType = 0x1c, vehicleFactoryType = 0x28;
constexpr unsigned shipDockType = 0x2a, aircraftParkingType = 0x2f;
constexpr int usedPurchaseTitle = 0x10d5, licensePurchaseTitle = 0x8ab9;
constexpr std::size_t modelLicensedOffset = 0x9cd8;
constexpr Byte priceHelperGuard[]{0x40, 0x56, 0x57, 0x41, 0x57, 0x48, 0x83, 0xec, 0x10};
constexpr std::size_t usedMarketOffset = 0x78, purchaseSpawnRva = 0x403e60, usedMarketBucketRva = 0x689710;
constexpr std::size_t usedMarketPriceRva = 0x688740, usedMarketWearRva = 0x689230, usedMarketApplyRva = 0x688650;
constexpr std::size_t usedMarketRemoveRva = 0x68a0b0, usedMarketAvailableRva = 0x68a1e0, usedMarketPrepareRva = 0x689d80;
constexpr std::size_t usedModelFitRva = 0x401c70, storageAttachRva = 0x003430, storageRefreshRva = 0x2c7380;
constexpr std::size_t removeVehicleRva = 0x3ffa60, coupleVehicleRva = 0x420960, storageSlotSize = 0xe0;
constexpr std::size_t roadCustomsRva = 0x44fe90, railCustomsRva = 0x450030;
constexpr std::size_t refreshCustomsRva = 0x7a76d0, appendVehicleRva = 0x054960;
constexpr std::size_t getNodePositionIatRva = 0x8b1858, overseasOriginRva = 0x44fc90;
constexpr std::size_t setVehiclePositionRva = 0x6e18c0, refreshVehiclePositionRva = 0x6e11e0;
constexpr std::size_t addRouteStopRva = 0x6eb0c0, startVehicleRouteRva = 0x6ecf00;
constexpr std::size_t appendWaypointRva = 0x0320d0, shipImportValueRva = 0x418830;
constexpr std::size_t fixedMembersOffset = 0x7c58, memberSize = 0x110, optionalMembersOffset = 0x7cc8;
constexpr std::size_t optionalSelectionOffset = 0x7d08;
constexpr std::size_t memberDefinitionOffset = 0x100, memberReverseOffset = 0x108, liveVehiclesOffset = 0x128c8;
constexpr std::size_t maxFixedMembers = 256;
constexpr Byte spawnGuard[]{0x48, 0x8b, 0xc4, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
constexpr Byte removeVehicleGuard[]{0x48, 0x8b, 0xc4, 0x44, 0x88, 0x48, 0x20, 0x44, 0x88, 0x40, 0x18};
constexpr Byte coupleVehicleGuard[]{0x44, 0x89, 0x4c, 0x24, 0x20, 0x4c, 0x89, 0x44, 0x24, 0x18};
constexpr Byte roadCustomsGuard[]{0x48, 0x8b, 0xc4, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec};
constexpr Byte railCustomsGuard[]{0x48, 0x8b, 0xc4, 0x56, 0x57, 0x41, 0x56, 0x48, 0x81, 0xec};
constexpr Byte appendVehicleGuard[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20};
using Position = std::array<float, 3>;
using GetPosition = const Position* (*)(const void*, Position*);
constexpr std::size_t managerCategoryOffset = 0x84;
constexpr std::size_t managerPairOffset = 0xc0;
constexpr std::size_t wasteRulesOffset = 0x5e0;
constexpr std::size_t modelLimit = 65536;
constexpr double daysPerYear = 365.25;

constexpr int categoryCount = 6;
constexpr int historyCategory = categoryCount;
constexpr int trainsCategory = 1;
constexpr int shipsCategory = 2;
constexpr int privateCarsCategory = 5;
constexpr std::size_t historyEntriesOffset = 0x10;
constexpr std::size_t historyEntrySize = 0x58;
constexpr int replacementDefinitionCategories[]{1, 4, 6, 8, 10};
constexpr const char* categoryNames[]{"Road vehicles", "Trains", "Ships", "Airplanes", "Helicopters", "Private cars"};
constexpr const char* categoryShortNames[]{"Road", "Rail", "Ship", "Air", "Heli", "Car"};

template<class T> T read(const void* ptr, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const Byte*>(ptr) + offset, sizeof value);
    return value;
}

template<class T> void write(void* ptr, std::size_t offset, T value)
{
    std::memcpy(static_cast<Byte*>(ptr) + offset, &value, sizeof value);
}

template<std::size_t N> bool bytesAt(const TsmHost* host, std::size_t rva, const Byte (&expected)[N])
{
    return rva < host->exeSize && N <= host->exeSize - rva &&
           std::memcmp(host->exeBase + rva, expected, N) == 0;
}

bool matchesGameImage(const TsmHost* host, const void* game)
{
    if (!host || !host->exeBase || !host->readablePtr || host->exeSize != 0xae9000 ||
        game != host->exeBase + gameRva || !read<Byte>(host->exeBase, worldLoadedRva) ||
        read<std::uint16_t>(host->exeBase, 0) != IMAGE_DOS_SIGNATURE) return false;
    const auto pe = read<std::uint32_t>(host->exeBase, 0x3c);
    return pe <= host->exeSize - 0x58 && read<std::uint32_t>(host->exeBase, pe) == IMAGE_NT_SIGNATURE &&
           read<std::uint16_t>(host->exeBase, pe + 4) == IMAGE_FILE_MACHINE_AMD64 &&
           read<std::uint32_t>(host->exeBase, pe + 8) == 0x6b05a574 &&
           read<std::uint32_t>(host->exeBase, pe + 0x50) == host->exeSize;
}

bool matchesGame(const TsmHost* host, void* game)
{
    if (!matchesGameImage(host, game) || read<int>(game, maintenanceOffset) < 1) return false;
    constexpr Byte dispatcher[]{0x49, 0x8b, 0x8e, 0xe0, 0xd4, 0, 0, 0xe8, 0xf4, 0xcb, 0x2f, 0};
    constexpr Byte toggle[]{0x40, 0x38, 0x33, 0x0f, 0x94, 0xc0, 0x88, 0x03};
    constexpr Byte models[]{0x48, 0x6b, 0xd0, 0x70, 0x48, 0x03, 0x57, 0x18, 0x48, 0x8b, 0x42, 0x60,
                            0x48, 0x2b, 0x42, 0x58};
    constexpr Byte definitionName[]{0x41, 0x8b, 0x90, 0x80, 0x02, 0, 0, 0xeb, 0x05, 0xba, 0x88, 0x13,
                                    0, 0, 0xff, 0x15, 0x24, 0xf9, 0x55, 0};
    constexpr Byte shipSource[]{0x83, 0xbf, 0x84, 0, 0, 0, 0x02, 0x75, 0x0a, 0x40, 0x38, 0x73, 0x03,
                                 0x75, 0x04, 0xc6, 0x43, 0x03, 0x01};
    return bytesAt(host, 0x33d820, dispatcher) && bytesAt(host, 0x63abe0, toggle) &&
           bytesAt(host, 0x62e9f2, models) && bytesAt(host, 0x351ff8, definitionName) &&
           bytesAt(host, 0x63ad97, shipSource);
}

bool writable(Byte* address, std::size_t size)
{
    MEMORY_BASIC_INFORMATION memory{};
    if (!VirtualQuery(address, &memory, sizeof memory) || memory.State != MEM_COMMIT || memory.Protect & PAGE_GUARD ||
        !(memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
    const auto offset = reinterpret_cast<std::uintptr_t>(address) - reinterpret_cast<std::uintptr_t>(memory.BaseAddress);
    return offset < memory.RegionSize && size <= memory.RegionSize - offset;
}

struct Span {
    std::uintptr_t start{};
    std::size_t count{};
    bool valid{};

    const Byte* at(std::size_t index, std::size_t stride) const
    {
        return index < count ? reinterpret_cast<const Byte*>(start + index * stride) : nullptr;
    }
};

Span span(const void* owner, std::size_t offset, std::size_t stride, std::size_t limit)
{
    const auto start = read<std::uintptr_t>(owner, offset);
    const auto end = read<std::uintptr_t>(owner, offset + sizeof(void*));
    if (start == end) return {start, 0, true};
    if (!start || end < start || (end - start) % stride || (end - start) / stride > limit) return {};
    return {start, (end - start) / stride, true};
}

Byte* replacementManager(const TsmHost* host, void* game)
{
    auto* manager = read<Byte*>(game, managerOffset);
    if (!manager || !host->readablePtr(manager, 0x108) || read<int>(manager, 8) != categoryCount) return nullptr;
    const auto* policies = read<const Byte*>(manager, 0);
    if (!policies || !host->readablePtr(policies, policySize * categoryCount)) return nullptr;
    for (int i = 0; i < categoryCount; ++i) {
        if (read<int>(policies, i * policySize) != 0x1061 + i) return nullptr;
    }
    return manager;
}

std::string label(const TsmHost* host, int id)
{
    using Lookup = const wchar_t* (*)(void*, int);
    const auto lookup = read<Lookup>(host->exeBase, languageStringIatRva);
    if (id <= 0 || !lookup || !host->readablePtr(reinterpret_cast<const void*>(lookup), 1)) return {};
    const auto* text = lookup(host->exeBase + languageRva, id);
    constexpr int limit = 256;
    if (!text || !host->readablePtr(text, limit * sizeof(wchar_t))) return {};
    int length = 0;
    while (length < limit && text[length]) ++length;
    if (!length) return {};
    char utf8[limit * 4 + 1]{};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, length, utf8, sizeof utf8, nullptr, nullptr);
    return {utf8, static_cast<std::size_t>(std::max(0, size))};
}

bool ownsModel(const TsmHost* host, const Span& catalogue, const Byte* definition)
{
    const auto address = reinterpret_cast<std::uintptr_t>(definition);
    if (!definition || !catalogue.valid || address < catalogue.start) return false;
    const auto offset = address - catalogue.start;
    return offset % definitionSize == 0 && offset / definitionSize < catalogue.count &&
           host->readablePtr(definition, definitionNameOffset + sizeof(int));
}

bool containsPointer(const TsmHost* host, const Span& span, const void* pointer)
{
    if (!span.valid || !span.count || !host->readablePtr(span.at(0, sizeof(void*)), span.count * sizeof(void*))) return false;
    for (std::size_t i = 0; i < span.count; ++i) {
        if (read<const void*>(span.at(i, sizeof(void*)), 0) == pointer) return true;
    }
    return false;
}

bool purchaseCodeAvailable(const TsmHost* host, const void* game)
{
    constexpr Byte purchase[]{0x48, 0x8b, 0xc4, 0x53, 0x55, 0x57, 0x41, 0x54, 0x48, 0x81, 0xec, 0xd8, 0x00, 0x00, 0x00};
    constexpr Byte quote[]{0x48, 0x89, 0x6c, 0x24, 0x20, 0x41, 0x56, 0x48, 0x83, 0xec, 0x30, 0x48, 0xc7, 0x02};
    constexpr Byte capacity[]{0x44, 0x89, 0x4c, 0x24, 0x20, 0x53, 0x56, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56};
    constexpr Byte length[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0xf3, 0x0f, 0x10, 0x91, 0xb0, 0x7a};
    return matchesGameImage(host, game) &&
           bytesAt(host, purchaseVehicleRva, purchase) && bytesAt(host, vehicleQuoteRva, quote) &&
           bytesAt(host, purchaseSpaceRva, capacity) && bytesAt(host, vehicleLengthRva, length);
}

bool ordinaryPurchaseCodeAvailable(const TsmHost* host, const void* game)
{
    return purchaseCodeAvailable(host, game) && read<int>(game, tutorialStepOffset) == -1;
}

bool usedPurchaseAvailableInWorld(const TsmHost* host, const void* game)
{
    constexpr Byte bucket[]{0x83, 0xfa, 0x01, 0x75, 0x0e, 0x45, 0x84, 0xc0};
    constexpr Byte quote[]{0x48, 0x83, 0xec, 0x78, 0x48, 0x8b, 0x01, 0x4c, 0x8b, 0xd1};
    constexpr Byte wear[]{0x0f, 0x57, 0xd2, 0x48, 0x8b, 0xd1, 0x66, 0x0f, 0x2f, 0xd1};
    constexpr Byte apply[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0xde, 0x00, 0x00, 0x00, 0x53};
    constexpr Byte remove[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x26, 0x01, 0x00, 0x00, 0x57};
    constexpr Byte fit[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x44, 0x88, 0x4c};
    return ordinaryPurchaseCodeAvailable(host, game) && read<int>(game, maintenanceOffset) > 0 &&
           host->readablePtr(read<const void*>(game, usedMarketOffset), 0xc0) &&
           bytesAt(host, usedMarketBucketRva, bucket) && bytesAt(host, usedMarketPriceRva, quote) &&
           bytesAt(host, usedMarketWearRva, wear) && bytesAt(host, usedMarketApplyRva, apply) &&
           bytesAt(host, usedMarketRemoveRva, remove) && bytesAt(host, purchaseSpawnRva, spawnGuard) &&
           bytesAt(host, usedModelFitRva, fit) && bytesAt(host, removeVehicleRva, removeVehicleGuard);
}

bool usedStoragePlacementAvailable(const TsmHost* host)
{
    constexpr Byte attach[]{0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x30};
    constexpr Byte refresh[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0xef, 0x05, 0x00, 0x00};
    return bytesAt(host, storageAttachRva, attach) && bytesAt(host, storageRefreshRva, refresh) &&
           bytesAt(host, removeVehicleRva, removeVehicleGuard);
}

bool usesLandCustoms(VehicleImportRoute route)
{
    return route == VehicleImportRoute::Road || route == VehicleImportRoute::Rail;
}

bool overseasDispatchAvailable(const TsmHost* host, VehicleImportRoute route)
{
    constexpr Byte origin[]{0x48, 0x8b, 0xc4, 0x53, 0x48, 0x83, 0xec, 0x60};
    constexpr Byte setPosition[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57};
    constexpr Byte refreshPosition[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x57};
    constexpr Byte addStop[]{0x48, 0x89, 0x54, 0x24, 0x10, 0x55, 0x56, 0x57};
    constexpr Byte start[]{0x48, 0x8b, 0xc4, 0x88, 0x50, 0x10, 0x55, 0x56};
    constexpr Byte waypoint[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20};
    constexpr Byte shipValue[]{0x40, 0x56, 0x57, 0x41, 0x57, 0x48, 0x83, 0xec, 0x10};
    const auto getPosition = read<GetPosition>(host->exeBase, getNodePositionIatRva);
    return getPosition && host->readablePtr(reinterpret_cast<const void*>(getPosition), 1) &&
        bytesAt(host, overseasOriginRva, origin) && bytesAt(host, setVehiclePositionRva, setPosition) &&
        bytesAt(host, refreshVehiclePositionRva, refreshPosition) && bytesAt(host, addRouteStopRva, addStop) &&
        bytesAt(host, startVehicleRouteRva, start) && (route == VehicleImportRoute::Sea ?
            bytesAt(host, shipImportValueRva, shipValue) :
            bytesAt(host, appendWaypointRva, waypoint) && bytesAt(host, appendVehicleRva, appendVehicleGuard));
}

const void* purchaseBuildingDefinition(const TsmHost* host, const void* building)
{
    const auto* definition = host->readablePtr(building, 0x320) ? read<const void*>(building, 0x318) : nullptr;
    return host->readablePtr(definition, 0xa34) ? definition : nullptr;
}

bool tutorialKey(const TsmHost* host, const void* ptr, std::string_view key)
{
    return host->readablePtr(ptr, key.size() + 1) && std::memcmp(ptr, key.data(), key.size()) == 0 &&
           static_cast<const char*>(ptr)[key.size()] == '\0';
}

enum class TutorialPurchaseLesson { None, Buy, Purchased };

const TutorialPurchaseOffer* tutorialPurchaseOffer(int step)
{
    switch (step) {
    case metroTrainset.step: return &metroTrainset;
    case metroBoringMachine.step: return &metroBoringMachine;
    case metroTrackBuilder.step: return &metroTrackBuilder;
    case railwaysTrackBuilder.step: return &railwaysTrackBuilder;
    default: return nullptr;
    }
}

bool parkedTutorialConsist(const TsmHost* host, const void* game, const void* building, const TutorialPurchaseOffer& offer)
{
    const auto parked = span(building, 0xc70, sizeof(void*), modelLimit);
    const auto live = span(game, liveVehiclesOffset, sizeof(void*), 1000000);
    const auto catalogue = span(host->exeBase, catalogueRva, definitionSize, modelLimit);
    const auto parkedModel = [&](const void* part, const void* head, std::string_view key) {
        if (!host->readablePtr(part, 0x1750) || !containsPointer(host, live, part) ||
            read<const void*>(part, 0x398) != head || read<const void*>(part, 0x4f0) != building ||
            read<const void*>(part, 0x4f8) != building) return false;
        const auto* definition = read<const Byte*>(part, 0x1748);
        return ownsModel(host, catalogue, definition) && tutorialKey(host, definition + 0x200, key);
    };
    if (!parked.valid || !parked.count ||
        !host->readablePtr(parked.at(0, sizeof(void*)), parked.count * sizeof(void*))) return false;
    for (std::size_t i = 0; i < parked.count; ++i) {
        const auto* head = read<const void*>(parked.at(i, sizeof(void*)), 0);
        if (!parkedModel(head, nullptr, offer.model)) continue;
        const auto sections = span(head, 0x3a0, sizeof(void*), maxFixedMembers);
        const std::size_t count = offer.sections.back().empty() ? 1 : 2;
        if (!sections.valid || sections.count != count ||
            !host->readablePtr(sections.at(0, sizeof(void*)), count * sizeof(void*))) continue;
        bool matches = true;
        for (std::size_t section = 0; matches && section < count; ++section)
            matches = parkedModel(read<const void*>(sections.at(section, sizeof(void*)), 0), head, offer.sections[section]);
        if (matches) return true;
    }
    return false;
}

TutorialPurchaseLesson tutorialPurchaseLesson(const TsmHost* host, const void* game, const void* building, unsigned currency)
{
    if (currency != 2 || !matchesGameImage(host, game) || read<Byte>(game, 0x1450a)) return TutorialPurchaseLesson::None;
    const auto* state = static_cast<const Byte*>(game);
    const int step = read<int>(game, tutorialStepOffset);
    const auto* offer = tutorialPurchaseOffer(step);
    const bool railways = step == railwaysTrackBuilder.step || step == railwaysPurchaseCompleteStep;
    if ((!offer && step != 1324 && step != 1348 && step != railwaysPurchaseCompleteStep) ||
        !host->readablePtr(building, 0xc88) ||
        !tutorialKey(host, host->exeBase + 0x9deca0, railways ? "tutorial_map6" : "tutorial_map14") ||
        !bytesAt(host, tutorialRejectRva, tutorialRejectGuard) ||
        !bytesAt(host, tutorialPurchaseCheckRva, tutorialPurchaseCheckGuard)) return TutorialPurchaseLesson::None;

    const bool office = railways || step >= metroBoringMachine.step;
    if (!tutorialKey(host, purchaseBuildingDefinition(host, building), office ? "rail_construction_office" : "raildepobig"))
        return TutorialPurchaseLesson::None;
    const int caption = read<int>(game, tutorialTextOffset);
    const auto* actor = read<const Byte*>(game, tutorialActorOffset);
    if (offer)
        return caption == offer->caption && actor == building && tutorialKey(host, state + tutorialActionOffset, "BuyVehicle") &&
            tutorialKey(host, state + tutorialModelOffset, offer->model) ? TutorialPurchaseLesson::Buy : TutorialPurchaseLesson::None;

    if (office) {
        if (caption != 0x97f9 || actor || read<char>(state, tutorialActionOffset)) return TutorialPurchaseLesson::None;
        if (railways)
            return !read<char>(state, tutorialModelOffset) && parkedTutorialConsist(host, game, building, railwaysTrackBuilder) ?
                TutorialPurchaseLesson::Purchased : TutorialPurchaseLesson::None;
        return parkedTutorialConsist(host, game, building, metroBoringMachine) && parkedTutorialConsist(host, game, building, metroTrackBuilder) ?
            TutorialPurchaseLesson::Purchased : TutorialPurchaseLesson::None;
    }

    // The lesson advances before the player closes the still-open stock picker.
    if (caption != metroTrainset.caption || !tutorialKey(host, state + tutorialActionOffset, "AddVehicleStop") ||
        !tutorialKey(host, state + tutorialModelOffset, "metro_endstation") || !host->readablePtr(actor, 0x1750) ||
        !containsPointer(host, span(game, liveVehiclesOffset, sizeof(void*), 1000000), actor) ||
        !containsPointer(host, span(building, 0xc70, sizeof(void*), modelLimit), actor) ||
        read<const void*>(actor, 0x4f0) != building || read<const void*>(actor, 0x4f8) != building)
        return TutorialPurchaseLesson::None;
    const auto* model = read<const Byte*>(actor, 0x1748);
    const auto catalogue = span(host->exeBase, catalogueRva, definitionSize, modelLimit);
    return ownsModel(host, catalogue, model) && tutorialKey(host, model + 0x200, metroTrainset.model) ?
        TutorialPurchaseLesson::Purchased : TutorialPurchaseLesson::None;
}

VehiclePurchasePicker purchaseTarget(const TsmHost* host, const void* game, const void* building, unsigned currency,
                                     bool used, bool license = false)
{
    if (currency - 1u > 1u) return {};
    if (license) {
        if (used || !purchaseCodeAvailable(host, game) || !bytesAt(host, shipImportValueRva, priceHelperGuard)) return {};
    } else if (used ? !usedPurchaseAvailableInWorld(host, game) :
        !(purchaseCodeAvailable(host, game) && (read<int>(game, tutorialStepOffset) == -1 ||
          tutorialPurchaseLesson(host, game, building, currency) != TutorialPurchaseLesson::None))) return {};
    const auto buildings = span(game, 0x11bb8, sizeof(void*), 1000000);
    if (!building || !containsPointer(host, buildings, building) || !host->readablePtr(building, 0xea9) ||
        !(read<float>(building, 0x604) >= 1.f) || read<Byte>(building, 0xea8) ||
        read<const void*>(building, 0x5d0)) return {};
    const auto* definition = purchaseBuildingDefinition(host, building);
    if (!definition) return {};
    const auto buildingType = read<unsigned>(definition, 0x368);
    if (license) {
        const auto subtype = read<unsigned>(definition, 0x36c);
        if (buildingType != vehicleFactoryType || subtype == 0x1a || subtype == 0x2b) return {};
        if (!read<Byte>(game, currency == 1 ? 0x13730 : 0x13728)) return {};
        return {building, static_cast<int>(currency), licensePurchaseTitle, false, VehicleImportRoute::None, true};
    }
    const bool realistic = read<Byte>(game, 0x1450a) != 0;
    auto importRoute = VehicleImportRoute::None;
    // Stock foreign vehicle storage packs the used purchase on site in both modes.
    if (realistic && !(used && buildingType == vehicleStorageType)) {
        if (!used && buildingType == roadDepotType && read<int>(definition, 0x36c) != 0x20 &&
            bytesAt(host, roadCustomsRva, roadCustomsGuard)) importRoute = VehicleImportRoute::Road;
        if (!used && (buildingType == railDepotType || buildingType == railConstructionOfficeType) &&
            bytesAt(host, railCustomsRva, railCustomsGuard))
            importRoute = VehicleImportRoute::Rail;
        if (buildingType == shipDockType) importRoute = VehicleImportRoute::Sea;
        if (buildingType == aircraftParkingType) importRoute = VehicleImportRoute::Air;
        if (importRoute == VehicleImportRoute::None || !bytesAt(host, purchaseSpawnRva, spawnGuard) ||
            !bytesAt(host, removeVehicleRva, removeVehicleGuard)) return {};
        if (usesLandCustoms(importRoute)) {
            if (!usedStoragePlacementAvailable(host) || !bytesAt(host, appendVehicleRva, appendVehicleGuard)) return {};
        } else if (!overseasDispatchAvailable(host, importRoute)) return {};
    }

    int title = 0;
    std::size_t purchasePermission = 0;
    switch (buildingType) {
    case roadDepotType:
        if (used) return {};
        title = 0x76c;
        purchasePermission = 0x1375e;
        break;
    case railDepotType:
    case railConstructionOfficeType:
        if (used || (buildingType == railConstructionOfficeType && read<int>(definition, 0xa30) <= 0)) return {};
        title = 0x76d;
        purchasePermission = 0x13760;
        break;
    case vehicleStorageType:
        if (!used || read<unsigned>(building, 0x9ec) != currency + 2 || !usedStoragePlacementAvailable(host)) return {};
        return {building, static_cast<int>(currency), usedPurchaseTitle, true};
    case shipDockType: title = 0x771; purchasePermission = 0x13762; break;
    case aircraftParkingType: {
        const auto subtype = read<unsigned>(definition, 0x36c);
        if (subtype == 0x2d || subtype == 0x30 || read<int>(definition, 0xa30) <= 0 ||
            !bytesAt(host, aircraftParkingFitRva, aircraftParkingFit)) return {};
        title = 0x772;
        purchasePermission = 0x13764;
        break;
    }
    default: return {};
    }
    if (!read<Byte>(game, purchasePermission + currency - 1)) return {};
    return {building, static_cast<int>(currency), used ? usedPurchaseTitle : title, used, importRoute};
}

struct UsedMarketRecord {
    const void* definition = nullptr;
    double ageDays = 0;
    double usedDays = 0;
    double priceAdjustment = 0;
    std::uint64_t source = 0;
};
static_assert(sizeof(UsedMarketRecord) == 0x28);

Span usedMarketBucket(const TsmHost* host, const void* game, unsigned type, bool usd)
{
    using Bucket = const void* (*)(const void*, unsigned, bool);
    const auto bucket = reinterpret_cast<Bucket>(host->exeBase + usedMarketBucketRva)
        (read<const void*>(game, usedMarketOffset), type, usd);
    if (!bucket) return {};
    const auto stock = span(bucket, 0, sizeof(UsedMarketRecord), modelLimit);
    if (stock.count && !host->readablePtr(stock.at(0, sizeof(UsedMarketRecord)), stock.count * sizeof(UsedMarketRecord))) return {};
    return stock;
}

std::array<unsigned, 2> usedMarketGroups(const TsmHost* host, const void* building)
{
    const auto* definition = purchaseBuildingDefinition(host, building);
    if (!definition) return {};
    switch (read<unsigned>(definition, 0x368)) {
    case shipDockType: return {6, 0};
    case aircraftParkingType: return {8, 0};
    case vehicleStorageType: return {1, 4};
    default: return {};
    }
}

UsedMarketRecord findUsedMarketRecord(const TsmHost* host, const void* game, const VehiclePurchasePicker& picker,
                                    const void* definition)
{
    const auto catalogue = span(host->exeBase, catalogueRva, definitionSize, modelLimit);
    if (!ownsModel(host, catalogue, static_cast<const Byte*>(definition)) ||
        !host->readablePtr(definition, 0x9f50) || (read<int>(definition, 0x860c) > 0) != (picker.currency == 1)) return {};
    const auto stock = usedMarketBucket(host, game, read<unsigned>(definition, 0x2b8), picker.currency == 1);
    for (std::size_t i = 0; i < stock.count; ++i) {
        const auto* row = stock.at(i, sizeof(UsedMarketRecord));
        if (read<const void*>(row, 0) != definition) continue;
        const auto offer = read<UsedMarketRecord>(row, 0);
        if (!std::isfinite(offer.ageDays) || offer.ageDays < 0 || !std::isfinite(offer.usedDays) || offer.usedDays < 0 ||
            !std::isfinite(offer.priceAdjustment) || offer.priceAdjustment < -1) return {};
        return offer;
    }
    return {};
}

bool readablePurchaseMaterials(const TsmHost* host, const void* definition)
{
    constexpr std::size_t materialSize = 0x10;
    const auto materials = span(definition, 0x8618, materialSize, 4096);
    if (!materials.valid || (materials.count &&
        !host->readablePtr(materials.at(0, materialSize), materials.count * materialSize))) return false;
    for (std::size_t i = 0; i < materials.count; ++i) {
        if (!host->readablePtr(read<const void*>(materials.at(i, materialSize), 0), 0x60)) return false;
    }
    return true;
}

bool cataloguePurchasePrices(const TsmHost* host, const void* game, const void* model,
                             const VehiclePurchasePicker& picker, const Span& fixed, const Span& optional,
                             double& outRub, double& outUsd)
{
    outRub = 0;
    outUsd = 0;
    if (picker.license) {
        using Price = double (*)(const void*, const void*, bool, bool, bool, bool);
        const auto priceOf = reinterpret_cast<Price>(host->exeBase + shipImportValueRva);
        const auto addLicense = [&](const void* part) {
            const bool hasUsd = read<int>(part, 0x860c) > 0;
            const bool hasRub = read<int>(part, 0x8610) > 0;
            if (!hasUsd && !hasRub) return true;
            const double value = priceOf(game, part, true, false, false, false);
            if (!std::isfinite(value) || value < 0) return false;
            if (hasUsd) outUsd += value;
            else outRub += value;
            return true;
        };
        if (!addLicense(model)) return false;
        for (std::size_t i = 0; i < fixed.count; ++i)
            if (!addLicense(read<const void*>(fixed.at(i, memberSize), memberDefinitionOffset))) return false;
        return true;
    }

    const auto addComponent = [&](const void* part, bool optionalMember = false) {
        const bool hasUsd = read<int>(part, 0x860c) > 0;
        const bool hasRub = read<int>(part, 0x8610) > 0;
        if (!hasUsd && !hasRub) return !optionalMember;
        const bool toUsd = optionalMember ? (read<int>(model, 0x860c) > 0) : hasUsd;
        double amount = 0;
        constexpr std::size_t materialSize = 0x10;
        const auto materials = span(part, 0x8618, materialSize, 4096);
        for (std::size_t i = 0; i < materials.count; ++i) {
            const auto* row = materials.at(i, materialSize);
            const auto* resource = read<const void*>(row, 0);
            const float qty = read<float>(row, 8);
            if (!std::isfinite(qty) || qty < 0.f) return false;
            if (toUsd && !hasRub) {
                const float cost = read<float>(resource, 0x58) * qty;
                if (!std::isfinite(cost) || cost < 0.f) return false;
                amount += cost;
            } else if (toUsd && hasRub) {
                float unitPrice = read<float>(resource, 0x5c);
                if (read<int>(resource, 0x44) == -1) unitPrice *= 0.45f;
                const float cost = unitPrice * qty;
                if (!std::isfinite(cost) || cost < 0.f) return false;
                amount = (amount + cost) * 1.2699999809265137;
            } else {
                float unitPrice = read<float>(resource, 0x5c);
                if (read<int>(resource, 0x44) == -1) unitPrice *= 0.45f;
                const float cost = unitPrice * qty;
                if (!std::isfinite(cost) || cost < 0.f) return false;
                amount += cost;
                if (hasUsd) amount *= 1.2699999809265137;
            }
        }
        const unsigned type = read<unsigned>(part, 0x2b8);
        if (type == 8 || type == 10) amount *= 2.0;
        if (!std::isfinite(amount) || amount < 0) return false;
        if (toUsd) outUsd += amount;
        else outRub += amount;
        return true;
    };

    if (!addComponent(model)) return false;
    for (std::size_t i = 0; i < fixed.count; ++i)
        if (!addComponent(read<const void*>(fixed.at(i, memberSize), memberDefinitionOffset))) return false;
    for (unsigned i = 0; i < read<unsigned>(model, optionalSelectionOffset) && i < optional.count; ++i)
        if (!addComponent(read<const void*>(optional.at(i, memberSize), memberDefinitionOffset), true)) return false;
    return outRub > 0 || outUsd > 0;
}

UsedVehicleOffer evaluateUsedMarketRecord(const TsmHost* host, const UsedMarketRecord& record)
{
    if (!record.definition || !readablePurchaseMaterials(host, record.definition)) return {};
    const double price = reinterpret_cast<float (*)(const UsedMarketRecord*)>(host->exeBase + usedMarketPriceRva)(&record);
    const double wear = reinterpret_cast<double (*)(const UsedMarketRecord*, double)>(host->exeBase + usedMarketWearRva)(&record, -1.0);
    if (!std::isfinite(price) || price < 0 || !std::isfinite(wear) || wear < 0 || wear > 1) return {};
    return {price, wear, (record.ageDays + 60.0) / daysPerYear, true};
}

Span fixedPurchaseMembers(const void* model)
{
    return span(model, fixedMembersOffset, memberSize, maxFixedMembers);
}

Span optionalPurchaseMembers(const void* model)
{
    return span(model, optionalMembersOffset, memberSize, maxFixedMembers);
}

bool tutorialPurchaseCandidate(const TsmHost* host, const void* game, const VehiclePurchasePicker& picker, const void* definition)
{
    const auto* offer = tutorialPurchaseOffer(read<int>(game, tutorialStepOffset));
    if (!offer || picker.used || picker.title != 0x76d || picker.importRoute != VehicleImportRoute::None ||
        tutorialPurchaseLesson(host, game, picker.building, picker.currency) != TutorialPurchaseLesson::Buy ||
        read<Byte>(game, tutorialPurchaseAckOffset)) return false;
    const auto* model = static_cast<const Byte*>(definition);
    const auto catalogue = span(host->exeBase, catalogueRva, definitionSize, modelLimit);
    if (!ownsModel(host, catalogue, model) || !host->readablePtr(model, optionalMembersOffset + 3 * sizeof(void*)) ||
        read<unsigned>(model, 0x2b8) != 4 || !tutorialKey(host, model + 0x200, offer->model)) return false;

    const auto members = fixedPurchaseMembers(model);
    const auto optional = optionalPurchaseMembers(model);
    const std::size_t count = offer->sections.back().empty() ? 1 : 2;
    if (!members.valid || members.count != count || !optional.valid || optional.count ||
        !host->readablePtr(members.at(0, memberSize), count * memberSize)) return false;
    for (std::size_t i = 0; i < count; ++i) {
        const auto* member = members.at(i, memberSize);
        const auto* section = read<const Byte*>(member, memberDefinitionOffset);
        const bool reversed = i + 1 == count && offer->reverseLast;
        if (!ownsModel(host, catalogue, section) || !tutorialKey(host, section + 0x200, offer->sections[i]) ||
            read<Byte>(member, memberReverseOffset) != Byte(reversed)) return false;
    }

    using Blocked = bool (*)(const void*, const void*, const char*);
    const auto blocked = reinterpret_cast<Blocked>(host->exeBase + tutorialRejectRva);
    return !blocked(game, picker.building, reinterpret_cast<const char*>(model + 0x200));
}

bool supportedFixedMembers(const TsmHost* host, const Span& catalogue, const void* model, const Span& members)
{
    if (!members.valid) return false;
    if (!members.count) return true;
    if (read<unsigned>(model, 0x2b8) != 4 || !bytesAt(host, purchaseSpawnRva, spawnGuard) ||
        !bytesAt(host, coupleVehicleRva, coupleVehicleGuard) || !bytesAt(host, removeVehicleRva, removeVehicleGuard) ||
        !host->readablePtr(members.at(0, memberSize), members.count * memberSize)) return false;
    for (std::size_t i = 0; i < members.count; ++i) {
        const auto* part = members.at(i, memberSize);
        const auto* definition = read<const Byte*>(part, memberDefinitionOffset);
        if (!ownsModel(host, catalogue, definition) || !host->readablePtr(definition, 0x8628) ||
            read<unsigned>(definition, 0x2b8) - 3u > 2 || read<Byte>(part, memberReverseOffset) > 1 ||
            read<unsigned>(definition, optionalSelectionOffset) != 0 || !readablePurchaseMaterials(host, definition)) return false;
    }
    return true;
}

bool supportedOptionalMembers(const TsmHost* host, const Span& catalogue, const Byte* model, const Span& members)
{
    if (!members.valid || read<unsigned>(model, optionalSelectionOffset) > members.count) return false;
    if (!members.count) return true;
    // The vehicle loader resolves every horse model, including horses beyond the selected prefix.
    if (read<unsigned>(model, 0x2b8) != 1 || !host->readablePtr(members.at(0, memberSize), members.count * memberSize)) return false;
    for (std::size_t i = 0; i < members.count; ++i) {
        const auto* horse = read<const Byte*>(members.at(i, memberSize), memberDefinitionOffset);
        if (!ownsModel(host, catalogue, horse) || !host->readablePtr(horse, 0x8628) || read<unsigned>(horse, 0x2b8) != 1 ||
            read<unsigned>(horse, optionalSelectionOffset) || !readablePurchaseMaterials(host, horse)) return false;
        const auto nested = optionalPurchaseMembers(horse);
        if (!nested.valid || nested.count) return false;
    }
    return true;
}

bool supportedPurchaseModel(const TsmHost* host, const void* game, const VehiclePurchasePicker& picker,
                            const Byte* model)
{
    const auto catalogue = span(host->exeBase, catalogueRva, definitionSize, modelLimit);
    if (!ownsModel(host, catalogue, model) ||
        !host->readablePtr(model, picker.license ? modelLicensedOffset + 1 : 0x8620 + sizeof(void*))) return false;
    const bool usd = read<int>(model, 0x860c) > 0;
    const bool rub = read<int>(model, 0x8610) > 0;
    if (picker.used) {
        if (usd == rub || usd != (picker.currency == 1)) return false;
    } else if (!(picker.currency == 1 ? usd : rub)) {
        return false;
    }
    if (read<const void*>(model, 0x7c50) || !readablePurchaseMaterials(host, model)) return false;

    const auto candidates = span(game, vehiclePickerCandidatesOffset, sizeof(void*), modelLimit);
    if (picker.license) {
        return containsPointer(host, candidates, model) &&
               supportedFixedMembers(host, catalogue, model, fixedPurchaseMembers(model));
    }

    const auto type = read<unsigned>(model, 0x2b8);
    if (picker.importRoute != VehicleImportRoute::None) {
        if ((picker.importRoute == VehicleImportRoute::Road && type != 1) ||
            (picker.importRoute == VehicleImportRoute::Rail && type != 4)) return false;
        if (!picker.used && (!host->readablePtr(model, 0x8678) || !std::isfinite(read<float>(model, 0x8674)) ||
                            read<float>(model, 0x8674) <= 0.f)) return false;
        if (!usesLandCustoms(picker.importRoute) &&
            (fixedPurchaseMembers(model).count || optionalPurchaseMembers(model).count)) return false;
    }
    bool supportedType = (picker.title == 0x76c && type - 1u < 2u) ||
        (picker.title == 0x76d && type - 3u < 3u) || (picker.title == 0x771 && type == 6) ||
        (picker.title == 0x772 && (type == 8 || type == 10));
    if (picker.used) {
        const auto* buildingDefinition = purchaseBuildingDefinition(host, picker.building);
        if (!buildingDefinition) return false;
        const auto buildingType = read<unsigned>(buildingDefinition, 0x368);
        supportedType = (buildingType == vehicleStorageType && (type == 1 || type == 4)) ||
            (buildingType == shipDockType && type == 6) || (buildingType == aircraftParkingType && (type == 8 || type == 10));
        if (supportedType && buildingType == vehicleStorageType) {
            const auto permissions = type == 1 ? 0x1375e : 0x13760;
            supportedType = read<Byte>(game, permissions + picker.currency - 1) != 0;
        }
    }
    return supportedType && containsPointer(host, candidates, model) &&
           supportedFixedMembers(host, catalogue, model, fixedPurchaseMembers(model)) &&
           supportedOptionalMembers(host, catalogue, model, optionalPurchaseMembers(model));
}

bool readableAircraftMarkers(const TsmHost* host, const void* building)
{
    constexpr std::size_t markerSize = 0x20;
    if (!host->readablePtr(building, 0xa78)) return false;
    const auto* definition = read<const void*>(building, 0x318);
    if (definition && !host->readablePtr(definition, 0x388)) return false;
    const auto markers = span(building, 0xa40, markerSize, modelLimit);
    return markers.valid && (!markers.count || host->readablePtr(markers.at(0, markerSize), markers.count * markerSize));
}

bool aircraftFitsParking(const TsmHost* host, const void* building, const Byte* model)
{
    if (!bytesAt(host, aircraftParkingFitRva, aircraftParkingFit) || !host->readablePtr(model, 0x86d0) ||
        !std::isfinite(read<float>(model, 0x7aa4)) || !std::isfinite(read<float>(model, 0x86cc)) ||
        !readableAircraftMarkers(host, building)) return false;
    const unsigned type = read<unsigned>(model, 0x2b8);
    const auto* parking = read<const void*>(building, 0x318);
    if ((type != 8 && type != 10) || !parking || read<unsigned>(parking, 0x368) != aircraftParkingType) return false;

    const auto attachments = span(building, 0x5b8, sizeof(void*), modelLimit);
    if (!attachments.valid || (attachments.count &&
        !host->readablePtr(attachments.at(0, sizeof(void*)), attachments.count * sizeof(void*)))) return false;
    for (std::size_t i = 0; i < attachments.count; ++i) {
        if (!readableAircraftMarkers(host, read<const void*>(attachments.at(i, sizeof(void*)), 0))) return false;
    }

    // The stock catalogue applies both the fixture weight and aircraft marker length tests here.
    using Fits = bool (*)(std::uint64_t, const void*, const void*);
    return reinterpret_cast<Fits>(host->exeBase + aircraftParkingFitRva)(0, building, model);
}

bool fitsDepotPurchase(const TsmHost* host, const void* game, const void* building, const void* model)
{
    const auto* depot = read<const Byte*>(building, 0x318);
    if (!depot || !host->readablePtr(depot, 0x36c)) return false;
    const float maxLength = read<float>(depot, 0x2c8);
    if (read<int>(model, 0x2b8) == 1 && maxLength > 0.f) {
        const auto length = reinterpret_cast<float (*)(const void*)>(host->exeBase + vehicleLengthRva)(model);
        if (!std::isfinite(length) || length > maxLength) return false;
    }
    using Fits = bool (*)(const void*, const void*, const void*, unsigned, int*);
    return reinterpret_cast<Fits>(host->exeBase + purchaseSpaceRva)(game, building, model, 0, nullptr);
}

bool fixedMembersFit(const TsmHost* host, const void* building, const void* model, const Span& members)
{
    if (!members.count) return true;
    const auto* definition = purchaseBuildingDefinition(host, building);
    if (!host->readablePtr(definition, 0xbf8)) return false;
    constexpr std::size_t lengthOffset = 0x7aa4;
    float length = read<float>(model, lengthOffset);
    if (!std::isfinite(length) || length < 0.f) return false;
    for (std::size_t i = 0; i < members.count; ++i) {
        const auto* part = read<const void*>(members.at(i, memberSize), memberDefinitionOffset);
        const float memberLength = read<float>(part, lengthOffset);
        if (!std::isfinite(memberLength) || memberLength < 0.f) return false;
        length += memberLength;
    }
    return length < read<float>(definition, 0xbf4);
}

struct PurchasePlacement {
    const Byte* slot = nullptr;
    const void* packer = nullptr;
    int index = -1;
    bool valid = false;
};

PurchasePlacement purchaseStorageSlot(const TsmHost* host, const void* game, const void* building, const void* model)
{
    if (!host->readablePtr(building, 0x988)) return {};
    const auto slots = span(building, 0x970, storageSlotSize, 16384);
    if (!slots.count || !host->readablePtr(slots.at(0, storageSlotSize), slots.count * storageSlotSize)) return {};
    for (std::size_t i = 0; i < slots.count; ++i) {
        const auto* packer = read<const void*>(slots.at(i, storageSlotSize), 0xc0);
        if (packer && !host->readablePtr(packer, 0x88)) return {};
    }
    int index = -1;
    using Fits = bool (*)(const void*, const void*, const void*, unsigned, int*);
    if (!reinterpret_cast<Fits>(host->exeBase + purchaseSpaceRva)(game, building, model, 0, &index) || index < 0) return {};
    const auto* slot = slots.at(static_cast<std::size_t>(index), storageSlotSize);
    const auto* packer = slot ? read<const void*>(slot, 0xc0) : nullptr;
    return {slot, packer, index, packer != nullptr};
}

PurchasePlacement usedPlacement(const TsmHost* host, const void* game, const void* building, const void* model)
{
    const auto* definition = purchaseBuildingDefinition(host, building);
    if (!definition) return {};
    if (read<unsigned>(definition, 0x368) == vehicleStorageType) return purchaseStorageSlot(host, game, building, model);
    return {nullptr, nullptr, -1, fitsDepotPurchase(host, game, building, model)};
}

const Byte* vehicleImportBorder(const TsmHost* host, void* game, const VehiclePurchasePicker& picker)
{
    const auto* definition = purchaseBuildingDefinition(host, picker.building);
    if (picker.importRoute == VehicleImportRoute::None || !definition) return nullptr;
    if (!usesLandCustoms(picker.importRoute)) {
        const auto* border = read<const Byte*>(game, picker.currency == 2 ? 0x11ba0 : 0x11b98);
        return host->readablePtr(border, 0x320) ? border : nullptr;
    }
    const Byte* border = nullptr;
    if (picker.importRoute == VehicleImportRoute::Rail) {
        using Customs = const Byte* (*)(void*, const void*, bool);
        border = reinterpret_cast<Customs>(host->exeBase + railCustomsRva)(game, picker.building, picker.currency == 2);
    } else {
        const int subtype = read<int>(definition, 0x36c);
        const int filter = subtype == 0x1b ? 1 : subtype == 0x24 ? 2 : 0;
        using Customs = const Byte* (*)(void*, const void*, bool, int);
        border = reinterpret_cast<Customs>(host->exeBase + roadCustomsRva)
            (game, picker.building, picker.currency == 2, filter);
    }
    const auto buildings = span(game, 0x11bb8, sizeof(void*), 1000000);
    const auto* customs = border && border != picker.building && containsPointer(host, buildings, border) ?
        purchaseBuildingDefinition(host, border) : nullptr;
    return customs && read<unsigned>(customs, 0x368) == vehicleStorageType ? border : nullptr;
}

void removePurchaseVehicle(const TsmHost* host, void* game, void* vehicle)
{
    using Remove = void (*)(void*, void*, bool, bool, bool, bool, float);
    if (containsPointer(host, span(game, liveVehiclesOffset, sizeof(void*), 1000000), vehicle))
        reinterpret_cast<Remove>(host->exeBase + removeVehicleRva)(game, vehicle, true, false, false, false, 0.f);
}

void* spawnPurchase(const TsmHost* host, void* game, const void* building, const void* definition,
                    const PurchasePlacement& placement, const Span& members, Byte* border = nullptr)
{
    using Spawn = void* (*)(void*, const void*, const void*, bool, int, Byte, bool, int, bool, bool, bool);
    using Attach = bool (*)(const void*, void*);
    using Couple = std::uint64_t (*)(void*, void*, void*, int, bool, bool, int*);
    const auto spawn = reinterpret_cast<Spawn>(host->exeBase + purchaseSpawnRva);
    const auto attach = reinterpret_cast<Attach>(host->exeBase + storageAttachRva);
    const auto couple = reinterpret_cast<Couple>(host->exeBase + coupleVehicleRva);
    std::array<void*, maxFixedMembers + 1> created{};
    std::size_t count = 0;

    const auto create = [&](const void* part, int ordinal, Byte reverse, bool flip) {
        const auto initial = span(game, liveVehiclesOffset, sizeof(void*), 1000000);
        if (!initial.valid) return static_cast<void*>(nullptr);
        auto* vehicle = static_cast<Byte*>(spawn(game, part, building, true, ordinal, reverse, false,
                                                 border ? -1 : placement.index, flip, true, false));
        if (!vehicle) return static_cast<void*>(nullptr);
        created[count++] = vehicle;
        const auto live = span(game, liveVehiclesOffset, sizeof(void*), 1000000);
        const auto* last = live.count == initial.count + 1 ? live.at(initial.count, sizeof(void*)) : nullptr;
        if (!host->readablePtr(last, sizeof(void*)) || read<const void*>(last, 0) != vehicle ||
            !host->readablePtr(vehicle, 0x1750) || read<const void*>(vehicle, 0x1748) != part) return static_cast<void*>(nullptr);
        if (border && members.count) {
            if (!writable(vehicle + 0x4f0, 2 * sizeof(void*))) return static_cast<void*>(nullptr);
            write(vehicle, 0x4f0, border);
            write(vehicle, 0x4f8, border);
        }
        return static_cast<void*>(vehicle);
    };

    auto* head = create(definition, members.count ? 0 : -1, 0, false);
    bool complete = head && (border || !placement.slot || attach(placement.packer, head));
    for (std::size_t i = 0; complete && i < members.count; ++i) {
        const auto* member = members.at(i, memberSize);
        const bool flip = (border || !placement.slot) && read<Byte>(head, 0x67d) != 0;
        auto* child = create(read<const void*>(member, memberDefinitionOffset), static_cast<int>(i + 1),
                             read<Byte>(member, memberReverseOffset), flip);
        complete = child && (couple(game, head, child, -1, false, true, nullptr) & 0xffu) &&
                   read<const void*>(child, 0x398) == head;
    }
    if (complete && border) {
        auto* actor = static_cast<Byte*>(head);
        const auto attached = span(head, 0x3a0, sizeof(void*), maxFixedMembers);
        complete = attached.valid && attached.count == members.count &&
            (!attached.count || host->readablePtr(attached.at(0, sizeof(void*)), attached.count * sizeof(void*))) &&
            writable(actor + 0x182c, sizeof(int)) && writable(actor + 0x4f0, 2 * sizeof(void*)) &&
            writable(actor + 0x600, sizeof(void*)) && attach(placement.packer, head);
        if (complete) {
            using Append = void (*)(void*, const void*);
            const auto append = reinterpret_cast<Append>(host->exeBase + appendVehicleRva);
            append(border + 0xc70, &head);
            for (std::size_t i = 0; i < attached.count; ++i) append(border + 0xc70, attached.at(i, sizeof(void*)));
            write(actor, 0x182c, placement.index + 2);
            write(actor, 0x4f0, border);
            write(actor, 0x4f8, border);
            write(actor, 0x600, building);
        }
    }
    if (complete) return head;

    // Remove only actors created by this purchase, with native detach and depot cleanup and no sale proceeds.
    while (count) removePurchaseVehicle(host, game, created[--count]);
    return nullptr;
}

bool stageLandImport(const TsmHost* host, void* game, const VehiclePurchasePicker& picker,
                     const void* definition, const Span& members)
{
    auto* border = const_cast<Byte*>(vehicleImportBorder(host, game, picker));
    if (!border || !writable(border + 0xc70, 3 * sizeof(void*)) ||
        !span(border, 0xc70, sizeof(void*), modelLimit).valid) return false;
    const auto placement = purchaseStorageSlot(host, game, border, definition);
    return placement.valid && spawnPurchase(host, game, picker.building, definition, placement, members, border);
}

bool dispatchOverseasImport(const TsmHost* host, void* game, const VehiclePurchasePicker& picker, const void* model,
                            const UsedMarketRecord* used = nullptr, double usedPrice = 0)
{
    const bool sea = picker.importRoute == VehicleImportRoute::Sea;
    const bool soviet = picker.currency == 2;
    if ((!used && !vehicleImportBorder(host, game, picker)) || !host->readablePtr(picker.building, 0x328)) return false;
    const auto getPosition = read<GetPosition>(host->exeBase, getNodePositionIatRva);
    Position destination{}, origin{};
    const auto* node = static_cast<const Byte*>(picker.building) + 0x320;
    if (getPosition(node, &destination) != &destination ||
        !std::all_of(destination.begin(), destination.end(), [](float value) { return std::isfinite(value); })) return false;
    using FindOrigin = const Position* (*)(const void*, Position*, const Position*, int, bool);
    const auto findOrigin = reinterpret_cast<FindOrigin>(host->exeBase + overseasOriginRva);
    // The stock picker uses the same class-10 border coordinate resolver for all three overseas vehicle classes.
    if (findOrigin(game, &origin, &destination, 10, soviet) != &origin ||
        !std::all_of(origin.begin(), origin.end(), [](float value) { return std::isfinite(value); })) return false;
    double shipValue = 0;
    if (sea) {
        using Value = double (*)(const void*, const void*, bool, bool, bool, bool);
        shipValue = used ? usedPrice : reinterpret_cast<Value>(host->exeBase + shipImportValueRva)
            (game, model, false, soviet, !soviet, false);
        if (!std::isfinite(static_cast<float>(shipValue)) || shipValue <= 0) return false;
    }

    auto* actor = static_cast<Byte*>(spawnPurchase(host, game, picker.building, model, {}, {}));
    if (!actor) return false;
    const bool stateWritable = sea ? writable(actor + 0x182c, sizeof(int)) && writable(actor + 0x1b94, sizeof(float)) :
        writable(actor + 0x1a9c, sizeof(int)) && writable(actor + 0x6a0, 3 * sizeof(void*)) &&
        writable(actor + 0x738, 3 * sizeof(void*));
    if (!stateWritable || !writable(actor + 0x680, 3 * sizeof(void*))) {
        removePurchaseVehicle(host, game, actor);
        return false;
    }
    // The native market action copies age, wear and odometer before assigning the overseas state.
    if (used) reinterpret_cast<void (*)(const UsedMarketRecord*, void*)>(host->exeBase + usedMarketApplyRva)(used, actor);
    if (!sea) write(actor, 0x1a9c, 2);
    using SetPosition = void (*)(void*, Position*, float, bool, float, float);
    reinterpret_cast<SetPosition>(host->exeBase + setVehiclePositionRva)(actor, &origin, 0.f, false, origin[1], 0.f);
    reinterpret_cast<void (*)(void*)>(host->exeBase + refreshVehiclePositionRva)(actor);
    if (sea) {
        write(actor, 0x182c, soviet ? -1 : -2);
        write(actor, 0x1b94, static_cast<float>(shipValue));
    } else {
        reinterpret_cast<void (*)(void*, const Position*)>(host->exeBase + appendWaypointRva)(actor + 0x738, &destination);
        if (read<unsigned>(model, 0x2b8) == 8) {
            const void* leg = nullptr;
            const auto append = reinterpret_cast<void (*)(void*, const void*)>(host->exeBase + appendVehicleRva);
            append(actor + 0x6a0, &leg);
            append(actor + 0x6a0, &leg);
        }
    }
    reinterpret_cast<void (*)(void*, const void*)>(host->exeBase + addRouteStopRva)(actor, picker.building);
    if (!containsPointer(host, span(actor, 0x680, sizeof(void*), modelLimit), picker.building)) {
        removePurchaseVehicle(host, game, actor);
        return false;
    }
    reinterpret_cast<void (*)(void*, bool, bool, std::uint64_t)>(host->exeBase + startVehicleRouteRva)(actor, false, false, 0);
    return true;
}

bool purchaseAccountsWritable(void* game, int currency)
{
    auto* world = static_cast<Byte*>(game);
    return writable(world + (currency == 1 ? 0x5a8 : 0x5b0), sizeof(double)) &&
           writable(world + (currency == 1 ? 0x11550 : 0x11554), sizeof(float));
}

void chargePurchase(void* game, int currency, double amount)
{
    const std::size_t balance = currency == 1 ? 0x5a8 : 0x5b0;
    const std::size_t spending = currency == 1 ? 0x11550 : 0x11554;
    if (!read<int>(game, 0x5a0)) write(game, balance, read<double>(game, balance) - amount);
    write(game, spending, static_cast<float>(static_cast<double>(read<float>(game, spending)) + amount));
}

void purchaseSound(const TsmHost* host, void* game, const void* definition)
{
    constexpr Byte sound[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x57};
    if (!read<const void*>(game, 0xfda8) || !bytesAt(host, 0x422e60, sound)) return;
    const int type = read<int>(definition, 0x2b8);
    const char* event = "purchase_vehicle";
    if (type == 6) event = "building_purchase_vehicle_ship";
    else if (type == 10) event = "building_purchase_vehicle_helicopter";
    else if (type == 8) {
        const auto propellers = span(definition, 0x7b08, 12, modelLimit);
        event = propellers.count ? "building_purchase_vehicle_plane_prop" : "building_purchase_vehicle_plane_jet";
    } else if (type == 3) event = "building_purchase_vehicle_train_tram";
    else if (type == 4 || type == 5)
        event = read<Byte>(definition, 0x86d0) ? "building_purchase_vehicle_train_electric" :
                "building_purchase_vehicle_train_diesel";
    reinterpret_cast<void (*)(void*, const char*, bool)>(host->exeBase + 0x422e60)(game, event, true);
}

bool applyUsedPurchase(const TsmHost* host, void* game, const void* window, const VehiclePurchasePicker& picker,
                       const void* definition, double amount)
{
    auto* pickerState = static_cast<Byte*>(const_cast<void*>(window));
    if (!purchaseAccountsWritable(game, picker.currency) || !writable(pickerState + 0x298, sizeof(int))) return false;
    const auto record = findUsedMarketRecord(host, game, picker, definition);
    const auto placement = usedPlacement(host, game, picker.building, definition);
    if (!record.definition || !placement.valid) return false;

    void* localVehicle = nullptr;
    if (picker.importRoute != VehicleImportRoute::None) {
        if (!dispatchOverseasImport(host, game, picker, definition, &record, amount)) return false;
    } else {
        localVehicle = spawnPurchase(host, game, picker.building, definition, placement, fixedPurchaseMembers(definition));
        if (!localVehicle) return false;
    }

    using Remove = void (*)(void*, const void*);
    reinterpret_cast<Remove>(host->exeBase + usedMarketRemoveRva)(read<void*>(game, usedMarketOffset), definition);
    if (localVehicle)
        reinterpret_cast<void (*)(const UsedMarketRecord*, void*)>(host->exeBase + usedMarketApplyRva)(&record, localVehicle);
    if (placement.slot) {
        using Refresh = void (*)(void*, const void*, const void*);
        reinterpret_cast<Refresh>(host->exeBase + storageRefreshRva)(game, picker.building, placement.slot);
    }
    chargePurchase(game, picker.currency, amount);
    write(pickerState, 0x298, 1);
    if (!span(game, vehiclePickerCandidatesOffset, sizeof(void*), modelLimit).count) native::closeInspector(game, window);
    return true;
}

const Byte* findModelRule(const TsmHost* host, const Byte* policy, const void* source)
{
    const auto models = span(policy, modelsOffset, modelSize, modelLimit);
    if (!models.valid || !models.count || !host->readablePtr(models.at(0, modelSize), models.count * modelSize)) return nullptr;
    for (std::size_t i = 0; i < models.count; ++i) {
        const auto* model = models.at(i, modelSize);
        if (read<const void*>(model, 0) == source) return model;
    }
    return nullptr;
}

struct LiveReplacementPicker {
    Byte* manager = nullptr;
    const Byte* rule = nullptr;
    const Byte* source = nullptr;
    const Byte* current = nullptr;
};

LiveReplacementPicker readReplacementPicker(const TsmHost* host, void* game, const void* window)
{
    constexpr Byte apply[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0xf0, 0x00, 0x00, 0x00, 0x57, 0x48, 0x83, 0xec, 0x20};
    constexpr Byte refresh[]{0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57};
    if (!matchesGame(host, game) || !host->readablePtr(window, 0x24c) || read<Byte>(window, 0) ||
        read<int>(window, 0x34) || read<int>(window, 0x248) != 0xc || read<int>(window, 0x23c) != 0xb ||
        !bytesAt(host, applyReplacementRva, apply) || !bytesAt(host, 0x62dbf0, refresh)) return {};

    auto* manager = replacementManager(host, game);
    if (!manager || read<const Byte*>(window, 0x240) != manager + managerPairOffset) return {};
    const auto* source = read<const Byte*>(manager, managerPairOffset);
    const auto catalogue = span(host->exeBase, catalogueRva, definitionSize, modelLimit);
    if (!ownsModel(host, catalogue, source) || !host->readablePtr(source, 0x2bc)) return {};
    const int type = read<int>(source, 0x2b8);
    const auto category = std::find(std::begin(replacementDefinitionCategories),
                                    std::end(replacementDefinitionCategories), type);
    if (category == std::end(replacementDefinitionCategories)) return {};
    const auto* policy = read<const Byte*>(manager, 0) + (category - replacementDefinitionCategories) * policySize;
    const auto* rule = findModelRule(host, policy, source);
    if (!rule) return {};
    const auto* current = read<const Byte*>(rule, sizeof(void*));
    if (current && !ownsModel(host, catalogue, current)) return {};
    return {manager, rule, source, current};
}

std::string modelLabel(const TsmHost* host, const Span& catalogue, const Byte* definition)
{
    return ownsModel(host, catalogue, definition) ? label(host, read<int>(definition, definitionNameOffset)) : std::string{};
}

using Switches = std::array<Byte, 5>;

void applySwitches(Byte* policy, int category, Switches switches)
{
    // The stock page keeps a valid replacement source when a switch is clicked.
    if (category == shipsCategory) switches[3] = 1;
    if (category == trainsCategory && switches[2]) switches[1] = 1;
    if (category != privateCarsCategory && !switches[1] && !switches[2] && !switches[3]) switches[1] = 1;
    std::memcpy(policy + enabledOffset, switches.data(), switches.size());
}

void policyControls(const TsmHost* host, void* game, Byte* policy, int category)
{
    auto switches = read<Switches>(policy, enabledOffset);
    const bool canEdit = writable(policy + enabledOffset, switches.size()) &&
        std::all_of(switches.begin(), switches.end(), [](Byte value) { return value <= 1; });
    bool changed = false;
    ImGui::BeginDisabled(!canEdit);
    bool enabled = switches[0] != 0;
    if (live_ui::checkbox(category == privateCarsCategory ? "Automatic discard" : "Automatic replacement", &enabled)) {
        switches[0] = enabled;
        changed = true;
    }
    if (category != privateCarsCategory) {
        constexpr const char* sources[]{"From depot", "From vehicle storage", "Purchase new"};
        const int first = category == shipsCategory ? 3 : 1;
        std::array<std::string, 3> names;
        float rowWidth = 0;
        for (int i = first; i <= 3; ++i) {
            auto& name = names[i - 1];
            name = label(host, 0x106a + i);
            if (name.empty()) name = sources[i - 1];
            const auto& style = ImGui::GetStyle();
            rowWidth += ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + style.ItemSpacing.x +
                        ImGui::CalcTextSize(name.c_str()).x;
        }
        const bool horizontal = rowWidth <= ImGui::GetContentRegionAvail().x;
        for (int i = first; i <= 3; ++i) {
            if (horizontal && i != first) ImGui::SameLine();
            bool selected = switches[i] != 0 || category == shipsCategory;
            ImGui::BeginDisabled(category == shipsCategory || (category == trainsCategory && i == 1 && switches[2]));
            if (live_ui::checkbox(names[i - 1].c_str(), &selected)) {
                switches[i] = selected;
                changed = true;
            }
            ImGui::EndDisabled();
        }
    }
    if (category != shipsCategory && read<int>(game, wasteRulesOffset) > 1) {
        bool scrapyard = switches[4] != 0;
        const auto text = label(host, 0x10c2);
        if (live_ui::checkbox(text.empty() ? "Send to scrapyard" : text.c_str(), &scrapyard)) {
            switches[4] = scrapyard;
            changed = true;
        }
    }
    ImGui::EndDisabled();
    if (changed) applySwitches(policy, category, switches);

    const auto wear = read<double>(policy, wearOffset) * 100.0;
    const auto age = read<double>(policy, ageOffset) / daysPerYear;
    if (!std::isfinite(wear) || !std::isfinite(age)) return;
    const auto heading = label(host, 0x1069);
    if (ImGui::TreeNode(heading.empty() ? "Replacement conditions" : heading.c_str())) {
        ImGui::BeginDisabled(!writable(policy + wearOffset, 2 * sizeof(double)));
        float percent = static_cast<float>(std::clamp(wear, 0., 100.));
        float years = static_cast<float>(std::clamp(age, 1., 100.));
        if (ImGui::SliderFloat("Wear", &percent, 0, 100, "%.1f%%", ImGuiSliderFlags_AlwaysClamp))
            write(policy, wearOffset, static_cast<double>(percent) / 100.0);
        if (ImGui::SliderFloat("Vehicle age", &years, 1, 100, "%.1f years", ImGuiSliderFlags_AlwaysClamp))
            write(policy, ageOffset, static_cast<double>(years) * daysPerYear);
        ImGui::EndDisabled();
        ImGui::TreePop();
    } else {
        ImGui::SameLine();
        ImGui::TextDisabled("%.1f%% and %.1f years", wear, age);
    }
}

struct PickerRequest {
    const Byte* manager{};
    const Byte* source{};
    int category{};
    int frame{};
    ImGuiContext* gui{};
} pickerRequest;

struct Rule {
    const Byte* source;
    const Byte* target;
    std::size_t candidates;
};

void modelRules(const TsmHost* host, const Byte* manager, const Byte* policy, int category)
{
    const auto models = span(policy, modelsOffset, modelSize, modelLimit);
    if (!models.valid || (models.count && !host->readablePtr(models.at(0, modelSize), models.count * modelSize))) {
        ImGui::TextDisabled("Model replacement rules unavailable");
        return;
    }
    std::vector<Rule> rules;
    for (std::size_t i = 0; i < models.count; ++i) {
        const auto* model = models.at(i, modelSize);
        const auto* source = read<const Byte*>(model, 0);
        const auto* target = read<const Byte*>(model, 8);
        const auto candidates = span(model, candidatesOffset, sizeof(void*), 10000000);
        if (source && candidates.valid && (source != target || candidates.count))
            rules.push_back({source, target, candidates.count});
    }
    if (rules.empty()) {
        ImGui::TextDisabled("No vehicle models or configured replacements in this category");
        return;
    }

    const auto catalogue = span(host->exeBase, catalogueRva, definitionSize, modelLimit);
    const auto generic = managedSprite(host, read<const void*>(policy, iconOffset));
    const float minimum = ImGui::GetFrameHeightWithSpacing() * 4;
    const float height = std::max(minimum, ImGui::GetContentRegionAvail().y);
    constexpr auto tableFlags = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;
    if (!ImGui::BeginTable("Model replacements", 3, tableFlags, {0, height})) return;
    ImGui::TableSetupColumn("Current model", ImGuiTableColumnFlags_WidthStretch, 1);
    ImGui::TableSetupColumn("Replacement", ImGuiTableColumnFlags_WidthStretch, 1);
    ImGui::TableSetupColumn("Candidates", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rules.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const auto& rule = rules[i];
            const auto source = modelLabel(host, catalogue, rule.source);
            const auto target = rule.source != rule.target ? modelLabel(host, catalogue, rule.target) : std::string{};
            ImGui::PushID(rule.source);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            const auto openPicker = [&] {
                pickerRequest = {manager, rule.source, category, ImGui::GetFrameCount(), ImGui::GetCurrentContext()};
            };
            const char* sourceName = source.empty() ? "Unknown model" : source.c_str();
            const char* targetName = !rule.target ? "None" : rule.source == rule.target ? "Same model" :
                                     target.empty() ? "Unknown model" : target.c_str();
            auto sourceIcon = vehicleListIcon(host, rule.source);
            const auto targetIcon = rule.source == rule.target ? sourceIcon : vehicleListIcon(host, rule.target);
            if (!sourceIcon.image) sourceIcon = generic;
            const bool canPick = category != privateCarsCategory && !source.empty();
            ImGui::BeginDisabled(!canPick);
            if (objectListName(sourceIcon, sourceName)) openPicker();
            review::nameItem(sourceName);
            if (canPick) live_ui::itemTooltip("Choose a replacement for %s", sourceName);
            ImGui::EndDisabled();
            ImGui::TableSetColumnIndex(1);
            ImGui::PushID("Replacement");
            ImGui::BeginDisabled(!canPick);
            if (objectListName(targetIcon, targetName)) openPicker();
            review::nameItem(targetName);
            if (canPick) live_ui::itemTooltip("Choose a replacement for %s", sourceName);
            ImGui::EndDisabled();
            ImGui::PopID();
            ImGui::TableSetColumnIndex(2);
            ImGui::Text("%zu", rule.candidates);
            ImGui::PopID();
        }
    }
    ImGui::EndTable();
}

std::string wideField(const TsmHost* host, const Byte* entry, std::size_t offset)
{
    const auto* text = read<const wchar_t*>(entry, offset);
    const int count = read<int>(entry, offset + sizeof(void*));
    if (!text || count <= 0 || count > 256 || !host->readablePtr(text, static_cast<std::size_t>(count) * sizeof(wchar_t)))
        return {};
    char utf8[256 * 4 + 1]{};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, count, utf8, sizeof utf8, nullptr, nullptr);
    return {utf8, static_cast<std::size_t>(std::max(0, size))};
}

std::string historyDate(int dayOfYear, int year)
{
    constexpr int monthDays[]{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int day = std::clamp(dayOfYear, 0, 364);
    int month = 0;
    while (month < 11 && day >= monthDays[month]) {
        day -= monthDays[month];
        ++month;
    }
    char text[32]{};
    std::snprintf(text, sizeof text, "%02d.%02d.%d", day + 1, month + 1, year);
    return text;
}

const char* historyCategoryTag(int vehicleClass)
{
    switch (vehicleClass) {
    case 1: return "Road";
    case 4: return "Rail";
    case 6: return "Ship";
    case 8: return "Air";
    case 10: return "Heli";
    default: return "Car";
    }
}

void replacementHistory(const TsmHost* host, const Byte* manager)
{
    const auto heading = label(host, 0x10a2);
    ImGui::SeparatorText(heading.empty() ? "History of automatic vehicle replacement" : heading.c_str());

    const auto entries = span(manager, historyEntriesOffset, sizeof(void*), 100000);
    if (!entries.valid || (entries.count && !host->readablePtr(entries.at(0, sizeof(void*)), entries.count * sizeof(void*)))) {
        ImGui::TextDisabled("Replacement history unavailable");
        return;
    }

    const auto recordsLabel = label(host, 0x10b2);
    ImGui::TextDisabled("%s: %zu", recordsLabel.empty() ? "Number of records" : recordsLabel.c_str(), entries.count);
    if (!entries.count) {
        const auto emptyLabel = label(host, 0x10a7);
        ImGui::TextDisabled("%s", emptyLabel.empty() ? "No record" : emptyLabel.c_str());
        return;
    }

    const auto colDate = label(host, 0x10a9);
    const auto colOld = label(host, 0x10aa);
    const auto colNew = label(host, 0x10ab);
    const auto colPlace = label(host, 0x10ac);
    const auto colAge = label(host, 0x10ad);
    const auto colPrice = label(host, 0x10ae);

    const float minimum = ImGui::GetFrameHeightWithSpacing() * 4;
    const float height = std::max(minimum, ImGui::GetContentRegionAvail().y);
    constexpr auto tableFlags = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                                ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
    if (!ImGui::BeginTable("Replacement history", 7, tableFlags, {0, height})) return;
    ImGui::TableSetupColumn(colDate.empty() ? "Date" : colDate.c_str(), ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn(colOld.empty() ? "Old vehicle" : colOld.c_str(), ImGuiTableColumnFlags_WidthStretch, 1.1f);
    ImGui::TableSetupColumn(colNew.empty() ? "New vehicle type" : colNew.c_str(), ImGuiTableColumnFlags_WidthStretch, 1.1f);
    ImGui::TableSetupColumn(colPlace.empty() ? "Workplace / Line" : colPlace.c_str(), ImGuiTableColumnFlags_WidthStretch, 1.2f);
    ImGui::TableSetupColumn("Wear", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn(colAge.empty() ? "Age" : colAge.c_str(), ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn(colPrice.empty() ? "Price" : colPrice.c_str(), ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();

    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(entries.count));
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const std::size_t index = entries.count - 1 - static_cast<std::size_t>(row);
            const auto* entry = read<const Byte*>(entries.at(index, sizeof(void*)), 0);
            if (!entry || !host->readablePtr(entry, historyEntrySize)) continue;

            const int source = read<int>(entry, 0x00);
            const int day = read<int>(entry, 0x04);
            const int year = read<int>(entry, 0x08);
            const float wear = read<float>(entry, 0x0c);
            const float ageDays = read<float>(entry, 0x10);
            const float rub = read<float>(entry, 0x18);
            const float usd = read<float>(entry, 0x1c);
            const int vehicleClass = read<int>(entry, 0x20);
            const auto oldName = wideField(host, entry, 0x28);
            const auto newName = wideField(host, entry, 0x38);
            const auto placeName = wideField(host, entry, 0x48);

            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("%s [%s]", historyDate(day, year).c_str(), historyCategoryTag(vehicleClass));
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(oldName.empty() ? "-" : oldName.c_str());
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(newName.empty() ? "-" : newName.c_str());
            ImGui::TableSetColumnIndex(3);
            ImGui::TextUnformatted(placeName.empty() ? "-" : placeName.c_str());
            ImGui::TableSetColumnIndex(4);
            if (wear > 0.f) ImGui::Text("%.0f%%", double(wear * 100.f));
            else ImGui::TextDisabled("-");
            ImGui::TableSetColumnIndex(5);
            if (ageDays > 0.f) ImGui::Text("%.1f y", double(ageDays) / daysPerYear);
            else ImGui::TextDisabled("-");
            ImGui::TableSetColumnIndex(6);
            if (rub > 0.f && usd > 0.f) ImGui::Text("%.0f RUB / %.0f USD", double(rub), double(usd));
            else if (rub > 0.f) ImGui::Text("%.0f RUB", double(rub));
            else if (usd > 0.f) ImGui::Text("%.0f USD", double(usd));
            else if (source == 1) ImGui::TextDisabled("Depot");
            else if (source == 2) ImGui::TextDisabled("Storage");
            else ImGui::TextDisabled("-");
        }
    }
    ImGui::EndTable();
}

} // namespace

bool drawVehicleReplacement(const TsmHost* host, void* game)
{
    if (!matchesGame(host, game)) return false;
    const auto* manager = replacementManager(host, game);
    if (!manager) return false;
    auto* policies = read<Byte*>(manager, 0);

    static int category = 0;
    static const Byte* previousManager = nullptr;
    if (manager != previousManager) {
        category = std::clamp(read<int>(manager, managerCategoryOffset), 0, historyCategory);
        previousManager = manager;
    }
    const float iconSize = ImGui::GetTextLineHeight() * 1.5f;
    for (int i = 0; i < categoryCount; ++i) {
        const auto* policy = policies + i * policySize;
        const auto texture = managedSprite(host, read<const void*>(policy, iconOffset));
        ImGui::PushID(i);
        if (i) ImGui::SameLine();
        const bool selected = i == category;
        if (selected) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        const bool pressed = texture.image ? ImGui::ImageButton("##category", texture.image, {iconSize, iconSize},
                                                               texture.min, texture.max) : ImGui::Button(categoryShortNames[i]);
        if (selected) ImGui::PopStyleColor();
        if (pressed) category = i;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
            const auto name = label(host, read<int>(policy, 0));
            live_ui::tooltip("%s", name.empty() ? categoryNames[i] : name.c_str());
        }
        ImGui::PopID();
    }
    ImGui::SameLine();
    {
        const bool selected = category == historyCategory;
        if (selected) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button("History", {0, iconSize + ImGui::GetStyle().FramePadding.y * 2})) category = historyCategory;
        if (selected) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
            const auto historyTitle = label(host, 0x10a2);
            live_ui::tooltip("%s", historyTitle.empty() ? "History of automatic vehicle replacement" : historyTitle.c_str());
        }
    }
    if (category == historyCategory) {
        replacementHistory(host, manager);
        return true;
    }
    auto* policy = policies + category * policySize;
    const auto name = label(host, read<int>(policy, 0));
    ImGui::SeparatorText(name.empty() ? categoryNames[category] : name.c_str());
    policyControls(host, game, policy, category);
    ImGui::Separator();
    modelRules(host, manager, policy, category);
    return true;
}

void applyVehicleReplacementRequest(const TsmHost* host, void* game)
{
    const auto request = std::exchange(pickerRequest, PickerRequest{});
    if (!request.gui || request.gui != ImGui::GetCurrentContext() || request.frame != ImGui::GetFrameCount() ||
        request.category < 0 || request.category >= privateCarsCategory || !matchesGame(host, game)) return;
    const auto world = native::worldInfo(game);
    if (!world.valid || world.nativePanelOpen || world.nativeModalOpen) return;
    auto* manager = replacementManager(host, game);
    if (!manager || manager != request.manager || !writable(manager + managerPairOffset, 2 * sizeof(void*))) return;

    constexpr Byte callback[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x50, 0x48, 0x8b,
                               0x42, 0x08, 0x49, 0x8d, 0x98, 0xc0, 0x00, 0x00, 0x00};
    constexpr Byte collectChoices[]{0x49, 0x8b, 0xc8, 0xe8, 0x6b, 0x41, 0x00, 0x00};
    constexpr Byte openPicker[]{0xc7, 0x44, 0x24, 0x20, 0x0b, 0x00, 0x00, 0x00, 0x41, 0x8d, 0x51, 0xf7,
                                 0xe8, 0xb8, 0x62, 0x0f, 0x00};
    constexpr Byte selectCategory[]{0x89, 0x8f, 0x84, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x47, 0x28,
                                      0x48, 0x89, 0x47, 0x30, 0x66, 0xc7, 0x87, 0x81, 0x00, 0x00, 0x00,
                                      0x01, 0x01, 0x89, 0xb7, 0x88, 0x00, 0x00, 0x00};
    if (!bytesAt(host, pickerRva, callback) || !bytesAt(host, 0x62df8d, collectChoices) ||
        !bytesAt(host, 0x62e027, openPicker) || !bytesAt(host, 0x63a753, selectCategory)) return;

    const auto catalogue = span(host->exeBase, catalogueRva, definitionSize, modelLimit);
    if (!ownsModel(host, catalogue, request.source) ||
        !host->readablePtr(catalogue.at(0, definitionSize), catalogue.count * definitionSize)) return;
    if (read<int>(request.source, 0x2b8) != replacementDefinitionCategories[request.category]) return;

    const auto* policy = read<const Byte*>(manager, 0) + request.category * policySize;
    const auto* selected = findModelRule(host, policy, request.source);
    if (!selected) return;
    if (const auto* target = read<const Byte*>(selected, 8); target && !ownsModel(host, catalogue, target)) return;

    if (read<int>(manager, managerCategoryOffset) != request.category) {
        if (!writable(manager + 0x81, 0xf) || !writable(manager + 0x30, sizeof(void*))) return;
        // Match the stock category click before passing the selected row to the picker.
        write(manager, managerCategoryOffset, request.category);
        write(manager, 0x30, read<const void*>(manager, 0x28));
        write<std::uint16_t>(manager, 0x81, 0x101);
        write(manager, 0x88, 0);
        write(manager, 0x8c, -1);
    }
    const struct { const void* reserved; const Byte* model; } row{nullptr, selected};
    using Open = void (*)(void*, const void*, void*);
    reinterpret_cast<Open>(host->exeBase + pickerRva)(nullptr, &row, manager);
}

VehicleReplacementPicker vehicleReplacementPicker(const TsmHost* host, void* game, const void* window)
{
    const auto picker = readReplacementPicker(host, game, window);
    return {picker.source, picker.current};
}

bool applyVehicleReplacementChoice(const TsmHost* host, void* game, const void* window,
                                   const VehicleReplacementPicker& picker, const void* model)
{
    const auto live = readReplacementPicker(host, game, window);
    if (!live.source || live.source != picker.source || live.current != picker.current ||
        window != native::frontWindow(game) || read<Byte>(window, 1) ||
        !writable(const_cast<Byte*>(live.rule) + sizeof(void*), sizeof(void*)) ||
        !writable(static_cast<Byte*>(const_cast<void*>(window)), 1)) return false;

    const auto candidates = span(game, vehiclePickerCandidatesOffset, sizeof(void*), modelLimit);
    if (!candidates.valid || !candidates.count || !host->readablePtr(candidates.at(0, sizeof(void*)),
        candidates.count * sizeof(void*)) || read<const void*>(candidates.at(0, sizeof(void*)), 0)) return false;
    if (model) {
        const auto catalogue = span(host->exeBase, catalogueRva, definitionSize, modelLimit);
        const auto* target = static_cast<const Byte*>(model);
        if (!ownsModel(host, catalogue, target) || !host->readablePtr(target, 0x2bc) ||
            read<int>(target, 0x2b8) != read<int>(live.source, 0x2b8)) return false;
        if (!containsPointer(host, candidates, model)) return false;
        if (read<int>(game, tutorialStepOffset) != -1) {
            if (!bytesAt(host, tutorialRejectRva, tutorialRejectGuard)) return false;
            using Blocked = bool (*)(const void*, const void*, const char*);
            const auto blocked = reinterpret_cast<Blocked>(host->exeBase + tutorialRejectRva);
            if (blocked(game, live.manager + managerPairOffset, reinterpret_cast<const char*>(target + 0x200))) return false;
        }
    }

    // The native setter updates the rule and any cached replacement decisions.
    using Apply = void (*)(void*, const void*, const void*);
    reinterpret_cast<Apply>(host->exeBase + applyReplacementRva)(live.manager, live.source, model);
    const auto updated = readReplacementPicker(host, game, window);
    if (updated.source != live.source || updated.current != model) return false;
    return native::closeInspector(game, window);
}

bool usedVehiclePurchaseContext(const TsmHost* host, void* game, const void* building, int currency)
{
    return purchaseTarget(host, game, building, static_cast<unsigned>(currency), true).building != nullptr;
}

bool railOfficeVehiclePurchaseContext(const TsmHost* host, void* game, const void* building, unsigned currency)
{
    if (!matchesGameImage(host, game)) return false;
    const auto* definition = purchaseBuildingDefinition(host, building);
    return definition && read<unsigned>(definition, 0x368) == railConstructionOfficeType &&
           (read<int>(game, tutorialStepOffset) == -1 ||
            tutorialPurchaseLesson(host, game, building, currency) == TutorialPurchaseLesson::Buy) &&
           purchaseTarget(host, game, building, currency, false).building != nullptr;
}

int usedVehiclePurchaseNotice(const TsmHost* host, void* game, const void* building, int currency)
{
    constexpr Byte available[]{0x48, 0x8b, 0xc4, 0x55, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57};
    if (!usedVehiclePurchaseContext(host, game, building, currency) || !bytesAt(host, usedMarketAvailableRva, available)) return 0;
    const auto groups = usedMarketGroups(host, building);
    const bool usd = currency == 1;
    using Available = bool (*)(const void*, unsigned, bool, const void*, Byte*);
    const auto availableAtBuilding = reinterpret_cast<Available>(host->exeBase + usedMarketAvailableRva);
    const auto* market = read<const void*>(game, usedMarketOffset);
    bool marketHasStock = false;
    for (const auto type : groups) {
        if (!type || !usedMarketBucket(host, game, type, usd).valid) continue;
        Byte bucketHasStock = 0;
        if (availableAtBuilding(market, type, usd, building, &bucketHasStock)) return 0x10d3;
        marketHasStock |= bucketHasStock != 0;
    }
    return marketHasStock ? 0x10e4 : 0x10d4;
}

bool usedVehiclePurchaseAvailable(const TsmHost* host, void* game, const void* building, int currency)
{
    return usedVehiclePurchaseNotice(host, game, building, currency) == 0x10d3;
}

bool openUsedVehiclePurchase(const TsmHost* host, void* game, const void* building, const void* parent, int currency)
{
    constexpr Byte prepare[]{0x40, 0x55, 0x56, 0x41, 0x54, 0x41, 0x56, 0x48, 0x83, 0xec, 0x78};
    constexpr Byte open[]{0x48, 0x8b, 0xc4, 0x44, 0x89, 0x48, 0x20, 0x89, 0x50, 0x10};
    if (!usedVehiclePurchaseAvailable(host, game, building, currency) || parent != native::frontWindow(game) ||
        !bytesAt(host, usedMarketPrepareRva, prepare) || !bytesAt(host, 0x7242f0, open)) return false;

    const auto groups = usedMarketGroups(host, building);
    auto* world = static_cast<Byte*>(game);
    write(world, 0x129c8, -1);
    for (const std::size_t offset : {0x12910, 0x12928, 0x12940, 0x12958})
        write(world, offset + sizeof(void*), read<const void*>(game, offset));
    using Prepare = void (*)(void*, unsigned, bool, const void*);
    const auto prepareGroup = reinterpret_cast<Prepare>(host->exeBase + usedMarketPrepareRva);
    auto* market = read<void*>(game, usedMarketOffset);
    for (const auto type : groups) {
        if (type && usedMarketBucket(host, game, type, currency == 1).count)
            prepareGroup(market, type, currency == 1, building);
    }
    if (!span(game, vehiclePickerCandidatesOffset, sizeof(void*), modelLimit).count) return false;
    using Open = void* (*)(void*, unsigned, const void*, int, unsigned, int, int, const wchar_t*, const void*);
    return reinterpret_cast<Open>(host->exeBase + 0x7242f0)(game, 3, building, 0xe, static_cast<unsigned>(currency),
                                                        0, 0, nullptr, parent) != nullptr;
}

VehiclePurchasePicker vehiclePurchasePicker(const TsmHost* host, void* game, const void* window)
{
    if (!matchesGameImage(host, game) || !host->readablePtr(window, 0x24c) ||
        read<Byte>(window, 0) || read<int>(window, 0x34)) return {};
    const auto category = read<unsigned>(window, 0x248);
    if (category != 0 && category != 0xe) return {};
    const auto mode = read<unsigned>(window, 0x23c);
    if (category == 0 && (mode == 5 || mode == 6))
        return purchaseTarget(host, game, read<const void*>(window, 0x240), mode == 5 ? 1u : 2u, false, true);
    return purchaseTarget(host, game, read<const void*>(window, 0x240), mode, category == 0xe);
}

VehicleImportAccess vehicleImportAccess(const TsmHost* host, void* game, const void* window,
                                        const void* building, unsigned currency, bool recheck)
{
    using Access = VehicleImportAccess;
    const auto picker = purchaseTarget(host, game, building, currency, false);
    const auto offset = currency == 1 ? 0x2c8 : 0x2c0;
    constexpr Byte refresh[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0xee, 0x01, 0, 0, 0x48, 0x89, 0x5c, 0x24, 0x20};
    if (picker.importRoute == VehicleImportRoute::None || !host->readablePtr(window, 0x2d0) || read<const void*>(window, 0x240) != building ||
        read<int>(window, 0x34) || read<int>(window, 0x248) || read<Byte>(window, 0) ||
        !bytesAt(host, refreshCustomsRva, refresh)) return Access::Unsupported;
    auto* owner = static_cast<Byte*>(const_cast<void*>(window));
    if (recheck) {
        if (!writable(owner + offset, sizeof(void*))) return Access::Unsupported;
        const auto* border = vehicleImportBorder(host, game, picker);
        write(owner, offset, border);
        return border ? Access::Available : Access::NoConnection;
    }
    if (!read<const void*>(window, offset) && read<float>(window, 0x2bc) <= 0.f && writable(owner + 0x2b8, 24)) {
        using Refresh = void (*)(void*, void*);
        reinterpret_cast<Refresh>(host->exeBase + refreshCustomsRva)(game, owner);
    }
    return read<const void*>(window, offset) ? Access::Available : Access::NoConnection;
}

VehiclePurchaseTeam vehiclePurchaseTeam(const TsmHost* host, const void* definition)
{
    const auto* model = static_cast<const Byte*>(definition);
    const auto catalogue = span(host->exeBase, catalogueRva, definitionSize, modelLimit);
    if (!ownsModel(host, catalogue, model) || !host->readablePtr(model, optionalSelectionOffset + sizeof(unsigned))) return {};
    const auto members = optionalPurchaseMembers(model);
    if (!members.count || !supportedOptionalMembers(host, catalogue, model, members)) return {};
    return {read<unsigned>(model, optionalSelectionOffset), static_cast<unsigned>(members.count)};
}

bool cycleVehiclePurchaseTeam(const TsmHost* host, void* game, const void* window, const void* definition)
{
    const auto picker = vehiclePurchasePicker(host, game, window);
    auto* model = static_cast<Byte*>(const_cast<void*>(definition));
    if (!picker.building || window != native::frontWindow(game) || read<Byte>(window, 1) ||
        !supportedPurchaseModel(host, game, picker, model)) return false;
    const auto team = vehiclePurchaseTeam(host, definition);
    if (!team.maximum || !writable(model + optionalSelectionOffset, sizeof(unsigned))) return false;
    const unsigned next = team.selected >= team.maximum ? 1 : team.selected + 1;
    write(model, optionalSelectionOffset, next);
    return true;
}

UsedVehicleOffer usedVehicleOffer(const TsmHost* host, void* game, const VehiclePurchasePicker& picker,
                                 const void* definition)
{
    if (!picker.used || !usedPurchaseAvailableInWorld(host, game)) return {};
    return evaluateUsedMarketRecord(host, findUsedMarketRecord(host, game, picker, definition));
}

bool vehiclePurchaseCandidate(const TsmHost* host, void* game, const VehiclePurchasePicker& picker,
                              const void* definition)
{
    if (!picker.building || !definition || !matchesGameImage(host, game)) return false;
    if (picker.license) return supportedPurchaseModel(host, game, picker, static_cast<const Byte*>(definition));
    if (read<int>(game, tutorialStepOffset) != -1)
        return tutorialPurchaseCandidate(host, game, picker, definition);
    unsigned type = 0;
    if (picker.used) {
        const auto* building = purchaseBuildingDefinition(host, picker.building);
        if (!building || !usedPurchaseAvailableInWorld(host, game) ||
            !findUsedMarketRecord(host, game, picker, definition).definition) return false;
        type = read<unsigned>(building, 0x368);
    } else if (picker.title == 0x771) type = shipDockType;
    else if (picker.title == 0x772) type = aircraftParkingType;
    if (type != shipDockType && type != aircraftParkingType) return true;

    const auto* model = static_cast<const Byte*>(definition);
    const auto catalogue = span(host->exeBase, catalogueRva, definitionSize, modelLimit);
    if (!ownsModel(host, catalogue, model)) return false;
    if (type == aircraftParkingType) return aircraftFitsParking(host, picker.building, model);

    constexpr Byte fit[]{0x45, 0x33, 0xd2, 0x0f, 0x28, 0xd9, 0x45, 0x85, 0xc9, 0x79, 0x56};
    constexpr std::size_t berthSize = 0x20, hullLengthOffset = 0x7aa4;
    if (!bytesAt(host, shipBerthFitRva, fit) || !host->readablePtr(picker.building, 0xa50) ||
        !host->readablePtr(model, hullLengthOffset + sizeof(float))) return false;
    const auto* dock = read<const void*>(picker.building, 0x318);
    if (!dock || !host->readablePtr(dock, 0x36c) || read<unsigned>(dock, 0x368) != shipDockType) return false;
    const auto berths = span(picker.building, 0xa40, berthSize, modelLimit);
    if (!berths.valid || !berths.count || !host->readablePtr(berths.at(0, berthSize), berths.count * berthSize)) return false;
    const float length = read<float>(model, hullLengthOffset);
    if (!std::isfinite(length)) return false;

    // The picker filter uses -1 so the game resolves the dock's first ship marker.
    using Fits = bool (*)(std::uint64_t, float, const void*, int);
    return reinterpret_cast<Fits>(host->exeBase + shipBerthFitRva)(0, length, picker.building, -1);
}

double vehiclePurchasePrice(const TsmHost* host, void* game, const VehiclePurchasePicker& picker,
                            const void* definition)
{
    const auto quote = vehiclePurchaseQuote(host, game, picker, definition);
    return quote.status == VehiclePurchaseStatus::Unsupported ? 0 : quote.amount;
}

VehiclePurchaseQuote vehiclePurchaseQuote(const TsmHost* host, void* game, const VehiclePurchasePicker& picker,
                                         const void* definition)
{
    if (!picker.building || static_cast<unsigned>(picker.currency) - 1u > 1u ||
        !(picker.used ? usedPurchaseAvailableInWorld(host, game) : purchaseCodeAvailable(host, game)) ||
        !supportedPurchaseModel(host, game, picker, static_cast<const Byte*>(definition)) ||
        !vehiclePurchaseCandidate(host, game, picker, definition) ||
        !host->readablePtr(picker.building, 0xea9)) return {};

    double rub = 0, usd = 0;
    if (picker.license) {
        if (read<Byte>(definition, modelLicensedOffset))
            return {0, VehiclePurchaseStatus::AlreadyLicensed, 0, 0};
        if (!cataloguePurchasePrices(host, game, definition, picker, fixedPurchaseMembers(definition), {}, rub, usd))
            return {};
    } else if (picker.used) {
        const auto offer = usedVehicleOffer(host, game, picker, definition);
        if (!offer.valid) return {};
        (picker.currency == 1 ? usd : rub) = offer.price;
        using Fits = bool (*)(const void*, const void*, const void*, bool, bool);
        const auto compatible = reinterpret_cast<Fits>(host->exeBase + usedModelFitRva);
        if (!compatible(game, picker.building, definition, true, false) || !usedPlacement(host, game, picker.building, definition).valid)
            return {offer.price, VehiclePurchaseStatus::Unavailable, rub, usd};
    } else {
        const auto optional = optionalPurchaseMembers(definition);
        if (picker.importRoute != VehicleImportRoute::None || optional.count) {
            if (!cataloguePurchasePrices(host, game, definition, picker, fixedPurchaseMembers(definition), optional, rub, usd))
                return {};
        } else {
            std::array<float, 2> nativeQuote{};
            using Quote = float* (*)(const void*, float*, const void*);
            reinterpret_cast<Quote>(host->exeBase + vehicleQuoteRva)(game, nativeQuote.data(), definition);
            if (!std::isfinite(nativeQuote[0]) || !std::isfinite(nativeQuote[1]) ||
                nativeQuote[0] < 0.f || nativeQuote[1] < 0.f || (nativeQuote[0] == 0.f && nativeQuote[1] == 0.f)) return {};
            rub = nativeQuote[0];
            usd = nativeQuote[1];
        }
        const double primary = picker.currency == 1 ? (usd > 0 ? usd : rub) : (rub > 0 ? rub : usd);
        if (!fitsDepotPurchase(host, game, picker.building, definition))
            return {primary, VehiclePurchaseStatus::Unavailable, rub, usd};
        if (picker.importRoute != VehicleImportRoute::None) {
            const auto* border = vehicleImportBorder(host, game, picker);
            if (!border) return {primary, VehiclePurchaseStatus::NoCustomsConnection, rub, usd};
            if (usesLandCustoms(picker.importRoute) && !purchaseStorageSlot(host, game, border, definition).valid)
                return {primary, VehiclePurchaseStatus::CustomsFull, rub, usd};
        }
    }
    const double amount = picker.currency == 1 ? (usd > 0 ? usd : rub) : (rub > 0 ? rub : usd);
    if (!picker.license && !fixedMembersFit(host, picker.building, definition, fixedPurchaseMembers(definition)))
        return {amount, VehiclePurchaseStatus::Unavailable, rub, usd};
    if ((rub == 0 && usd == 0) || read<int>(game, 0x5a0))
        return {amount, VehiclePurchaseStatus::Available, rub, usd};
    const double usdBalance = read<double>(game, 0x5a8);
    const double rubBalance = read<double>(game, 0x5b0);
    if (!std::isfinite(usdBalance) || !std::isfinite(rubBalance)) return {};
    const bool affordable = (usd <= 0 || usdBalance >= usd) && (rub <= 0 || rubBalance >= rub);
    return {amount, affordable ? VehiclePurchaseStatus::Available : VehiclePurchaseStatus::InsufficientFunds, rub, usd};
}

bool applyVehiclePurchaseChoice(const TsmHost* host, void* game, const void* window,
                                const VehiclePurchasePicker& picker, const void* definition)
{
    const auto live = vehiclePurchasePicker(host, game, window);
    if (!live.building || live.building != picker.building || live.currency != picker.currency ||
        live.used != picker.used || live.importRoute != picker.importRoute || live.license != picker.license ||
        window != native::frontWindow(game) || read<Byte>(window, 1)) return false;
    const auto quote = vehiclePurchaseQuote(host, game, live, definition);
    if (quote.status != VehiclePurchaseStatus::Available) return false;
    if (live.license) {
        auto* model = static_cast<Byte*>(const_cast<void*>(definition));
        if ((quote.usd > 0 && !purchaseAccountsWritable(game, 1)) ||
            (quote.rub > 0 && !purchaseAccountsWritable(game, 2)) ||
            !writable(model + modelLicensedOffset, 1)) return false;
        if (quote.usd > 0) chargePurchase(game, 1, quote.usd);
        if (quote.rub > 0) chargePurchase(game, 2, quote.rub);
        write<Byte>(model, modelLicensedOffset, 1);
        if (read<int>(game, tutorialStepOffset) != -1 &&
            tutorialKey(host, static_cast<const Byte*>(game) + tutorialActionOffset, "BuyVehicle") &&
            writable(static_cast<Byte*>(game) + tutorialPurchaseAckOffset, 1))
            write<Byte>(game, tutorialPurchaseAckOffset, 1);
        purchaseSound(host, game, definition);
        return true;
    }
    if (live.used) {
        if (!applyUsedPurchase(host, game, window, live, definition, quote.amount)) return false;
        purchaseSound(host, game, definition);
        return true;
    }

    const auto members = fixedPurchaseMembers(definition);
    const bool mixedCurrency = quote.rub > 0 && quote.usd > 0;
    if (live.importRoute != VehicleImportRoute::None || members.count || optionalPurchaseMembers(definition).count ||
        mixedCurrency) {
        if ((quote.usd > 0 && !purchaseAccountsWritable(game, 1)) ||
            (quote.rub > 0 && !purchaseAccountsWritable(game, 2)) ||
            !bytesAt(host, purchaseSpawnRva, spawnGuard) ||
            !bytesAt(host, removeVehicleRva, removeVehicleGuard)) return false;
        const bool tutorialPurchase = tutorialPurchaseLesson(host, game, live.building, live.currency) == TutorialPurchaseLesson::Buy;
        auto* const acknowledgement = static_cast<Byte*>(game) + tutorialPurchaseAckOffset;
        if (tutorialPurchase && !writable(acknowledgement, 1)) return false;
        bool spawned;
        if (usesLandCustoms(live.importRoute)) spawned = stageLandImport(host, game, live, definition, members);
        else if (live.importRoute != VehicleImportRoute::None) spawned = dispatchOverseasImport(host, game, live, definition);
        else spawned = spawnPurchase(host, game, live.building, definition, {}, members) != nullptr;
        if (!spawned) {
            // The head can acknowledge the lesson before all fixed members have coupled.
            if (tutorialPurchase && tutorialPurchaseLesson(host, game, live.building, live.currency) == TutorialPurchaseLesson::Buy)
                *acknowledgement = 0;
            return false;
        }
        if (quote.usd > 0) chargePurchase(game, 1, quote.usd);
        if (quote.rub > 0) chargePurchase(game, 2, quote.rub);
        purchaseSound(host, game, definition);
        return true;
    }

    // The automatic replacement purchase helper owns the spawn, payment and statistics transaction.
    // Its plain depot placement is the same call used by the stock picker for single vehicles.
    using Purchase = void* (*)(void*, const void*, const void*, std::uint64_t);
    const auto* vehicle = reinterpret_cast<Purchase>(host->exeBase + purchaseVehicleRva)(game, definition, live.building, 0);
    if (!vehicle) return false;
    purchaseSound(host, game, definition);
    return true;
}

} // namespace live_ui
