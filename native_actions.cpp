#include "native_actions.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <utility>

#include <windows.h>

#include "tesmio_api.h"
#include "building_services.h"
#include "object_view.h"
#include "progression_views.h"
#include "traffic_view.h"
#include "terrain_editor_view.h"

namespace native {
namespace {

constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t worldLoadedRva = 0x9dec98;
constexpr std::size_t pendingLoadRva = 0x9dec9a;
constexpr std::size_t loadPathRva = 0x9deca0;
constexpr std::size_t campaignLoadRva = 0x9ddc74;
constexpr std::size_t archiveLoadRva = 0x9ddc77;
constexpr std::size_t titleActionRva = 0x2a6be0;
constexpr std::size_t menuBeginRva = 0x2a6bed;
constexpr std::size_t afterWorkshopRva = 0x2a706e;
constexpr std::size_t checkSaveRva = 0x45eb00;
constexpr std::size_t checkArchiveRva = 0x45fd50;
constexpr std::size_t checkTerrainRva = 0x45f450;
constexpr std::size_t fullPathIatRva = 0x8b13d0;
constexpr std::size_t saveBrowserRva = 0x2a1910;
constexpr std::size_t folderToWideIatRva = 0x8b2350;
constexpr std::size_t buildingNameRva = 0x351600;
constexpr std::size_t focusObjectRva = 0x3f67a0;
constexpr std::size_t resetHistoryRangeRva = 0x31bdd0;
constexpr std::size_t resetLineListRva = 0x3ff100;
constexpr std::size_t findToolRva = 0x03d8d0;
constexpr std::size_t languageRva = 0x9e15a0;
constexpr std::size_t languageStringIatRva = 0x8b1930;

constexpr std::size_t titleContinueOffset = 0x505c;
constexpr std::size_t titlePressedOffset = 0x5068;
constexpr std::size_t titleSelectionOffset = 0x506c;
constexpr std::size_t titleScreenOffset = 0x5074;
constexpr std::size_t saveModeOffset = 0x5078;
constexpr std::size_t saveNameDestination = 0x720;
constexpr std::size_t saveFolderDestination = 0xa20;
constexpr std::size_t saveRecordsOffset = 0xec0;
constexpr std::size_t saveRecordsEndOffset = 0xec8;
constexpr std::size_t saveCorruptBitsOffset = 0xed8;
constexpr std::size_t saveTimesOffset = 0xef8;
constexpr std::size_t saveTimesEndOffset = 0xf00;
constexpr std::size_t saveCloudBitsOffset = 0xf10;
constexpr std::size_t saveArchiveBitsOffset = 0xf30;
constexpr std::size_t saveSelectedOffset = 0xadc4;
constexpr std::size_t savePageOffset = 0xadc8;
constexpr std::size_t saveWorkshopDownloadOffset = 0xadd0;
constexpr std::size_t saveMissingItemsOffset = 0xadd1;
constexpr std::size_t saveDeleteOffset = 0xadd3;
constexpr std::size_t saveDlcPromptOffset = 0xadd4;
constexpr std::size_t saveRecordSize = 0x20c;
constexpr std::size_t saveRecordName = 4;
constexpr std::size_t saveRecordFolder = 0x104;
constexpr std::size_t saveRecordDay = 0x198;
constexpr std::size_t saveRecordYear = 0x19c;
constexpr std::size_t saveRecordFolderCapacity = 0x80;
constexpr std::size_t maxSaves = 16384;
constexpr int terrainSaveMode = 1;
constexpr int workshopTitleSelector = 0x14;
constexpr std::size_t worldSpeedOffset = 0x5cc;
constexpr std::size_t previousSpeedOffset = 0x5d0;
constexpr std::size_t worldSpeedLockOffset = 0xffe;
constexpr std::size_t sidebarBeginOffset = 0xc6a8;
constexpr std::size_t sidebarEndOffset = 0xc6b0;
constexpr std::size_t sidebarRecordSize = 0x68;
constexpr std::size_t activeSidebarOffset = 0xc6f0;
constexpr std::size_t activeSidebarPageOffset = 0xc6fc;
constexpr std::size_t activeToolOffset = 0xd4c8;
constexpr std::size_t windowsBeginOffset = 0xcb60;
constexpr std::size_t windowsEndOffset = 0xcb68;
constexpr std::size_t windowKindOffset = 0x34;
constexpr std::size_t windowObjectOffset = 0x240;
constexpr std::size_t windowObjectCategoryOffset = 0x248;
constexpr std::size_t windowParentOffset = 0x6c8;
constexpr std::size_t windowSize = 0x6d8;
// Stock window chrome tests this auto-close flag for the pin and uses byte 1 for minimization.
constexpr std::size_t windowAutoCloseOffset = 0x5f0;
constexpr std::size_t windowMinimizedOffset = 1;
constexpr std::size_t buildingDefinitionOffset = 0x318;
constexpr std::size_t buildingCaptionOffset = 0x3de;
constexpr int buildingCaptionCapacity = 36;
constexpr std::size_t buildingTypeOffset = 0x368;
constexpr std::size_t buildingSubtypeOffset = 0x36c;
constexpr std::size_t buildingMoveInOffset = 0x1414;
constexpr std::size_t residentsBeginOffset = 0xbc0;
constexpr std::size_t residentsEndOffset = 0xbc8;
constexpr std::size_t storageBeginOffset = 0x970;
constexpr std::size_t storageEndOffset = 0x978;
constexpr std::size_t storageRecordSize = 0xe0;
constexpr std::size_t cargoRecordSize = 0x10;
constexpr std::size_t nameScratchOffset = 0x1185c;

using Byte = unsigned char;
const TsmHost* host;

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

bool accessible(const void* ptr, std::size_t size, bool writable = false)
{
    auto address = reinterpret_cast<std::uintptr_t>(ptr);
    if (!address || size > UINTPTR_MAX - address) return false;
    const auto end = address + size;
    while (address < end) {
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(reinterpret_cast<const void*>(address), &memory, sizeof memory) ||
            memory.State != MEM_COMMIT || memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
        if (writable && !(memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY |
                                           PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
        const auto boundary = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
        if (boundary <= address) return false;
        address = boundary;
    }
    return true;
}

template<std::size_t N> bool bytesAt(const TsmHost* loader, std::size_t rva, const Byte (&expected)[N])
{
    return rva < loader->exeSize && N <= loader->exeSize - rva &&
           std::memcmp(loader->exeBase + rva, expected, N) == 0;
}

bool matchesGame(const TsmHost* loader)
{
    if (!loader || !loader->exeBase || loader->exeSize != 0xae9000 ||
        read<std::uint16_t>(loader->exeBase, 0) != IMAGE_DOS_SIGNATURE) return false;
    const auto pe = read<std::uint32_t>(loader->exeBase, 0x3c);
    if (pe > loader->exeSize - 0x58) return false;
    return read<std::uint32_t>(loader->exeBase, pe) == IMAGE_NT_SIGNATURE &&
           read<std::uint16_t>(loader->exeBase, pe + 4) == IMAGE_FILE_MACHINE_AMD64 &&
           read<std::uint32_t>(loader->exeBase, pe + 8) == 0x6b05a574 &&
           read<std::uint32_t>(loader->exeBase, pe + 0x50) == loader->exeSize;
}

bool validGame(void* game)
{
    return host && game == host->exeBase + gameRva;
}

bool loadedWorld(void* game)
{
    return validGame(game) && read<Byte>(host->exeBase, worldLoadedRva) != 0;
}

bool frontEndReady(void* game)
{
    return validGame(game) && !loadedWorld(game) && !read<Byte>(host->exeBase, pendingLoadRva) &&
           !read<Byte>(game, saveWorkshopDownloadOffset);
}

// Panel Foundry can insert rows in this routine. Check its interception sites at action time.
bool stockTitleRows()
{
    constexpr Byte entry[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x60};
    constexpr Byte menu[]{0xba, 0x57, 0x02, 0x00, 0x00, 0x48, 0x8d, 0x0d, 0xa7, 0xa9, 0x73, 0x00};
    constexpr Byte workshop[]{0xff, 0x83, 0xe0, 0x11, 0x00, 0x00, 0x48, 0x8d, 0x0d, 0x25, 0xa5, 0x73, 0x00};
    return bytesAt(host, titleActionRva, entry) && bytesAt(host, menuBeginRva, menu) &&
           bytesAt(host, afterWorkshopRva, workshop);
}

struct Span {
    const Byte* first = nullptr;
    std::size_t count = 0;
};

Span vectorSpan(const void* owner, std::size_t beginOffset, std::size_t endOffset, std::size_t stride,
                std::size_t maxCount)
{
    const auto first = read<std::uintptr_t>(owner, beginOffset);
    const auto end = read<std::uintptr_t>(owner, endOffset);
    if (!first || end <= first) return {};
    const auto size = end - first;
    auto* data = reinterpret_cast<const Byte*>(first);
    if (size % stride || size / stride > maxCount || !accessible(data, size)) return {};
    return {data, size / stride};
}

Span windows(void* game)
{
    return vectorSpan(game, windowsBeginOffset, windowsEndOffset, sizeof(void*), 1024);
}

Span saveRecords(void* game)
{
    return vectorSpan(game, saveRecordsOffset, saveRecordsEndOffset, saveRecordSize, maxSaves);
}

bool canBrowseSaves(void* game, int mode)
{
    if (!frontEndReady(game) || read<int>(game, titleScreenOffset) != 2 || read<int>(game, saveModeOffset) != mode ||
        read<std::uint32_t>(game, saveWorkshopDownloadOffset) || read<int>(game, saveDlcPromptOffset)) return false;
    return read<void*>(game, saveRecordsOffset) == read<void*>(game, saveRecordsEndOffset) || saveRecords(game).first;
}

bool hasSaveBrowser(void* game)
{
    return saveBrowser(game) || terrainBrowser(game);
}

const Byte* saveRecord(void* game, int index)
{
    if (index < 0 || !hasSaveBrowser(game)) return nullptr;
    const auto records = saveRecords(game);
    if (static_cast<std::size_t>(index) >= records.count) return nullptr;
    return records.first + index * saveRecordSize;
}

bool readSaveBit(const void* game, std::size_t offset, std::size_t index, bool& result)
{
    const auto size = read<std::size_t>(game, offset + 0x18);
    const auto* words = read<const Byte*>(game, offset);
    const auto byteOffset = (index / 32) * sizeof(std::uint32_t);
    if (index >= size || !accessible(words, byteOffset + sizeof(std::uint32_t))) return false;
    result = (read<std::uint32_t>(words, byteOffset) & (std::uint32_t{1} << (index % 32))) != 0;
    return true;
}

void splitDate(int dayOfYear, int& month, int& day)
{
    if (dayOfYear < 0 || dayOfYear >= 365) return;
    constexpr int days[]{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    month = 1;
    day = dayOfYear + 1;
    while (day > days[month - 1]) {
        day -= days[month - 1];
        ++month;
    }
}

void selectSave(void* game, int index)
{
    write(game, saveSelectedOffset, index);
    write(game, savePageOffset, index / 10);
    if (read<int>(game, saveModeOffset) == 0) {
        write<Byte>(game, 0xd498, 1);
        write(game, 0xd98, 1);
    }
}

struct TerrainTemplate {
    const char* path;
    std::size_t icon;
    std::size_t entitlement;
    const char* fallback;
};

constexpr TerrainTemplate terrainTemplates[]{
    {"terrain5", 0xbc98, 0, "Create new default map"},
    {"dlc2/terrains_new/terrain_desert", 0xbca8, 0x9e0839, "Create new desert map"},
    {"dlc2/terrains_new/terrain_jungle", 0xbca0, 0x9e0839, "Create new jungle map"},
    {"dlc2/terrains_new/terrain_siberia", 0xbcb0, 0x9e0839, "Create new Siberian map"},
    {"dlc5/terrains_new/terrain_baikonur", 0xbcb8, 0x9e083c, "Create new Baikonur map"},
};
static_assert(std::size(terrainTemplates) == maxTerrainPresets);

bool terrainAvailable(const TerrainTemplate& preset)
{
    return !preset.entitlement || read<Byte>(host->exeBase, preset.entitlement);
}

void setPendingSaveLoad(void* game, bool terrain)
{
    write<Byte>(game, 0x10c0, terrain);
    write<Byte>(host->exeBase, campaignLoadRva, 0);
    write<Byte>(host->exeBase, pendingLoadRva, 1);
}

void playSaveSound(void* game, const char* event)
{
    if (!read<void*>(game, 0xfda8)) return;
    const auto play = reinterpret_cast<void (*)(void*, const char*, bool)>(host->exeBase + 0x422e60);
    play(game, event, true);
}

bool nativeOverlayPresent(void* game, bool retainConstructionTool = false)
{
    // The hidden-HUD stock path resets tools, so an active tool needs the full stock path.
    if (!retainConstructionTool && read<void*>(game, activeToolOffset)) return true;
    if (const auto* popup = read<const Byte*>(game, 0x13ca8);
        accessible(popup, 0x15) && popup[0x14]) return true;
    const auto list = windows(game);
    for (std::size_t i = 0; i < list.count; ++i) {
        const auto* window = read<const Byte*>(list.first, i * sizeof(void*));
        if (!accessible(window, windowObjectCategoryOffset + sizeof(int))) continue;
        // Stock must pump closed windows even while ImGui usually hides its window frame.
        if (window[0]) return true;
        if (live_ui::objectWindowSupported(host, game, window)) continue;
        if (read<int>(window, windowObjectCategoryOffset) == 7 &&
            live_ui::helpArticleWindowSupported(host, game, window)) continue;
        if (read<int>(window, windowKindOffset) == 0x1d && live_ui::measurementWindowSupported(host, game, window)) continue;
        const int kind = read<int>(window, windowKindOffset);
        if ((kind != 0 && kind != 0x21) || read<int>(window, windowObjectCategoryOffset)) return true;
        if (read<int>(window, 0x23c) != 0) return true;
    }
    return false;
}

struct OpenBuilding {
    Byte* window = nullptr;
    Byte* object = nullptr;
    const Byte* definition = nullptr;
};

OpenBuilding readBuildingWindow(Byte* window)
{
    if (!accessible(window, windowObjectCategoryOffset + sizeof(int)) || window[0]) return {};
    const int kind = read<int>(window, windowKindOffset);
    if ((kind != 0 && kind != 0x21) || read<int>(window, windowObjectCategoryOffset) ||
        read<int>(window, 0x23c)) return {};
    auto* object = read<Byte*>(window, windowObjectOffset);
    if (!accessible(object, buildingDefinitionOffset + sizeof(void*))) return {};
    const auto* definition = read<const Byte*>(object, buildingDefinitionOffset);
    if (definition && !accessible(definition, buildingSubtypeOffset + sizeof(int))) return {};
    return {window, object, definition};
}

OpenBuilding currentBuilding(void* game, const void* selected)
{
    if (!loadedWorld(game)) return {};
    const auto list = windows(game);
    // The native window frame treats the first pointer as the front window.
    for (std::size_t i = 0; i < list.count; ++i) {
        auto* window = read<Byte*>(list.first, i * sizeof(void*));
        if (selected && window != selected) continue;
        const auto building = readBuildingWindow(window);
        if (building.window || selected) return building;
    }
    return {};
}

bool inspectorWindow(void* game, Byte* window)
{
    return readBuildingWindow(window).window || live_ui::objectWindowSupported(host, game, window);
}

int inspectorIndex(void* game, const void* target)
{
    if (!target || !loadedWorld(game)) return -1;
    const auto list = windows(game);
    for (std::size_t i = 0; i < list.count; ++i) {
        auto* window = read<Byte*>(list.first, i * sizeof(void*));
        if (window == target) return inspectorWindow(game, window) ? static_cast<int>(i) : -1;
    }
    return -1;
}

bool moveInAvailable(const OpenBuilding& building)
{
    return building.definition && read<int>(building.definition, buildingTypeOffset) == 2 &&
           read<int>(building.definition, buildingSubtypeOffset) != 1 &&
           accessible(building.object + buildingMoveInOffset, 1);
}

template<std::size_t N> void copyUtf8(char (&destination)[N], const wchar_t* source, int maxLength)
{
    int length = 0;
    while (length < maxLength && source[length]) ++length;
    if (length) WideCharToMultiByte(CP_UTF8, 0, source, length, destination, N - 1, nullptr, nullptr);
}

void readResidence(const OpenBuilding& building, BuildingInfo& info)
{
    if (info.type != 2 || info.subtype == 1 ||
        !accessible(building.object + residentsBeginOffset, 2 * sizeof(void*))) return;
    const auto list = vectorSpan(building.object, residentsBeginOffset, residentsEndOffset, sizeof(void*), 10000);
    if (!list.first && read<void*>(building.object, residentsBeginOffset) !=
                      read<void*>(building.object, residentsEndOffset)) return;
    info.residents = static_cast<int>(list.count);

    const auto storage = vectorSpan(building.object, storageBeginOffset, storageEndOffset, storageRecordSize, 128);
    if (!storage.first) return;
    const float capacity = read<float>(storage.first, 0x8c);
    if (capacity > 0 && capacity <= 1000000.0f) info.flatCapacity = static_cast<int>(capacity);
}

void readStorage(const OpenBuilding& building, BuildingInfo& info)
{
    if ((info.type != 3 && info.type != 5) ||
        !accessible(building.object + storageBeginOffset, 2 * sizeof(void*))) return;
    const auto storages = vectorSpan(building.object, storageBeginOffset, storageEndOffset, storageRecordSize, 128);
    if (!storages.first) return;
    using LanguageString = const wchar_t* (*)(const void*, int);
    const auto lookup = read<LanguageString>(host->exeBase, languageStringIatRva);
    if (!lookup) return;

    const Byte* resources[sizeof info.storage / sizeof info.storage[0]]{};
    for (std::size_t i = 0; i < storages.count; ++i) {
        const auto* storage = storages.first + i * storageRecordSize;
        const auto transport = read<unsigned>(storage, 0x90);
        // Covered, open, bulk, liquid, and refrigerated cargo stores track metric tonnes.
        if (transport > 5) continue;
        info.hasStorage = true;
        const auto cargo = vectorSpan(storage, 0, sizeof(void*), cargoRecordSize, 256);
        for (std::size_t j = 0; j < cargo.count; ++j) {
            const auto* entry = cargo.first + j * cargoRecordSize;
            const auto* resource = read<const Byte*>(entry, 0);
            const float amount = read<float>(entry, 8);
            if (!(amount > 0 && amount < 1e9f) || !accessible(resource, 0x44)) continue;
            int row = 0;
            while (row < info.storageCount && resources[row] != resource) ++row;
            if (row < info.storageCount) {
                info.storage[row].tonnes += amount;
            } else if (row < static_cast<int>(std::size(info.storage))) {
                resources[row] = resource;
                auto& item = info.storage[row];
                const int caption = read<int>(resource, 0x40);
                const auto* label = lookup(host->exeBase + languageRva, caption);
                if (accessible(label, 41 * sizeof(wchar_t))) copyUtf8(item.label, label, 41);
                if (!item.label[0]) std::memcpy(item.label, resource, 32);
                item.tonnes = amount;
                ++info.storageCount;
            }
        }
    }
}

const char* panelKey(WorldPanel panel)
{
    switch (panel) {
    case WorldPanel::System: return "system";
    case WorldPanel::Buildings: return "building";
    case WorldPanel::Construction: return "infrastructure";
    case WorldPanel::WorkshopBuildings: return "workshopbuildings";
    case WorldPanel::Storage: return "storage";
    case WorldPanel::Trade: return "trade";
    case WorldPanel::Population: return "population";
    case WorldPanel::Lines: return "lines";
    case WorldPanel::List: return "list";
    case WorldPanel::Notifications: return "notifi_tab";
    case WorldPanel::Offices: return "const_offi";
    case WorldPanel::VehicleReplacement: return "veh_replace";
    case WorldPanel::Scripts: return "scripts";
    case WorldPanel::TimeLapse: return "timelapse";
    case WorldPanel::Help: return "qa";
    }
    return nullptr;
}

void closeCityWindows(void* game)
{
    const auto list = windows(game);
    for (std::size_t i = 0; i < list.count; ++i) {
        auto* window = read<Byte*>(list.first, i * sizeof(void*));
        if (!accessible(window, windowObjectCategoryOffset + sizeof(int)) ||
            read<int>(window, windowObjectCategoryOffset)) continue;
        const auto* object = read<const Byte*>(window, windowObjectOffset);
        if (!accessible(object, buildingDefinitionOffset + sizeof(void*))) continue;
        const auto* definition = read<const Byte*>(object, buildingDefinitionOffset);
        if (accessible(definition, buildingTypeOffset + sizeof(int)) &&
            read<int>(definition, buildingTypeOffset) == 0x27 && accessible(window, 1, true)) {
            write<Byte>(window, 0, 1);
        }
    }
}

void initializeSidebar(void* game, WorldPanel panel)
{
    switch (panel) {
    case WorldPanel::Trade:
    case WorldPanel::Population:
        closeCityWindows(game);
        write(game, 0xc874, -1);
        write<Byte>(game, 0xc878, 0);
        write(game, 0x10fc0, 0);
        if (panel == WorldPanel::Population) {
            write(game, 0x10fc4, 0);
        } else {
            write(game, activeSidebarPageOffset, 0);
            write(game, 0xc870, 0);
            write(game, 0x10c88, -1);
            write<Byte>(game, 0x1043a, 0);
        }
        reinterpret_cast<std::uint64_t (*)(void*, int, char)>(host->exeBase + resetHistoryRangeRva)(game, 0, 0);
        break;
    case WorldPanel::List:
    case WorldPanel::Lines:
        write(game, 0xcd68, -1);
        write(game, 0xcd70, 0);
        write(game, 0xcd6c, 0);
        write(game, activeSidebarPageOffset, 0);
        if (panel == WorldPanel::List) {
            write<Byte>(game, 0xcd8c, 0);
            write<Byte>(game, 0xcd8d, 0);
        } else {
            write(game, 0xcd88, -1);
            write(game, 0xcd80, -1);
            write<Byte>(game, 0xcd84, 1);
            reinterpret_cast<void (*)(void*)>(host->exeBase + resetLineListRva)(game);
        }
        break;
    case WorldPanel::Storage:
        write<std::uint64_t>(game, 0xc930, 0);
        write(game, 0xc92c, 0);
        write<Byte>(game, 0xc928, 1);
        write(game, 0xcd70, 0);
        write(game, 0xcd6c, 3);
        write(game, 0xc744, 0);
        write(game, 0xc950, 1);
        write(game, 0xc954, 1);
        write(game, 0xc958, 1);
        break;
    case WorldPanel::WorkshopBuildings:
    case WorldPanel::Scripts:
        write(game, 0xc748, -1);
        break;
    case WorldPanel::Offices: {
        using FindTool = void* (*)(void*, const char*);
        const auto findTool = reinterpret_cast<FindTool>(host->exeBase + findToolRva);
        write(game, activeToolOffset, findTool(game, "assign_co"));
        break;
    }
    default:
        break;
    }
}

} // namespace

bool initialize(const TsmHost* loader)
{
    host = nullptr;
    if (!matchesGame(loader)) return false;
    // Guard actionable code paths and the loads that define the HUD snapshot layout.
    constexpr Byte speed[]{0xff, 0x15, 0x37, 0x87, 0x57, 0x00, 0x84, 0xc0, 0x74, 0x4b, 0x41, 0x89, 0xb6, 0xcc};
    constexpr Byte date[]{0x41, 0x8b, 0x86, 0xbc, 0x05, 0x00, 0x00, 0x89, 0x44, 0x24, 0x20, 0x45, 0x8b, 0x8e, 0xb8, 0x05, 0x00, 0x00};
    constexpr Byte money[]{0xf2, 0x41, 0x0f, 0x10, 0x8e, 0xa8, 0x05, 0x00, 0x00};
    constexpr Byte temperature[]{0xf3, 0x41, 0x0f, 0x10, 0x8e, 0x58, 0x0e, 0x00, 0x00};
    constexpr Byte sidebar[]{0x48, 0x8b, 0x45, 0x40, 0x48, 0x8b, 0x0c, 0xf0, 0x49, 0x89, 0x8e, 0xf0, 0xc6, 0x00};
    constexpr Byte buildingName[]{0x40, 0x55, 0x41, 0x56, 0x41, 0x57, 0xb8, 0x60, 0x10, 0x00, 0x00};
    constexpr Byte focus[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x55, 0x56, 0x57, 0x48, 0x8b, 0xec, 0x48, 0x83, 0xec, 0x70};
    constexpr Byte moveIn[]{0x88, 0x86, 0x14, 0x14, 0x00, 0x00};
    constexpr Byte residents[]{0x49, 0x8b, 0x82, 0xc8, 0x0b, 0x00, 0x00, 0x41, 0x8b, 0xd5, 0x49, 0x2b, 0x82, 0xc0, 0x0b, 0x00, 0x00};
    constexpr Byte residentFamily[]{0x48, 0x8b, 0x88, 0xc8, 0x00, 0x00, 0x00, 0x8d, 0x42, 0x01, 0x48, 0x85, 0xc9};
    constexpr Byte residentCapacity[]{0x49, 0x8b, 0x82, 0x70, 0x09, 0x00, 0x00, 0xf3, 0x0f, 0x2c, 0x88, 0x8c, 0x00, 0x00, 0x00};
    constexpr Byte storages[]{0x49, 0x8b, 0x8f, 0x78, 0x09, 0x00, 0x00, 0x49, 0x2b, 0x8f, 0x70, 0x09, 0x00, 0x00};
    constexpr Byte storageLabel[]{0x8b, 0x51, 0x40, 0x48, 0x8d, 0x0d, 0x10, 0x1c, 0x2a, 0x00, 0xff, 0x15, 0x9a, 0x1f, 0x17, 0x00};
    constexpr Byte resetHistory[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20};
    constexpr Byte resetLines[]{0x48, 0x8b, 0x81, 0x18, 0x2a, 0x01, 0x00, 0x48, 0x89, 0x81, 0x20, 0x2a, 0x01, 0x00};
    constexpr Byte findTool[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7c, 0x24, 0x18};
    constexpr Byte saveCheck[]{0x40, 0x55, 0x53, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x48, 0x8d, 0xac, 0x24, 0xb8, 0xfa};
    constexpr Byte saveRead[]{0x49, 0x69, 0xd1, 0x0c, 0x02, 0x00, 0x00, 0x49, 0x8b, 0xce, 0x49, 0x03, 0x96, 0xc0, 0x0e, 0x00, 0x00, 0xe8, 0xee, 0xa3, 0x1b, 0x00};
    constexpr Byte savePath[]{0x48, 0x81, 0xc2, 0x04, 0x01, 0x00, 0x00, 0x49, 0x03, 0xd5, 0xff, 0x15, 0xae, 0xfa, 0x60, 0x00};
    constexpr Byte saveRequest[]{0xc6, 0x05, 0x6a, 0xa4, 0x73, 0x00, 0x01, 0xa9, 0xfd, 0xff, 0xff, 0xff, 0xc6, 0x05, 0x38, 0x94, 0x73, 0x00, 0x00};
    if (!bytesAt(loader, 0x33921b, speed) || !bytesAt(loader, 0x33ab7a, date) ||
        !bytesAt(loader, 0x33a838, money) || !bytesAt(loader, 0x33b704, temperature) ||
        !bytesAt(loader, 0x33e44c, sidebar) || !bytesAt(loader, buildingNameRva, buildingName) ||
        !bytesAt(loader, focusObjectRva, focus) || !bytesAt(loader, 0x7a04f5, moveIn) ||
        !bytesAt(loader, 0x871869, residents) || !bytesAt(loader, 0x8718aa, residentFamily) ||
        !bytesAt(loader, 0x8718c1, residentCapacity) || !bytesAt(loader, 0x75ee26, storages) ||
        !bytesAt(loader, 0x73f986, storageLabel) || !bytesAt(loader, resetHistoryRangeRva, resetHistory) ||
        !bytesAt(loader, resetLineListRva, resetLines) || !bytesAt(loader, findToolRva, findTool) ||
        !bytesAt(loader, checkSaveRva, saveCheck) || !bytesAt(loader, checkArchiveRva, saveCheck) ||
        !bytesAt(loader, 0x2a46fc, saveRead) || !bytesAt(loader, 0x2a2892, savePath) ||
        !bytesAt(loader, 0x2a4829, saveRequest)) return false;
    host = loader;
    return true;
}

bool titleRoot(void* game)
{
    return frontEndReady(game) && read<int>(game, titleScreenOffset) == 1;
}

bool hasContinue(void* game)
{
    return titleRoot(game) && read<Byte>(game, titleContinueOffset);
}

bool openTitle(void* game, TitleAction action)
{
    constexpr Byte entry[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x60};
    if (!titleRoot(game) || !bytesAt(host, titleActionRva, entry)) return false;
    const int actionIndex = static_cast<int>(action);
    if (actionIndex < 0 || actionIndex > static_cast<int>(TitleAction::Quit)) return false;
    const bool canContinue = hasContinue(game);
    if (action == TitleAction::Continue && !canContinue) return false;

    const auto titleFn = reinterpret_cast<void (*)(void*)>(host->exeBase + titleActionRva);
    const int previousPress = read<int>(game, titlePressedOffset);
    const int previousRow = read<int>(game, titleSelectionOffset);

    int row = -1;
    if (stockTitleRows()) {
        row = actionIndex - (canContinue ? 0 : 1);
    } else {
        // If Panel Foundry (wrsr.gui) has a custom main-menu page or canvas active,
        // its 0x2a6bed hook replaces the stock row list with 0 rows. Close it first
        // so our dry pass and dispatch see the real stock rows.
        struct PanelFoundryGuiApi {
            std::size_t size;
            void* fn[12];
            void (*closeMainMenuPage)();
        };
        if (host && host->consume) {
            const auto* gui = static_cast<const PanelFoundryGuiApi*>(host->consume("wrsr.gui", 1));
            if (gui && gui->size >= offsetof(PanelFoundryGuiApi, closeMainMenuPage) + sizeof(gui->closeMainMenuPage) &&
                gui->closeMainMenuPage) {
                gui->closeMainMenuPage();
            }
        }
        // Panel Foundry (wrsr_gui) can insert extra main-menu rows (e.g. after Workshop).
        // Run a dry pass with pressed=0 to populate live labels at game+0x11e4 (stride 0x204)
        // and locate the exact row matching this action's localized string.
        constexpr int actionLocales[]{0x247, 0x25f, 600, 0x259, 0x2f7, 40000, 0x25a, 0x25b, 0x25c};
        using LanguageString = const wchar_t* (*)(const void*, int);
        const auto lookup = read<LanguageString>(host->exeBase, languageStringIatRva);
        const auto* expected = lookup ? lookup(host->exeBase + languageRva, actionLocales[actionIndex]) : nullptr;
        if (!expected || !expected[0]) return false;
        write(game, 0x11e0, 0);
        write(game, titlePressedOffset, 0);
        write(game, titleSelectionOffset, -1);
        titleFn(game);
        const int count = std::clamp(read<int>(game, 0x11e0), 0, 28);
        for (int i = 0; i < count; ++i) {
            const auto* label = reinterpret_cast<const wchar_t*>(
                static_cast<const Byte*>(game) + 0x11e4 + static_cast<std::size_t>(i) * 0x204);
            if (accessible(label, 0x204) && std::wcsncmp(label, expected, 256) == 0) {
                row = i;
                break;
            }
        }
        if (row < 0) {
            write(game, titlePressedOffset, previousPress);
            write(game, titleSelectionOffset, previousRow);
            return false;
        }
    }

    write(game, 0x11e0, 0);
    write(game, titleSelectionOffset, row);
    write(game, titlePressedOffset, 1);
    titleFn(game);
    write(game, titlePressedOffset, previousPress);
    write(game, titleSelectionOffset, previousRow);
    return true;
}

bool saveBrowser(void* game)
{
    return canBrowseSaves(game, 0);
}

bool terrainBrowser(void* game)
{
    constexpr Byte browser[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18};
    constexpr Byte verify[]{0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56};
    return canBrowseSaves(game, terrainSaveMode) && read<int>(game, 0x5480) <= 0 &&
           bytesAt(host, saveBrowserRva, browser) && bytesAt(host, checkTerrainRva, verify);
}

int saveCount(void* game)
{
    return hasSaveBrowser(game) ? static_cast<int>(saveRecords(game).count) : 0;
}

bool readSave(void* game, int index, SaveEntry& entry)
{
    entry = {};
    const auto* record = saveRecord(game, index);
    if (!record) return false;

    entry.index = index;
    bool corrupt = true;
    if (readSaveBit(game, saveCorruptBitsOffset, index, corrupt)) {
        entry.loadable = !corrupt && read<unsigned>(record, 0) < 0x7e;
    }
    readSaveBit(game, saveArchiveBitsOffset, index, entry.archive);
    readSaveBit(game, saveCloudBitsOffset, index, entry.cloud);

    const auto* name = reinterpret_cast<const wchar_t*>(record + saveRecordName);
    copyUtf8(entry.name, name, 128);
    const auto* folder = reinterpret_cast<const char*>(record + saveRecordFolder);
    using FolderToWide = void (*)(wchar_t*, const char*);
    const auto convertFolder = read<FolderToWide>(host->exeBase, folderToWideIatRva);
    if (convertFolder && std::memchr(folder, 0, saveRecordFolderCapacity)) {
        wchar_t wideFolder[256]{};
        convertFolder(wideFolder, folder);
        copyUtf8(entry.folder, wideFolder, 255);
    }

    int month = 0;
    int day = 0;
    splitDate(read<int>(record, saveRecordDay), month, day);
    const auto year = read<int>(record, saveRecordYear);
    if (read<int>(game, saveModeOffset) == 0 && year > 0 && year < 10000 && month)
        std::snprintf(entry.date, sizeof entry.date, "%04d-%02d-%02d", year, month, day);

    const auto times = vectorSpan(game, saveTimesOffset, saveTimesEndOffset, sizeof(SYSTEMTIME), maxSaves);
    if (static_cast<std::size_t>(index) < times.count) {
        const auto time = read<SYSTEMTIME>(times.first, index * sizeof(SYSTEMTIME));
        if (time.wYear >= 1601 && time.wYear <= 9999 && time.wMonth >= 1 && time.wMonth <= 12 &&
            time.wDay >= 1 && time.wDay <= 31 && time.wHour < 24 && time.wMinute < 60) {
            std::snprintf(entry.lastSaved, sizeof entry.lastSaved, "%04u-%02u-%02u %02u:%02u",
                          unsigned(time.wYear), unsigned(time.wMonth), unsigned(time.wDay),
                          unsigned(time.wHour), unsigned(time.wMinute));
        }
    }
    return true;
}

bool requestLoadSave(void* game, int index)
{
    const auto* record = saveRecord(game, index);
    if (!record || read<unsigned>(record, 0) >= 0x7e) return false;
    bool corrupt = true;
    bool archive = false;
    if (!readSaveBit(game, saveCorruptBitsOffset, index, corrupt) || corrupt ||
        !readSaveBit(game, saveArchiveBitsOffset, index, archive)) return false;

    const auto* folder = reinterpret_cast<const char*>(record + saveRecordFolder);
    const auto* folderEnd = static_cast<const char*>(std::memchr(folder, 0, saveRecordFolderCapacity));
    const auto* name = reinterpret_cast<const wchar_t*>(record + saveRecordName);
    const auto* nameEnd = std::wmemchr(name, L'\0', 128);
    if (!folderEnd || folderEnd == folder || !nameEnd) return false;
    const auto pathSize = static_cast<std::size_t>(folderEnd - folder + 1);
    const auto nameSize = static_cast<std::size_t>(nameEnd - name + 1) * sizeof(wchar_t);
    const bool terrain = read<int>(game, saveModeOffset) == terrainSaveMode;
    using FullPath = void (*)(char*, const char*);
    const auto fullPath = terrain && !archive ? read<FullPath>(host->exeBase, fullPathIatRva) : nullptr;
    if (terrain && !archive && !fullPath) return false;

    selectSave(game, index);
    std::memcpy(host->exeBase + loadPathRva, folder, pathSize);
    std::memcpy(static_cast<Byte*>(game) + saveFolderDestination, folder, pathSize);
    std::memcpy(static_cast<Byte*>(game) + saveNameDestination, name, nameSize);
    write<Byte>(host->exeBase, archiveLoadRva, archive);
    if (terrain) playSaveSound(game, "gui_confirm");

    using CheckSave = void (*)(void*, const Byte*);
    if (fullPath) {
        char header[256]{};
        char absolute[1024]{};
        std::snprintf(header, sizeof header, "%s/headerE.bin", folder);
        fullPath(absolute, header);
        const auto check = reinterpret_cast<void (*)(void*, const char*)>(host->exeBase + checkTerrainRva);
        check(game, absolute);
    } else {
        const auto checkRva = archive ? checkArchiveRva : checkSaveRva;
        reinterpret_cast<CheckSave>(host->exeBase + checkRva)(game, record);
    }

    // The stock browser owns DLC prompts and the subscribe/continue/cancel flow.
    int missingDlc = 0;
    for (int i = 0; i < 5; ++i) {
        if (read<Byte>(game, 0xf68 + i)) missingDlc = i + 1;
    }
    write(game, saveDlcPromptOffset, missingDlc);
    if (missingDlc) return true;
    if (read<void*>(game, 0xf78) != read<void*>(game, 0xf80)) {
        write<Byte>(game, saveMissingItemsOffset, 1);
        return true;
    }
    setPendingSaveLoad(game, terrain);
    return true;
}

bool requestDeleteSave(void* game, int index)
{
    const auto* record = saveRecord(game, index);
    bool archive = false;
    if (!record || !readSaveBit(game, saveArchiveBitsOffset, index, archive)) return false;
    const auto* folder = reinterpret_cast<const char*>(record + saveRecordFolder);
    if (!folder[0] || !std::memchr(folder, 0, saveRecordFolderCapacity)) return false;
    selectSave(game, index);
    write<Byte>(game, saveDeleteOffset, 1);
    if (read<int>(game, saveModeOffset) == terrainSaveMode) playSaveSound(game, "gui_cancel");
    return true;
}

bool leaveSaveBrowser(void* game)
{
    if (!hasSaveBrowser(game)) return false;
    const bool terrain = read<int>(game, saveModeOffset) == terrainSaveMode;
    write(game, 0xadf8, terrain ? 4 : 2);
    write(game, 0xadfc, 0);
    write(game, 0xae24, 1);
    write(game, titleScreenOffset, terrain ? workshopTitleSelector : 1);
    if (terrain) playSaveSound(game, "gui_cancel");
    return true;
}

int readTerrainPresets(void* game, TerrainPreset (&presets)[maxTerrainPresets])
{
    if (!terrainBrowser(game)) return 0;
    using LanguageString = const wchar_t* (*)(const void*, int);
    const auto lookup = read<LanguageString>(host->exeBase, languageStringIatRva);
    int count = 0;
    for (int i = 0; i < maxTerrainPresets; ++i) {
        const auto& preset = terrainTemplates[i];
        if (!terrainAvailable(preset)) continue;
        auto& row = presets[count++];
        row = {};
        row.index = i;
        row.icon = read<const void*>(game, preset.icon);
        const auto* label = lookup ? lookup(host->exeBase + languageRva, 0x9f03 + i) : nullptr;
        if (accessible(label, 128 * sizeof(wchar_t))) copyUtf8(row.label, label, 128);
        if (!row.label[0]) std::snprintf(row.label, sizeof row.label, "%s", preset.fallback);
        for (auto length = std::strlen(row.label); length > 0; --length) {
            const char ch = row.label[length - 1];
            if (ch != ' ' && ch != '\r' && ch != '\n' && ch != '\t') break;
            row.label[length - 1] = '\0';
        }
    }
    return count;
}

bool requestNewTerrain(void* game, int presetIndex)
{
    if (presetIndex < 0 || presetIndex >= maxTerrainPresets || !terrainBrowser(game)) return false;
    const auto& preset = terrainTemplates[presetIndex];
    if (!terrainAvailable(preset)) return false;

    constexpr char defaultName[] = "default";
    constexpr wchar_t defaultCaption[] = L"default";
    auto* bytes = static_cast<Byte*>(game);
    std::memcpy(bytes + saveFolderDestination, defaultName, sizeof defaultName);
    std::memcpy(bytes + saveNameDestination, defaultCaption, sizeof defaultCaption);
    std::memcpy(host->exeBase + loadPathRva, preset.path, std::strlen(preset.path) + 1);
    write<Byte>(host->exeBase, archiveLoadRva, 0);
    write<Byte>(game, 0x14df9, 0);
    playSaveSound(game, "gui_cancel");
    setPendingSaveLoad(game, true);
    return true;
}

WorldInfo worldInfo(void* game, bool retainConstructionTool)
{
    WorldInfo info;
    if (!loadedWorld(game)) return info;
    info.valid = true;
    info.speed = read<int>(game, worldSpeedOffset);
    info.speedLocked = read<Byte>(game, worldSpeedLockOffset) != 0;
    info.unlimitedMoney = read<int>(game, 0x5a0) != 0;
    info.nativePanelOpen = read<void*>(game, activeSidebarOffset) != nullptr;
    info.nativeModalOpen = nativeOverlayPresent(game, retainConstructionTool);
    info.year = read<int>(game, 0x5bc);
    splitDate(read<int>(game, 0x5b8), info.month, info.day);
    info.rubles = read<double>(game, 0x5b0);
    info.dollars = read<double>(game, 0x5a8);
    info.temperatureC = read<float>(game, 0xe58);
    info.dayProgress = std::clamp(read<float>(game, 0x5c4) / 60.0f, 0.0f, 1.0f);
    const float population = read<float>(game, 0xc768);
    if (population >= 0.0f && population < 1e9f) info.population = static_cast<int>(std::lround(population));
    return info;
}

bool setSpeed(void* game, int speed)
{
    if (!loadedWorld(game) || read<Byte>(game, worldSpeedLockOffset) || speed < 0 || speed > 2) return false;
    const int current = read<int>(game, worldSpeedOffset);
    if (current == speed) return true;
    if (speed == 0 && current > 0) write(game, previousSpeedOffset, current);
    write(game, worldSpeedOffset, speed);
    write(game, 0x5d4, 0);
    return true;
}

bool togglePause(void* game)
{
    if (!loadedWorld(game)) return false;
    if (read<int>(game, worldSpeedOffset) != 0) return setSpeed(game, 0);
    const int previous = read<int>(game, previousSpeedOffset);
    return setSpeed(game, previous == 2 ? 2 : 1);
}

bool openWorldPanel(void* game, WorldPanel panel)
{
    if (!loadedWorld(game) || read<Byte>(game, worldSpeedLockOffset) || nativeOverlayPresent(game)) return false;
    const auto* key = panelKey(panel);
    if (!key) return false;
    const auto length = std::strlen(key) + 1;
    const auto records = vectorSpan(game, sidebarBeginOffset, sidebarEndOffset, sidebarRecordSize, 128);
    const auto* active = read<const Byte*>(game, activeSidebarOffset);
    for (std::size_t i = 0; i < records.count; ++i) {
        const auto* record = records.first + i * sidebarRecordSize;
        if (std::memcmp(record + 1, key, length) != 0) continue;
        if (active == record) return true;
        // A stock panel already owns the UI. Leave its close/apply paths to stock.
        if (active) return false;
        write(game, activeSidebarOffset, record);
        write(game, activeSidebarPageOffset, -1);
        write<void*>(game, activeToolOffset, nullptr);
        write(game, 0xcd78, 0);
        write<Byte>(game, 0xcd7c, 1);
        initializeSidebar(game, panel);
        return true;
    }
    return false;
}

const void* frontWindow(void* game)
{
    const auto list = windows(game);
    return list.count ? read<const void*>(list.first, 0) : nullptr;
}

std::vector<const void*> inspectorWindows(void* game)
{
    std::vector<const void*> result;
    if (!loadedWorld(game)) return result;
    const auto list = windows(game);
    result.reserve(list.count);
    for (std::size_t i = 0; i < list.count; ++i) {
        auto* window = read<Byte*>(list.first, i * sizeof(void*));
        if (inspectorWindow(game, window)) result.push_back(window);
    }
    return result;
}

bool releaseDetachedWindow(void* game, const void* window)
{
    constexpr Byte cleanupCode[]{0x48, 0x8b, 0xd3, 0xe8, 0x22, 0x35, 0x00, 0x00};
    constexpr Byte previewCode[]{0x48, 0x8d, 0x8f, 0xd0, 0x30, 0x01, 0x00, 0xe8, 0x5d, 0x75, 0xd4, 0xff};
    constexpr Byte releaseCode[]{0x48, 0x8b, 0xcb, 0xe8, 0xdc, 0x78, 0xb5, 0xff, 0xba, 0xd8,
                                 0x06, 0x00, 0x00, 0x48, 0x8b, 0xcb, 0xe8, 0x33, 0x0d, 0x17, 0x00};
    if (!loadedWorld(game) || !accessible(window, windowSize, true) ||
        !bytesAt(host, 0x71fe36, cleanupCode) || !bytesAt(host, 0x71fe57, previewCode) ||
        !bytesAt(host, 0x71febc, releaseCode)) return false;
    const auto* popup = read<const Byte*>(game, 0x13ca8);
    if (accessible(popup, 0x70) && popup[0x14] && read<const void*>(popup, 0x68) == window) return false;

    const auto list = windows(game);
    auto index = list.count;
    for (std::size_t i = 0; i < list.count; ++i) {
        const auto* candidate = read<const Byte*>(list.first, i * sizeof(void*));
        if (candidate == window) index = i;
        if (accessible(candidate, windowSize) && read<const void*>(candidate, windowParentOffset) == window)
            return false;
    }
    if (index == list.count || !accessible(list.first, list.count * sizeof(void*), true)) return false;

    // Mirror the native pump's teardown and vector erase without drawing its HUD.
    if (read<const void*>(game, 0xcc20) == window) write<const void*>(game, 0xcc20, nullptr);
    if (read<const void*>(game, 0xcc28) == window) {
        write<const void*>(game, 0xcc28, nullptr);
        for (const auto offset : {0xcc30, 0xcc48, 0xcc60})
            write(game, offset + sizeof(void*), read<const void*>(game, offset));
    }
    const auto* target = read<const void*>(window, windowObjectOffset);
    reinterpret_cast<void (*)(void*, const void*)>(host->exeBase + 0x723360)(game, window);
    if (target && (target == read<const void*>(game, 0x130e8) || target == read<const void*>(game, 0x130f8)))
        reinterpret_cast<void (*)(void*)>(host->exeBase + 0x4673c0)(static_cast<Byte*>(game) + 0x130d0);
    reinterpret_cast<void (*)(const void*)>(host->exeBase + 0x2777a0)(window);
    reinterpret_cast<void (*)(const void*, std::size_t)>(host->exeBase + 0x890c04)(window, windowSize);
    auto* slot = const_cast<Byte*>(list.first) + index * sizeof(void*);
    std::memmove(slot, slot + sizeof(void*), (list.count - index - 1) * sizeof(void*));
    write(game, windowsEndOffset, list.first + (list.count - 1) * sizeof(void*));
    return true;
}

bool autoCloseInspectors(void* game, std::vector<const void*>& windows)
{
    bool keepUnpinned = true;
    bool needsStockCleanup = false;
    const auto stale = std::remove_if(windows.begin(), windows.end(), [&](const void* window) {
        const auto* flags = static_cast<const Byte*>(window) + windowAutoCloseOffset;
        if (!accessible(flags, 1) || !*flags || live_ui::keepLineDraft(host, game, window) ||
            live_ui::traffic::keepDraft(host, game, window)) return false;
        if (read<int>(window, 0x23c) == 7 &&
            live_ui::objectWindow(host, game, window).kind == live_ui::ObjectKind::VehicleProduction) return false;
        if (std::exchange(keepUnpinned, false) || live_ui::keepJusticeCaseInspector(host, game, window)) return false;
        live_ui::prepareLineWindowClose(host, game, window, false);
        live_ui::traffic::prepareClose(host, game, window, false);
        // A linked ImGui inspector has its own lifetime once the source auto-closes.
        const auto list = native::windows(game);
        for (std::size_t i = 0; i < list.count; ++i) {
            auto* child = read<Byte*>(list.first, i * sizeof(void*));
            if (accessible(child, windowSize, true) && read<const void*>(child, windowParentOffset) == window &&
                inspectorWindow(game, child)) write<const void*>(child, windowParentOffset, nullptr);
        }
        if (releaseDetachedWindow(game, window)) return true;
        if (!closeInspector(game, window)) return false;
        needsStockCleanup = true;
        return true;
    });
    windows.erase(stale, windows.end());
    return needsStockCleanup;
}

BuildingInfo buildingInfo(void* game, const void* window)
{
    BuildingInfo info;
    const auto building = currentBuilding(game, window);
    if (!building.window) return info;
    info.valid = true;
    info.window = building.window;
    info.object = building.object;
    info.definition = building.definition;
    info.minimized = read<Byte>(building.window, windowMinimizedOffset) != 0;
    info.pinned = accessible(building.window + windowAutoCloseOffset, 1) &&
                  !read<Byte>(building.window, windowAutoCloseOffset);
    info.reconstructionWindow = read<int>(building.window, windowKindOffset) == 0x21;
    if (building.definition) {
        info.type = read<int>(building.definition, buildingTypeOffset);
        info.subtype = read<int>(building.definition, buildingSubtypeOffset);
        // The caption editor stores the sign text separately from the formatted building name.
        const auto* caption = reinterpret_cast<const wchar_t*>(building.object + buildingCaptionOffset);
        if (accessible(caption, buildingCaptionCapacity * sizeof(wchar_t)) &&
            std::wmemchr(caption, L'\0', buildingCaptionCapacity))
            copyUtf8(info.caption, caption, buildingCaptionCapacity - 1);
    }
    info.hasMoveInControl = moveInAvailable(building);
    info.moveInAllowed = info.hasMoveInControl && !read<Byte>(building.object, buildingMoveInOffset);

    using FormatName = void (*)(void*, Byte*, int, bool, bool);
    reinterpret_cast<FormatName>(host->exeBase + buildingNameRva)(game, building.object, 256, true, false);
    const auto* source = reinterpret_cast<const wchar_t*>(static_cast<Byte*>(game) + nameScratchOffset);
    copyUtf8(info.name, source, 255);
    readResidence(building, info);
    readStorage(building, info);
    return info;
}

bool activateInspector(void* game, const void* window)
{
    const int index = inspectorIndex(game, window);
    if (index <= 0) return index == 0;
    constexpr std::size_t raiseWindowRva = 0x723170;
    constexpr Byte raiseWindow[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x40,
                                0x4c, 0x63, 0xc2, 0x48, 0x8d, 0x99, 0x60, 0xcb, 0, 0};
    if (!bytesAt(host, raiseWindowRva, raiseWindow)) return false;
    // The same routine handles clicking and reopening a live stock inspector.
    reinterpret_cast<void (*)(void*, int)>(host->exeBase + raiseWindowRva)(game, index);
    return frontWindow(game) == window;
}

bool setInspectorPanelState(void* game, const void* window, InspectorPanelAction action)
{
    if (action == InspectorPanelAction::None || inspectorIndex(game, window) < 0) return false;
    const bool pinAction = action == InspectorPanelAction::Pin || action == InspectorPanelAction::Unpin;
    const auto offset = pinAction ? windowAutoCloseOffset : windowMinimizedOffset;
    auto* target = static_cast<Byte*>(const_cast<void*>(window));
    if (!accessible(target + offset, 1, true)) return false;
    const bool setFlag = action == InspectorPanelAction::Unpin || action == InspectorPanelAction::Minimize;
    write<Byte>(target, offset, setFlag);
    return true;
}

bool focusBuilding(void* game, const void* window)
{
    if (!window) return false;
    const auto building = currentBuilding(game, window);
    if (!building.object || (!building.definition &&
        (!accessible(building.object + 0x5d0, sizeof(void*)) || !read<void*>(building.object, 0x5d0)))) return false;
    reinterpret_cast<void (*)(void*, Byte*, int)>(host->exeBase + focusObjectRva)(game, building.object, 0);
    return true;
}

bool openBuildingRename(void* game, const void* window)
{
    if (!window) return false;
    const auto building = currentBuilding(game, window);
    constexpr Byte queueCode[]{0x48, 0x8b, 0xc4, 0x44, 0x89, 0x48, 0x20, 0x89, 0x50, 0x10};
    constexpr std::size_t queueRva = 0x7242f0;
    constexpr std::size_t scratchOffset = 0x820;
    wchar_t currentName[buildingCaptionCapacity]{};
    if (!building.definition || !bytesAt(host, queueRva, queueCode) ||
        !accessible(building.object + buildingCaptionOffset, sizeof currentName) ||
        !accessible(static_cast<Byte*>(game) + scratchOffset, sizeof currentName, true)) return false;
    std::memcpy(currentName, building.object + buildingCaptionOffset, sizeof currentName - sizeof(wchar_t));
    std::memcpy(static_cast<Byte*>(game) + scratchOffset, currentName, sizeof currentName);
    // The toolbar queues kind 0x0c with the building window as its parent.
    using OpenWindow = void* (*)(void*, unsigned, void*, int, unsigned, int, int, const wchar_t*, void*);
    reinterpret_cast<OpenWindow>(host->exeBase + queueRva)(game, 1, building.object, 0, 0, 0x0c, 0x162,
                                                           nullptr, building.window);
    return true;
}

bool closeInspector(void* game, const void* window)
{
    if (inspectorIndex(game, window) < 0 || !accessible(window, 1, true)) return false;
    // Unlink any child inspector windows so releaseDetachedWindow can tear down without flashing stock UI.
    const auto list = native::windows(game);
    for (std::size_t i = 0; i < list.count; ++i) {
        auto* child = read<Byte*>(list.first, i * sizeof(void*));
        if (accessible(child, windowSize, true) && read<const void*>(child, windowParentOffset) == window &&
            inspectorWindow(game, child)) write<const void*>(child, windowParentOffset, nullptr);
    }
    if (releaseDetachedWindow(game, window)) return true;
    // Fallback: let the native window pump unlink and free the marked window.
    write<Byte>(const_cast<void*>(window), 0, 1);
    write(game, 0xff8, -0.5f);
    return true;
}

bool setBuildingMoveIn(void* game, const void* window, bool allow)
{
    if (!window) return false;
    const auto building = currentBuilding(game, window);
    if (!moveInAvailable(building) || !accessible(building.object + buildingMoveInOffset, 1, true)) return false;
    // The simulation's residence-admission function treats a set byte as a move-in ban.
    write<Byte>(building.object, buildingMoveInOffset, allow ? 0 : 1);
    return true;
}

} // namespace native
