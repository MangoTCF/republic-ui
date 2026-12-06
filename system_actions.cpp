#include "system_actions.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <string_view>

#include <windows.h>

#include "native_actions.h"
#include "simulation_rules.h"
#include "tesmio_api.h"

namespace native {
namespace {

using Byte = unsigned char;
constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t languageRva = 0x9e15a0;
constexpr std::size_t languageStringIatRva = 0x8b1930;
constexpr std::size_t soundRva = 0x422e60;
constexpr std::size_t prepareSavesRva = 0x4606b0;
constexpr std::size_t openWindowRva = 0x7242f0;
constexpr std::size_t configRva = 0xa07fd0;
constexpr std::size_t configDestructorIatRva = 0x8b1d78;
constexpr std::size_t configConstructorIatRva = 0x8b1d80;
constexpr std::size_t configAssignIatRva = 0x8b2510;
constexpr std::size_t gameAllocateRva = 0x890c14;
constexpr std::size_t gameReleaseRva = 0x890c04;
constexpr std::size_t configSize = 0xa0;
constexpr std::size_t configSnapshot = 0xadb8;
constexpr std::size_t activeTab = 0xc6f0;
constexpr std::size_t activePage = 0xc6fc;
constexpr std::size_t tabBegin = 0xc6a8;
constexpr std::size_t tabEnd = 0xc6b0;
constexpr std::size_t tabSize = 0x68;
constexpr std::size_t settingSize = 0x50;
constexpr int settingCount = 5;
constexpr int settingStartId = 5;
constexpr int otherStartId = settingStartId + settingCount;
constexpr std::size_t windowBegin = 0xcb60;
constexpr std::size_t windowEnd = 0xcb68;
constexpr std::size_t editorMode = 0x10c0;
constexpr std::size_t saveMode = 0x5078;
constexpr int browserWindow = 0x17;

struct FileAction {
    int locale;
    const char* text;
    std::size_t texture;
};

constexpr FileAction fileActions[]{
    {0x28a, "Save", 0xb8b0},
    {0x28b, "Save as", 0xb8b8},
    {0x259, "Load game", 0xb8a8},
    {0x28c, "Quit to menu", 0xb8c0},
    {0x29c, "Quit to Desktop", 0xb8c8},
};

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

std::size_t recordCount(const void* begin, std::uintptr_t end, std::size_t stride, std::size_t maxCount)
{
    const auto start = reinterpret_cast<std::uintptr_t>(begin);
    if (!start || end <= start || (end - start) % stride ||
        end - start > stride * maxCount || readableBytes(begin) < end - start) return 0;
    return (end - start) / stride;
}

std::string_view boundedString(const char* data, std::size_t capacity)
{
    const auto* end = static_cast<const char*>(std::memchr(data, 0, capacity));
    return end ? std::string_view(data, end - data) : std::string_view{};
}

void copyLabel(const TsmHost* host, int languageId, std::string_view fallback, char* output, std::size_t capacity)
{
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Lookup>(host->exeBase, languageStringIatRva);
    const auto* label = lookup ? lookup(host->exeBase + languageRva, languageId) : nullptr;
    const auto limit = std::min(readableBytes(label) / sizeof(wchar_t), capacity);
    std::size_t count = 0;
    while (count < limit && label[count]) ++count;
    const auto maxOutput = static_cast<int>(std::min<std::size_t>(capacity - 1, std::numeric_limits<int>::max()));
    const int size = count && count < limit
        ? WideCharToMultiByte(CP_UTF8, 0, label, static_cast<int>(count), output, maxOutput, nullptr, nullptr) : 0;
    if (size > 0) {
        output[size] = '\0';
    } else {
        const auto length = std::min(fallback.size(), capacity - 1);
        std::memcpy(output, fallback.data(), length);
        output[length] = '\0';
    }
}

const Byte* settingRecords(const Byte* rootTab)
{
    const auto* first = read<const Byte*>(rootTab, 0x48);
    const auto count = recordCount(first, read<std::uintptr_t>(rootTab, 0x50), settingSize, 64);
    return count >= settingCount ? first : nullptr;
}

std::string_view settingKey(const Byte* record)
{
    return boundedString(reinterpret_cast<const char*>(record), 0x40);
}

bool visibleSetting(void* game, std::string_view key)
{
    return key != "map_settings" || !read<Byte>(game, editorMode);
}

bool configSetting(std::string_view key)
{
    return key == "audio" || key == "graphic" || key == "controls" || key == "notification_settings";
}

bool saveAllowed(void* game)
{
    const auto folder = boundedString(static_cast<const char*>(game) + 0xa20, 0x100);
    return !folder.empty() && folder != "default" && folder != "campaign_map" &&
           folder.find("/autosave") == std::string_view::npos && folder.find("\\autosave") == std::string_view::npos &&
           folder.find("/editor-autosave") == std::string_view::npos &&
           folder.find("\\editor-autosave") == std::string_view::npos &&
           (!read<Byte>(game, editorMode) || read<Byte>(game, 0x10c1));
}

std::size_t saveTexture(void* game)
{
    const auto folder = boundedString(static_cast<const char*>(game) + 0xa20, 0x100);
    const bool cloud = folder.find("save_cloud") != std::string_view::npos;
    const bool zipped = read<Byte>(game, 0x507c) != 0;
    if (cloud) return zipped ? 0xb878 : 0xb898;
    return zipped ? 0xb888 : fileActions[0].texture;
}

void playSound(const TsmHost* host, void* game, const char* sound)
{
    if (!read<void*>(game, 0xfda8)) return;
    using Play = void (*)(void*, const char*, bool);
    const auto play = reinterpret_cast<Play>(host->exeBase + soundRva);
    play(game, sound, true);
}

void requestWindow(const TsmHost* host, void* game, int mode, int kind, int flags)
{
    using OpenWindow = void (*)(void*, int, void*, int, int, int, int, double, void*);
    const auto openWindow = reinterpret_cast<OpenWindow>(host->exeBase + openWindowRva);
    // Let the game create the confirmation window and choose when to save, load, or exit.
    openWindow(game, mode, nullptr, 4, flags, kind, 0, 0.0, nullptr);
}

void prepareBrowser(const TsmHost* host, void* game)
{
    const auto* windows = read<const Byte*>(game, windowBegin);
    const auto count = recordCount(windows, read<std::uintptr_t>(game, windowEnd), sizeof(void*), 4096);
    for (std::size_t i = 0; i < count; ++i) {
        auto* window = read<void*>(windows, i * sizeof(void*));
        if (readableBytes(window) >= 0x38 && read<int>(window, 0x34) == browserWindow) {
            write<Byte>(window, 0, 1);
            break;
        }
    }
    int mode = read<int>(game, saveMode);
    if (mode == 2) {
        mode = 0;
        write(game, saveMode, mode);
    }
    using Prepare = void (*)(void*, int);
    const auto prepare = reinterpret_cast<Prepare>(host->exeBase + prepareSavesRva);
    prepare(game, mode);
}

bool activateFileAction(const TsmHost* host, void* game, int id)
{
    if ((id < 3 && read<int>(game, 0x13230) >= 0) || (id == 0 && !saveAllowed(game))) return false;
    playSound(host, game, "gui_click");
    switch (id) {
    case 0:
        requestWindow(host, game, 1, read<Byte>(game, editorMode) && !read<Byte>(game, 0xfd30) ? 0x20 : 6, 0);
        return true;
    case 1:
    case 2:
        prepareBrowser(host, game);
        requestWindow(host, game, 4, browserWindow, id == 2 ? 4 : 0);
        if (read<int>(game, 0xae18)) write<void*>(game, activeTab, nullptr);
        return true;
    case 3:
        requestWindow(host, game, 1, 4, 0);
        return true;
    case 4:
        requestWindow(host, game, 1, 0x1f, 0);
        return true;
    default:
        return false;
    }
}

bool snapshotConfig(const TsmHost* host, void* game)
{
    using Construct = void* (*)(void*);
    using Assign = void* (*)(void*, const void*);
    using Destroy = void (*)(void*);
    using Allocate = void* (*)(std::size_t);
    using Release = void (*)(void*, std::size_t);
    const auto construct = read<Construct>(host->exeBase, configConstructorIatRva);
    const auto assign = read<Assign>(host->exeBase, configAssignIatRva);
    const auto destroy = read<Destroy>(host->exeBase, configDestructorIatRva);
    if (!construct || !assign || !destroy) return false;
    const auto allocate = reinterpret_cast<Allocate>(host->exeBase + gameAllocateRva);
    const auto release = reinterpret_cast<Release>(host->exeBase + gameReleaseRva);
    auto* storage = allocate(configSize);
    if (!storage) return false;
    auto* copy = construct(storage);
    if (!copy) {
        release(storage, configSize);
        return false;
    }
    assign(copy, host->exeBase + configRva);
    if (auto* previous = read<void*>(game, configSnapshot)) {
        destroy(previous);
        release(previous, configSize);
    }
    write(game, configSnapshot, copy);
    return true;
}

} // namespace

void snapshotWorldRules(void* game)
{
    for (const auto& rule : live_ui::simulation::rules) {
        if (!rule.pending) continue;
        if (rule.byte) write(game, rule.pending, read<Byte>(game, rule.current));
        else write(game, rule.pending, read<int>(game, rule.current));
    }
}

bool systemMenuRoot(const TsmHost* host, void* game)
{
    if (!host || !host->exeBase || host->exeSize <= gameRva || game != host->exeBase + gameRva ||
        !worldInfo(game).valid || read<int>(game, activePage) != -1) return false;
    const auto* tab = read<const Byte*>(game, activeTab);
    return readableBytes(tab) >= tabSize &&
           boundedString(reinterpret_cast<const char*>(tab + 1), 0x40) == "system";
}

std::size_t systemMenuItems(const TsmHost* host, void* game, SystemMenuItem* output, std::size_t capacity)
{
    if (!output || !capacity || !systemMenuRoot(host, game)) return 0;
    std::size_t count = 0;
    const bool maySaveOrLoad = read<int>(game, 0x13230) < 0;
    for (std::size_t i = 0; i < std::size(fileActions) && count < capacity; ++i) {
        if (i < 3 && !maySaveOrLoad) continue;
        auto& item = output[count++];
        item = {};
        item.id = static_cast<int>(i);
        item.enabled = i != 0 || saveAllowed(game);
        item.texture = read<void*>(game, i == 0 ? saveTexture(game) : fileActions[i].texture);
        copyLabel(host, fileActions[i].locale, fileActions[i].text, item.label, sizeof item.label);
    }

    const auto* settings = settingRecords(read<const Byte*>(game, activeTab));
    for (int i = 0; settings && i < settingCount && count < capacity; ++i) {
        const auto* record = settings + i * settingSize;
        const auto key = settingKey(record);
        if (key.empty() || !visibleSetting(game, key)) continue;
        auto& item = output[count++];
        item = {};
        item.id = settingStartId + i;
        item.enabled = configSetting(key) || key == "map_settings";
        item.settings = true;
        item.texture = read<void*>(record, 0x48);
        copyLabel(host, read<int>(record, 0x40), key, item.label, sizeof item.label);
    }

    const auto* tabs = read<const Byte*>(game, tabBegin);
    auto n = recordCount(tabs, read<std::uintptr_t>(game, tabEnd), tabSize, 128);
    while (n && count < capacity) {
        --n;
        const auto* tab = tabs + n * tabSize;
        const auto key = boundedString(reinterpret_cast<const char*>(tab + 1), 0x40);
        if (key != "scripts" && key != "timelapse") continue;
        auto& item = output[count++];
        item = {};
        item.id = otherStartId + static_cast<int>(n);
        item.enabled = true;
        item.other = true;
        item.localAppKey = key == "scripts" ? "scripts" : "timelapse";
        item.texture = read<void*>(tab, 0x60);
        copyLabel(host, read<int>(tab, 0x44), key, item.label, sizeof item.label);
    }
    return count;
}

bool activateSystemMenuItem(const TsmHost* host, void* game, int id)
{
    if (id < 0 || !systemMenuRoot(host, game) || worldInfo(game).nativeModalOpen) return false;
    if (id < settingStartId) return activateFileAction(host, game, id);

    if (id < otherStartId) {
        const auto* settings = settingRecords(read<const Byte*>(game, activeTab));
        if (!settings) return false;
        const int index = id - settingStartId;
        const auto key = settingKey(settings + index * settingSize);
        if (!visibleSetting(game, key)) return false;
        if (key == "map_settings") {
            snapshotWorldRules(game);
        } else if (key == "controls") {
            const auto remember = read<void (*)(void*)>(host->exeBase, 0x8b23a8);
            if (!remember) return false;
            remember(host->exeBase + 0xa9ec50);
        } else if (!configSetting(key) || !snapshotConfig(host, game)) {
            return false;
        }
        write(game, activePage, index);
    } else {
        const auto* tabs = read<const Byte*>(game, tabBegin);
        const auto count = recordCount(tabs, read<std::uintptr_t>(game, tabEnd), tabSize, 128);
        const auto index = static_cast<std::size_t>(id - otherStartId);
        if (index >= count) return false;
        const auto* tab = tabs + index * tabSize;
        const auto key = boundedString(reinterpret_cast<const char*>(tab + 1), 0x40);
        if (key != "scripts" && key != "timelapse") return false;
        write(game, activeTab, tab);
    }
    playSound(host, game, "gui_subtab_click");
    write<std::uint64_t>(game, 0xadf8, 0);
    write(game, 0xae24, 2);
    return true;
}

bool closeSystemMenuRoot(const TsmHost* host, void* game)
{
    if (!systemMenuRoot(host, game) || worldInfo(game).nativeModalOpen) return false;
    playSound(host, game, "gui_cancel");
    write<void*>(game, activeTab, nullptr);
    return true;
}

AchievementEligibility systemMenuAchievementStatus(const TsmHost* host, void* game, char* output, std::size_t capacity)
{
    if (!output || !capacity || !systemMenuRoot(host, game) || read<Byte>(game, editorMode))
        return AchievementEligibility::Unavailable;
    auto eligibility = AchievementEligibility::Eligible;
    int locale = 0xee48;
    const char* fallback = "Eligible for achievements";
    if (!read<Byte>(game, 0xd458)) {
        eligibility = AchievementEligibility::Ineligible;
        locale = 0xee49;
        fallback = "Not eligible for achievements";
    } else {
        const bool cheats = read<Byte>(game, 0xd499);
        const bool rules = read<Byte>(game, 0xd49a);
        if (cheats || rules) eligibility = AchievementEligibility::Limited;
        if (cheats && rules) {
            locale = 0xee4c;
            fallback = "Some achievements are disabled by cheats and settings changes";
        } else if (cheats) {
            locale = 0xee4a;
            fallback = "Some achievements are disabled by cheats";
        } else if (rules) {
            locale = 0xee4b;
            fallback = "Some achievements are disabled by settings changes";
        }
    }
    copyLabel(host, locale, fallback, output, capacity);
    return eligibility;
}

} // namespace native
