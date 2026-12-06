#include "sidebar_actions.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include <optional>

#include <windows.h>

#include "native_actions.h"
#include "tesmio_api.h"

namespace native {
namespace {

using Byte = unsigned char;
constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t terrainStateRva = 0x9ddc88;
constexpr std::size_t languageRva = 0x9e15a0;
constexpr std::size_t languageStringIatRva = 0x8b1930;
constexpr std::size_t configuratorRva = 0xa07fd0;
constexpr std::size_t readIntegerIatRva = 0x8b10c8;
constexpr std::size_t integerPointerIatRva = 0x8b19c0;
constexpr std::size_t saveConfigIatRva = 0x8b19c8;
constexpr std::size_t playSoundIatRva = 0x8b22e8;
constexpr std::size_t playConfiguredSoundRva = 0x422e60;
constexpr std::size_t openObjectWindowRva = 0x7242f0;
constexpr std::size_t formatObjectiveScriptRva = 0x475160;
constexpr std::size_t startObjectiveScriptRva = 0x5f29c0;
constexpr std::size_t scriptNameFormatRva = 0x8fa3e4;
constexpr std::size_t scriptDirectoryFormatRva = 0x8fa438;
constexpr std::size_t recordsBegin = 0xc6a8;
constexpr std::size_t recordsEnd = 0xc6b0;
constexpr std::size_t recordSize = 0x68;
constexpr std::size_t recordLocale = 0x44;
constexpr std::size_t recordTexture = 0x60;
constexpr std::size_t activeTab = 0xc6f0;
constexpr std::size_t activePage = 0xc6fc;
constexpr std::size_t activeTool = 0xd4c8;
constexpr std::size_t objective = 0x13788;
constexpr std::size_t objectiveTasksBegin = 0x137a8;
constexpr std::size_t objectiveTasksEnd = 0x137b0;
constexpr std::size_t objectiveItemsBegin = 0x13888;
constexpr std::size_t objectiveItemsEnd = 0x13890;
constexpr std::size_t unreadObjectives = 0x13834;
constexpr std::size_t scriptsBegin = 0x13c70;
constexpr std::size_t scriptsEnd = 0x13c78;
constexpr char autoHideKey[] = "AUTOHIDE_LEFT_BAR";
constexpr char shelfAutoHideKey[] = "AUTOHIDE_BOTTOM_MENU";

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

std::size_t readableBytes(const void* ptr)
{
    MEMORY_BASIC_INFORMATION memory{};
    if (!ptr || !VirtualQuery(ptr, &memory, sizeof memory) || memory.State != MEM_COMMIT ||
        (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return 0;
    const auto address = reinterpret_cast<std::uintptr_t>(ptr);
    const auto base = reinterpret_cast<std::uintptr_t>(memory.BaseAddress);
    return memory.RegionSize - (address - base);
}

bool matchesGame(const TsmHost* host, void* game)
{
    return host && host->exeBase && host->exeSize > gameRva && game == host->exeBase + gameRva;
}

struct RecordSpan {
    const Byte* first = nullptr;
    std::size_t count = 0;
};

RecordSpan sidebarRecords(void* game)
{
    const auto* begin = read<const Byte*>(game, recordsBegin);
    const auto first = reinterpret_cast<std::uintptr_t>(begin);
    const auto last = read<std::uintptr_t>(game, recordsEnd);
    if (!first || last <= first || (last - first) % recordSize ||
        last - first > recordSize * 128 || readableBytes(begin) < last - first) return {};
    return {begin, (last - first) / recordSize};
}

std::string_view recordKey(const Byte* record)
{
    const auto* key = reinterpret_cast<const char*>(record + 1);
    const auto* end = static_cast<const char*>(std::memchr(key, '\0', sizeof(SidebarButton::key)));
    if (!end) return {};
    return {key, static_cast<std::size_t>(end - key)};
}

bool anyOf(std::string_view key, std::initializer_list<std::string_view> names)
{
    for (const auto name : names) {
        if (key == name) return true;
    }
    return false;
}

bool hasEntries(void* game, std::size_t begin, std::size_t end)
{
    const auto first = read<std::uintptr_t>(game, begin);
    const auto last = read<std::uintptr_t>(game, end);
    return first && last > first && last - first >= sizeof(void*);
}

bool visible(void* game, std::string_view key)
{
    // The game filters the common tab vector for live play, map editing, and building editing.
    if (anyOf(key, {"infrastructure", "building"})) return false;
    if (read<Byte>(game, 0x10c0)) {
        if (anyOf(key, {"trade", "population", "storage", "lines", "const_offi", "veh_replace",
                        "notifi_tab", "objectives", "qa"})) return false;
    } else {
        if (anyOf(key, {"terrain", "randomterrain", "watererosion", "borders",
                        "rocks", "trees", "resources"})) return false;
        if (key == "veh_replace" && read<int>(game, 0x5e4) <= 0) return false;
    }
    if (anyOf(key, {"buildingparts", "buildingconstruction", "buildingsettings", "buildingvarious",
                    "buildingparticles", "buildingconnections"})) return false;
    return key != "objectives" || read<void*>(game, objective) ||
           hasEntries(game, objectiveTasksBegin, objectiveTasksEnd) ||
           hasEntries(game, objectiveItemsBegin, objectiveItemsEnd);
}

std::optional<WorldPanel> existingPanel(std::string_view key)
{
    constexpr struct { std::string_view key; WorldPanel panel; } panels[]{
        {"system", WorldPanel::System}, {"building", WorldPanel::Buildings},
        {"infrastructure", WorldPanel::Construction}, {"workshopbuildings", WorldPanel::WorkshopBuildings},
        {"storage", WorldPanel::Storage}, {"trade", WorldPanel::Trade}, {"population", WorldPanel::Population},
        {"lines", WorldPanel::Lines}, {"list", WorldPanel::List}, {"notifi_tab", WorldPanel::Notifications},
        {"const_offi", WorldPanel::Offices}, {"veh_replace", WorldPanel::VehicleReplacement},
        {"scripts", WorldPanel::Scripts}, {"timelapse", WorldPanel::TimeLapse}, {"qa", WorldPanel::Help},
    };
    for (const auto& entry : panels) {
        if (entry.key == key) return entry.panel;
    }
    return std::nullopt;
}

bool hasNativePane(std::string_view key)
{
    return anyOf(key, {"editorbuildings", "mtlist", "objectives", "terrain", "randomterrain",
                       "watererosion", "makecity", "borders", "rocks", "trees", "resources"});
}

void copyLabel(const TsmHost* host, int languageId, SidebarButton& button)
{
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Lookup>(host->exeBase, languageStringIatRva);
    const auto* label = lookup ? lookup(host->exeBase + languageRva, languageId) : nullptr;
    const auto readable = readableBytes(label) / sizeof(wchar_t);
    const auto limit = readable < sizeof button.label ? readable : sizeof button.label;
    std::size_t count = 0;
    while (count < limit && label[count]) ++count;
    if (count && WideCharToMultiByte(CP_UTF8, 0, label, static_cast<int>(count), button.label,
                                    static_cast<int>(sizeof button.label - 1), nullptr, nullptr) > 0) return;
    std::memcpy(button.label, button.key, std::strlen(button.key) + 1);
}

bool scriptRunning(void* game, const wchar_t* name, const wchar_t* directory)
{
    const auto* scripts = read<const Byte*>(game, scriptsBegin);
    const auto first = reinterpret_cast<std::uintptr_t>(scripts);
    const auto last = read<std::uintptr_t>(game, scriptsEnd);
    if (!first || last <= first || (last - first) % sizeof(void*) || readableBytes(scripts) < last - first) return false;
    for (std::size_t offset = 0; offset < last - first; offset += sizeof(void*)) {
        const auto* script = read<const Byte*>(scripts, offset);
        if (readableBytes(script) < 0xc8) continue;
        const auto* activeName = read<const wchar_t*>(script, 0xb8);
        const auto* activeDirectory = read<const wchar_t*>(script, 0xc0);
        if (activeName && activeDirectory && !std::wcscmp(activeName, name) &&
            !std::wcscmp(activeDirectory, directory)) return true;
    }
    return false;
}

void selectObjectives(const TsmHost* host, void* game)
{
    const int unread = read<int>(game, unreadObjectives);
    if (unread > 0) write(game, unreadObjectives, unread - 1);
    if (read<void*>(game, objective) || !hasEntries(game, objectiveTasksBegin, objectiveTasksEnd)) return;

    const auto* tasks = read<const Byte*>(game, objectiveTasksBegin);
    if (readableBytes(tasks) < sizeof(void*)) return;
    auto* task = read<void*>(tasks, 0);
    if (readableBytes(task) < 0x48) return;
    using OpenWindow = void (*)(void*, int, void*, int, int, int, int, double, void*);
    const auto openWindow = reinterpret_cast<OpenWindow>(host->exeBase + openObjectWindowRva);
    openWindow(game, 4, task, 4, 0, 0x29, 0, 0.0, nullptr);

    const auto* name = read<const char*>(task, 0x40);
    if (!name || !*name) return;
    const auto* directory = read<const char*>(task, 0x38);
    using Format = int (*)(wchar_t*, const wchar_t*, ...);
    const auto format = reinterpret_cast<Format>(host->exeBase + formatObjectiveScriptRva);
    wchar_t scriptName[260]{};
    wchar_t scriptDirectory[260]{};
    if (format(scriptName, reinterpret_cast<const wchar_t*>(host->exeBase + scriptNameFormatRva), name) <= 0 ||
        format(scriptDirectory, reinterpret_cast<const wchar_t*>(host->exeBase + scriptDirectoryFormatRva), directory) <= 0 ||
        scriptRunning(game, scriptName, scriptDirectory)) return;

    using StartScript = void (*)(void*, const wchar_t*, const wchar_t*, void*);
    const auto startScript = reinterpret_cast<StartScript>(host->exeBase + startObjectiveScriptRva);
    startScript(game, scriptName, scriptDirectory, nullptr);
}

void setTerrainOverlay(const TsmHost* host, std::string_view key)
{
    auto* terrain = read<void*>(host->exeBase, terrainStateRva);
    if (readableBytes(terrain) <= 0x20) return;
    const bool erosion = key == "watererosion";
    write<Byte>(terrain, 0x1a, !erosion);
    write<Byte>(terrain, 0x20, erosion);
}

void playConfiguredSound(const TsmHost* host, void* game, const char* sound)
{
    if (!read<void*>(game, 0xfda8)) return;
    using Play = void (*)(void*, const char*, bool);
    const auto play = reinterpret_cast<Play>(host->exeBase + playConfiguredSoundRva);
    play(game, sound, true);
}

void playButtonSound(const TsmHost* host, void* game, std::string_view key)
{
    using Play = bool (*)(void*, const char*, bool, float, const char*);
    const auto play = read<Play>(host->exeBase, playSoundIatRva);
    auto* sounds = read<void*>(game, 0xfda8);
    constexpr char prefix[] = "maintab_";
    char name[sizeof prefix + sizeof(SidebarButton::key)]{};
    std::memcpy(name, prefix, sizeof prefix - 1);
    std::memcpy(name + sizeof prefix - 1, key.data(), key.size());
    if (!play || !sounds || !play(sounds, name, false, 1.0f, nullptr)) {
        playConfiguredSound(host, game, "gui_maintab_click");
    }
}

} // namespace

std::size_t sidebarButtons(const TsmHost* host, void* game, SidebarButton* output, std::size_t capacity)
{
    if (!output || !capacity || !matchesGame(host, game)) return 0;
    const auto state = worldInfo(game);
    if (!state.valid) return 0;

    const auto records = sidebarRecords(game);
    const auto* selected = read<const Byte*>(game, activeTab);
    std::size_t count = 0;
    for (std::size_t i = 0; i < records.count && count < capacity; ++i) {
        const auto* record = records.first + i * recordSize;
        const auto key = recordKey(record);
        if (key.empty() || !visible(game, key)) continue;

        auto& button = output[count++];
        button = {};
        std::memcpy(button.key, key.data(), key.size());
        copyLabel(host, read<int>(record, recordLocale), button);
        button.texture = read<void*>(record, recordTexture);
        button.selected = record == selected;
        button.actionable = bool(existingPanel(key)) || hasNativePane(key);
    }
    return count;
}

bool activateSidebarButton(const TsmHost* host, void* game, std::string_view key)
{
    if (!matchesGame(host, game) || key.empty()) return false;
    const auto state = worldInfo(game);
    if (!state.valid || state.speedLocked || state.nativeModalOpen || !visible(game, key)) return false;

    const auto records = sidebarRecords(game);
    for (std::size_t i = 0; i < records.count; ++i) {
        const auto* record = records.first + i * recordSize;
        if (recordKey(record) != key) continue;
        if (const auto panel = existingPanel(key)) {
            if (!openWorldPanel(game, *panel)) return false;
            setTerrainOverlay(host, key);
            playButtonSound(host, game, key);
            return true;
        }
        if (!hasNativePane(key)) return false;
        if (state.nativePanelOpen) return read<const Byte*>(game, activeTab) == record;

        write(game, activeTab, record);
        if (key == "objectives") selectObjectives(host, game);
        setTerrainOverlay(host, key);
        write(game, activePage, -1);
        write<void*>(game, activeTool, nullptr);
        write(game, 0xcd78, 0);
        write<Byte>(game, 0xcd7c, 1);
        if (key == "editorbuildings") write(game, 0xc748, -1);
        playButtonSound(host, game, key);
        return true;
    }
    return false;
}

static int hudSetting(const TsmHost* host, void* game, const char* key)
{
    if (!matchesGame(host, game)) return 0;
    using ReadInteger = int (*)(const void*, const char*);
    const auto readInteger = read<ReadInteger>(host->exeBase, readIntegerIatRva);
    return readInteger ? readInteger(host->exeBase + configuratorRva, key) : 0;
}

static bool toggleAutoHide(const TsmHost* host, void* game, const char* key, bool shelf)
{
    if (!matchesGame(host, game) || !worldInfo(game).valid) return false;
    using IntegerPointer = int* (*)(const void*, const char*);
    using SaveConfig = int (*)(const void*);
    const auto integerPointer = read<IntegerPointer>(host->exeBase, integerPointerIatRva);
    const auto saveConfig = read<SaveConfig>(host->exeBase, saveConfigIatRva);
    if (!integerPointer || !saveConfig) return false;
    const auto* config = host->exeBase + configuratorRva;
    auto* autoHide = integerPointer(config, key);
    if (!autoHide) return false;

    playConfiguredSound(host, game, "gui_click");
    *autoHide = !*autoHide;
    if (*autoHide) {
        if (shelf) {
            write<std::uint16_t>(game, 0xfef, 0);
            write<float>(game, 0xc9b4, 0);
        } else write<Byte>(game, 0xff5, 0);
    }
    saveConfig(config);
    return true;
}

bool sidebarAutoHide(const TsmHost* host, void* game) { return hudSetting(host, game, autoHideKey) != 0; }
bool toggleSidebarAutoHide(const TsmHost* host, void* game) { return toggleAutoHide(host, game, autoHideKey, false); }
bool shelfAutoHide(const TsmHost* host, void* game) { return hudSetting(host, game, shelfAutoHideKey) != 0; }
bool toggleShelfAutoHide(const TsmHost* host, void* game) { return toggleAutoHide(host, game, shelfAutoHideKey, true); }
bool shelfOnTop(const TsmHost* host, void* game) { return hudSetting(host, game, "BOTTOM_MENU_ON_TOP") != 0; }

float shelfSizeMultiplier(const TsmHost* host, void* game)
{
    return 1.f + .003f * std::clamp(hudSetting(host, game, "BOTTOM_MENU_LEVEL_1_SCALE"), 0, 100);
}

float shelfGroupSizeMultiplier(const TsmHost* host, void* game)
{
    constexpr char key[] = "BOTTOM_MENU_LEVEL_2_SCALE";
    if (!matchesGame(host, game)) return 1.f;
    using Exists = bool (*)(const void*, const char*);
    const auto exists = read<Exists>(host->exeBase, 0x8b1d58);
    if (!exists || !exists(host->exeBase + configuratorRva, key)) return 1.f;
    return .75f + .0025f * std::clamp(hudSetting(host, game, key), 0, 100);
}

} // namespace native
