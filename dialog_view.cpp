#include "dialog_view.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string_view>
#include <utility>
#include <vector>

#include "native_actions.h"
#include "building_services.h"
#include "building_logistics.h"
#include "economy_view.h"
#include "native_render.h"
#include "review_capture.h"
#include "notifications_view.h"
#include "object_view.h"
#include "progression_views.h"
#include "tesmio_api.h"

namespace live_ui {
namespace {

using Byte = unsigned char;

constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t loadedWorldRva = 0x9dec98;
constexpr std::size_t pendingLoadRva = 0x9dec9a;
constexpr std::size_t loadPathRva = 0x9deca0;
constexpr std::size_t campaignLoadRva = 0x9ddc74;
constexpr std::size_t archiveLoadRva = 0x9ddc77;
constexpr std::size_t languageRva = 0x9e15a0;
constexpr std::size_t languageIatRva = 0x8b1930;
constexpr std::size_t soundRva = 0x422e60;
constexpr std::size_t windowAllocatorRva = 0x7242f0;
constexpr std::size_t titleSelector = 0x5074;
constexpr std::size_t saveMode = 0x5078;
constexpr std::size_t selectedSave = 0xadc4;
constexpr std::size_t workshopDownload = 0xadd0;
constexpr std::size_t workshopMissing = 0xadd1;
constexpr std::size_t workshopSubscribed = 0xadd2;
constexpr std::size_t deletePending = 0xadd3;
constexpr std::size_t dlcMissing = 0xadd4;
constexpr std::size_t titleStoreBody = 0x5480;
constexpr std::size_t titleStoreHeading = 0x5484;
constexpr std::size_t titleStoreUrl = 0x5488;
constexpr std::size_t mouseDelay = 0xff8;
constexpr std::size_t worldWindows = 0xcb60;
constexpr std::size_t windowKind = 0x34;
constexpr std::size_t windowLocale = 0x38;
constexpr std::size_t windowBody = 0x3c;
constexpr std::size_t windowFlags = 0x23c;
constexpr std::size_t windowTarget = 0x240;
constexpr std::size_t windowFamily = 0x248;
constexpr std::size_t windowCountdown = 0x5f4;
constexpr std::size_t windowParent = 0x6c8;
constexpr std::size_t windowLongBody = 0x6d0;
constexpr std::size_t windowSize = 0x6d8;
constexpr std::size_t scenarioCaption = 0x139f2;
constexpr std::size_t scenarioBody = 0x13c00;
constexpr std::size_t scenarioPages = 0x13c20;
constexpr std::size_t scenarioArt = 0x13c38;
constexpr std::size_t scenarioPointer = 0x139ec;
constexpr std::size_t scenarioPage = 0x2d0;
constexpr int scenarioBriefingKind = 0x27;
constexpr int scenarioMapPointerKind = 0x28;
constexpr int scenarioCampaignKind = 0x29;
constexpr int campaignCompleteKind = 0x2a;
constexpr std::size_t scenarioGroups = 0x137a8;
constexpr std::size_t scenarioActiveMission = 0x13788;
constexpr std::size_t windowRenameLimit = 0x5a4;
constexpr std::size_t gameReleaseRva = 0x890c04;
constexpr std::size_t buildingCaption = 0x3de;
constexpr std::size_t captionLimit = 36;
constexpr std::size_t saveName = 0x720;
constexpr std::size_t saveFolder = 0xa20;
constexpr std::size_t pendingSave = 0x14ded;
constexpr std::size_t saveRecordSize = 0x20c;
constexpr std::size_t nameLimit = 128;
constexpr std::size_t folderLimit = 128;

constexpr int missingTitle = 0x289;
constexpr int downloadingTitle = 0x9efd;
constexpr int savingTitle = 0x26c;
constexpr int saveFailureText = 0x26f;
constexpr int autosaveFailureText = 0x270;
constexpr int lowDiskTitle = 0xe697;
constexpr int cancelLabel = 0x26a;
constexpr int loadAnywayLabel = 0x16f;
constexpr int sellVehicleKind = 2;
constexpr int sellVehiclePrompt = 0x6d6;
constexpr int scrapVehiclePrompt = 0x6f2;
constexpr int renameObjectKind = 8;
constexpr int renameObjectTitle = 0x291;
constexpr int renameEmptyHint = 0x167;
constexpr int renameDuplicateError = 0x15e;
constexpr int renameTooLongError = 0x160;
constexpr int discardChangesKind = 0x0d;
constexpr int discardChangesPrompt = 0x171;
constexpr int campaignCompleteTitle = 0xafd2;
constexpr int sellAllKind = 0x12;
constexpr int sellAllLabel = 0x4e29;
constexpr int sellAllPrompt = 0x4e2b;
constexpr int sellLoadedWaste = 0x6d8;
constexpr int sellInsufficientFunds = 0x1017;
constexpr int sellProtectedVehicle = 0xafd0;
constexpr int discardCargoKind = 0x0a;
constexpr int discardCargoTitle = 0xbd9;
constexpr int discardCargoPrompt = 0xbda;

struct SaveSelection {
    const Byte* record = nullptr;
    int index = -1;
    bool archive = false;
    std::wstring name;
    std::string folder;
};

struct DialogInput {
    DialogKind kind = DialogKind::None;
    const void* window = nullptr;
    int selection = -1;
    int browserRow = -1;
    std::array<char, 4 * nameLimit> name{};
    std::string error;
    const void* researchProject = nullptr;
    const void* unlockLink = nullptr;
    const void* scenarioMission = nullptr;
    double researchDismissAt = 0.0;
};

DialogInput input;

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

bool readable(const TsmHost* host, const void* ptr, std::size_t size)
{
    return ptr && host->readablePtr(ptr, size);
}

bool matchesGame(const TsmHost* host, const void* game)
{
    // native::initialize checks the PE and original instruction sites before this view is installed.
    return host && host->exeBase && host->exeSize == 0xae9000 && game == host->exeBase + gameRva;
}

std::size_t recordCount(const TsmHost* host, std::uintptr_t start, std::uintptr_t end,
                        std::size_t stride, std::size_t maxCount)
{
    if (!start || end <= start || (end - start) % stride || (end - start) / stride > maxCount ||
        !readable(host, reinterpret_cast<const void*>(start), end - start)) return 0;
    return (end - start) / stride;
}

struct NativeRecords {
    const Byte* first = nullptr;
    std::size_t count = 0;
    bool valid = false;

    const Byte* pointer(std::size_t index) const { return read<const Byte*>(first, index * sizeof(void*)); }
    bool contains(const void* object) const
    {
        for (std::size_t i = 0; i < count; ++i)
            if (pointer(i) == object) return true;
        return false;
    }
};

NativeRecords nativeRecords(const TsmHost* host, const void* owner, std::size_t offset,
                        std::size_t stride = sizeof(void*), std::size_t maximum = 65'536)
{
    const auto first = read<std::uintptr_t>(owner, offset);
    const auto end = read<std::uintptr_t>(owner, offset + sizeof(void*));
    const auto count = recordCount(host, first, end, stride, maximum);
    return {reinterpret_cast<const Byte*>(first), count, first == end || count != 0};
}

bool liveSaleTarget(const TsmHost* host, const void* game, const Byte* target, int family)
{
    if (family == 0)
        return readable(host, target, 0xc80) &&
               nativeRecords(host, game, 0x11bb8, sizeof(void*), 1'000'000).contains(target);
    if (family != 8 || !readable(host, target, 0x290)) return false;
    const auto* lines = read<const void*>(game, 0x128b8);
    return readable(host, lines, 0x28) &&
           (nativeRecords(host, lines, 0).contains(target) || nativeRecords(host, lines, 0x18).contains(target));
}

// Rail distribution offices keep detached wagons in a separate storage roster.
bool appendOfficeWagons(const TsmHost* host, const Byte* building, std::vector<const Byte*>& wagons)
{
    const auto* definition = read<const void*>(building, 0x318);
    if (!definition) return true;
    if (!readable(host, definition, 0x36c)) return false;
    if (read<int>(definition, 0x368) != 0x34) return true;
    const auto storages = nativeRecords(host, building, 0x970, 0xe0, 4096);
    if (!storages.valid) return false;
    for (std::size_t i = 0; i < storages.count; ++i) {
        const auto* node = read<const void*>(storages.first, i * 0xe0 + 0xc0);
        if (!node) continue;
        if (!readable(host, node, 0x58)) return false;
        const auto stored = nativeRecords(host, node, 0x48, 0x28);
        if (!stored.valid) return false;
        for (std::size_t j = 0; j < stored.count; ++j)
            if (const auto* wagon = read<const Byte*>(stored.first, j * 0x28 + 0x20)) wagons.push_back(wagon);
    }
    return true;
}

const char* saleError(int locale)
{
    switch (locale) {
    case sellLoadedWaste: return "Containers with waste can be sold only when delivered to customs.";
    case sellInsufficientFunds: return "Not enough money";
    case sellProtectedVehicle: return "This vehicle cannot be sold.";
    default: return nullptr;
    }
}

bool containerHasWaste(const TsmHost* host, const Byte* vehicle, bool& hasWaste)
{
    const auto* definition = read<const void*>(vehicle, 0x1748);
    if (!readable(host, definition, 0x2bc)) return false;
    if (read<int>(definition, 0x2b8) != 9) return true;
    const auto materials = nativeRecords(host, vehicle, 0x3b8, 0x10);
    if (!materials.valid) return false;
    for (std::size_t i = 0; i < materials.count; ++i) {
        const auto* row = materials.first + i * 0x10;
        const auto* resource = read<const void*>(row, 0);
        if (!readable(host, resource, 0x54)) return false;
        if (read<float>(resource, 0x50) != 0.f && read<float>(row, 8) > 0.f) {
            hasWaste = true;
            break;
        }
    }
    return true;
}

Byte* captionTarget(const TsmHost* host, const void* game, const Byte* window)
{
    if (read<int>(window, windowFamily) || read<int>(window, windowFlags) ||
        read<int>(window, windowLocale) != 0x162) return nullptr;
    auto* target = read<Byte*>(window, windowTarget);
    if (!readable(host, target, 0x426) || !readable(host, read<const void*>(target, 0x318), 1)) return nullptr;
    const auto first = read<std::uintptr_t>(game, worldWindows);
    const auto end = read<std::uintptr_t>(game, worldWindows + sizeof(void*));
    const auto count = recordCount(host, first, end, sizeof(void*), 4096);
    const auto* slots = reinterpret_cast<const void*>(first);
    for (std::size_t i = 0; i < count; ++i) {
        const auto* parent = read<const Byte*>(slots, i * sizeof(void*));
        if (readable(host, parent, windowFamily + sizeof(int)) && !parent[0] &&
            !read<int>(parent, windowKind) && !read<int>(parent, windowFamily) &&
            read<const void*>(parent, windowTarget) == target) return target;
    }
    return nullptr;
}

Byte* demolitionTarget(const TsmHost* host, const void* game, const Byte* window)
{
    if (read<int>(window, windowFamily) || read<int>(window, windowFlags) ||
        read<int>(window, windowLocale) != 0x424) return nullptr;
    auto* target = read<Byte*>(window, windowTarget);
    if (!readable(host, target, 0xeb2) || read<Byte>(target, 0xea8)) return nullptr;
    for (const std::size_t listOffset : {std::size_t{0x11bb8}, std::size_t{0x11cd8}}) {
        const auto first = read<std::uintptr_t>(game, listOffset);
        const auto end = read<std::uintptr_t>(game, listOffset + sizeof(void*));
        const auto count = recordCount(host, first, end, sizeof(void*), 1000000);
        const auto* slots = reinterpret_cast<const void*>(first);
        for (std::size_t i = 0; i < count; ++i)
            if (read<const void*>(slots, i * sizeof(void*)) == target) return target;
    }
    return nullptr;
}

std::wstring wideString(const TsmHost* host, const wchar_t* text, std::size_t limit)
{
    if (!text) return {};
    if (readable(host, text, limit * sizeof(wchar_t))) {
        const auto* end = std::wmemchr(text, L'\0', limit);
        return end ? std::wstring(text, end) : std::wstring{};
    }
    for (std::size_t i = 0; i < limit; ++i) {
        if (!readable(host, text + i, sizeof(wchar_t))) return {};
        if (!text[i]) return {text, i};
    }
    return {};
}

std::string utf8(const std::wstring& text)
{
    const int length = static_cast<int>(text.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (!bytes) return {};
    std::string result(static_cast<std::size_t>(bytes), '\0');
    if (!WideCharToMultiByte(CP_UTF8, 0, text.data(), length, result.data(), bytes, nullptr, nullptr)) return {};
    // Stock language entries use both CRLF and LF.
    result.erase(std::remove(result.begin(), result.end(), '\r'), result.end());
    return result;
}

std::string plainScenarioText(const TsmHost* host, const void* value)
{
    const auto length = read<std::size_t>(value, 0x10);
    const auto capacity = read<std::size_t>(value, 0x18);
    if (!length || length > capacity || length > 16384) return {};
    const auto* text = capacity <= 7 ? static_cast<const wchar_t*>(value) : read<const wchar_t*>(value, 0);
    if (!readable(host, text, (length + 1) * sizeof(wchar_t)) || text[length]) return {};
    auto result = utf8({text, length});
    // Inline images, links and font switches are interpreted by the stock text renderer.
    for (const auto* tag : {"[IM", "[OP", "[font"})
        if (result.find(tag) != std::string::npos) return {};
    return result;
}

std::wstring wideUtf8(const char* text)
{
    std::array<wchar_t, nameLimit> buffer{};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, buffer.data(),
                                          static_cast<int>(buffer.size()));
    return count > 0 ? std::wstring(buffer.data(), static_cast<std::size_t>(count - 1)) : std::wstring{};
}

const wchar_t* gameText(const TsmHost* host, int id)
{
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Lookup>(host->exeBase, languageIatRva);
    return lookup && id > 0 ? lookup(host->exeBase + languageRva, id) : nullptr;
}

std::string loc(const TsmHost* host, int id, const char* fallback)
{
    auto result = utf8(wideString(host, gameText(host, id), 1024));
    return result.empty() ? fallback : result;
}

std::string_view narrowString(const TsmHost* host, const char* text, std::size_t limit)
{
    if (!text) return {};
    if (readable(host, text, limit)) {
        const auto* end = static_cast<const char*>(std::memchr(text, 0, limit));
        return end ? std::string_view(text, end - text) : std::string_view{};
    }
    for (std::size_t i = 0; i < limit; ++i) {
        if (!readable(host, text + i, 1)) return {};
        if (!text[i]) return {text, i};
    }
    return {};
}

std::string_view missionKey(const TsmHost* host, const Byte* string)
{
    const auto size = read<std::size_t>(string, 0x10);
    const auto capacity = read<std::size_t>(string, 0x18);
    if (!size || size > capacity || size > 96) return {};
    const auto* key = capacity < 16 ? reinterpret_cast<const char*>(string) : read<const char*>(string, 0);
    const auto text = narrowString(host, key, size + 1);
    return text.size() == size ? text : std::string_view{};
}

void sound(const TsmHost* host, void* game, const char* key)
{
    if (!read<void*>(game, 0xfda8)) return;
    const auto play = reinterpret_cast<void (*)(void*, const char*, bool)>(host->exeBase + soundRva);
    play(game, key, true);
}

Dialog makeDialog(void* game, DialogKind kind, std::string title, std::string body,
                  std::string accept, std::string proceed = {}, std::string cancel = {})
{
    Dialog dialog;
    dialog.kind = kind;
    dialog.paper = read<const void*>(game, 0xafa8);
    dialog.title = std::move(title);
    dialog.body = std::move(body);
    dialog.accept = std::move(accept);
    dialog.proceed = std::move(proceed);
    dialog.cancel = std::move(cancel);
    return dialog;
}

Dialog readScenarioDialog(const TsmHost* host, void* game, Byte* window)
{
    const int kind = read<int>(window, windowKind);
    if (kind != scenarioBriefingKind && kind != scenarioMapPointerKind) return {};
    if (!readable(host, window, windowSize) || read<int>(window, windowFamily) != 4 ||
        read<int>(window, windowLocale) || read<int>(window, windowFlags) || read<const void*>(window, windowTarget) ||
        read<const void*>(window, windowParent)) return {};

    const auto* state = static_cast<const Byte*>(game);
    auto title = utf8(wideString(host, reinterpret_cast<const wchar_t*>(state + scenarioCaption), 0x104));
    if (title.empty()) return {};
    const int size = read<int>(window, 0x24c);
    if (kind == scenarioBriefingKind) {
        constexpr Byte briefingCode[]{0x4c, 0x8b, 0xdc, 0x55, 0x53, 0x57, 0x41, 0x56, 0x49, 0x8d, 0x6b, 0xa1};
        const int layout = read<int>(window, 0x2dc);
        if (std::memcmp(host->exeBase + 0x843b50, briefingCode, sizeof briefingCode) ||
            size < 2 || size > 4 || layout < 0 || layout > 2) return {};
        const auto* art = layout ? read<const void*>(game, scenarioArt) : nullptr;
        if (layout && (!readable(host, art, 0x1c) || !managedSprite(host, art).image)) return {};
        auto body = plainScenarioText(host, state + scenarioBody);
        if (body.empty()) return {};
        auto dialog = makeDialog(game, DialogKind::WorldScenarioBriefing, std::move(title), std::move(body),
                                 "OK", {}, "Close");
        dialog.window = window;
        if (art) {
            dialog.illustration = art;
            const auto width = read<unsigned>(art, 0x14);
            const auto height = read<unsigned>(art, 0x18);
            if (width && height) dialog.illustrationAspect = std::clamp(float(width) / float(height), .2f, 5.f);
        }
        return dialog;
    }

    constexpr Byte pagedCode[]{0x4c, 0x8b, 0xdc, 0x49, 0x89, 0x5b, 0x18, 0x57, 0x48, 0x81, 0xec, 0xe0};
    constexpr Byte projectCode[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x48, 0x89, 0x70, 0x10};
    const int pointer = read<int>(game, scenarioPointer);
    const auto* camera = read<const Byte*>(host->exeBase, 0xa34dd0);
    if (size != 5 || pointer < 0 || pointer > 4 ||
        std::memcmp(host->exeBase + 0x8451a0, pagedCode, sizeof pagedCode) ||
        std::memcmp(host->exeBase + 0x844990, projectCode, sizeof projectCode)) return {};
    if (pointer >= 2) {
        if (!readable(host, camera, 0x108)) return {};
        if (pointer == 2) {
            const auto point = read<std::array<float, 3>>(game, 0x139e0);
            if (!std::all_of(point.begin(), point.end(), [](float value) { return std::isfinite(value); })) return {};
        } else if (pointer == 3) {
            if (!readable(host, read<const void*>(game, 0x139d0), 0x360)) return {};
        } else if (pointer == 4) {
            if (!readable(host, read<const void*>(game, 0x139d8), 0xdd8)) return {};
        }
    }
    const auto pages = nativeRecords(host, game, scenarioPages, 0x20, 128);
    const int page = read<int>(window, scenarioPage);
    if (!pages.valid || page < 0 || static_cast<std::size_t>(page) >= pages.count) return {};
    auto body = plainScenarioText(host, pages.first + page * 0x20);
    if (body.empty()) return {};

    float anchorX = .5f, anchorY = .5f;
    if (pointer >= 1) {
        // Passing no window asks the native map-pointer helper only for its projected anchor.
        using Project = void (*)(const void*, void*, float*);
        std::array<float, 3> anchor{};
        reinterpret_cast<Project>(host->exeBase + 0x844990)(game, nullptr, anchor.data());
        const float viewportWidth = static_cast<float>(read<int>(host->exeBase, 0x9e0374));
        const float viewportHeight = static_cast<float>(read<int>(host->exeBase, 0x9e0370));
        if (viewportWidth <= 0.f || viewportHeight <= 0.f || !std::isfinite(anchor[0]) || !std::isfinite(anchor[1])) return {};
        anchorX = anchor[0] / viewportWidth;
        anchorY = anchor[1] / viewportHeight;
    }
    const bool final = static_cast<std::size_t>(page + 1) == pages.count;
    auto dialog = makeDialog(game, DialogKind::WorldScenarioMapPointer, std::move(title), std::move(body),
                             final ? "OK" : "", final ? "" : "Next", "Close");
    dialog.window = window;
    dialog.selection = page;
    dialog.scenarioPageCount = static_cast<int>(pages.count);
    dialog.scenarioAnchorX = anchorX;
    dialog.scenarioAnchorY = anchorY;
    return dialog;
}

Dialog readRocketTransportationAdvice(const TsmHost* host, void* game, Byte* window, const Byte* tool)
{
    // The placement tool opens this one-time briefing before a rocket assembly hall is placed.
    constexpr Byte producer[]{0xc7, 0x44, 0x24, 0x28, 0x27, 0x00, 0x00, 0x00,
                              0x89, 0x7c, 0x24, 0x20, 0x41, 0xb9, 0x04, 0x00, 0x00, 0x00};
    if (!readable(host, window, windowSize) || window[0] || window[1] ||
        read<int>(window, windowKind) != scenarioBriefingKind || read<int>(window, 0x24c) != 4 ||
        std::memcmp(host->exeBase + 0x331339, producer, sizeof producer) || !readable(host, tool, 0x50)) return {};
    const auto* definition = read<const Byte*>(tool, 0x48);
    if (!readable(host, definition, 0x370) || read<int>(definition, 0x368) != 0x28) return {};
    const int subtype = read<int>(definition, 0x36c);
    if (subtype != 0x2d && subtype != 0x30) return {};

    auto dialog = readScenarioDialog(host, game, window);
    if (!dialog || dialog.title != loc(host, 0x10a99, "") || dialog.body != loc(host, 0x10a98, "")) return {};
    return dialog;
}

Dialog readScenarioCampaign(const TsmHost* host, void* game, Byte* window)
{
    constexpr Byte graph[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x50, 0x10, 0x48, 0x89, 0x48, 0x08};
    constexpr Byte lookup[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7c, 0x24, 0x18};
    if (std::memcmp(host->exeBase + 0x845f00, graph, sizeof graph) ||
        std::memcmp(host->exeBase + 0x314140, lookup, sizeof lookup) ||
        std::memcmp(host->exeBase + 0x4099b0, lookup, sizeof lookup) ||
        !readable(host, window, windowSize) || read<int>(window, windowFamily) != 4 ||
        read<int>(window, 0x24c) != 4 || read<int>(window, windowFlags) || read<int>(window, windowLocale) ||
        read<const void*>(window, windowParent) || (read<Byte>(game, 9) && read<Byte>(host->exeBase, 0xa9ec64))) return {};

    const auto* group = read<const Byte*>(window, windowTarget);
    const auto groups = nativeRecords(host, game, scenarioGroups, sizeof(void*), 128);
    if (!groups.contains(group) || !readable(host, group, 0x80)) return {};
    const auto key = narrowString(host, read<const char*>(group, 0x38), 64);
    if (key != "campaign2" && key != "campaign3" && key != "campaign4") return {};
    const auto missions = nativeRecords(host, group, 0x68, sizeof(void*), 64);
    if (!missions.count) return {};
    const auto missionText = [host](const Byte* node, std::size_t text, std::size_t locale) {
        auto value = utf8(wideString(host, read<const wchar_t*>(node, text), 4096));
        return value.empty() ? loc(host, read<int>(node, locale), "") : value;
    };
    const auto prefix = "scenarios/" + std::string(key) + "/";
    const auto* active = read<const void*>(game, scenarioActiveMission);
    if (active && !missions.contains(active)) return {};
    auto dialog = makeDialog(game, DialogKind::WorldScenarioCampaign, loc(host, 0xafce, "Scenarios"), {},
                             "Start scenario", {}, "Close");
    dialog.window = window;
    const auto title = missionText(group, 0x28, 0x14);
    if (!title.empty()) dialog.title = title;

    using Lookup = const Byte* (*)(const void*, const char*);
    const auto research = reinterpret_cast<Lookup>(host->exeBase + 0x314140);
    const auto vehicle = reinterpret_cast<Lookup>(host->exeBase + 0x4099b0);
    std::vector<std::string_view> missionKeys;
    missionKeys.reserve(missions.count);
    for (std::size_t i = 0; i < missions.count; ++i) {
        const auto* node = missions.pointer(i);
        if (!readable(host, node, 0x118) || read<int>(node, 0x78) != 0) return {};
        const auto id = missionKey(host, node + 0x30);
        const auto path = narrowString(host, read<const char*>(node, 0x28), 128);
        const auto script = narrowString(host, read<const char*>(node, 0x20), 128);
        if (id.empty() || script.empty() || path != prefix + std::string(id) ||
            std::find(missionKeys.begin(), missionKeys.end(), id) != missionKeys.end()) return {};
        missionKeys.push_back(id);

        ScenarioMission mission;
        mission.native = node;
        mission.illustration = read<const void*>(node, 0);
        mission.title = missionText(node, 0x18, 0xc);
        mission.description = missionText(node, 0x10, 0x8);
        if (mission.title.empty()) return {};
        for (const auto* tag : {"[IM", "[OP", "[font"})
            if (mission.description.find(tag) != std::string::npos) return {};
        const auto required = nativeRecords(host, node, 0x80, 0x20, 64);
        const auto rewarded = nativeRecords(host, node, 0xa0, 0x20, 64);
        const auto vehicles = nativeRecords(host, node, 0xb8, 0x20, 64);
        const auto quantities = nativeRecords(host, node, 0xd0, sizeof(int), 64);
        const auto blueprints = nativeRecords(host, node, 0xe8, 0x20, 64);
        if (!required.valid || !rewarded.valid || !vehicles.valid || !quantities.valid || !blueprints.valid ||
            quantities.count != vehicles.count) return {};
        for (std::size_t n = required.count; n-- > 0;) {
            const auto requiredKey = missionKey(host, required.first + n * 0x20);
            if (requiredKey.empty()) return {};
            if (!read<Byte>(game, 0x1450b)) continue;
            const auto* record = research(game, requiredKey.data());
            if (!readable(host, record, 0x124) || !(read<float>(record, 0x120) < 1.f)) continue;
            mission.missingResearch.push_back(loc(host, read<int>(record, 0x60), requiredKey.data()));
        }
        for (const auto currency : {0, 1}) {
            const auto amount = read<float>(node, 0x98 + currency * sizeof(float));
            if (!std::isfinite(amount)) return {};
            if (!amount) continue;
            char value[64];
            std::snprintf(value, sizeof value, "%.0f", double(amount));
            mission.rewards.push_back(loc(host, 0x1f92 + currency, currency ? "USD" : "RUB") + " " + value);
        }
        for (std::size_t n = 0; n < rewarded.count; ++n) {
            const auto rewardKey = missionKey(host, rewarded.first + n * 0x20);
            if (rewardKey.empty()) return {};
            if (const auto* record = research(game, rewardKey.data()); readable(host, record, 0x64))
                mission.rewards.push_back(loc(host, 0xe6b1, "Research") + " · " +
                                          loc(host, read<int>(record, 0x60), rewardKey.data()));
        }
        for (const bool blueprint : {false, true}) {
            const auto assets = blueprint ? blueprints : vehicles;
            for (std::size_t n = 0; n < assets.count; ++n) {
                const auto rewardKey = missionKey(host, assets.first + n * 0x20);
                if (rewardKey.empty()) return {};
                const auto* record = vehicle(game, rewardKey.data());
                if (!readable(host, record, 0x284)) continue;
                auto label = loc(host, blueprint ? 0x8ab9 : 0x155, blueprint ? "Blueprints" : "Vehicle") +
                             " · " + loc(host, read<int>(record, 0x280), rewardKey.data());
                if (!blueprint) {
                    const int count = read<int>(quantities.first, n * sizeof(int));
                    if (count > 1) label += " × " + std::to_string(count);
                }
                mission.rewards.push_back(std::move(label));
            }
        }
        mission.completed = read<Byte>(node, 0x59);
        const bool unlocked = read<Byte>(node, 0x58);
        mission.available = !mission.completed && unlocked && mission.missingResearch.empty() && !active;
        if (mission.completed) mission.status = "Completed";
        else if (!unlocked) mission.status = loc(host, 0xafcd, "Locked");
        else if (!mission.missingResearch.empty()) mission.status = loc(host, 0xafcc, "Research required");
        else if (node == active) mission.status = "In progress";
        else if (active) mission.status = loc(host, 0xafcf, "Scenario is already running.");
        dialog.scenarioMissions.push_back(std::move(mission));
    }
    for (auto& mission : dialog.scenarioMissions) {
        const auto next = nativeRecords(host, mission.native, 0x60, 0x20, 64);
        if (!next.valid) return {};
        for (std::size_t n = 0; n < next.count; ++n) {
            const auto nextKey = missionKey(host, next.first + n * 0x20);
            const auto match = std::find(missionKeys.begin(), missionKeys.end(), nextKey);
            if (match == missionKeys.end()) return {};
            mission.unlocks.push_back(dialog.scenarioMissions[match - missionKeys.begin()].title);
        }
    }
    return dialog;
}

Dialog readCampaignComplete(const TsmHost* host, void* game, Byte* window)
{
    constexpr Byte completeCode[]{0x40, 0x53, 0x48, 0x81, 0xec, 0xa0, 0x00, 0x00, 0x00};
    if (std::memcmp(host->exeBase + 0x8458e0, completeCode, sizeof completeCode) ||
        !readable(host, window, windowSize) || read<int>(window, windowFamily) != 4 ||
        read<int>(window, windowFlags) || read<int>(window, windowLocale) ||
        read<const void*>(window, windowParent)) return {};
    const auto* group = read<const Byte*>(window, windowTarget);
    const auto groups = nativeRecords(host, game, scenarioGroups, sizeof(void*), 128);
    if (!groups.contains(group) || !readable(host, group, 0x80)) return {};
    auto body = utf8(wideString(host, read<const wchar_t*>(group, 0x30), 4096));
    if (body.empty()) body = loc(host, read<int>(group, 0x18), "");
    for (const auto* tag : {"[IM", "[OP", "[font"})
        if (body.find(tag) != std::string::npos) return {};
    auto dialog = makeDialog(game, DialogKind::WorldCampaignComplete,
                             loc(host, campaignCompleteTitle, "Campaign completed."), std::move(body),
                             "OK", {}, "Close");
    dialog.window = window;
    const auto* art = read<const Byte*>(group, 8);
    if (readable(host, art, 0x1c) && managedSprite(host, art).image) {
        dialog.illustration = art;
        const auto width = read<unsigned>(art, 0x14);
        const auto height = read<unsigned>(art, 0x18);
        if (width && height) dialog.illustrationAspect = std::clamp(float(width) / float(height), .2f, 5.f);
    }
    return dialog;
}

Dialog missingDialog(const TsmHost* host, void* game, DialogKind kind, int selection)
{
    auto dialog = makeDialog(game, kind, loc(host, missingTitle, "Missing workshop item(s)"),
                            loc(host, 0x27c, "Workshop items used in this save are missing."),
                            "Subscribe", loc(host, loadAnywayLabel, "Load anyway"),
                            loc(host, cancelLabel, "Cancel"));
    dialog.selection = selection;
    return dialog;
}

Dialog deleteDialog(const TsmHost* host, void* game, DialogKind kind, const SaveSelection& selection)
{
    auto dialog = makeDialog(game, kind, loc(host, 0x268, "Delete saved game"),
                             loc(host, 0x269, "Delete the selected save?"),
                             loc(host, 0x26b, "Delete"), {}, loc(host, cancelLabel, "Cancel"));
    dialog.selection = selection.index;
    const auto name = utf8(selection.name);
    if (!name.empty()) dialog.body += "\n\n" + name;
    return dialog;
}

std::size_t countSaves(const TsmHost* host, const void* game)
{
    const auto begin = read<std::uintptr_t>(game, 0xec0);
    const auto end = read<std::uintptr_t>(game, 0xec8);
    return recordCount(host, begin, end, saveRecordSize, 16384);
}

const Byte* saveRecord(const TsmHost* host, const void* game, int index)
{
    if (index < 0 || static_cast<std::size_t>(index) >= countSaves(host, game)) return nullptr;
    const auto* begin = read<const Byte*>(game, 0xec0);
    return begin + saveRecordSize * static_cast<std::size_t>(index);
}

SaveSelection saveSelection(const TsmHost* host, const void* game, int index)
{
    const auto* record = saveRecord(host, game, index);
    if (!record) return {};
    const auto* folder = reinterpret_cast<const char*>(record + 0x104);
    const auto* folderEnd = static_cast<const char*>(std::memchr(folder, 0, folderLimit));
    if (!folderEnd || folderEnd == folder) return {};
    const auto* name = reinterpret_cast<const wchar_t*>(record + 4);
    const auto* nameEnd = std::wmemchr(name, L'\0', nameLimit);
    if (!nameEnd) return {};
    const auto* archiveBits = read<const std::uint32_t*>(game, 0xf30);
    const auto* word = archiveBits ? archiveBits + index / 32 : nullptr;
    if (!readable(host, word, sizeof(*word))) return {};
    return {record, index, (*word & (1u << (index % 32))) != 0, {name, nameEnd}, {folder, folderEnd}};
}

SaveSelection saveSelection(const TsmHost* host, const void* game)
{
    return saveSelection(host, game, read<int>(game, selectedSave));
}

void copySelection(const TsmHost* host, void* game, const SaveSelection& selection)
{
    std::memcpy(host->exeBase + loadPathRva, selection.folder.c_str(), selection.folder.size() + 1);
    auto* bytes = static_cast<Byte*>(game);
    std::memcpy(bytes + saveFolder, selection.folder.c_str(), selection.folder.size() + 1);
    std::memcpy(bytes + saveName, selection.name.c_str(), (selection.name.size() + 1) * sizeof(wchar_t));
}

void scheduleLoad(const TsmHost* host)
{
    write<Byte>(host->exeBase, campaignLoadRva, 0);
    write<Byte>(host->exeBase, pendingLoadRva, 1);
}

std::size_t missingCount(const TsmHost* host, const void* game)
{
    return recordCount(host, read<std::uintptr_t>(game, 0xf78), read<std::uintptr_t>(game, 0xf80),
                       sizeof(std::uint64_t), 65536);
}

bool subscribe(const TsmHost* host, void* game)
{
    const auto count = missingCount(host, game);
    auto* downloadOwner = read<Byte*>(game, 0xd448);
    if (!count || !readable(host, downloadOwner, 0x38)) return false;
    const auto* ids = read<const std::uint64_t*>(game, 0xf78);
    const std::vector<std::uint64_t> requests(ids, ids + count);
    using GetContext = void** (*)(void*);
    const auto context = read<GetContext>(host->exeBase, 0x8b3160);
    auto** state = context ? context(host->exeBase + 0x9dc188) : nullptr;
    if (!readable(host, state, sizeof(*state)) || !readable(host, *state, sizeof(void*))) return false;
    const auto* vtable = read<const Byte*>(*state, 0);
    if (!readable(host, vtable, 0x1d0)) return false;
    using SubscribeItem = std::uint64_t (*)(void*, std::uint64_t);
    const auto subscribeItem = read<SubscribeItem>(vtable, 0x1c8);
    if (!subscribeItem) return false;
    write<std::uint64_t>(downloadOwner, 0x30, 0);
    for (const auto id : requests) subscribeItem(*state, id);
    return true;
}

const char* storePage(int dlc)
{
    switch (dlc) {
    case 2: return "https://store.steampowered.com/app/2499360/";
    case 3: return "https://store.steampowered.com/app/3334790/";
    case 4: return "https://store.steampowered.com/app/3333420/";
    case 5: return "https://store.steampowered.com/app/5303130/";
    default: return nullptr;
    }
}

bool openStore(const TsmHost* host, const char* page)
{
    using OpenUrl = HINSTANCE (WINAPI *)(HWND, LPCSTR, LPCSTR, LPCSTR, LPCSTR, INT);
    const auto open = read<OpenUrl>(host->exeBase, 0x8b2bb0);
    if (!open || !page) return false;
    return reinterpret_cast<std::intptr_t>(open(nullptr, "open", page, nullptr, "", SW_SHOW)) > 32;
}

void closeWindow(void* game, void* window)
{
    write<Byte>(window, 0, 1);
    write(game, mouseDelay, -0.5f);
}

bool saveNoticeWindow(const TsmHost* host, const Byte* window)
{
    return readable(host, window, windowSize) && !window[0] && !window[1] &&
           !read<int>(window, windowFlags) && !read<const void*>(window, windowTarget) &&
           !read<const void*>(window, windowParent);
}

bool saveProgressWindow(const TsmHost* host, const Byte* window)
{
    return saveNoticeWindow(host, window) && read<int>(window, windowFamily) == 4 &&
           read<int>(window, windowKind) == 9 && read<int>(window, windowLocale) == savingTitle;
}

std::string saveNoticeBody(const TsmHost* host, const Byte* window)
{
    constexpr auto inlineLimit = (windowTarget - windowBody) / sizeof(wchar_t) - 1;
    return utf8(wideString(host, reinterpret_cast<const wchar_t*>(window + windowBody), inlineLimit));
}

Dialog readSaveResult(const TsmHost* host, void* game, Byte* window)
{
    if (!saveNoticeWindow(host, window) || read<int>(window, windowKind) != 1) return {};
    const int family = read<int>(window, windowFamily);
    const int locale = read<int>(window, windowLocale);
    const bool lowDisk = family == 9 && locale == lowDiskTitle;
    if (!lowDisk && (family != 4 || locale != savingTitle)) return {};
    auto body = saveNoticeBody(host, window);
    if (body.empty()) return {};
    auto title = loc(host, locale, lowDisk ? "Low disk space" : "Saving game");
    const bool autoFailure = !lowDisk && body == loc(host, autosaveFailureText, "");
    if (!lowDisk) {
        const auto failureFormat = loc(host, saveFailureText, "");
        const auto argument = failureFormat.find('%');
        const auto detailLine = failureFormat.rfind('\n', argument);
        const bool manualFailure = argument != 0 && argument != std::string::npos &&
                                   body.compare(0, argument, failureFormat, 0, argument) == 0;
        if (manualFailure || autoFailure) {
            // C3D uses the same error status for failed file opens and failed texture writes.
            constexpr auto guidance = "The game could not write the save. Check the destination and its permissions.";
            title = autoFailure ? "Autosave failed" : "Save failed";
            if (manualFailure && detailLine != std::string::npos)
                body = std::string(guidance) + "\n\n" + body.substr(detailLine + 1);
            else
                body = guidance;
        }
    }
    auto dialog = makeDialog(game, DialogKind::WorldSaveResult, std::move(title), std::move(body), "OK");
    dialog.window = window;
    if (autoFailure) dialog.selection = autosaveFailureText;
    return dialog;
}

void closeSaveProgress(const TsmHost* host, void* game, bool automatic)
{
    if (read<Byte>(game, pendingSave)) return;
    const auto begin = read<std::uintptr_t>(game, worldWindows);
    const auto end = read<std::uintptr_t>(game, worldWindows + sizeof(void*));
    const auto count = recordCount(host, begin, end, sizeof(void*), 4096);
    for (std::size_t i = 0; i < count; ++i) {
        auto* window = read<Byte*>(reinterpret_cast<const void*>(begin), i * sizeof(void*));
        if (saveProgressWindow(host, window) && (automatic || !read<wchar_t>(window, windowBody))) {
            write<Byte>(window, 0, 1);
        }
    }
}

bool requestWorldRulesReload(const TsmHost* host, void* game)
{
    constexpr Byte dispatch[]{0x83, 0x7b, 0x34, 0x10, 0x75, 0x11, 0x41, 0xb8, 0x01, 0x00, 0x00, 0x00};
    constexpr int activeSettings = 0xc6fc;
    if (std::memcmp(host->exeBase + 0x720424, dispatch, sizeof dispatch) ||
        read<int>(game, activeSettings) < 0 || read<Byte>(game, 0x14df4)) return false;
    // The game consumes these flags together when it saves and reloads the pending rules.
    const int energy = read<int>(game, 0x5d8);
    const int pendingEnergy = read<int>(game, 0xc8bc);
    const int seasons = read<int>(game, 0x5e8);
    const int pendingSeasons = read<int>(game, 0xc8c0);
    const bool startEnergy = pendingEnergy > 0 && energy == 0;
    const bool seasonChange = (pendingSeasons > 0) != (seasons > 0);
    write<Byte>(game, 0x14df5, startEnergy);
    write<Byte>(game, 0x14df6, (startEnergy && pendingSeasons != 0) || (seasonChange && pendingEnergy != 0));
    write<Byte>(game, 0x14df7, read<int>(game, 0x5dc) != read<int>(game, 0xc8e4));
    write(game, activeSettings, -1);
    write<Byte>(game, 0x14df4, 1);
    return true;
}

ScriptOperation scriptOperation(DialogKind kind)
{
    if (kind == DialogKind::WorldScriptStart) return ScriptOperation::Start;
    return kind == DialogKind::WorldScriptStop ? ScriptOperation::Stop : ScriptOperation::StopAll;
}

void* openWindow(const TsmHost* host, void* game, int kind, int locale = 0, const wchar_t* body = nullptr,
                 const void* target = nullptr, int family = 4, const void* parent = nullptr)
{
    using OpenWindow = void* (*)(void*, unsigned, const void*, int, unsigned, int, int, const wchar_t*, const void*);
    const auto open = reinterpret_cast<OpenWindow>(host->exeBase + windowAllocatorRva);
    return open(game, 1, target, family, 0, kind, locale, body, parent);
}

bool saleAllocatorAvailable(const TsmHost* host)
{
    constexpr Byte signature[]{0x48, 0x8b, 0xc4, 0x44, 0x89, 0x48, 0x20, 0x89, 0x50, 0x10};
    return std::memcmp(host->exeBase + windowAllocatorRva, signature, sizeof signature) == 0;
}

struct VehicleCargo {
    std::vector<const Byte*> consist;
    NativeRecords carried;
};

VehicleCargo readVehicleCargo(const TsmHost* host, const void* game, const Byte* vehicle)
{
    const auto registered = nativeRecords(host, game, 0x128c8, sizeof(void*), 1'000'000);
    const auto live = [&](const Byte* unit) {
        return readable(host, unit, 0x1bc4) && registered.contains(unit) &&
               readable(host, read<const void*>(unit, 0x1748), 0x8678);
    };
    if (!live(vehicle)) return {};
    const auto coupled = nativeRecords(host, vehicle, 0x3a0);
    const auto carried = nativeRecords(host, vehicle, 0x488);
    if (!coupled.valid || !carried.valid) return {};
    VehicleCargo result{{vehicle}, carried};
    for (std::size_t i = 0; i < coupled.count; ++i) {
        const auto* unit = coupled.pointer(i);
        if (!live(unit) || unit == vehicle) return {};
        result.consist.push_back(unit);
    }
    for (std::size_t i = 0; i < carried.count; ++i)
        if (!live(carried.pointer(i)) || carried.pointer(i) == vehicle) return {};
    return result;
}

bool applyVehicleCargoDiscard(const TsmHost* host, void* game, void* window)
{
    constexpr Byte discardCode[]{0x40, 0x57, 0x41, 0x57, 0x48, 0x83, 0xec, 0x38, 0x48, 0x8b, 0x81, 0xa8, 0x03};
    constexpr Byte removeCode[]{0x48, 0x8b, 0xc4, 0x44, 0x88, 0x48, 0x20, 0x44, 0x88, 0x40, 0x18};
    if (!saleAllocatorAvailable(host) || std::memcmp(host->exeBase + 0x6f2f30, discardCode, sizeof discardCode) ||
        std::memcmp(host->exeBase + 0x3ffa60, removeCode, sizeof removeCode)) return false;
    const auto* vehicle = read<const Byte*>(window, windowTarget);
    const auto cargo = readVehicleCargo(host, game, vehicle);
    if (cargo.consist.empty()) return false;
    for (const auto* unit : cargo.consist)
        if (!nativeRecords(host, unit, 0x3b8, 0x10).valid) return false;
    if (!nativeRecords(host, vehicle, 0x458, 0x10).valid) return false;

    bool loadedWaste = false;
    bool protectedVehicle = false;
    std::vector<const Byte*> discardable;
    for (std::size_t i = cargo.carried.count; i > 0; --i) {
        const auto* unit = cargo.carried.pointer(i - 1);
        bool carriesWaste = false;
        if (!containerHasWaste(host, unit, carriesWaste)) return false;
        const bool protectedUnit = read<Byte>(unit, 0x38a) != 0;
        loadedWaste |= carriesWaste;
        protectedVehicle |= protectedUnit;
        if (!carriesWaste && !protectedUnit && std::find(discardable.begin(), discardable.end(), unit) == discardable.end())
            discardable.push_back(unit);
    }

    // Stock discards the root and consist resources before removing eligible carried vehicles.
    reinterpret_cast<void (*)(const void*, bool)>(host->exeBase + 0x6f2f30)(vehicle, true);
    if (cargo.consist.size() > 1 && read<const void*>(vehicle, 0x528)) {
        for (const auto* unit : cargo.consist) {
            auto* record = const_cast<Byte*>(unit);
            write<std::uint64_t>(record, 0x55c, 0);
            write<std::uint64_t>(record, 0x594, 0);
            write(record, 0x568, 1.f);
            write(record, 0x1834, 0);
            write(record, 0x564, 0);
            write(record, 0x1348, 0);
            write<Byte>(record, 0x59c, 0);
        }
    }
    const auto remove = reinterpret_cast<void (*)(void*, const void*, bool, bool, bool, bool, float)>(
        host->exeBase + 0x3ffa60);
    for (const auto* unit : discardable) remove(game, unit, true, false, false, false, 0.f);
    const auto* parent = read<const void*>(window, windowParent);
    const auto windows = nativeRecords(host, game, worldWindows, sizeof(void*), 4096);
    if (!windows.contains(parent)) parent = nullptr;
    write<Byte>(window, 0, 1);
    if (loadedWaste) openWindow(host, game, 1, sellLoadedWaste, nullptr, vehicle, 1, parent);
    if (protectedVehicle) openWindow(host, game, 1, sellProtectedVehicle, nullptr, vehicle, 1, parent);
    return true;
}

bool applySellAll(const TsmHost* host, void* game, void* window)
{
    constexpr Byte quoteCode[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x44, 0x88, 0x4c, 0x24, 0x20, 0x55, 0x56, 0x57};
    constexpr Byte fundsCode[]{0x48, 0x83, 0xec, 0x18, 0x8b, 0x81, 0xa0, 0x05, 0x00, 0x00};
    constexpr Byte queueCode[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8b, 0x82, 0x48, 0x17, 0x00, 0x00};
    if (!saleAllocatorAvailable(host) || std::memcmp(host->exeBase + 0x418b70, quoteCode, sizeof quoteCode) ||
        std::memcmp(host->exeBase + 0x355a00, fundsCode, sizeof fundsCode) ||
        std::memcmp(host->exeBase + 0x3fe170, queueCode, sizeof queueCode)) return false;

    const int family = read<int>(window, windowFamily);
    const auto* target = read<const Byte*>(window, windowTarget);
    if (!liveSaleTarget(host, game, target, family)) return false;
    const auto roster = nativeRecords(host, target, family == 0 ? 0xc70 : 0x240);
    const auto worldVehicles = nativeRecords(host, game, 0x128c8, sizeof(void*), 1'000'000);
    if (!roster.valid || !worldVehicles.valid) return false;

    std::vector<std::uintptr_t> registered;
    registered.reserve(worldVehicles.count);
    for (std::size_t i = 0; i < worldVehicles.count; ++i)
        registered.push_back(reinterpret_cast<std::uintptr_t>(worldVehicles.pointer(i)));
    std::sort(registered.begin(), registered.end());
    const auto live = [&](const Byte* vehicle) {
        return std::binary_search(registered.begin(), registered.end(), reinterpret_cast<std::uintptr_t>(vehicle)) &&
               readable(host, vehicle, 0x1bc4) && readable(host, read<const void*>(vehicle, 0x1748), 0x8610);
    };

    std::vector<const Byte*> vehicles;
    vehicles.reserve(roster.count);
    for (std::size_t i = 0; i < roster.count; ++i) {
        const auto* vehicle = roster.pointer(i);
        if (!live(vehicle)) return false;
        if (read<Byte>(vehicle, 0x38a) || (family == 0 && read<const void*>(vehicle, 0x4f8) != target)) continue;
        const auto cargoVehicles = nativeRecords(host, vehicle, 0x488);
        if (!cargoVehicles.valid) return false;
        bool eligible = true;
        for (std::size_t j = 0; j < cargoVehicles.count; ++j) {
            const auto* member = cargoVehicles.pointer(j);
            if (!live(member)) return false;
            if (read<Byte>(member, 0x38a)) eligible = false;
        }
        if (eligible) vehicles.push_back(vehicle);
    }

    bool loadedWaste = false;
    bool protectedVehicle = false;
    const auto checkUnit = [&](const Byte* unit) {
        if (!live(unit)) return false;
        const auto carried = nativeRecords(host, unit, 0x488);
        if (!carried.valid) return false;
        for (std::size_t i = 0; i <= carried.count; ++i) {
            const auto* vehicle = i ? carried.pointer(i - 1) : unit;
            if (i && !live(vehicle)) return false;
            if (read<Byte>(vehicle, 0x38a)) {
                protectedVehicle = true;
                break;
            }
            if (!containerHasWaste(host, vehicle, loadedWaste)) return false;
        }
        return true;
    };

    const auto quote = reinterpret_cast<float* (*)(void*, float*, const void*, bool)>(host->exeBase + 0x418b70);
    const auto canAfford = reinterpret_cast<bool (*)(void*, std::uint64_t)>(host->exeBase + 0x355a00);
    float rubles = 0.f;
    float dollars = 0.f;
    for (auto iter = vehicles.rbegin(); iter != vehicles.rend(); ++iter) {
        const auto* vehicle = *iter;
        const auto coupled = nativeRecords(host, vehicle, 0x3a0);
        if (!coupled.valid || !checkUnit(vehicle)) return false;
        for (std::size_t i = 0; i < coupled.count; ++i)
            if (!checkUnit(coupled.pointer(i))) return false;
        if (family == 0) {
            float proceeds[2]{};
            quote(game, proceeds, vehicle, true);
            rubles -= proceeds[0];
            dollars -= proceeds[1];
        }
    }

    if (!std::isfinite(rubles) || !std::isfinite(dollars)) return false;
    const float usdCost[]{0.f, dollars};
    const float rubCost[]{rubles, 0.f};
    const bool usdAffordable = canAfford(game, read<std::uint64_t>(usdCost, 0));
    const bool rubAffordable = canAfford(game, read<std::uint64_t>(rubCost, 0));
    int error = 0;
    if (loadedWaste) error = sellLoadedWaste;
    else if (!usdAffordable || !rubAffordable) error = sellInsufficientFunds;
    else if (protectedVehicle) error = sellProtectedVehicle;
    if (error) {
        const auto* parent = read<const void*>(window, windowParent);
        const auto windows = nativeRecords(host, game, worldWindows, sizeof(void*), 4096);
        closeWindow(game, window);
        openWindow(host, game, 1, error, nullptr, target, family, windows.contains(parent) ? parent : nullptr);
        return true;
    }

    std::vector<const Byte*> wagons;
    if (family == 0 && (!appendOfficeWagons(host, target, wagons) || !std::all_of(wagons.begin(), wagons.end(), live)))
        return false;
    const auto queueSale = reinterpret_cast<void (*)(void*, const void*, bool, bool, bool, bool, unsigned)>(
        host->exeBase + 0x3fe170);
    closeWindow(game, window);
    for (auto iter = vehicles.rbegin(); iter != vehicles.rend(); ++iter) queueSale(game, *iter, true, false, false, false, 0);
    for (const auto* wagon : wagons) queueSale(game, wagon, true, false, false, false, 0);
    return true;
}

bool sellVehicleAvailable(const TsmHost* host)
{
    constexpr Byte bodyCode[]{0x48, 0x8b, 0xc4, 0x56, 0x57, 0x41, 0x56, 0x48, 0x81, 0xec, 0xd0, 0x02, 0x00, 0x00};
    constexpr Byte quoteCode[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x44, 0x88, 0x4c, 0x24, 0x20, 0x55, 0x56, 0x57};
    constexpr Byte fundsCode[]{0x48, 0x83, 0xec, 0x18, 0x8b, 0x81, 0xa0, 0x05, 0x00, 0x00};
    constexpr Byte queueCode[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8b, 0x82, 0x48, 0x17, 0x00, 0x00};
    constexpr Byte priceCode[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x50, 0x10, 0x53, 0x56, 0x57, 0x48, 0x83, 0xec, 0x40};
    constexpr Byte releaseCode[]{0xe9, 0x17, 0x01, 0x00, 0x00};
    return saleAllocatorAvailable(host) &&
           !std::memcmp(host->exeBase + 0x832c00, bodyCode, sizeof bodyCode) &&
           !std::memcmp(host->exeBase + 0x418b70, quoteCode, sizeof quoteCode) &&
           !std::memcmp(host->exeBase + 0x355a00, fundsCode, sizeof fundsCode) &&
           !std::memcmp(host->exeBase + 0x3fe170, queueCode, sizeof queueCode) &&
           !std::memcmp(host->exeBase + 0x419bb0, priceCode, sizeof priceCode) &&
           !std::memcmp(host->exeBase + gameReleaseRva, releaseCode, sizeof releaseCode);
}

bool vehicleSaleQuote(const TsmHost* host, void* game, const Byte* vehicle, float (&proceeds)[2])
{
    const auto* home = read<const Byte*>(vehicle, 0x4f0);
    const auto* homeDef = readable(host, home, 0x320) ? read<const Byte*>(home, 0x318) : nullptr;
    const bool atCustoms = readable(host, homeDef, 0x36c) && read<int>(homeDef, 0x368) == 0xf;
    const auto quote = reinterpret_cast<float* (*)(void*, float*, const void*, bool)>(host->exeBase + 0x418b70);
    proceeds[0] = 0.f;
    proceeds[1] = 0.f;
    quote(game, proceeds, vehicle, !atCustoms);
    return std::isfinite(proceeds[0]) && std::isfinite(proceeds[1]);
}

std::string formatVehicleProceeds(const TsmHost* host, void* game, const float (&proceeds)[2])
{
    struct GameString {
        wchar_t* text;
        int length;
    } formatted{};
    const auto packed = read<std::uint64_t>(proceeds, 0);
    reinterpret_cast<GameString* (*)(void*, GameString*, std::uint64_t)>(host->exeBase + 0x419bb0)(
        game, &formatted, packed);
    auto text = utf8(wideString(host, formatted.text, 256));
    if (formatted.text) reinterpret_cast<void (*)(void*)>(host->exeBase + gameReleaseRva)(formatted.text);
    return text;
}

std::string vehicleClassLabel(const TsmHost* host, int transport)
{
    switch (transport) {
    case 1: return loc(host, 0x6a4, "Road vehicle");
    case 3: return loc(host, 0x6a6, "Wagon");
    case 4: return loc(host, 0x6a5, "Locomotive");
    case 6: return loc(host, 0x6a7, "Ship");
    case 8: return loc(host, 0x6a8, "Airplane");
    case 10: return loc(host, 0x6e8, "Helicopter");
    default: return loc(host, 5, "Vehicle");
    }
}

Dialog readSellVehicle(const TsmHost* host, void* game, Byte* window)
{
    const int family = read<int>(window, windowFamily);
    const int locale = read<int>(window, windowLocale);
    if (!sellVehicleAvailable(host) || family != 1 || read<int>(window, windowFlags) ||
        (locale != sellVehiclePrompt && locale != scrapVehiclePrompt) ||
        !readable(host, window, windowSize)) return {};
    const auto* vehicle = read<const Byte*>(window, windowTarget);
    const auto cargo = readVehicleCargo(host, game, vehicle);
    if (cargo.consist.empty()) return {};
    float proceeds[2]{};
    if (!vehicleSaleQuote(host, game, vehicle, proceeds)) return {};
    const bool scrap = locale == scrapVehiclePrompt ||
                       ((proceeds[0] < 0.f || proceeds[1] < 0.f) && locale == sellVehiclePrompt);
    const int promptLocale = scrap ? scrapVehiclePrompt : locale;
    auto body = loc(host, promptLocale, scrap ? "Really scrap for: %ls?" : "Really sell for: %ls?");
    const auto price = formatVehicleProceeds(host, game, proceeds);
    if (const auto pos = body.find("%ls"); pos != std::string::npos) body.replace(pos, 3, price);
    else if (const auto posS = body.find("%s"); posS != std::string::npos) body.replace(posS, 2, price);
    else if (!price.empty()) body += " " + price;

    const auto* definition = read<const Byte*>(vehicle, 0x1748);
    auto title = vehicleClassLabel(host, read<int>(definition, 0x2b8));
    if (const auto name = liveVehicleName(host, game, vehicle); !name.empty()) title += " - " + name;
    auto dialog = makeDialog(game, DialogKind::WorldSellVehicle, std::move(title), std::move(body),
                             scrap ? "Scrap vehicle" : "Sell vehicle", {}, loc(host, cancelLabel, "Cancel"));
    dialog.window = window;
    dialog.selection = promptLocale;
    return dialog;
}

bool applySellVehicle(const TsmHost* host, void* game, void* window)
{
    if (!sellVehicleAvailable(host)) return false;
    const auto* vehicle = read<const Byte*>(window, windowTarget);
    const auto cargo = readVehicleCargo(host, game, vehicle);
    if (cargo.consist.empty()) return false;
    bool protectedVehicle = read<Byte>(vehicle, 0x38a) != 0;
    for (std::size_t i = cargo.carried.count; !protectedVehicle && i > 0; --i)
        if (read<Byte>(cargo.carried.pointer(i - 1), 0x38a) != 0) protectedVehicle = true;
    const auto* parent = read<const void*>(window, windowParent);
    const auto windows = nativeRecords(host, game, worldWindows, sizeof(void*), 4096);
    const auto* validParent = windows.contains(parent) ? parent : nullptr;
    if (protectedVehicle) {
        closeWindow(game, window);
        openWindow(host, game, 1, sellProtectedVehicle, nullptr, vehicle, 1, validParent);
        return true;
    }
    float proceeds[2]{};
    if (!vehicleSaleQuote(host, game, vehicle, proceeds)) return false;
    const float cost[]{-proceeds[0], -proceeds[1]};
    const auto canAfford = reinterpret_cast<bool (*)(void*, std::uint64_t)>(host->exeBase + 0x355a00);
    closeWindow(game, window);
    if (!canAfford(game, read<std::uint64_t>(cost, 0))) {
        openWindow(host, game, 1, sellInsufficientFunds, nullptr, vehicle, 1, validParent);
        return true;
    }
    const auto queueSale = reinterpret_cast<void (*)(void*, const void*, bool, bool, bool, bool, unsigned)>(
        host->exeBase + 0x3fe170);
    queueSale(game, vehicle, true, false, false, false, 0);
    return true;
}

bool liveIntersection(const TsmHost* host, const Byte* record)
{
    return readable(host, record, 0x148) && read<unsigned>(record, 0) < 3 &&
           nativeRecords(host, record, 0x88, sizeof(void*), 256).valid &&
           nativeRecords(host, record, 0xa0, 0x1d8, 256).valid &&
           nativeRecords(host, record, 0xb8, 12, 4096).valid;
}

bool renameObjectAvailable(const TsmHost* host)
{
    constexpr Byte renameCode[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x55, 0x41, 0x57, 0x48, 0x83, 0xec, 0x70};
    constexpr Byte validateCode[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x7c, 0x24, 0x10, 0x49, 0x83, 0xca, 0xff};
    constexpr Byte customCode[]{0x66, 0x83, 0xba, 0x14, 0x01, 0x00, 0x00, 0x42, 0x75, 0x53};
    constexpr Byte formatCode[]{0x40, 0x55, 0x41, 0x56, 0x41, 0x57, 0xb8, 0x60, 0x10, 0x00, 0x00};
    constexpr Byte notifyCode[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x9f, 0x00, 0x00, 0x00};
    return !std::memcmp(host->exeBase + 0x841d60, renameCode, sizeof renameCode) &&
           !std::memcmp(host->exeBase + 0x34bd60, validateCode, sizeof validateCode) &&
           !std::memcmp(host->exeBase + 0x351c60, customCode, sizeof customCode) &&
           !std::memcmp(host->exeBase + 0x351600, formatCode, sizeof formatCode) &&
           !std::memcmp(host->exeBase + 0x4bc850, notifyCode, sizeof notifyCode);
}

struct RenameTarget {
    Byte* target = nullptr;
    wchar_t* field = nullptr;
    int family = -1;
    int maxLength = 0;
};

RenameTarget resolveRenameTarget(const TsmHost* host, const void* game, const Byte* window)
{
    if (!readable(host, window, windowSize) || read<int>(window, windowFlags)) return {};
    const int family = read<int>(window, windowFamily);
    const int limit = read<int>(window, windowRenameLimit);
    if (limit < 2 || limit > static_cast<int>(nameLimit)) return {};
    auto* target = read<Byte*>(window, windowTarget);
    if (!target) return {};
    if (family == 0) {
        if (!readable(host, target, 0x320) ||
            !nativeRecords(host, game, 0x11bb8, sizeof(void*), 1'000'000).contains(target)) return {};
        return {target, reinterpret_cast<wchar_t*>(target + 0x114), family, std::min(limit, 0x80)};
    }
    if (family == 1) {
        if (!readable(host, target, 0x1bc4) ||
            !nativeRecords(host, game, 0x128c8, sizeof(void*), 1'000'000).contains(target)) return {};
        return {target, reinterpret_cast<wchar_t*>(target + 0x10a), family, std::min(limit, 0x40)};
    }
    if (family == 3) {
        if (!nativeRecords(host, game, 0x103e8, sizeof(void*), 65'536).contains(target) ||
            !readable(host, target, 0x10 + static_cast<std::size_t>(limit) * sizeof(wchar_t))) return {};
        return {target, reinterpret_cast<wchar_t*>(target + 0x10), family, std::min(limit, 0x40)};
    }
    if (family == 8) {
        if (!liveSaleTarget(host, game, target, 8)) return {};
        return {target, reinterpret_cast<wchar_t*>(target + 0xc), family, std::min(limit, 0x80)};
    }
    if (family == 10) {
        if (!liveIntersection(host, target)) return {};
        return {target, reinterpret_cast<wchar_t*>(target + 4), family, std::min(limit, 0x40)};
    }
    return {};
}

Dialog readRenameObject(const TsmHost* host, void* game, Byte* window)
{
    if (!renameObjectAvailable(host)) return {};
    const auto info = resolveRenameTarget(host, game, window);
    if (!info.target) return {};
    const auto objectType = info.family == 10
        ? loc(host, 0xfa0, "Crossroad")
        : loc(host, info.family + 0x154,
              info.family == 0 ? "Building" : info.family == 1 ? "Vehicle" :
              info.family == 3 ? "City/area" : "Line");
    auto title = loc(host, renameObjectTitle, "Rename object") + " - " + objectType;
    auto body = (info.family == 0 || info.family == 1)
        ? loc(host, renameEmptyHint, "Leaving name empty will reset it to default name")
        : std::string("Enter a new name.");

    std::wstring current;
    if (info.family == 0 &&
        !reinterpret_cast<Byte (*)(std::uintptr_t, const void*)>(host->exeBase + 0x351c60)(0, info.target)) {
        reinterpret_cast<void (*)(void*, const void*, int, Byte, Byte)>(host->exeBase + 0x351600)(
            game, info.target, 0x24, 1, 0);
        current = wideString(host, reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(game) + 0x1185c),
                             static_cast<std::size_t>(info.maxLength));
    } else {
        current = wideString(host, info.field, static_cast<std::size_t>(info.maxLength));
    }
    auto dialog = makeDialog(game, DialogKind::WorldRenameObject, std::move(title), std::move(body),
                             loc(host, 0x28a, "Save"), {}, loc(host, cancelLabel, "Cancel"));
    dialog.window = window;
    dialog.selection = info.family;
    dialog.initialName = utf8(current);
    return dialog;
}

bool applyRenameObject(const TsmHost* host, void* game, void* window)
{
    if (!renameObjectAvailable(host)) return false;
    const auto info = resolveRenameTarget(host, game, static_cast<const Byte*>(window));
    if (!info.target) return false;
    auto name = wideUtf8(input.name.data());
    if (name.empty() && input.name[0]) {
        input.error = "Enter a valid name.";
        return false;
    }
    if (name.size() >= static_cast<std::size_t>(info.maxLength)) {
        input.error = loc(host, renameTooLongError, "Name is too long.");
        return false;
    }
    const auto validate = reinterpret_cast<int (*)(void*, const wchar_t*, const void*, int)>(host->exeBase + 0x34bd60);
    const int status = validate(game, name.c_str(), info.target, info.maxLength - 1);
    if (status == 1) {
        input.error = loc(host, renameDuplicateError, "Choose a different name!\nThat name already exists.");
        return false;
    }
    if (status == 3) {
        input.error = loc(host, renameTooLongError, "Name is too long.");
        return false;
    }
    if (status == 2) {
        if (info.family != 0 && info.family != 1) {
            input.error = "Enter a name.";
            return false;
        }
        if (info.family == 0) {
            wchar_t defaultTag[0x80]{};
            std::swprintf(defaultTag, 0x80, L"Building %d", read<int>(info.target, 0));
            std::memcpy(info.field, defaultTag, (std::wcslen(defaultTag) + 1) * sizeof(wchar_t));
            reinterpret_cast<void (*)(void*, const void*, int, Byte, Byte)>(host->exeBase + 0x351600)(
                game, info.target, 0x24, 1, 0);
            name = wideString(host, reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(game) + 0x1185c),
                              static_cast<std::size_t>(info.maxLength - 1));
        }
    }
    if (name.size() >= static_cast<std::size_t>(info.maxLength))
        name.resize(static_cast<std::size_t>(info.maxLength - 1));
    std::memcpy(info.field, name.c_str(), (name.size() + 1) * sizeof(wchar_t));
    if (info.family == 1) {
        write<Byte>(info.target, 0x108, status == 2 ? 0 : 1);
    } else if (info.family == 0) {
        if (auto* lines = read<void*>(game, 0x128b8); readable(host, lines, 0x28))
            reinterpret_cast<void (*)(void*, void*)>(host->exeBase + 0x4bc850)(lines, info.target);
        write(game, 0xc758, read<std::uintptr_t>(game, 0xc750));
    } else if (info.family == 8) {
        write<Byte>(info.target, 1, 1);
    } else if (info.family == 10) {
        write<Byte>(info.target, 0xd0, 1);
    }
    const auto windows = nativeRecords(host, game, worldWindows, sizeof(void*), 4096);
    for (std::size_t i = 0; i < windows.count; ++i) {
        auto* candidate = const_cast<Byte*>(windows.pointer(i));
        if (!readable(host, candidate, 0x280)) continue;
        if (read<const void*>(candidate, windowTarget) == info.target) write(candidate, 0x258, 0);
        if (read<int>(candidate, windowFamily) == 8) {
            write(candidate, 0x258, 0);
            write(candidate, 0x278, 0);
        }
    }
    closeWindow(game, window);
    return true;
}

Dialog readDiscardChanges(const TsmHost* host, void* game, Byte* window)
{
    constexpr Byte discardCode[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x24, 0x05, 0x00, 0x00};
    constexpr Byte formatCode[]{0x40, 0x55, 0x41, 0x56, 0x41, 0x57, 0xb8, 0x60, 0x10, 0x00, 0x00};
    if (std::memcmp(host->exeBase + 0x848010, discardCode, sizeof discardCode) ||
        std::memcmp(host->exeBase + 0x351600, formatCode, sizeof formatCode) ||
        !readable(host, window, windowSize) || read<int>(window, windowFamily) != 9 ||
        read<int>(window, windowFlags) || read<int>(window, windowLocale)) return {};
    const auto* parent = read<const Byte*>(window, windowTarget);
    const auto windows = nativeRecords(host, game, worldWindows, sizeof(void*), 4096);
    if (!parent || !windows.contains(parent) || !readable(host, parent, windowSize)) return {};
    const int parentFamily = read<int>(parent, windowFamily);
    const auto* parentTarget = read<const Byte*>(parent, windowTarget);
    std::string title;
    if (parentFamily == 8) {
        if (parentTarget && liveSaleTarget(host, game, parentTarget, 8))
            title = utf8(wideString(host, reinterpret_cast<const wchar_t*>(parentTarget + 0xc), 0x80));
    } else if (parentFamily == 10) {
        if (parentTarget && liveIntersection(host, parentTarget))
            title = utf8(wideString(host, reinterpret_cast<const wchar_t*>(parentTarget + 4), 0x40));
    } else if (parentFamily == 0 && read<int>(parent, windowFlags) == 8) {
        if (parentTarget && readable(host, parentTarget, 0x320) &&
            nativeRecords(host, game, 0x11bb8, sizeof(void*), 1'000'000).contains(parentTarget)) {
            reinterpret_cast<void (*)(void*, const void*, int, Byte, Byte)>(host->exeBase + 0x351600)(
                game, parentTarget, 0x100, 1, 0);
            title = utf8(wideString(host, reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(game) + 0x1185c), 0x100));
        }
    } else {
        return {};
    }
    if (title.empty()) title = "Discard changes";
    auto dialog = makeDialog(game, DialogKind::WorldDiscardChanges, std::move(title),
                             loc(host, discardChangesPrompt, "Close window without accept changes?"),
                             "Discard changes", {}, loc(host, cancelLabel, "Cancel"));
    dialog.window = window;
    dialog.selection = parentFamily;
    return dialog;
}

bool applyDiscardChanges(const TsmHost* host, void* game, void* window)
{
    auto* parent = read<Byte*>(window, windowTarget);
    const auto windows = nativeRecords(host, game, worldWindows, sizeof(void*), 4096);
    if (!parent || !windows.contains(parent) || !readable(host, parent, 0x28c)) return false;
    closeWindow(game, window);
    write<Byte>(parent, 0, 1);
    write(parent, 0x288, 1);
    return true;
}

struct TutorialRoute { std::size_t picker = 0; int index = 0; };

TutorialRoute tutorialRoute(const TsmHost* host)
{
    const auto* path = reinterpret_cast<const char*>(host->exeBase + loadPathRva);
    if (!std::memchr(path, 0, 256)) return {};
    constexpr const char* basic[]{"tutorial_map1", "tutorial_map2", "tutorial_map3",
                                  "tutorial_map13", "tutorial_map16", "tutorial_map17"};
    constexpr const char* transport[]{"tutorial_map18", "tutorial_map5", "tutorial_map15", "tutorial_map6",
                                      "tutorial_map8", "tutorial_map9", "tutorial_map10", "tutorial_map11"};
    constexpr const char* networks[]{"tutorial_map14", "tutorial_map4", "tutorial_map7"};
    if (const auto* row = std::find(std::begin(basic), std::end(basic), std::string_view(path)); row != std::end(basic))
        return {0x27d8a0, static_cast<int>(row - basic + 1)};
    if (const auto* row = std::find(std::begin(transport), std::end(transport), std::string_view(path)); row != std::end(transport))
        return {0x27e320, static_cast<int>(row - transport)};
    if (const auto* row = std::find(std::begin(networks), std::end(networks), std::string_view(path)); row != std::end(networks))
        return {0x27eec0, static_cast<int>(row - networks)};
    return {};
}

bool applyDemolition(const TsmHost* host, void* game, void* window)
{
    constexpr Byte demolitionCall[]{0xe8, 0x2e, 0x37, 0x94, 0xff};
    constexpr Byte previewClearCall[]{0xe8, 0x00, 0x99, 0xc2, 0xff};
    auto* target = demolitionTarget(host, game, static_cast<const Byte*>(window));
    if (!target || std::memcmp(host->exeBase + 0x83da5d, demolitionCall, sizeof demolitionCall) ||
        std::memcmp(host->exeBase + 0x83dabb, previewClearCall, sizeof previewClearCall)) return false;
    if (const auto* depot = read<const void*>(target, 0x5d0)) {
        if (!readable(host, depot, 0x48)) return false;
        const auto first = read<std::uintptr_t>(depot, 0x38);
        const auto end = read<std::uintptr_t>(depot, 0x40);
        const auto count = recordCount(host, first, end, sizeof(void*), 65536);
        if (first != end && !count) return false;
        for (std::size_t i = 0; i < count; ++i) {
            const auto* vehicle = read<const void*>(reinterpret_cast<const void*>(first), i * sizeof(void*));
            if (!readable(host, vehicle, 0x530)) return false;
            if (read<const void*>(vehicle, 0x528) == target || read<const void*>(vehicle, 0x4f0) == target) continue;
            closeWindow(game, window);
            openWindow(host, game, 1, 0x41a);
            return true;
        }
    }
    const auto* limit = read<const void*>(game, 0xc830);
    const bool waste = read<int>(game, 0x5e0) > 1;
    if (waste && limit && !readable(host, limit, 0x238)) return false;
    write<Byte>(target, 0xeb1, 0);
    using Demolish = void (*)(void*, void*, bool, bool, bool, unsigned, bool);
    reinterpret_cast<Demolish>(host->exeBase + 0x181190)(game, target, true, true, true, 0, false);
    if (waste) {
        if (!read<Byte>(game, 0xc838)) write<Byte>(target, 0x879, 0);
        int workers = read<int>(target, 0x630);
        if (limit) {
            const auto current = reinterpret_cast<float (*)(const void*)>(host->exeBase + 0x117120)(limit);
            if (std::isfinite(current) && current >= 0 && current <= 100000) workers = static_cast<int>(current);
        }
        write(target, 0x630, std::min(workers, read<int>(target, 0x62c)));
    }
    closeWindow(game, window);
    reinterpret_cast<void (*)(void*)>(host->exeBase + 0x4673c0)(static_cast<Byte*>(game) + 0x130d0);
    sound(host, game, "building_demolish");
    sound(host, game, "building_demolish_fall");
    return true;
}

bool applyTreeOperation(const TsmHost* host, void* game, bool fill)
{
    const auto* terrain = read<const void*>(host->exeBase, 0x9ddc88);
    if (!read<Byte>(game, 0x10c0) || !readable(host, terrain, 0x1068)) return false;
    auto* forest = read<void*>(terrain, 0x1060);
    constexpr Byte selectCall[]{0xff, 0x15, 0x6c, 0x27, 0x07, 0x00};
    constexpr Byte deleteCall[]{0xff, 0x15, 0x0f, 0x17, 0x07, 0x00};
    if (!readable(host, forest, 0x208) ||
        std::memcmp(host->exeBase + 0x83f9fe, selectCall, sizeof selectCall) ||
        std::memcmp(host->exeBase + 0x83fa23, deleteCall, sizeof deleteCall)) return false;
    std::array<double, 5> factors{};
    if (fill) {
        for (std::size_t i = 0; i < factors.size(); ++i) {
            const auto* slider = read<const void*>(game, 0x13d28 + sizeof(void*) * i);
            if (!readable(host, slider, 0x18)) return false;
            factors[i] = read<double>(slider, 0x10);
            if (!(factors[i] >= 0 && factors[i] <= 1)) return false;
        }
    }
    const auto select = read<void (*)(void*, const float*, const float*)>(host->exeBase, 0x8b2170);
    const auto erase = read<void (*)(void*)>(host->exeBase, 0x8b1138);
    if (!select || !erase) return false;
    alignas(16) const float minimum[]{-20001.f, 0.f, -20001.f};
    alignas(16) const float maximum[]{20001.f, 0.f, 20001.f};
    select(forest, minimum, maximum);
    if (auto* decorations = read<void*>(game, 0xfb98))
        reinterpret_cast<void (*)(void*)>(host->exeBase + 0x101d00)(decorations);
    erase(forest);
    if (fill) {
        using Generate = void (*)(void*, float, float, int, int, float);
        reinterpret_cast<Generate>(host->exeBase + 0x26a320)(game,
            static_cast<float>(factors[0] * 200 + 1), static_cast<float>(factors[1] * 200 + 1),
            1 + static_cast<int>(factors[2] * 15), 1 + static_cast<int>(factors[3] * 300),
            static_cast<float>(factors[4] * 500 + 1));
    }
    return true;
}

void startWorldLoad(const TsmHost* host, void* game, const SaveSelection& selection)
{
    copySelection(host, game, selection);
    write<Byte>(host->exeBase, archiveLoadRva, selection.archive);
    scheduleLoad(host);
}

void scheduleSave(const TsmHost* host, void* game, bool archive)
{
    write<Byte>(game, 0x14dee, archive);
    write(game, 0x14df0, 2);
    write<Byte>(game, pendingSave, 1);
    openWindow(host, game, 9, savingTitle);
}

void rememberLoadPath(const TsmHost* host, void* game)
{
    if (read<Byte>(game, 0xaa0)) return;
    const auto* path = reinterpret_cast<const char*>(host->exeBase + loadPathRva);
    const auto* end = static_cast<const char*>(std::memchr(path, 0, folderLimit));
    if (end) std::memcpy(static_cast<Byte*>(game) + 0xaa0, path, static_cast<std::size_t>(end - path + 1));
}

bool saveAs(const TsmHost* host, void* game, void* window)
{
    const auto name = wideUtf8(input.name.data());
    if (name.empty()) {
        input.error = "Enter a save name with fewer than 128 characters.";
        return false;
    }
    const int mode = read<int>(game, saveMode);
    if (static_cast<unsigned>(mode) > 2) return false;
    const char* directory = mode == 0 ? "save" : mode == 1 ? "save_terraineditor" : "save_cloud";
    const bool archive = mode != 1 && read<Byte>(game, 0x14dee);

    using Narrow = void (*)(char*, const wchar_t*);
    const auto narrow = read<Narrow>(host->exeBase, 0x8b2040);
    if (!narrow) return false;
    std::array<char, 4 * nameLimit> converted{};
    narrow(converted.data(), name.c_str());
    auto fileName = std::string(converted.data());
    const auto last = fileName.find_last_not_of(" .");
    fileName.resize(last == std::string::npos ? 0 : last + 1);
    if (fileName.empty() || fileName.find_first_of("<>:\"/\\|?*") != std::string::npos ||
        std::any_of(fileName.begin(), fileName.end(), [](unsigned char ch) { return ch < 32; }))
        fileName = "unsupported letters";

    const int id = read<int>(game, 0x14dfc);
    std::string folder = std::string(directory) + '/' + std::to_string(id) + " - " + fileName;
    if (folder.size() >= folderLimit) folder = std::string(directory) + '/' + std::to_string(id) + " - unsupported letters";
    const auto path = std::string("media_soviet/") + folder;
    if ((archive && GetFileAttributesA((path + ".zip").c_str()) != INVALID_FILE_ATTRIBUTES) ||
        (!archive && !CreateDirectoryA(path.c_str(), nullptr))) {
        input.error = "Could not create the save. Check the name and the save folder.";
        return false;
    }
    if (!mode) rememberLoadPath(host, game);
    auto* bytes = static_cast<Byte*>(game);
    const auto nameBytes = (name.size() + 1) * sizeof(wchar_t);
    std::memcpy(bytes + saveName, name.c_str(), nameBytes);
    std::memcpy(bytes + 0x820, name.c_str(), nameBytes);
    std::memcpy(bytes + saveFolder, folder.c_str(), folder.size() + 1);
    closeWindow(game, window);
    scheduleSave(host, game, archive);
    return true;
}

bool deleteSave(const TsmHost* host, void* game, const Dialog& dialog)
{
    const auto selection = saveSelection(host, game);
    if (!selection.record || selection.index != dialog.selection) return false;
    auto folder = selection.folder;
    std::replace(folder.begin(), folder.end(), '\\', '/');
    const auto split = folder.find('/');
    const auto leaf = split == std::string::npos ? std::string_view{} : std::string_view(folder).substr(split + 1);
    const auto group = folder.substr(0, split);
    // Stock save records put one file or directory under one of these three roots.
    if ((group != "save" && group != "save_cloud" && group != "save_terraineditor") ||
        leaf.empty() || leaf == "." || leaf == ".." || leaf.find_first_of("/\\:<>\"|?*") != std::string::npos ||
        leaf.back() == '.' || leaf.back() == ' ') {
        input.error = "The selected save folder could not be verified.";
        return false;
    }
    using ToWide = void (*)(wchar_t*, const char*);
    const auto toWide = read<ToWide>(host->exeBase, 0x8b2350);
    if (!toWide) return false;
    std::array<wchar_t, nameLimit> converted{};
    toWide(converted.data(), folder.c_str());
    std::wstring path = L"media_soviet\\";
    path += converted.data();
    std::replace(path.begin(), path.end(), L'/', L'\\');
    if (selection.archive) {
        if (!DeleteFileW((path + L".zip").c_str())) {
            input.error = "Could not delete the save archive.";
            return false;
        }
    } else {
        const auto attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            input.error = "The selected save folder could not be verified.";
            return false;
        }
        WIN32_FIND_DATAW entry{};
        const auto search = FindFirstFileW((path + L"\\*").c_str(), &entry);
        if (search == INVALID_HANDLE_VALUE) {
            input.error = "Could not open the selected save folder.";
            return false;
        }
        std::vector<std::wstring> files;
        do {
            const std::wstring_view name(entry.cFileName);
            if (name == L"." || name == L"..") continue;
            if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                FindClose(search);
                input.error = "The selected save folder contains a subfolder.";
                return false;
            }
            files.emplace_back(name);
        } while (FindNextFileW(search, &entry));
        const auto error = GetLastError();
        FindClose(search);
        if (error != ERROR_NO_MORE_FILES) return false;
        for (const auto& file : files) {
            if (DeleteFileW((path + L'\\' + file).c_str())) continue;
            input.error = "A file in the save folder could not be deleted.";
            return false;
        }
        if (!RemoveDirectoryW(path.c_str())) {
            input.error = "Could not remove the empty save folder.";
            return false;
        }
    }
    const auto refresh = reinterpret_cast<void (*)(void*, int)>(host->exeBase + 0x4606b0);
    refresh(game, read<int>(game, saveMode));
    return true;
}

bool currentSaveNeedsVersionWarning(const TsmHost* host, void* game)
{
    const auto* folder = static_cast<const char*>(game) + saveFolder;
    const int mode = read<int>(game, saveMode);
    if (!std::memchr(folder, 0, 128) || (mode != 0 && mode != 1)) return false;
    char relative[256];
    char absolute[256]{};
    std::snprintf(relative, sizeof relative, "%s/%s", folder, mode == 1 ? "headerE.bin" : "header.bin");
    using Resolve = void (*)(char*, const char*);
    const auto resolve = read<Resolve>(host->exeBase, 0x8b13d0);
    if (!resolve) return false;
    resolve(absolute, relative);
    const auto header = CreateFileA(absolute, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (header == INVALID_HANDLE_VALUE) return false;
    std::array<Byte, saveRecordSize> contents{};
    DWORD bytes = 0;
    const bool readHeader = ReadFile(header, contents.data(), static_cast<DWORD>(contents.size()), &bytes, nullptr);
    CloseHandle(header);
    return readHeader && bytes == contents.size() && read<int>(contents.data(), 0) < 0x7d;
}

void quitWorld(const TsmHost* host, void* game, bool desktop)
{
    const auto flushHotkeys = reinterpret_cast<void (*)(void*)>(host->exeBase + 0x4fd350);
    auto* hotkeys = read<void*>(game, 0xd4a8);
    if (readable(host, hotkeys, 0x28)) flushHotkeys(hotkeys);
    if (!desktop && read<Byte>(host->exeBase, 0x9ddc76)) {
        write<Byte>(host->exeBase, 0x9dc090, 1);
        return;
    }
    write<std::uint16_t>(game, 0x14ded, 1);
    write(game, 0x14df0, 0);
    write(game, 0x5060, desktop ? 2 : 1);
}

bool browserAction(const TsmHost* host, void* game, const Dialog& dialog, DialogAction action)
{
    const bool load = dialog.selection == 4;
    const bool badBorders = read<Byte>(game, 0x10c0) && !read<Byte>(game, 0xfd30);
    if (action == DialogAction::Accept || action == DialogAction::Delete) {
        const auto row = saveSelection(host, game, input.browserRow);
        if (!row.record) return false;
        const bool autosave = row.folder.find("autosave") != std::string::npos;
        if ((!load && autosave) || (action == DialogAction::Accept &&
             (!saveLoadWarning(host, game, row.index).empty() || (load && dialog.saveMode == 2)))) return false;
        write(game, selectedSave, row.index);
        write(game, 0xd98, 1);
        if (action == DialogAction::Delete) {
            openWindow(host, game, 0x18);
            if (!load) closeWindow(game, dialog.window);
        } else {
            openWindow(host, game, load ? 0x16 : badBorders ? 0x20 : 0x15, !load && badBorders ? 1 : 0);
            closeWindow(game, dialog.window);
        }
        sound(host, game, "gui_click");
        return true;
    }
    if (load || (action != DialogAction::NewSave && action != DialogAction::NewArchive &&
                 action != DialogAction::NewCloudArchive)) return false;
    if ((action == DialogAction::NewArchive && dialog.saveMode == 1) ||
        (action == DialogAction::NewCloudArchive && dialog.saveMode != 0)) return false;
    const bool archive = action != DialogAction::NewSave;
    write(game, 0xd98, 1);
    if (action == DialogAction::NewCloudArchive) write(game, saveMode, 2);
    if (action == DialogAction::NewArchive) write<Byte>(host->exeBase, archiveLoadRva, 1);
    write<Byte>(game, 0x14dee, archive);
    if (archive) write(game, 0x14df0, 2);
    const wchar_t* name = dialog.saveMode == 1 ? L"My terrain" : L"My republic";
    std::memcpy(static_cast<Byte*>(game) + 0x820, name, (std::wcslen(name) + 1) * sizeof(wchar_t));
    const bool borderConfirmation = !archive && badBorders;
    auto* opened = openWindow(host, game, borderConfirmation ? 0x20 : 7, borderConfirmation ? 2 : 0);
    if (readable(host, opened, 0x5a8)) write(opened, 0x5a4, 25);
    closeWindow(game, dialog.window);
    sound(host, game, "gui_click");
    return true;
}

bool titleAction(const TsmHost* host, void* game, const Dialog& dialog, DialogAction action)
{
    switch (dialog.kind) {
    case DialogKind::TitleWorkshop:
        if (action == DialogAction::Accept) {
            if (!subscribe(host, game)) return false;
            write<std::uint16_t>(game, workshopMissing, 0);
            write(game, titleSelector, 1);
            write<Byte>(game, workshopDownload, 1);
        } else {
            write<Byte>(game, workshopMissing, 0);
            if (action == DialogAction::Continue) {
                write<Byte>(game, 0x10c0, read<int>(game, saveMode) == 1);
                scheduleLoad(host);
            }
        }
        break;
    case DialogKind::TitleDownloading:
        write<Byte>(game, workshopDownload, 0);
        break;
    case DialogKind::TitleSubscribed:
        write<Byte>(game, workshopSubscribed, 0);
        break;
    case DialogKind::TitleDlc:
        if (action == DialogAction::Accept) {
            if (!openStore(host, storePage(dialog.selection))) {
                input.error = "Could not open the store page.";
                return false;
            }
            input.error.clear();
        } else if (action == DialogAction::Continue) {
            write<Byte>(game, workshopMissing, 0);
            write<Byte>(game, 0x10c0, read<int>(game, saveMode) == 1);
            scheduleLoad(host);
        } else {
            write(game, dlcMissing, 0);
        }
        break;
    case DialogKind::TitleStore:
        if (action == DialogAction::Accept) {
            const auto* page = static_cast<const char*>(game) + titleStoreUrl;
            if (!std::memchr(page, 0, 256) || std::strncmp(page, "https://", 8) != 0 || !openStore(host, page)) {
                input.error = "Could not open the store page.";
                return false;
            }
        }
        write(game, titleStoreBody, -1);
        break;
    case DialogKind::TitleDelete:
        if (action == DialogAction::Accept && !deleteSave(host, game, dialog)) return false;
        write<Byte>(game, deletePending, 0);
        break;
    default:
        return false;
    }
    sound(host, game, action == DialogAction::Accept ? "gui_confirm" : "gui_cancel");
    return true;
}

bool worldAction(const TsmHost* host, void* game, const Dialog& dialog, DialogAction action)
{
    const bool autosave = dialog.kind == DialogKind::WorldAutosaveProgress;
    if (autosave || dialog.kind == DialogKind::WorldSaveProgress) {
        // Match the native pump's countdown even while its HUD drawing route is suspended.
        const int remaining = read<int>(dialog.window, windowCountdown);
        if (remaining > 0) write(dialog.window, windowCountdown, remaining - 1);
        else if (!native::releaseDetachedWindow(game, dialog.window))
            write<Byte>(dialog.window, 0, 1);
        return false;
    }
    if (action == DialogAction::None) return false;
    if (dialog.kind == DialogKind::WorldNotificationDetail) {
        if (action == DialogAction::Continue) {
            if (!locateNotificationDetail(host, game, dialog.window)) return false;
        } else if (action == DialogAction::Accept) {
            if (!removeNotificationDetail(host, game, dialog.window)) return false;
        } else if (action == DialogAction::Cancel) {
            closeWindow(game, dialog.window);
            native::releaseDetachedWindow(game, dialog.window);
        } else {
            return false;
        }
        sound(host, game, "gui_click");
        return true;
    }
    if (dialog.kind == DialogKind::WorldScenarioCampaign) {
        if (action == DialogAction::Cancel) {
            closeWindow(game, dialog.window);
            sound(host, game, "gui_cancel");
            return true;
        }
        constexpr Byte producer[]{0xc7, 0x44, 0x24, 0x28, 0x1c, 0x00, 0x00, 0x00,
                                  0x89, 0x5c, 0x24, 0x20, 0x41, 0xb9, 0x0f, 0x00, 0x00, 0x00};
        if (action != DialogAction::Accept || !saleAllocatorAvailable(host) ||
            std::memcmp(host->exeBase + 0x8470da, producer, sizeof producer)) return false;
        const auto mission = std::find_if(dialog.scenarioMissions.begin(), dialog.scenarioMissions.end(),
            [](const auto& entry) { return entry.native == input.scenarioMission && entry.available; });
        return mission != dialog.scenarioMissions.end() &&
               openWindow(host, game, 0x1c, 0x9094, nullptr, mission->native, 0xf);
    }
    if (dialog.kind == DialogKind::WorldScenarioBriefing || dialog.kind == DialogKind::WorldCampaignComplete) {
        if (action != DialogAction::Accept && action != DialogAction::Cancel) return false;
        closeWindow(game, dialog.window);
        return true;
    }
    if (dialog.kind == DialogKind::WorldScenarioMapPointer) {
        constexpr Byte finishCode[]{0xc6, 0x07, 0x01, 0xc7, 0x83, 0xec, 0x39, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00};
        if (std::memcmp(host->exeBase + 0x84582e, finishCode, sizeof finishCode)) return false;
        if (action == DialogAction::Previous && dialog.selection > 0) {
            write(dialog.window, scenarioPage, dialog.selection - 1);
            return true;
        }
        if (action == DialogAction::Continue && dialog.selection + 1 < dialog.scenarioPageCount) {
            write(dialog.window, scenarioPage, dialog.selection + 1);
            return true;
        }
        if (action != DialogAction::Cancel &&
            (action != DialogAction::Accept || dialog.selection + 1 != dialog.scenarioPageCount)) return false;
        closeWindow(game, dialog.window);
        write(game, scenarioPointer, 0);
        return true;
    }
    if (dialog.kind == DialogKind::WorldRailCoupling) {
        closeWindow(game, dialog.window);
        native::releaseDetachedWindow(game, dialog.window);
        sound(host, game, "gui_confirm");
        return true;
    }
    if (dialog.kind == DialogKind::WorldLowFundsAdvice) {
        if (action != DialogAction::Accept) return false;
        // The stock acknowledgment changes only the window's close flag.
        write<Byte>(dialog.window, 0, 1);
        return true;
    }
    if (dialog.kind == DialogKind::WorldSaveResult) {
        if (action != DialogAction::Accept) return false;
        closeSaveProgress(host, game, dialog.selection == autosaveFailureText);
        closeWindow(game, dialog.window);
        native::releaseDetachedWindow(game, dialog.window);
        sound(host, game, "gui_confirm");
        return true;
    }
    if (dialog.kind == DialogKind::WorldSellAllNotice) {
        closeWindow(game, dialog.window);
        sound(host, game, "gui_confirm");
        return true;
    }
    if (dialog.kind == DialogKind::WorldDiscardCargoNotice) {
        closeWindow(game, dialog.window);
        sound(host, game, "gui_confirm");
        return true;
    }
    if (dialog.kind == DialogKind::WorldDiscardVehicleCargo) {
        if (action == DialogAction::Cancel) {
            closeWindow(game, dialog.window);
            return true;
        }
        if (applyVehicleCargoDiscard(host, game, dialog.window)) return true;
        input.error = "Unable to discard cargo. Reopen the vehicle inspector and try again.";
        return false;
    }
    if (action == DialogAction::Cancel || dialog.kind == DialogKind::WorldNotice) {
        if (dialog.kind == DialogKind::WorldWorkshop) write<Byte>(game, workshopMissing, 0);
        closeWindow(game, dialog.window);
        sound(host, game, dialog.kind == DialogKind::WorldNotice ? "gui_confirm" : "gui_cancel");
        return true;
    }
    if (dialog.kind == DialogKind::WorldSaveBrowser) return browserAction(host, game, dialog, action);
    switch (dialog.kind) {
    case DialogKind::WorldSellAllVehicles:
        if (!applySellAll(host, game, dialog.window)) {
            input.error = "Unable to sell these vehicles. Close this dialog and reopen the vehicle list.";
            return false;
        }
        break;
    case DialogKind::WorldSellVehicle:
        if (!applySellVehicle(host, game, dialog.window)) {
            input.error = "Unable to sell this vehicle. Close this dialog and reopen the vehicle inspector.";
            return false;
        }
        break;
    case DialogKind::WorldRenameObject:
        if (!applyRenameObject(host, game, dialog.window)) return false;
        break;
    case DialogKind::WorldDiscardChanges:
        if (!applyDiscardChanges(host, game, dialog.window)) return false;
        break;
    case DialogKind::WorldRulesApply: {
        constexpr Byte apply[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x50, 0x48, 0x63, 0x81, 0xfc, 0xc6, 0x00, 0x00};
        if (std::memcmp(host->exeBase + 0x355ab0, apply, sizeof apply) || read<int>(game, 0xc6fc) < 0) return false;
        closeWindow(game, dialog.window);
        reinterpret_cast<void (*)(void*)>(host->exeBase + 0x355ab0)(game);
        break;
    }
    case DialogKind::WorldTutorialComplete: {
        closeWindow(game, dialog.window);
        if (tutorialRoute(host).picker)
            openWindow(host, game, 0x1a, 0x9b33, gameText(host, 0x9b32));
        break;
    }
    case DialogKind::WorldTutorialNext: {
        const auto route = tutorialRoute(host);
        if (!route.picker) return false;
        closeWindow(game, dialog.window);
        write(game, 0x5068, 1);
        write(game, 0x506c, route.index);
        write(game, 0x11e0, 0);
        write<wchar_t>(game, 0x4e5c, L'\0');
        reinterpret_cast<void (*)(void*)>(host->exeBase + route.picker)(game);
        write(game, 0x5074, 1);
        write(game, 0x5068, 0);
        break;
    }
    case DialogKind::WorldResourcePurchase:
        if (!applyResourcePurchase(host, game, dialog.window)) return false;
        closeWindow(game, dialog.window);
        break;
    case DialogKind::WorldDemolish:
        return applyDemolition(host, game, dialog.window);
    case DialogKind::WorldDeleteTrees:
    case DialogKind::WorldFillTrees:
        if (!applyTreeOperation(host, game, dialog.kind == DialogKind::WorldFillTrees)) return false;
        closeWindow(game, dialog.window);
        break;
    case DialogKind::WorldCutPrices: {
        constexpr Byte reset[]{0x40, 0x53, 0x83, 0xb9, 0xa0, 0x05, 0x00, 0x00, 0x00};
        if (std::memcmp(host->exeBase + 0x318460, reset, sizeof reset)) return false;
        closeWindow(game, dialog.window);
        reinterpret_cast<void (*)(void*)>(host->exeBase + 0x318460)(game);
        break;
    }
    case DialogKind::WorldRulesReload:
        if (!requestWorldRulesReload(host, game)) return false;
        closeWindow(game, dialog.window);
        break;
    case DialogKind::WorldScriptStart:
    case DialogKind::WorldScriptStop:
    case DialogKind::WorldScriptsStopAll:
        if (!confirmScriptOperation(host, game, scriptOperation(dialog.kind),
                                    read<const void*>(dialog.window, windowTarget))) return false;
        closeWindow(game, dialog.window);
        break;
    case DialogKind::WorldBuildingCaption: {
        auto* target = captionTarget(host, game, static_cast<const Byte*>(dialog.window));
        if (!target) return false;
        const auto name = wideUtf8(input.name.data());
        if (name.empty() && input.name[0]) {
            input.error = "Enter a valid building caption.";
            return false;
        }
        if (name.size() >= captionLimit) {
            input.error = "The caption is too long.";
            return false;
        }
        constexpr Byte refreshCode[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20,
                                     0x48, 0x8b, 0x41, 0x08};
        if (std::memcmp(host->exeBase + 0x54960, refreshCode, sizeof refreshCode) != 0) return false;
        std::memcpy(target + buildingCaption, name.c_str(), (name.size() + 1) * sizeof(wchar_t));
        write<wchar_t>(target, 0x424, 0);
        reinterpret_cast<void (*)(void*, Byte* const*)>(host->exeBase + 0x54960)(static_cast<Byte*>(game) + 0x13fe8,
                                                                               &target);
        closeWindow(game, dialog.window);
        break;
    }
    case DialogKind::WorldClearNotifications:
        if (!confirmNotificationHistoryClear(host, game, dialog.window)) return false;
        break;
    case DialogKind::WorldWorkshop:
        if (action == DialogAction::Accept) {
            if (!subscribe(host, game)) return false;
            const auto message = wideString(host, gameText(host, 0x9efe), 250);
            closeWindow(game, dialog.window);
            openWindow(host, game, 1, downloadingTitle, message.empty() ? nullptr : message.c_str());
        } else {
            const auto selection = saveSelection(host, game);
            if (!selection.record || selection.index != dialog.selection) return false;
            closeWindow(game, dialog.window);
            startWorldLoad(host, game, selection);
        }
        break;
    case DialogKind::WorldLoad: {
        const auto selection = saveSelection(host, game);
        if (!selection.record || selection.index != dialog.selection) return false;
        using Check = void (*)(void*, const void*);
        const auto check = reinterpret_cast<Check>(host->exeBase + (selection.archive ? 0x45fd50 : 0x45eb00));
        check(game, selection.record);
        const bool missing = read<void*>(game, 0xf78) != read<void*>(game, 0xf80);
        if (missing && !missingCount(host, game)) {
            input.error = "Could not read the save's Workshop dependencies.";
            return false;
        }
        closeWindow(game, dialog.window);
        if (missing) openWindow(host, game, 0x1e);
        else startWorldLoad(host, game, selection);
        break;
    }
    case DialogKind::WorldQuitMenu:
    case DialogKind::WorldQuitDesktop:
        closeWindow(game, dialog.window);
        quitWorld(host, game, dialog.kind == DialogKind::WorldQuitDesktop);
        break;
    case DialogKind::WorldOverwrite:
    case DialogKind::WorldSaveVersion:
        closeWindow(game, dialog.window);
        if (dialog.kind == DialogKind::WorldOverwrite && currentSaveNeedsVersionWarning(host, game))
            openWindow(host, game, 0xb);
        else scheduleSave(host, game, read<Byte>(game, 0x507c) != 0);
        break;
    case DialogKind::WorldOverwriteSelection: {
        const auto selection = saveSelection(host, game);
        if (!selection.record || selection.index != dialog.selection) return false;
        rememberLoadPath(host, game);
        copySelection(host, game, selection);
        closeWindow(game, dialog.window);
        scheduleSave(host, game, selection.archive);
        break;
    }
    case DialogKind::WorldSaveAs:
        if (!saveAs(host, game, dialog.window)) return false;
        break;
    case DialogKind::WorldDelete:
        if (!deleteSave(host, game, dialog)) return false;
        closeWindow(game, dialog.window);
        break;
    case DialogKind::WorldTerrainBorders: {
        // The confirmation resumes the original Save, overwrite, or Save As with the default border path.
        constexpr std::array<int, 3> continuations{6, 0x15, 7};
        openWindow(host, game, continuations[static_cast<std::size_t>(dialog.selection)]);
        closeWindow(game, dialog.window);
        break;
    }
    default:
        return false;
    }
    sound(host, game, action == DialogAction::Continue ? "gui_cancel" : "gui_confirm");
    return true;
}

void drawPaper(Sprite paper, ImVec2 pos, ImVec2 size, float scale)
{
    auto* draw = ImGui::GetWindowDrawList();
    // window_tiny.png is 600 x 450 with its top, body, and foot occupying rows 0 through 311.
    const std::array<float, 4> dest{pos.y, pos.y + 78 * scale, pos.y + size.y - 26 * scale, pos.y + size.y};
    constexpr std::array<float, 4> source{0, 78, 285, 311};
    draw->PushClipRect(pos, {pos.x + size.x, pos.y + size.y});
    for (std::size_t i = 0; i + 1 < source.size(); ++i)
        drawTextureRegion(paper, {pos.x, dest[i]}, {size.x, dest[i + 1] - dest[i]},
                          {0, source[i] / 450}, {1, source[i + 1] / 450});
    draw->PopClipRect();
}

void drawBrowserPaper(Sprite paper, ImVec2 pos, ImVec2 size, float scale)
{
    auto* draw = ImGui::GetWindowDrawList();
    constexpr std::array<float, 4> u{14.f / 1200, 46.f / 1200, 1145.f / 1200, 1176.f / 1200};
    constexpr std::array<float, 4> v{0, 64.f / 700, 674.f / 700, 1};
    draw->PushClipRect(pos, {pos.x + size.x, pos.y + size.y});
    drawNineSlice(paper, pos, size, {18 * scale, 18 * scale, u}, {69 * scale, 22 * scale, v});
    draw->PopClipRect();
}

void drawGameDate(const Byte* record)
{
    constexpr int days[]{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const int dayOfYear = read<int>(record, 0x198);
    const int year = read<int>(record, 0x19c);
    if (dayOfYear < 0 || dayOfYear >= 365 || year < 1 || year > 9999) return;
    int month = 0;
    int day = dayOfYear + 1;
    while (day > days[month]) day -= days[month++];
    ImGui::Text("%04d-%02d-%02d", year, month + 1, day);
}

DialogAction drawBrowser(const TsmHost* host, const Dialog& dialog, float height, float scale)
{
    const auto* game = host->exeBase + gameRva;
    const bool load = dialog.selection == 4;
    auto action = DialogAction::None;
    const auto saves = countSaves(host, game);
    if (input.browserRow >= static_cast<int>(saves)) input.browserRow = -1;
    const auto timesStart = read<std::uintptr_t>(game, 0xef8);
    const auto timesEnd = read<std::uintptr_t>(game, 0xf00);
    const auto times = recordCount(host, timesStart, timesEnd, sizeof(SYSTEMTIME), 16384);
    const auto* savedTimes = reinterpret_cast<const SYSTEMTIME*>(timesStart);
    if (ImGui::BeginTable("##world-save-list", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                          ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp, {0, height - 157 * scale})) {
        ImGui::TableSetupColumn(loc(host, 0x262, "Name").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableSetupColumn(loc(host, 0x263, "Folder").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableSetupColumn(loc(host, 0x264, "Game date").c_str(), ImGuiTableColumnFlags_WidthStretch, .6f);
        ImGui::TableSetupColumn(loc(host, 0x265, "Last saved").c_str(), ImGuiTableColumnFlags_WidthStretch, .8f);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        if (!saves) {
            ImGui::TableNextColumn();
            ImGui::TextDisabled("No saved games");
        }
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(saves));
        while (clipper.Step()) {
            for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                const auto row = saveSelection(host, game, index);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(index);
                const auto name = utf8(row.name);
                const auto* text = name.empty() ? row.folder.empty() ? "Unavailable" : row.folder.c_str() : name.c_str();
                if (ImGui::Selectable("##save", input.browserRow == index, ImGuiSelectableFlags_SpanAllColumns |
                                      ImGuiSelectableFlags_AllowDoubleClick, {0, ImGui::GetTextLineHeight()})) {
                    input.browserRow = index;
                    if (ImGui::IsMouseDoubleClicked(0)) action = DialogAction::Accept;
                }
                review::nameItem(row.folder.c_str());
                if (ImGui::IsItemHovered()) {
                    const auto warning = saveLoadWarning(host, game, index);
                    if (warning.empty()) live_ui::tooltip("%s", text);
                    else live_ui::tooltip("%s", warning.c_str());
                }
                ImGui::SameLine(0, 0);
                ImGui::TextUnformatted(text);
                ImGui::PopID();
                ImGui::TableNextColumn();
                ImGui::Text("%s%s", row.folder.c_str(), row.archive ? " (archive)" : "");
                ImGui::TableNextColumn();
                if (row.record && dialog.saveMode == 0) drawGameDate(row.record);
                ImGui::TableNextColumn();
                if (static_cast<std::size_t>(index) < times) {
                    const auto& time = savedTimes[index];
                    if (time.wYear) ImGui::Text("%04u-%02u-%02u %02u:%02u", unsigned(time.wYear),
                        unsigned(time.wMonth), unsigned(time.wDay), unsigned(time.wHour), unsigned(time.wMinute));
                }
            }
        }
        ImGui::EndTable();
    }
    const auto selected = saveSelection(host, game, input.browserRow);
    const bool mayDelete = selected.record && (load || selected.folder.find("autosave") == std::string::npos);
    const bool mayAccept = mayDelete && (dialog.saveMode != 2 || !load) && saveLoadWarning(host, game, selected.index).empty();
    if (!mayAccept) action = DialogAction::None;
    const auto button = [&](const char* label, DialogAction choice, bool enabled = true) {
        ImGui::BeginDisabled(!enabled);
        if (ImGui::Button(label, {0, 31 * scale})) action = choice;
        ImGui::EndDisabled();
        ImGui::SameLine();
    };
    button(loc(host, cancelLabel, "Cancel").c_str(), DialogAction::Cancel);
    button(dialog.accept.c_str(), DialogAction::Accept, mayAccept);
    button(loc(host, 0x268, "Delete selected game").c_str(), DialogAction::Delete, mayDelete);
    if (!load) {
        button("New save", DialogAction::NewSave);
        if (dialog.saveMode != 1) button("New ZIP", DialogAction::NewArchive);
        if (dialog.saveMode == 0) button("New cloud ZIP", DialogAction::NewCloudArchive);
    }
    ImGui::NewLine();
    return ImGui::IsKeyPressed(ImGuiKey_Escape, false) ? DialogAction::Cancel : action;
}

} // namespace

std::string saveLoadWarning(const TsmHost* host, const void* game, int index)
{
    if (!matchesGame(host, game)) return {};
    const auto* record = saveRecord(host, game, index);
    if (!record) return {};
    const auto* flags = read<const std::uint32_t*>(game, 0xed8);
    const auto* word = flags ? flags + index / 32 : nullptr;
    if (readable(host, word, sizeof(*word)) && (*word & (1u << (index % 32))))
        return loc(host, 0x2ed, "This save is corrupt.");
    if (read<unsigned>(record, 0) >= 0x7e) return loc(host, 0x2ee, "This save was made with a newer version.");
    return {};
}

Dialog readTitleDialog(const TsmHost* host, void* game)
{
    if (!matchesGame(host, game) || read<Byte>(host->exeBase, loadedWorldRva) ||
        read<Byte>(host->exeBase, pendingLoadRva)) return {};
    const int storeBody = read<int>(game, titleStoreBody);
    if (storeBody > 0) {
        auto dialog = makeDialog(game, DialogKind::TitleStore, loc(host, read<int>(game, titleStoreHeading), "Store"),
                                 loc(host, storeBody, "Open this page?"), storeBody == 0x15c04 ? "Open wiki" : "View store", {},
                                 loc(host, cancelLabel, "Cancel"));
        dialog.selection = storeBody;
        return dialog;
    }
    const int page = read<int>(game, titleSelector);
    if ((page == 1 || page == 2) && read<Byte>(game, workshopDownload))
        return makeDialog(game, DialogKind::TitleDownloading, loc(host, downloadingTitle, "Downloading workshop items"),
                          loc(host, 0x9efe, "Please wait while workshop items are being downloaded"), "OK");
    if (page != 2 || static_cast<unsigned>(read<int>(game, saveMode)) > 1) return {};
    if (read<Byte>(game, deletePending)) {
        const auto selection = saveSelection(host, game);
        return selection.record ? deleteDialog(host, game, DialogKind::TitleDelete, selection) : Dialog{};
    }
    if (read<Byte>(game, workshopSubscribed))
        return makeDialog(game, DialogKind::TitleSubscribed, loc(host, 0x16e, "Workshop items"),
                          loc(host, 0x27d, "Items subscribed. Restart the game."), "OK");
    const int dlc = read<int>(game, dlcMissing);
    if (dlc > 0 && dlc <= 5) {
        auto dialog = makeDialog(game, DialogKind::TitleDlc, loc(host, 0xded0, "DLC content is required"),
                                 loc(host, 0x15c02, "This map is part of downloadable content."),
                                 storePage(dlc) ? "View store" : "", loc(host, loadAnywayLabel, "Load anyway"),
                                 loc(host, cancelLabel, "Cancel"));
        dialog.selection = dlc;
        return dialog;
    }
    if (read<Byte>(game, workshopMissing) && missingCount(host, game))
        return missingDialog(host, game, DialogKind::TitleWorkshop, read<int>(game, selectedSave));
    return {};
}

void advanceScenarioUi(const TsmHost* host, void* game)
{
    if (!matchesGame(host, game) || !read<Byte>(host->exeBase, loadedWorldRva) ||
        read<Byte>(host->exeBase, pendingLoadRva) || read<Byte>(game, 0x10c0)) return;
    const auto scripts = nativeRecords(host, game, 0x13c70, sizeof(void*), 512);
    const auto markers = nativeRecords(host, game, 0x13c58, 0xd8, 4096);
    const auto windows = nativeRecords(host, game, worldWindows, sizeof(void*), 4096);
    const float cameraDistance = read<float>(game, 0x13c4c);
    const int pointerMode = read<int>(game, scenarioPointer);
    if (!scripts.valid || !markers.valid || !windows.valid || !std::isfinite(cameraDistance) ||
        pointerMode < 0 || pointerMode > 4 || !(scripts.count || markers.count || pointerMode || cameraDistance != 0.f))
        return;
    for (std::size_t i = 0; i < scripts.count; ++i)
        if (!readable(host, scripts.pointer(i), 0x100)) return;
    for (std::size_t i = 0; i < windows.count; ++i)
        if (!readable(host, windows.pointer(i), windowSize)) return;
    const auto* camera = read<const Byte*>(host->exeBase, 0xa34dd0);
    if (!readable(host, camera, 0x108)) return;

    constexpr Byte tickCall[]{0x0f, 0x28, 0xc8, 0x49, 0x8b, 0xce, 0xe8, 0xd2, 0x71, 0x2a, 0x00};
    constexpr Byte tickBody[]{0x48, 0x8b, 0xc4, 0x55, 0x53, 0x41, 0x57, 0x48, 0x8d, 0x68, 0x88};
    if (std::memcmp(host->exeBase + 0x34b3d3, tickCall, sizeof tickCall) ||
        std::memcmp(host->exeBase + 0x5f25b0, tickBody, sizeof tickBody)) return;
    using Timer = float (*)(void*, float, bool, bool);
    const auto powerTime = read<Timer>(host->exeBase, 0x8b1030);
    if (!readable(host, reinterpret_cast<const void*>(powerTime), 1)) return;
    const float delta = powerTime(host->exeBase + 0xa1eef0, .001f, true, true);
    if (!std::isfinite(delta) || delta < 0.f) return;
    // This stock update owns script waits, camera requests and the creation of projected pointer windows.
    using Advance = void (*)(void*, float);
    reinterpret_cast<Advance>(host->exeBase + 0x5f25b0)(game, delta);
}

Dialog readWorldDialog(const TsmHost* host, void* game)
{
    if (!matchesGame(host, game) || !read<Byte>(host->exeBase, loadedWorldRva) ||
        read<Byte>(host->exeBase, pendingLoadRva)) return {};
    const auto begin = read<std::uintptr_t>(game, worldWindows);
    const auto end = read<std::uintptr_t>(game, worldWindows + sizeof(void*));
    const auto count = recordCount(host, begin, end, sizeof(void*), 4096);
    if (!count) return {};
    auto* slots = reinterpret_cast<const void*>(begin);
    auto* window = read<Byte*>(slots, 0);
    if (auto result = readSaveResult(host, game, window)) return result;
    // The allocator puts kind 9 behind the focused window when one is open.
    for (std::size_t i = 0; i < count; ++i) {
        auto* candidate = read<Byte*>(slots, i * sizeof(void*));
        if (!saveProgressWindow(host, candidate)) continue;
        auto body = saveNoticeBody(host, candidate);
        const auto kind = body.empty() ? DialogKind::WorldSaveProgress : DialogKind::WorldAutosaveProgress;
        if (const auto firstLine = body.find('\n'); firstLine != std::string::npos) body.erase(0, firstLine + 1);
        auto dialog = makeDialog(game, kind, loc(host, savingTitle, "Saving game"),
                                 std::move(body), {});
        dialog.window = candidate;
        return dialog;
    }
    if (const auto* activeTool = read<const Byte*>(game, 0xd4c8)) {
        if (auto advice = readRocketTransportationAdvice(host, game, window, activeTool)) return advice;
        if (readable(host, window, windowSize) && !window[0] && !window[1] &&
            read<int>(window, windowKind) == scenarioBriefingKind && read<int>(window, windowFamily) == 4 &&
            read<int>(window, 0x2dc) == 1) {
            if (auto reward = readScenarioDialog(host, game, window);
                reward && reward.title == loc(host, 0x8eb4, "") &&
                (reward.body == loc(host, 0x10a96, "") || reward.body == loc(host, 0x10a97, "")))
                return reward;
        }
        if (readable(host, window, windowCountdown + sizeof(int)) && !window[0] && !window[1] &&
            read<int>(window, windowKind) == 1 && !read<int>(window, windowFlags)) {
            const int family = read<int>(window, windowFamily);
            if (family == 0 || family == 1 || family == 4) {
                const int locale = read<int>(window, windowLocale);
                const auto* text = reinterpret_cast<const wchar_t*>(window + windowBody);
                const auto limit = (windowTarget - windowBody) / sizeof(wchar_t) - 1;
                auto body = utf8(wideString(host, text, limit));
                if (!body.empty() || locale > 0) {
                    auto localized = locale > 0 ? loc(host, locale, "") : std::string{};
                    std::string title = "Notice";
                    if (body.empty()) {
                        body = std::move(localized);
                    } else if (!localized.empty()) {
                        if (localized.size() <= 42 && localized.find('\n') == std::string::npos)
                            title = std::move(localized);
                        else
                            body = localized + "\n\n" + body;
                    }
                    auto dialog = makeDialog(game, DialogKind::WorldNotice, std::move(title),
                                             std::move(body), "OK");
                    dialog.window = window;
                    return dialog;
                }
            }
        }
        if (readable(host, window, windowCountdown + sizeof(int)) && !window[0] && !window[1] &&
            read<int>(window, windowKind) == 3 && demolitionTarget(host, game, window)) {
            // Let Demolish confirmation dialogs (kind == 3) fall through while terrain_demolish is active.
        } else {
            return {};
        }
    }
    auto* popup = read<Byte*>(game, 0x13ca8);
    if (readable(host, popup, 0x15) && popup[0x14]) {
        const auto* project = activeResearchUnlockProject(host, game, popup, window);
        if (!project) return {};
        auto dialog = makeDialog(game, DialogKind::WorldResearchUnlock, loc(host, 0x2c9f, "Research unlocks"), {}, "Close");
        dialog.window = popup;
        dialog.researchParent = window;
        dialog.researchProject = project;
        return dialog;
    }
    if (!readable(host, window, windowCountdown + sizeof(int)) || window[0] || window[1]) return {};
    const int kind = read<int>(window, windowKind);
    if (const auto* notification = notificationDetailTarget(host, game, window)) {
        auto dialog = makeDialog(game, DialogKind::WorldNotificationDetail, loc(host, 0x364f, "Notification"),
                                 {}, loc(host, 0x3654, "Remove from history"),
                                 notificationDetailHasLocation(notification) ? loc(host, 0x3656, "Locate event") : "",
                                 "Close");
        dialog.window = window;
        dialog.notification = notification;
        return dialog;
    }
    if (kind == scenarioBriefingKind || kind == scenarioMapPointerKind) return readScenarioDialog(host, game, window);
    if (kind == scenarioCampaignKind) return readScenarioCampaign(host, game, window);
    if (kind == campaignCompleteKind) return readCampaignComplete(host, game, window);
    if (kind == sellVehicleKind) return readSellVehicle(host, game, window);
    if (kind == renameObjectKind) return readRenameObject(host, game, window);
    if (kind == discardChangesKind) return readDiscardChanges(host, game, window);
    if (kind == 0 && resourcePurchaseWindow(host, game, window)) {
        auto dialog = makeDialog(game, DialogKind::WorldResourcePurchase,
                                 read<int>(window, windowFlags) == 4 ? "Resource purchase (RUB)" : "Resource purchase (USD)",
                                 {}, {}, {}, loc(host, cancelLabel, "Cancel"));
        dialog.window = window;
        return dialog;
    }
    if (kind == 0x0c) {
        const auto* target = captionTarget(host, game, window);
        if (!target) return {};
        auto dialog = makeDialog(game, DialogKind::WorldBuildingCaption, loc(host, 0x292, "Change building caption"),
                                 "Leave the caption empty to use the default name.", loc(host, 0x28a, "Save"),
                                 {}, loc(host, cancelLabel, "Cancel"));
        dialog.window = window;
        dialog.initialName = utf8(wideString(host, reinterpret_cast<const wchar_t*>(target + buildingCaption), captionLimit));
        return dialog;
    }
    const auto* target = read<const Byte*>(window, windowTarget);
    const auto family = read<int>(window, windowFamily);
    const auto locale = read<int>(window, windowLocale);
    if (kind == discardCargoKind && family == 1 && locale == discardCargoPrompt && !read<int>(window, windowFlags) &&
        readable(host, window, windowSize) && !liveVehicleName(host, game, target).empty()) {
        const auto label = loc(host, discardCargoTitle, "Discard all cargo");
        auto dialog = makeDialog(game, DialogKind::WorldDiscardVehicleCargo, label,
                                 loc(host, discardCargoPrompt, "Do you really want to discard all cargo?"), label,
                                 {}, loc(host, cancelLabel, "Cancel"));
        dialog.window = window;
        return dialog;
    }
    if (kind == 1 && family == 1 &&
        (locale == sellLoadedWaste || locale == sellProtectedVehicle || locale == sellInsufficientFunds) &&
        !read<int>(window, windowFlags)) {
        auto heading = liveVehicleName(host, game, target);
        if (!heading.empty()) {
            auto dialog = makeDialog(game, DialogKind::WorldDiscardCargoNotice, std::move(heading),
                                     loc(host, locale, saleError(locale)), "OK");
            dialog.window = window;
            dialog.selection = locale;
            return dialog;
        }
    }
    if (kind == sellAllKind && locale == sellAllPrompt && !read<int>(window, windowFlags) &&
        readable(host, window, windowSize) && liveSaleTarget(host, game, target, family)) {
        const auto label = loc(host, sellAllLabel, "Sell all vehicles");
        auto dialog = makeDialog(game, DialogKind::WorldSellAllVehicles, label,
                                 loc(host, sellAllPrompt, "Sell all vehicles?"), label,
                                 {}, loc(host, cancelLabel, "Cancel"));
        dialog.window = window;
        return dialog;
    }
    if (kind == 1 && !read<int>(window, windowFlags)) {
        if (const auto* error = saleError(locale); error && liveSaleTarget(host, game, target, family)) {
            auto dialog = makeDialog(game, DialogKind::WorldSellAllNotice, loc(host, sellAllLabel, "Sell all vehicles"),
                                     loc(host, locale, error), "OK");
            dialog.window = window;
            dialog.selection = locale;
            return dialog;
        }
    }
    if (kind == 1 && family == 1 && locale >= 0x741 && locale <= 0x744 && !read<int>(window, windowFlags)) {
        auto heading = liveVehicleName(host, game, target);
        if (heading.empty()) heading = "Train coupling";
        auto dialog = makeDialog(game, DialogKind::WorldRailCoupling, std::move(heading),
                                 loc(host, locale, "These vehicles cannot be coupled."), "OK");
        dialog.window = window;
        dialog.selection = locale;
        return dialog;
    }
    if (kind == 3) {
        const auto* object = demolitionTarget(host, game, window);
        if (!object) return {};
        auto heading = utf8(wideString(host, reinterpret_cast<const wchar_t*>(object + 0x3de), 36));
        const auto* definition = read<const void*>(object, 0x318);
        if (heading.empty() && readable(host, definition, 0x204))
            heading = loc(host, read<int>(definition, 0x200), "Demolish building");
        if (heading.empty()) heading = "Demolish building";
        auto body = loc(host, 0x424, "Really demolish this building?");
        const auto warning = reinterpret_cast<bool (*)(const void*, const void*, float)>(host->exeBase + 0x1a9420);
        if ((!readable(host, definition, 0x36c) || read<int>(definition, 0x368) != 8) &&
            warning(game, object, 0.f))
            body += "\n\n" + loc(host, 0x104c, "Demolition will cause pollution");
        if (read<int>(game, 0x5e0) > 1 && (read<int>(game, 0xb20) || read<int>(game, 0xb24)) &&
            read<float>(object, 0x604) > 0) {
            const bool dollars = read<int>(game, 0xb24) != 0;
            const auto estimate = reinterpret_cast<float (*)(const void*, const void*, bool)>(host->exeBase + 0x1bd5a0);
            const auto price = estimate(game, object, !dollars);
            if (std::isfinite(price) && price > 0) {
                char amount[64]{};
                std::snprintf(amount, sizeof amount, "%.0f %s", static_cast<double>(price), dollars ? "$" : "₽");
                body += "\n\n" + loc(host, 0x102b, "Demolish for") + " " + amount;
            }
        }
        auto dialog = makeDialog(game, DialogKind::WorldDemolish, std::move(heading), std::move(body),
                                 "Demolish", {}, loc(host, cancelLabel, "Cancel"));
        dialog.window = window;
        return dialog;
    }
    if (family == 4 && !read<int>(window, windowFlags) &&
        ((kind == 0x1c && locale == 0x9094) || (kind == 0x25 && locale == 0x909b) ||
         (kind == 0x26 && locale == 0x9099))) {
        const auto choice = kind == 0x1c ? DialogKind::WorldScriptStart :
                            kind == 0x25 ? DialogKind::WorldScriptStop : DialogKind::WorldScriptsStopAll;
        std::string name;
        if (!readScriptConfirmation(host, game, scriptOperation(choice), target, name)) return {};
        const auto heading = kind == 0x1c ? std::string("Start script") :
                             kind == 0x25 ? loc(host, 0x909b, "Stop script") : loc(host, 0x9099, "Stop all scripts");
        auto body = kind == 0x1c ? loc(host, 0x9094, "Really start this script?") :
                    kind == 0x25 ? loc(host, 0x909c, "Stop this script?") : loc(host, 0x909a, "Really stop all scripts?");
        if (!name.empty()) body += "\n\n" + name;
        auto dialog = makeDialog(game, choice, heading, std::move(body), heading, {}, loc(host, cancelLabel, "Cancel"));
        dialog.window = window;
        return dialog;
    }
    if (target || (family != 4 && family != 9)) return {};
    const auto confirm = [&](DialogKind choice, int title, const char* heading, int body, const char* description) {
        return makeDialog(game, choice, loc(host, title, heading), loc(host, body, description),
                          loc(host, title, heading), {}, loc(host, cancelLabel, "Cancel"));
    };
    Dialog dialog;
    switch (kind) {
    case 0x0f:
        if (family != 4 || locale || read<int>(window, windowFlags) || read<int>(game, 0xc6fc) < 0) return {};
        dialog = confirm(DialogKind::WorldRulesApply, 0x2fe, "Change settings?", 0x2ff, "Apply these game settings?");
        dialog.accept = "Apply settings";
        break;
    case 0x1a:
    case 0x1b: {
        if (family != 4 || locale != (kind == 0x1a ? 0x9b33 : 0x9b32) || read<int>(window, windowFlags)) return {};
        const auto body = utf8(wideString(host, reinterpret_cast<const wchar_t*>(window + windowBody),
                                          (windowTarget - windowBody) / sizeof(wchar_t) - 1));
        if (kind == 0x1b)
            dialog = makeDialog(game, DialogKind::WorldTutorialComplete, loc(host, locale, "Tutorial completed"),
                                body, "OK");
        else if (tutorialRoute(host).picker)
            dialog = makeDialog(game, DialogKind::WorldTutorialNext, body.empty() ? "Tutorial completed" : body,
                                loc(host, locale, "Start next tutorial?"), "Start next tutorial",
                                {}, loc(host, cancelLabel, "Cancel"));
        break;
    }
    case 0x22:
        if (family != 4 || locale || target || read<int>(window, windowFlags) || read<int>(window, 0x24c) != 4)
            return {};
        dialog = makeDialog(game, DialogKind::WorldResearch, loc(host, 0x4a67, "Research tree"),
                            {}, {}, {}, "Close");
        break;
    case 0x24:
        if (family != 4 || locale || target || read<int>(window, windowFlags) || read<int>(window, 0x24c) != 4)
            return {};
        dialog = makeDialog(game, DialogKind::WorldResourceBrowser,
                            loc(host, 0x4a76, "What resources are there?"), {}, {}, {}, "Close");
        break;
    case 0x0e:
    case 0x14:
        if (!read<Byte>(game, 0x10c0) || read<int>(window, windowFlags)) return {};
        if (kind == 0x0e)
            dialog = confirm(DialogKind::WorldDeleteTrees, 0x9a89, "Delete all trees",
                             0x1b8, "Do you want to remove all trees?");
        else
            dialog = confirm(DialogKind::WorldFillTrees, 0x9a8a, "Fill map with trees",
                             0x9a9e, "Fill map with trees?");
        break;
    case 0x13:
        if (family != 4 || locale != 0xea8b || read<int>(window, windowFlags)) return {};
        dialog = makeDialog(game, DialogKind::WorldCutPrices, "Cut all prices",
                            loc(host, locale, "Do you want to cut all prices by 100?"),
                            "Cut prices", {}, loc(host, cancelLabel, "Cancel"));
        break;
    case 1:
    case 0x23: {
        const int locale = read<int>(window, windowLocale);
        const bool longText = kind == 0x23;
        const auto* text = reinterpret_cast<const wchar_t*>(window + windowBody);
        std::size_t limit = (windowTarget - windowBody) / sizeof(wchar_t) - 1;
        if (longText) {
            if (!readable(host, window, windowLongBody + sizeof(void*))) return {};
            text = read<const wchar_t*>(window, windowLongBody);
            limit = 8192;
        }
        auto body = utf8(wideString(host, text, limit));
        // Stock leaves title-only kind 1 messages in the same inline notice family.
        if (body.empty() && locale <= 0) return {};
        const auto heading = loc(host, locale, "Notice");
        if (body.empty() && locale == downloadingTitle) body = loc(host, 0x9efe, "Downloading workshop items");
        if (longText && body.empty()) return {};
        dialog = makeDialog(game, DialogKind::WorldNotice, heading, std::move(body), "OK");
        break;
    }
    case 4:
        dialog = confirm(DialogKind::WorldQuitMenu, 0x28c, "Quit to menu", 0x28d, "Really quit to menu?");
        break;
    case 0x1f:
        dialog = confirm(DialogKind::WorldQuitDesktop, 0x29c, "Quit to Desktop", 0x29d, "Really quit to desktop?");
        break;
    case 0x10:
        if (family != 4 || locale || read<int>(window, windowFlags) || read<int>(game, 0xc6fc) < 0) return {};
        dialog = confirm(DialogKind::WorldRulesReload, 0x2fe, "Change settings?", 0x300,
                         "Some changes require you to reload your game. Continue?");
        dialog.accept = "Apply and reload";
        break;
    case 6:
        if (static_cast<unsigned>(read<int>(game, saveMode)) > 1) return {};
        dialog = confirm(DialogKind::WorldOverwrite, 0x28a, "Save", 0x28e, "Overwrite the original save?");
        break;
    case 0xb:
        dialog = confirm(DialogKind::WorldSaveVersion, 0x16d, "Save version increased!", 0x16c, "Overwrite this save?");
        dialog.accept = loc(host, 0x28a, "Save");
        break;
    case 7:
        if (static_cast<unsigned>(read<int>(game, saveMode)) > 2) return {};
        dialog = confirm(DialogKind::WorldSaveAs, 0x28b, "Save as", 0x28f, "Enter a name for the new save.");
        dialog.accept = loc(host, 0x28a, "Save");
        dialog.initialName = utf8(wideString(host, reinterpret_cast<const wchar_t*>(static_cast<Byte*>(game) + 0x820),
                                             nameLimit));
        break;
    case 0x18: {
        const auto selection = saveSelection(host, game);
        if (!selection.record) return {};
        dialog = deleteDialog(host, game, DialogKind::WorldDelete, selection);
        break;
    }
    case 0x19:
        if (read<int>(window, windowFamily) != 4 || read<int>(window, windowLocale) != 0x365b) return {};
        dialog = confirm(DialogKind::WorldClearNotifications, 0x365b, "Delete all messages",
                         0x365c, "Delete all notification history?");
        break;
    case 0x2b: {
        constexpr Byte open[]{0xc7, 0x44, 0x24, 0x28, 0x2b, 0x00, 0x00, 0x00, 0x89, 0x44, 0x24, 0x20,
                              0xe8, 0x22, 0x39, 0x27, 0x00};
        constexpr Byte close[]{0xc6, 0x05, 0x63, 0xa6, 0x25, 0x00, 0x00, 0xc6, 0x03, 0x01};
        if (read<int>(window, windowFamily) != 4 || read<int>(window, windowLocale) || read<int>(window, windowFlags) ||
            std::memcmp(host->exeBase + 0x4b09bd, open, sizeof open) ||
            std::memcmp(host->exeBase + 0x8448e7, close, sizeof close)) return {};
        dialog = makeDialog(game, DialogKind::WorldLowFundsAdvice, loc(host, 0xe697, "Warning"),
                            loc(host, 0x4c95, "Funds are running low. Open Economy and select Loans to borrow rubles or dollars. Loans accrue interest."),
                            "OK");
        const auto* illustration = read<const Byte*>(game, 0xbe60);
        if (readable(host, illustration, 0x1c)) {
            const auto width = read<unsigned>(illustration, 0x14);
            const auto height = read<unsigned>(illustration, 0x18);
            if (width && height && width <= 16384 && height <= 16384) {
                dialog.illustration = illustration;
                dialog.illustrationAspect = float(width) / float(height);
            }
        }
        break;
    }
    case 0x20: {
        const int continuation = read<int>(window, windowLocale);
        if (static_cast<unsigned>(continuation) > 2) return {};
        dialog = confirm(DialogKind::WorldTerrainBorders, 0xa030, "Border problem", 0xa031,
                         "Current borders cannot be saved. Save with default borders?");
        dialog.accept = loc(host, 0x28a, "Save");
        dialog.selection = continuation;
        break;
    }
    case 0x17: {
        const int flags = read<int>(window, windowFlags);
        const int mode = read<int>(game, saveMode);
        if ((flags != 0 && flags != 4) || static_cast<unsigned>(mode) > 2) return {};
        const bool load = flags == 4;
        dialog = makeDialog(game, DialogKind::WorldSaveBrowser,
                            load ? loc(host, 0x259, "Load game") : loc(host, 0x28b, "Save as"), {},
                            load ? loc(host, 0x267, "Load selected game") : loc(host, 0x271, "Overwrite selected save"),
                            {}, loc(host, cancelLabel, "Cancel"));
        dialog.selection = flags;
        dialog.saveMode = mode;
        dialog.browserRow = read<int>(game, selectedSave);
        dialog.paper = read<const void*>(game, 0x11d8);
        break;
    }
    case 0x15:
    case 0x16:
    case 0x1e: {
        const auto selection = saveSelection(host, game);
        if (!selection.record) return {};
        if (kind == 0x1e && missingCount(host, game)) {
            dialog = missingDialog(host, game, DialogKind::WorldWorkshop, selection.index);
        } else if (kind == 0x16) {
            dialog = confirm(DialogKind::WorldLoad, 0x26e, "Load selected game", 0x26e, "Load selected game?");
            dialog.accept = loc(host, 0x6c0, "Load");
        } else if (kind == 0x15) {
            dialog = confirm(DialogKind::WorldOverwriteSelection, 0x28a, "Save", 0x28e, "Overwrite the selected save?");
        } else return {};
        dialog.selection = selection.index;
        const auto name = utf8(selection.name);
        if (!name.empty()) dialog.body += "\n\n" + name;
        break;
    }
    default:
        return {};
    }
    dialog.window = window;
    return dialog;
}

namespace {

const ScenarioMission* scenarioMissionSelection(const Dialog& dialog)
{
    const auto selected = std::find_if(dialog.scenarioMissions.begin(), dialog.scenarioMissions.end(),
        [](const auto& mission) { return mission.native == input.scenarioMission; });
    return selected == dialog.scenarioMissions.end() ? nullptr : &*selected;
}

void drawScenarioCampaign(const TsmHost* host, const Dialog& dialog)
{
    if (dialog.scenarioMissions.empty()) return;
    if (!scenarioMissionSelection(dialog)) {
        const auto firstAvailable = std::find_if(dialog.scenarioMissions.begin(), dialog.scenarioMissions.end(),
            [](const auto& mission) { return mission.available; });
        input.scenarioMission = firstAvailable == dialog.scenarioMissions.end() ? dialog.scenarioMissions.front().native
                                                                             : firstAvailable->native;
    }
    const float listWidth = ImGui::GetContentRegionAvail().x * .44f;
    if (ImGui::BeginChild("##missions", {listWidth, 0.f})) {
        for (const auto& mission : dialog.scenarioMissions) {
            ImGui::PushID(mission.native);
            const auto icon = managedSprite(host, mission.illustration);
            const float size = ImGui::GetTextLineHeightWithSpacing();
            if (icon.image) {
                ImGui::Image(icon.image, {size, size}, icon.min, icon.max);
                ImGui::SameLine();
            }
            if (ImGui::Selectable(mission.title.c_str(), input.scenarioMission == mission.native, 0, {0, size}))
                input.scenarioMission = mission.native;
            review::nameItem(mission.title.c_str());
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    if (ImGui::BeginChild("##mission details", {0.f, 0.f})) {
        if (const auto* mission = scenarioMissionSelection(dialog)) {
            ImGui::SeparatorText(mission->title.c_str());
            if (!mission->description.empty()) ImGui::TextWrapped("%s", mission->description.c_str());
            const auto displayRows = [](const std::vector<std::string>& rows) {
                for (const auto& row : rows) {
                    ImGui::TextWrapped("%s", row.c_str());
                    review::nameHoverRegion(row.c_str());
                }
            };
            if (!mission->status.empty()) {
                ImGui::Separator();
                ImGui::TextWrapped("%s", mission->status.c_str());
                review::nameHoverRegion(mission->status.c_str());
            }
            displayRows(mission->missingResearch);
            if (!mission->rewards.empty()) {
                ImGui::SeparatorText(loc(host, 0x8aba, "Reward").c_str());
                displayRows(mission->rewards);
            }
            if (!mission->unlocks.empty()) {
                ImGui::SeparatorText("Unlocks");
                displayRows(mission->unlocks);
            }
        }
    }
    ImGui::EndChild();
}

DialogAction drawDialogLayer(const TsmHost* host, const Dialog& dialog, bool textured, bool backdrop)
{
    if (!dialog) return DialogAction::None;
    if (!backdrop && (input.kind != dialog.kind || input.window != dialog.window || input.selection != dialog.selection ||
        input.researchProject != dialog.researchProject)) {
        input = {};
        input.kind = dialog.kind;
        input.window = dialog.window;
        input.selection = dialog.selection;
        input.browserRow = dialog.browserRow;
        input.researchProject = dialog.researchProject;
        input.researchDismissAt = ImGui::GetTime() + 1.0;
        std::snprintf(input.name.data(), input.name.size(), "%s", dialog.initialName.c_str());
    }
    auto action = DialogAction::None;
    const auto& style = ImGui::GetStyle();
    const float scale = style.FontScaleMain;
    const auto area = ImGui::GetIO().DisplaySize;
    const bool browser = dialog.kind == DialogKind::WorldSaveBrowser;
    const bool research = dialog.kind == DialogKind::WorldResearch;
    const bool researchUnlock = dialog.kind == DialogKind::WorldResearchUnlock;
    const bool resources = dialog.kind == DialogKind::WorldResourceBrowser;
    if (researchUnlock) {
        auto parent = dialog;
        parent.kind = DialogKind::WorldResearch;
        parent.title = loc(host, 0x4a67, "Research tree");
        parent.window = dialog.researchParent;
        parent.cancel = std::move(parent.accept);
        parent.accept.clear();
        drawDialogLayer(host, parent, textured, true);
    }
    const bool purchase = dialog.kind == DialogKind::WorldResourcePurchase;
    const bool autosaving = dialog.kind == DialogKind::WorldAutosaveProgress;
    const bool saving = autosaving || dialog.kind == DialogKind::WorldSaveProgress;
    const bool saveResult = dialog.kind == DialogKind::WorldSaveResult;
    const bool notification = dialog.kind == DialogKind::WorldNotificationDetail;
    const bool sellAll = dialog.kind == DialogKind::WorldSellAllVehicles;
    const bool sellVehicle = dialog.kind == DialogKind::WorldSellVehicle;
    const bool discardCargo = dialog.kind == DialogKind::WorldDiscardVehicleCargo;
    const bool discardChanges = dialog.kind == DialogKind::WorldDiscardChanges;
    const bool cargoNotice = dialog.kind == DialogKind::WorldSellAllNotice || dialog.kind == DialogKind::WorldDiscardCargoNotice;
    const bool scenarioBriefing = dialog.kind == DialogKind::WorldScenarioBriefing ||
                                  dialog.kind == DialogKind::WorldCampaignComplete;
    const bool scenarioMap = dialog.kind == DialogKind::WorldScenarioMapPointer;
    const bool scenarioCampaign = dialog.kind == DialogKind::WorldScenarioCampaign;
    const bool wide = browser || research || resources || purchase || scenarioCampaign;
    const float width = std::min(area.x - 24 * scale,
        (wide ? 940 : researchUnlock ? 560 : saving ? 390 : scenarioBriefing ? 760 : scenarioMap ? 420 : 600) * scale);
    const float innerWidth = width - 58 * scale;
    if (innerWidth <= 0) return action;
    const auto illustration = managedSprite(host, dialog.illustration);
    const float preferredImageHeight = (scenarioBriefing ? 330.f : 152.f) * scale;
    const float maxImageWidth = innerWidth * (scenarioBriefing ? .47f : .35f);
    const float imageWidth = illustration.image ? std::min(maxImageWidth, preferredImageHeight * dialog.illustrationAspect) : 0.f;
    const float imageHeight = imageWidth / dialog.illustrationAspect;
    const float textWidth = innerWidth - imageWidth - (imageWidth > 0 ? style.ItemSpacing.x : 0.f);
    const auto textSize = ImGui::CalcTextSize(dialog.body.c_str(), nullptr, false, textWidth);
    const bool editCaption = dialog.kind == DialogKind::WorldBuildingCaption;
    const bool editRename = dialog.kind == DialogKind::WorldRenameObject;
    const bool editName = dialog.kind == DialogKind::WorldSaveAs || editCaption || editRename;
    const float content = std::max(textSize.y, imageHeight) + (editName ? 40 * scale : 0) + (!input.error.empty() ? 36 * scale : 0);
    const float minimumHeight = (saving ? 125 : 190) * scale;
    const float wantedHeight = saving ? content + (dialog.body.empty() ? 116 : 136) * scale
                                      : content + 155 * scale;
    const float height = std::clamp(wide ? 535 * scale : researchUnlock || notification ? 480 * scale : wantedHeight,
                                   minimumHeight,
                                   std::max(minimumHeight, area.y - 24 * scale));
    ImVec2 pos{(area.x - width) / 2, (area.y - height) / 2};
    if (researchUnlock) {
        const float x = read<float>(dialog.window, 0), y = read<float>(dialog.window, 4);
        if (std::isfinite(x) && std::isfinite(y)) {
            pos.x = std::clamp(x, 0.f, std::max(0.f, area.x - width));
            pos.y = std::clamp(y, 0.f, std::max(0.f, area.y - height));
        }
    }
    if (scenarioMap) {
        pos = {std::clamp(dialog.scenarioAnchorX * area.x - width * .5f, 0.f, std::max(0.f, area.x - width)),
               std::clamp(dialog.scenarioAnchorY * area.y - height * .5f, 0.f, std::max(0.f, area.y - height))};
    }
    const auto paper = textured ? managedSprite(host, dialog.paper) : Sprite{};
    if (!researchUnlock && !scenarioMap && !scenarioBriefing)
        ImGui::GetBackgroundDrawList()->AddRectFilled({0, 0}, area, IM_COL32(0, 0, 0, 112));
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize({width, height});
    if (!backdrop) ImGui::SetNextWindowFocus();
    const auto options = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNavFocus |
                         (backdrop ? ImGuiWindowFlags_NoInputs : 0);
    ImGui::Begin(researchUnlock ? "Research unlock card" : "##republic-dialog", nullptr,
                 options | (paper.image ? ImGuiWindowFlags_NoBackground : 0));
    auto* draw = ImGui::GetWindowDrawList();
    if (paper.image && browser) drawBrowserPaper(paper, pos, {width, height}, scale);
    else if (paper.image) drawPaper(paper, pos, {width, height}, scale);
    else draw->AddRectFilled(pos, {pos.x + width, pos.y + 66 * scale}, IM_COL32(121, 61, 43, 255), style.WindowRounding);
    ImGui::SetCursorPos({22 * scale, 32 * scale});
    ImGui::PushFont(headingFont(), 20);
    ImGui::TextColored({.985f, .921f, .79f, 1}, "%s", dialog.title.c_str());
    ImGui::PopFont();
    if (scenarioMap || scenarioBriefing) {
        ImGui::SetCursorPos({width - 51 * scale, 25 * scale});
        if (ImGui::Button("×##scenario close", {30 * scale, 30 * scale})) action = DialogAction::Cancel;
        review::nameItem("Close scenario briefing");
    }
    ImGui::SetCursorPos({28 * scale, 78 * scale});
    if (browser) {
        action = drawBrowser(host, dialog, height, scale);
        ImGui::End();
        return action;
    }
    if (saving) {
        if (!dialog.body.empty()) {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerWidth);
            ImGui::TextUnformatted(dialog.body.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::ProgressBar(-static_cast<float>(ImGui::GetTime()), {innerWidth, 14 * scale}, "");
        review::nameHoverRegion(autosaving ? "Autosave progress" : "Save progress");
        ImGui::End();
        return action;
    }
    if (backdrop) ImGui::BeginDisabled();
    const auto bodyFlags = resources ? ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse : 0;
    if (notification) ImGui::PushID(dialog.notification);
    ImGui::BeginChild("##body", {innerWidth, height - 138 * scale}, 0, bodyFlags);
    if (notification) drawNotificationDetail(host, const_cast<Byte*>(host->exeBase) + gameRva, dialog.notification);
    if (scenarioCampaign) drawScenarioCampaign(host, dialog);
    if (research) drawResearchTree(host, const_cast<Byte*>(host->exeBase) + gameRva, dialog.window);
    if (resources && !drawResourceBrowser(host, const_cast<Byte*>(host->exeBase) + gameRva, dialog.window))
        ImGui::TextDisabled("Resource catalogue unavailable");
    if (researchUnlock) {
        input.unlockLink = drawResearchUnlockCard(host, const_cast<Byte*>(host->exeBase) + gameRva, dialog.researchProject);
        if (input.unlockLink) action = DialogAction::Accept;
    }
    if (purchase && drawResourcePurchase(host, const_cast<Byte*>(host->exeBase) + gameRva, dialog.window))
        action = DialogAction::Accept;
    if (imageWidth > 0) {
        ImGui::Image(illustration.image, {imageWidth, imageHeight}, illustration.min, illustration.max);
        ImGui::SameLine();
    }
    ImGui::PushTextWrapPos(0);
    if (!resources && !scenarioCampaign && !notification) {
        ImGui::TextUnformatted(dialog.body.c_str());
        if (dialog.kind == DialogKind::WorldRailCoupling || sellAll || sellVehicle || discardCargo ||
            discardChanges || cargoNotice || saveResult || editRename || scenarioBriefing)
            review::nameHoverRegion(dialog.body.c_str());
    }
    if (editName) {
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputText("##save-name", input.name.data(), input.name.size(), ImGuiInputTextFlags_EnterReturnsTrue))
            action = DialogAction::Accept;
        review::nameItem(editRename ? "Object name" : editCaption ? "Building caption" : "Save name");
    }
    if (!input.error.empty()) {
        ImGui::TextColored({.66f, .18f, .13f, 1.f}, "%s", input.error.c_str());
        if (dialog.kind == DialogKind::WorldSaveAs || dialog.kind == DialogKind::WorldSaveBrowser || editRename)
            review::nameHoverRegion(input.error.c_str());
    }
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
    if (notification) ImGui::PopID();
    const int buttons = !dialog.cancel.empty() + !dialog.proceed.empty() + !dialog.accept.empty();
    if (scenarioMap) {
        ImGui::SetCursorPos({28 * scale, height - 50 * scale});
        ImGui::BeginDisabled(dialog.selection == 0);
        if (ImGui::Button("Previous")) action = DialogAction::Previous;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::Text("%d / %d", dialog.selection + 1, dialog.scenarioPageCount);
        review::nameHoverRegion(("Page " + std::to_string(dialog.selection + 1) + " of " +
                                 std::to_string(dialog.scenarioPageCount)).c_str());
        ImGui::SameLine();
        if (ImGui::Button(dialog.proceed.empty() ? dialog.accept.c_str() : dialog.proceed.c_str()))
            action = dialog.proceed.empty() ? DialogAction::Accept : DialogAction::Continue;
    } else if (scenarioCampaign) {
        ImGui::SetCursorPos({28 * scale, height - 50 * scale});
        if (ImGui::Button(dialog.cancel.c_str(), {115 * scale, 32 * scale})) action = DialogAction::Cancel;
        review::nameItem("Close campaign scenarios");
        ImGui::SameLine();
        const auto* mission = scenarioMissionSelection(dialog);
        ImGui::BeginDisabled(!mission || !mission->available);
        if (ImGui::Button(dialog.accept.c_str(), {145 * scale, 32 * scale})) action = DialogAction::Accept;
        review::nameItem(dialog.accept.c_str());
        ImGui::EndDisabled();
    } else if (scenarioBriefing) {
        ImGui::SetCursorPos({width - 103 * scale, height - 50 * scale});
        if (ImGui::Button(dialog.accept.c_str(), {75 * scale, 32 * scale})) action = DialogAction::Accept;
    } else if (buttons) {
        ImGui::SetCursorPos({28 * scale, height - 50 * scale});
        const float buttonWidth = (innerWidth - style.ItemSpacing.x * static_cast<float>(buttons - 1)) / buttons;
        const auto button = [&](const std::string& label, DialogAction choice) {
            if (label.empty()) return;
            const auto caption = notification && choice == DialogAction::Accept
                ? label.substr(0, label.find_first_of("\r\n")) : label;
            if (ImGui::Button(caption.c_str(), {buttonWidth, 32 * scale})) action = choice;
            if (sellAll || sellVehicle || discardCargo || discardChanges || cargoNotice || saveResult ||
                notification || editRename)
                review::nameItem(label.c_str());
            if (caption != label && ImGui::IsItemHovered()) live_ui::tooltip("%s", label.c_str());
            ImGui::SameLine();
        };
        button(dialog.cancel, DialogAction::Cancel);
        button(dialog.proceed, DialogAction::Continue);
        button(dialog.accept, DialogAction::Accept);
        ImGui::NewLine();
    }
    if (backdrop) {
        ImGui::EndDisabled();
        ImGui::End();
        return DialogAction::None;
    }
    if ((sellAll || sellVehicle || discardCargo || discardChanges) &&
        (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)))
        action = DialogAction::Accept;
    if (notification && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) action = DialogAction::Accept;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        if (!dialog.cancel.empty()) action = DialogAction::Cancel;
        else if (!dialog.accept.empty() && dialog.proceed.empty()) action = DialogAction::Accept;
    }
    if (researchUnlock && action == DialogAction::None) {
        const double now = ImGui::GetTime();
        // A pressed row owns ImGui's active ID until release. Use the card bounds for outside clicks.
        const auto mouse = ImGui::GetIO().MousePos;
        const bool inside = mouse.x >= pos.x && mouse.y >= pos.y &&
                            mouse.x < pos.x + width && mouse.y < pos.y + height;
        if (inside) input.researchDismissAt = now + 1.0;
        else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || now >= input.researchDismissAt)
            action = DialogAction::Cancel;
    }
    ImGui::End();
    return action;
}

} // namespace

DialogAction drawDialog(const TsmHost* host, const Dialog& dialog, bool textured)
{
    return drawDialogLayer(host, dialog, textured, false);
}

bool buildingEditorQuitAvailable(const TsmHost* host)
{
    constexpr Byte editorExit[]{0x48,0x8b,0x8b,0xa8,0xd4,0x00,0x00,0xe8,0x10,0xe4,0xcb,0xff,
        0x80,0x3d,0x2f,0xed,0x19,0x00,0x00,0xc6,0x07,0x01,0x74,0x09,0xc6,0x05,0x3d,0xd1,0x19,0x00,0x01};
    return host && host->exeBase && host->exeSize == 0xae9000 &&
           std::memcmp(host->exeBase + 0x83ef34, editorExit, sizeof editorExit) == 0;
}

bool finishBuildingEditorQuit(const TsmHost* host, void* game, bool accept)
{
    if (!matchesGame(host, game) || !buildingEditorQuitAvailable(host) ||
        !read<Byte>(host->exeBase, 0x9ddc76) || read<Byte>(host->exeBase, loadedWorldRva) || native::frontWindow(game))
        return false;
    sound(host, game, accept ? "gui_confirm" : "gui_cancel");
    if (accept) quitWorld(host, game, false);
    write(game, mouseDelay, -0.5f);
    return true;
}

bool applyDialog(const TsmHost* host, void* game, const Dialog& dialog, DialogAction action)
{
    if (!dialog || (action == DialogAction::None && dialog.kind != DialogKind::WorldSaveProgress &&
                    dialog.kind != DialogKind::WorldAutosaveProgress)) return false;
    const auto current = dialog.window ? readWorldDialog(host, game) : readTitleDialog(host, game);
    if (dialog.kind == DialogKind::WorldResearchUnlock) {
        if (current.kind != dialog.kind || current.window != dialog.window || current.researchParent != dialog.researchParent ||
            current.researchProject != dialog.researchProject ||
            input.window != current.window || input.researchProject != current.researchProject ||
            (action != DialogAction::Accept && action != DialogAction::Cancel)) return false;
        const auto* link = action == DialogAction::Accept ? input.unlockLink : nullptr;
        if (!finishResearchUnlockCard(host, game, current.window, current.researchParent, current.researchProject,
                                      action == DialogAction::Accept, link)) return false;
        if (link) closeWindow(game, current.researchParent);
        input = {};
        return true;
    }
    if (current.kind != dialog.kind || current.window != dialog.window || current.selection != dialog.selection ||
        current.saveMode != dialog.saveMode || current.notification != dialog.notification ||
        (action == DialogAction::Accept && current.accept.empty() && current.kind != DialogKind::WorldResourcePurchase) ||
        (action == DialogAction::Continue && current.proceed.empty()) ||
        (action == DialogAction::Cancel && current.cancel.empty())) return false;
    const bool handled = dialog.window ? worldAction(host, game, current, action) : titleAction(host, game, current, action);
    if (handled && current.kind != DialogKind::TitleDlc) input = {};
    return handled;
}

bool requestTreeConfirmation(const TsmHost* host, void* game, bool fill)
{
    return matchesGame(host, game) && read<Byte>(game, 0x10c0) &&
           openWindow(host, game, fill ? 0x14 : 0x0e, fill ? 0x9a9e : 0x1b8);
}

bool buildingCanRequestSellAll(const TsmHost* host, const void* game, const void* window, const void* building)
{
    constexpr Byte progressCode[]{0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0xca, 0x4c, 0x8b, 0xd1, 0x48, 0x85, 0xd2};
    if (!matchesGame(host, game) || !readable(host, building, 0xc80) || !readable(host, window, windowFamily + sizeof(int)) ||
        std::memcmp(host->exeBase + 0x1c2d80, progressCode, sizeof progressCode)) return false;
    const auto* definition = read<const void*>(building, 0x318);
    if (definition && (!readable(host, definition, 0x36c) || read<int>(definition, 0x368) == 0x60)) return false;
    const auto roster = nativeRecords(host, building, 0xc70);
    if (!roster.valid) return false;
    if (!roster.count) {
        std::vector<const Byte*> wagons;
        if (!appendOfficeWagons(host, static_cast<const Byte*>(building), wagons) || wagons.empty()) return false;
    }
    if (read<float>(building, 0x604) >= 1.f && read<int>(window, windowKind) != 0x21) return true;
    const auto progress = reinterpret_cast<float (*)(const void*, const void*)>(host->exeBase + 0x1c2d80);
    return progress(game, building) >= 1.f;
}

bool requestSellAllVehicles(const TsmHost* host, void* game, const void* window)
{
    if (!matchesGame(host, game) || !read<Byte>(host->exeBase, loadedWorldRva) ||
        read<Byte>(host->exeBase, pendingLoadRva) || read<const void*>(game, 0xd4c8) ||
        !readable(host, window, windowFamily + sizeof(int)) || read<Byte>(window, 0) ||
        native::frontWindow(game) != window || !saleAllocatorAvailable(host)) return false;
    const auto* target = read<const Byte*>(window, windowTarget);
    const auto family = read<int>(window, windowFamily);
    const auto kind = read<int>(window, windowKind);
    if (!liveSaleTarget(host, game, target, family) || read<int>(window, windowFlags) ||
        (kind && (family != 0 || kind != 0x21))) return false;
    if (family == 0) {
        if (!buildingCanRequestSellAll(host, game, window, target)) return false;
        if (read<int>(game, 0x13230) >= 0)
            return openWindow(host, game, 1, 0x983e, nullptr, nullptr, 4, window);
    }
    return openWindow(host, game, sellAllKind, sellAllPrompt, nullptr, target, family, window);
}

bool vehicleCanDiscardCargo(const TsmHost* host, const void* game, const void* selected)
{
    if (!matchesGame(host, game)) return false;
    const auto* vehicle = static_cast<const Byte*>(selected);
    const auto cargo = readVehicleCargo(host, game, vehicle);
    if (cargo.consist.empty()) return false;
    constexpr Byte regularCode[]{0x40, 0x57, 0x48, 0xc7, 0x02, 0, 0, 0, 0, 0x49, 0x8b, 0xf8};
    constexpr Byte wasteCode[]{0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x38};
    constexpr Byte modelCode[]{0x40, 0x56, 0x57, 0x41, 0x57, 0x48, 0x83, 0xec, 0x10};
    constexpr Byte capacityCode[]{0x4c, 0x8b, 0xdc, 0x48, 0x83, 0xec, 0x28, 0x48, 0x8b, 0x81, 0xa8, 0x03};
    if (std::memcmp(host->exeBase + 0x1b0db0, regularCode, sizeof regularCode) ||
        std::memcmp(host->exeBase + 0x1b0b90, wasteCode, sizeof wasteCode) ||
        std::memcmp(host->exeBase + 0x418830, modelCode, sizeof modelCode) ||
        std::memcmp(host->exeBase + 0x6f40d0, capacityCode, sizeof capacityCode) ||
        std::memcmp(host->exeBase + 0x6f4280, capacityCode, sizeof capacityCode)) return false;
    const auto* definition = read<const void*>(vehicle, 0x1748);
    const auto* home = read<const void*>(vehicle, 0x4f8);
    const auto* homeDefinition = readable(host, home, 0x320) ? read<const void*>(home, 0x318) : nullptr;
    const int homeType = readable(host, homeDefinition, 0x36c) ? read<int>(homeDefinition, 0x368) : -1;
    for (const auto* unit : cargo.consist) {
        const auto resources = nativeRecords(host, unit, 0x3b8, 0x10);
        if (!resources.valid) return false;
        const bool waste = read<int>(read<const void*>(unit, 0x1748), 0x8650) == 0x11;
        for (std::size_t i = 0; i < resources.count; ++i) {
            const auto* resource = read<const void*>(resources.first, i * 0x10);
            if ((waste || resource) && !readable(host, resource, 0x68)) return false;
        }
    }

    // The stock button is shown for a positive total in the vehicle cargo value display.
    float total = 0.f;
    using Quote = float* (*)(const void*, float*, const void*);
    if (homeType != 0x6c) {
        const auto supplemental = nativeRecords(host, vehicle, 0x458, 0x10);
        if (!supplemental.valid) return false;
        for (std::size_t i = 0; i < supplemental.count; ++i) {
            const auto* row = supplemental.first + i * 0x10;
            const auto* resource = read<const void*>(row, 0);
            const float amount = read<float>(row, 8);
            if (!(amount > .001f) || !resource ||
                (resource != read<const void*>(game, 0xc428) && resource != read<const void*>(game, 0xc430))) continue;
            if (!readable(host, resource, 0x68)) return false;
            const bool water = read<int>(definition, 0x8650) == 0xf;
            const auto fill = reinterpret_cast<float (*)(const void*)>(host->exeBase + (water ? 0x6f40d0 : 0x6f4280));
            const float ratio = fill(vehicle);
            const float factor = water ? std::clamp((ratio - .9f) / .100000024f, 0.f, 1.f)
                                      : std::clamp((1.f - ratio) * 2.f, 0.f, 2.f);
            total += amount * read<float>(resource, 0x64) * factor;
        }
        float quote[2]{};
        reinterpret_cast<Quote>(host->exeBase + 0x1b0db0)(game, quote, vehicle);
        total += quote[0];
    }

    std::vector<const Byte*> loads;
    if (read<int>(vehicle, 0x182c) < 1 || (homeType == 0x34 && read<int>(definition, 0x2b8) == 3)) {
        const auto registered = nativeRecords(host, game, 0x128c8, sizeof(void*), 1'000'000);
        for (const auto* unit : cargo.consist) {
            const int state = read<int>(unit, 0x182c);
            if (unit != vehicle && state != 0) {
                if (state > 0) loads.push_back(unit);
                continue;
            }
            const auto carried = nativeRecords(host, unit, 0x488);
            if (!carried.valid) return false;
            for (std::size_t i = 0; i < carried.count; ++i) {
                const auto* load = carried.pointer(i);
                if (!readable(host, load, 0x1bc4) || !registered.contains(load)) return false;
                loads.push_back(load);
            }
        }
        if (loads.empty() && read<const void*>(vehicle, 0x4a0)) loads.push_back(vehicle);
    }
    for (const auto* load : loads) {
        const auto* model = read<const void*>(load, 0x1748);
        if (!readable(host, model, 0x8678)) return false;
        if (read<int>(model, 0x2b8) == 9) {
            const auto materials = nativeRecords(host, load, 0x3b8, 0x10);
            if (!materials.valid) return false;
            for (std::size_t i = 0; i < materials.count; ++i) {
                const auto* row = materials.first + i * 0x10;
                const float amount = read<float>(row, 8);
                if (!(amount > .001f)) continue;
                const auto* resource = read<const void*>(row, 0);
                if (!readable(host, resource, 0x68)) return false;
                total += amount * read<float>(resource, 0x64);
            }
        } else if (read<int>(load, 0x182c) != 0) {
            const auto quote = reinterpret_cast<double (*)(const void*, const void*, bool, bool, bool, bool)>(
                host->exeBase + 0x418830);
            total += static_cast<float>(quote(game, model, false, true, false, false));
        }
    }
    float waste[2]{};
    reinterpret_cast<Quote>(host->exeBase + 0x1b0b90)(game, waste, vehicle);
    return std::isfinite(total + waste[0]) && total + waste[0] > 0.f;
}

bool requestDiscardVehicleCargo(const TsmHost* host, void* game, const void* window)
{
    if (!matchesGame(host, game) || !read<Byte>(host->exeBase, loadedWorldRva) ||
        read<Byte>(host->exeBase, pendingLoadRva) || read<const void*>(game, 0xd4c8) ||
        !readable(host, window, windowFamily + sizeof(int)) || read<Byte>(window, 0) ||
        native::frontWindow(game) != window || !saleAllocatorAvailable(host) ||
        read<int>(window, windowKind) || read<int>(window, windowFlags) || read<int>(window, windowFamily) != 1) return false;
    const auto* vehicle = read<const void*>(window, windowTarget);
    if (!vehicleCanDiscardCargo(host, game, vehicle)) return false;
    if (!openWindow(host, game, discardCargoKind, discardCargoPrompt, nullptr, vehicle, 1, window)) return false;
    sound(host, game, "gui_click");
    return true;
}

bool requestObjectRename(const TsmHost* host, void* game, const void* window)
{
    if (!matchesGame(host, game) || !read<Byte>(host->exeBase, loadedWorldRva) ||
        read<Byte>(host->exeBase, pendingLoadRva) || read<const void*>(game, 0xd4c8) ||
        !readable(host, window, windowFamily + sizeof(int)) || read<Byte>(window, 0) ||
        native::frontWindow(game) != window || !saleAllocatorAvailable(host) || !renameObjectAvailable(host) ||
        read<int>(window, windowKind) || read<int>(window, windowFlags)) return false;
    const int family = read<int>(window, windowFamily);
    const auto* target = read<const Byte*>(window, windowTarget);
    int limit = 0;
    int locale = 0x162;
    if (family == 1) {
        if (!readable(host, target, 0x1bc4) ||
            !nativeRecords(host, game, 0x128c8, sizeof(void*), 1'000'000).contains(target)) return false;
        limit = 0x40;
    } else if (family == 3) {
        if (!nativeRecords(host, game, 0x103e8, sizeof(void*), 65'536).contains(target) ||
            !readable(host, target, 0x10 + 0x20 * sizeof(wchar_t))) return false;
        limit = 0x20;
        locale = 0x6d9;
    } else if (family == 8) {
        if (!liveSaleTarget(host, game, target, 8)) return false;
        limit = 0x80;
    } else {
        return false;
    }
    auto* opened = openWindow(host, game, renameObjectKind, locale, nullptr, target, family, window);
    if (!opened || !readable(host, opened, windowRenameLimit + sizeof(int))) return false;
    write(opened, windowRenameLimit, limit);
    sound(host, game, "gui_click");
    return true;
}

} // namespace live_ui
