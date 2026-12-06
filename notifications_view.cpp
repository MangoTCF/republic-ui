#include "notifications_view.h"
#include "compact_widgets.h"

#include "imgui.h"
#include "native_actions.h"
#include "native_render.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace live_ui {
namespace {

using Byte = unsigned char;
constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t worldLoadedRva = 0x9dec98;
constexpr std::size_t pendingLoadRva = 0x9dec9a;
constexpr std::size_t messagesOffset = 0xd290;
constexpr std::size_t trayOffset = 0xd2a8;
constexpr std::size_t trayModeOffset = 0xd2c0;
constexpr std::size_t trayAgeOffset = 0xd2c4;
constexpr std::size_t trayPageOffset = 0xd2c8;
constexpr std::size_t trayPageSize = 10;
constexpr std::size_t advisorsOffset = 0xcdb0;
constexpr std::size_t advisorStride = 0x28;
constexpr std::size_t messageSize = 0x4340;
constexpr std::size_t bodyOffset = 0x200;
constexpr std::size_t firstLabelOffset = 0x2200;
constexpr std::size_t firstValueOffset = 0x3200;
constexpr std::size_t fieldSize = 0x400;
constexpr std::size_t targetOffset = 0x3600;
constexpr std::size_t positionOffset = 0x4200;
constexpr std::size_t deletedOffset = 0x420c;
constexpr std::size_t dayOffset = 0x4210;
constexpr std::size_t yearOffset = 0x4214;
constexpr std::size_t artworkOffset = 0x421c;
constexpr std::size_t seenOffset = 0x431c;
constexpr std::size_t categoryOffset = 0x4320;
constexpr std::size_t priorityOffset = 0x4324;
constexpr std::size_t tallArtworkOffset = 0x4328;
constexpr std::size_t formatDateRva = 0x353ed0;
constexpr std::size_t openMessageRva = 0x4eadc0;
constexpr std::size_t rebuildTrayRva = 0x4eaeb0;
constexpr std::size_t locateRva = 0x3f67a0;
constexpr std::size_t openWindowRva = 0x7242f0;
constexpr std::size_t releaseMessageRva = 0x890c04;
constexpr std::size_t windowsOffset = 0xcb60;
constexpr std::size_t windowKindOffset = 0x34;
constexpr std::size_t windowLanguageOffset = 0x38;
constexpr std::size_t windowTargetOffset = 0x240;
constexpr std::size_t windowFamilyOffset = 0x248;
constexpr std::size_t windowModeOffset = 0x24c;
constexpr std::size_t mouseDelayOffset = 0xff8;
constexpr int confirmationKind = 0x19;
constexpr int confirmationText = 0x365b;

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

template<std::size_t N> bool bytesAt(const TsmHost* host, std::size_t rva, const Byte (&expected)[N])
{
    return rva < host->exeSize && N <= host->exeSize - rva &&
           std::memcmp(host->exeBase + rva, expected, N) == 0;
}

bool matchesGame(const TsmHost* host, void* game)
{
    if (!host || !host->exeBase || host->exeSize != 0xae9000 || game != host->exeBase + gameRva ||
        !read<Byte>(host->exeBase, worldLoadedRva) || read<std::uint16_t>(host->exeBase, 0) != IMAGE_DOS_SIGNATURE) return false;
    const auto pe = read<std::uint32_t>(host->exeBase, 0x3c);
    if (pe > host->exeSize - 0x58 || read<std::uint32_t>(host->exeBase, pe) != IMAGE_NT_SIGNATURE ||
        read<std::uint16_t>(host->exeBase, pe + 4) != IMAGE_FILE_MACHINE_AMD64 ||
        read<std::uint32_t>(host->exeBase, pe + 8) != 0x6b05a574 ||
        read<std::uint32_t>(host->exeBase, pe + 0x50) != host->exeSize) return false;

    constexpr Byte tableClick[]{0x49, 0x8b, 0x14, 0xfe, 0x48, 0x8b, 0xce, 0xe8, 0x20, 0x56, 0x14, 0x00};
    constexpr Byte tableDate[]{0x49, 0x8b, 0x04, 0xfe, 0x44, 0x8b, 0x80, 0x14, 0x42, 0x00, 0x00, 0x8b, 0x90, 0x10, 0x42, 0x00, 0x00};
    constexpr Byte date[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x56, 0x48, 0x83, 0xec, 0x30};
    constexpr Byte open[]{0x48, 0x83, 0xec, 0x58, 0x4c, 0x8b, 0x81, 0x68, 0xcb, 0x00, 0x00, 0x4c, 0x8b, 0xd1};
    constexpr Byte locate[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x55, 0x56, 0x57, 0x48, 0x8b, 0xec, 0x48, 0x83, 0xec, 0x70};
    return bytesAt(host, 0x3a5794, tableClick) && bytesAt(host, 0x3a5981, tableDate) &&
           bytesAt(host, formatDateRva, date) && bytesAt(host, openMessageRva, open) && bytesAt(host, locateRva, locate);
}

bool matchesClearPath(const TsmHost* host)
{
    constexpr Byte open[]{0x48, 0x8b, 0xc4, 0x44, 0x89, 0x48, 0x20, 0x89, 0x50, 0x10, 0x48, 0x89, 0x48, 0x08};
    constexpr Byte confirmation[]{0xc7, 0x44, 0x24, 0x28, 0x19, 0x00, 0x00, 0x00, 0x44, 0x89, 0x64, 0x24, 0x20,
                                  0x41, 0xb9, 0x04, 0x00, 0x00, 0x00, 0x45, 0x33, 0xc0, 0x41, 0x8d, 0x51, 0xfd,
                                  0x48, 0x8b, 0xce, 0xe8, 0x65, 0xf7, 0x37, 0x00};
    constexpr Byte releaseCall[]{0xba, 0x40, 0x43, 0x00, 0x00, 0xe8, 0x6a, 0xc8, 0x05, 0x00};
    constexpr Byte releaseThunk[]{0xe9, 0x17, 0x01, 0x00, 0x00};
    constexpr Byte deallocate[]{0xe9, 0xbd, 0x13, 0x00, 0x00};
    constexpr Byte freeImport[]{0xff, 0x25, 0xc0, 0x0c, 0x02, 0x00};
    constexpr Byte rebuildCall[]{0x48, 0x89, 0x83, 0x98, 0xd2, 0x00, 0x00, 0xe8, 0xda, 0x6a, 0xcb, 0xff};
    constexpr Byte rebuild[]{0x48, 0x8d, 0x99, 0xa8, 0xd2, 0x00, 0x00, 0x33, 0xed, 0x48, 0x8b, 0x03,
                             0x48, 0x8b, 0xf1, 0x48, 0x89, 0x43, 0x08};
    return bytesAt(host, openWindowRva, open) && bytesAt(host, 0x3a4b69, confirmation) &&
           bytesAt(host, 0x834390, releaseCall) && bytesAt(host, releaseMessageRva, releaseThunk) &&
           bytesAt(host, 0x890d20, deallocate) && bytesAt(host, 0x8920e2, freeImport) &&
           bytesAt(host, 0x8343ca, rebuildCall) && bytesAt(host, rebuildTrayRva + 0xf, rebuild);
}

bool clearAvailable(const TsmHost* host, void* game)
{
    return !read<Byte>(host->exeBase, pendingLoadRva) && !read<Byte>(game, 0x10c0) &&
           !read<const void*>(game, 0xd4c8) && matchesClearPath(host);
}

struct History {
    const Byte* first{};
    std::size_t count{};
};

bool history(void* game, History& result, std::size_t offset = messagesOffset, std::size_t limit = 65536)
{
    const auto first = read<std::uintptr_t>(game, offset);
    const auto end = read<std::uintptr_t>(game, offset + sizeof(void*));
    if (end == first) return true;
    if (!first || end < first || (end - first) % sizeof(void*) || (end - first) / sizeof(void*) > limit) return false;
    const auto* data = reinterpret_cast<const Byte*>(first);
    if (!accessible(data, end - first)) return false;
    result = {data, (end - first) / sizeof(void*)};
    return true;
}

bool worldWindows(void* game, History& windows)
{
    if (!history(game, windows, windowsOffset, 4096)) return false;
    for (std::size_t i = 0; i < windows.count; ++i) {
        const auto* window = read<const Byte*>(windows.first, i * sizeof(void*));
        if (!accessible(window, windowFamilyOffset + sizeof(int))) return false;
    }
    return true;
}

bool hasMessage(const History& messages, const Byte* message)
{
    for (std::size_t i = 0; i < messages.count; ++i) {
        if (read<const Byte*>(messages.first, i * sizeof(void*)) == message) return true;
    }
    return false;
}

struct Row {
    Byte* message{};
    int day{};
    int year{};
    int priority{};
    bool seen{};

    const wchar_t* title() const { return reinterpret_cast<const wchar_t*>(message); }
    const wchar_t* target() const { return reinterpret_cast<const wchar_t*>(message + targetOffset); }
};

std::string utf8(const wchar_t* text, int limit)
{
    int length = 0;
    while (length < limit && text[length]) ++length;
    if (!length) return {};
    const auto size = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, length, result.data(), size, nullptr, nullptr);
    return result;
}

std::string notificationText(const TsmHost* host, int id, const char* fallback = "")
{
    using Translate = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Translate>(host->exeBase, 0x8b1930);
    const auto* label = lookup && id > 0 ? lookup(host->exeBase + 0x9e15a0, id) : nullptr;
    auto text = accessible(label, 128 * sizeof(wchar_t)) ? utf8(label, 128) : std::string{};
    return text.empty() ? fallback : text;
}

std::string clearLabel(const TsmHost* host)
{
    return notificationText(host, confirmationText, "Delete all messages");
}

std::string stockDate(const TsmHost* host, void* game, const Row& row)
{
    if (row.day < -1 || row.day >= 365 || (row.day >= 0 && (row.year < 0 || row.year > 9999))) return {};
    using FormatDate = const wchar_t* (*)(void*, int, int);
    const auto* formatted = reinterpret_cast<FormatDate>(host->exeBase + formatDateRva)(game, row.day, row.year);
    return accessible(formatted, 128 * sizeof(wchar_t)) ? utf8(formatted, 128) : std::string{};
}

bool hasLocation(const Byte* message)
{
    const auto point = read<std::array<float, 3>>(message, positionOffset);
    return std::all_of(point.begin(), point.end(), [](float value) { return std::isfinite(value); }) &&
           std::any_of(point.begin(), point.end(), [](float value) { return value != 0.0f; });
}

struct PageState {
    const Byte* vector = nullptr;
    Byte* selection = nullptr;
    int priority = 0;
    bool unreadOnly = false;
} state;

enum class TrayAction { None, Read, Locate, Open, Dismiss, Expand, Minimize, Newer, Older };
struct TrayRequest {
    Byte* message;
    TrayAction action;
} trayRequest{};
struct ClearRequest {
    void* game{};
    ImGuiContext* gui{};
    int frame{};
} clearRequest;

constexpr const char* priorities[]{"Yellow", "Red", "Green", "Blue"};
constexpr const char* popupSettings[]{"MESSAGE_POPUP_YELLOW", "MESSAGE_POPUP_RED", "MESSAGE_POPUP_GREEN", "MESSAGE_POPUP_BLUE"};
constexpr const char* prioritySection = "Notification priorities";
std::string priorityFile;
std::unordered_map<std::uint64_t, int> priorityOverrides;

std::uint64_t messageType(const Byte* message)
{
    // Stock messages store the localized event heading, category, and target separately.
    auto key = std::uint64_t{14695981039346656037ull} ^ unsigned(read<int>(message, categoryOffset));
    for (std::size_t i = 0; i < 256; ++i) {
        const auto character = read<std::uint16_t>(message, i * sizeof(std::uint16_t));
        if (!character) break;
        key = (key ^ character) * 1099511628211ull;
    }
    return key;
}

void loadPriorities()
{
    static bool loaded = false;
    if (loaded || priorityFile.empty()) return;
    loaded = true;
    std::vector<char> values(65536);
    GetPrivateProfileSectionA(prioritySection, values.data(), DWORD(values.size()), priorityFile.c_str());
    for (auto* entry = values.data(); *entry; entry += std::strlen(entry) + 1) {
        if (std::strlen(entry) != 18 || entry[16] != '=' || entry[17] < '0' || entry[17] > '3') continue;
        std::uint64_t key{};
        const auto result = std::from_chars(entry, entry + 16, key, 16);
        if (result.ptr == entry + 16) priorityOverrides.emplace(key, entry[17] - '0');
    }
}

int priority(const Byte* message)
{
    if (!priorityOverrides.empty()) {
        const auto custom = priorityOverrides.find(messageType(message));
        if (custom != priorityOverrides.end()) return custom->second;
    }
    return read<int>(message, priorityOffset);
}

void editPriority(const Row& row)
{
    if (priorityFile.empty()) return;
    const auto key = messageType(row.message);
    const auto existing = priorityOverrides.find(key);
    const int selected = existing == priorityOverrides.end() ? -1 : existing->second;
    const auto title = selected < 0 ? "Game default" : priorities[selected];
    const bool open = live_ui::beginCombo("Message type priority", title);
    review::nameItem("Message type priority");
    if (!open) return;
    char name[17]{};
    std::snprintf(name, sizeof name, "%016llx", static_cast<unsigned long long>(key));
    if (ImGui::Selectable("Game default", selected < 0) &&
        WritePrivateProfileStringA(prioritySection, name, nullptr, priorityFile.c_str()))
        priorityOverrides.erase(key);
    for (int i = 0; i < int(std::size(priorities)); ++i) {
        if (!ImGui::Selectable(priorities[i], selected == i)) continue;
        const char value[]{char('0' + i), 0};
        if (WritePrivateProfileStringA(prioritySection, name, value, priorityFile.c_str()))
            priorityOverrides[key] = i;
    }
    ImGui::EndCombo();
}

Sprite messageIcon(const TsmHost* host, const void* game, int color, bool seen)
{
    return color >= 0 && color < int(std::size(priorities))
        ? managedSprite(host, read<const void*>(game, 0xd208 + std::size_t(color) * 0x10 + (seen ? 0 : 8)))
        : Sprite{};
}

const Byte* messageAdvisor(const void* game, const Byte* message)
{
    const int advisor = read<int>(message, categoryOffset);
    if (advisor <= 0) return {};
    const auto first = read<std::uintptr_t>(game, advisorsOffset);
    const auto end = read<std::uintptr_t>(game, advisorsOffset + sizeof(void*));
    if (!first || end < first || (end - first) % advisorStride ||
        (end - first) / advisorStride > 64 || static_cast<std::size_t>(advisor) > (end - first) / advisorStride)
        return {};
    auto* entry = reinterpret_cast<const Byte*>(first) + static_cast<std::size_t>(advisor - 1) * advisorStride;
    return accessible(entry, advisorStride) ? entry : nullptr;
}

Sprite advisorPortrait(const TsmHost* host, const void* game, const Byte* message)
{
    return gameSprite(host, messageAdvisor(game, message), 0);
}

Sprite messageArtwork(const TsmHost* host, const Byte* message)
{
    const auto* path = reinterpret_cast<const char*>(message + artworkOffset);
    const auto* end = static_cast<const char*>(std::memchr(path, 0, seenOffset - artworkOffset));
    return end ? stockArtworkSprite(host, {path, static_cast<std::size_t>(end - path)}) : Sprite{};
}

// Artwork selected by the stock tray and message-detail renderers.
enum class MessageArt : std::size_t {
    Previous = 0xb4b0, Next = 0xb4a8, Delete = 0xb748, Locate = 0xb418, Inspect = 0xb410, Minimize = 0xb370,
};

float messageButtonSize()
{
    return std::max(ImGui::GetFrameHeight(), ImGui::GetFontSize() * 1.4f);
}

bool messageButton(const TsmHost* host, const void* game, const char* label, MessageArt art)
{
    return framedIconButton(label, gameSprite(host, game, static_cast<std::size_t>(art)), messageButtonSize());
}

bool imGuiTray(const TsmHost* host, void* game, History& result)
{
    loadPriorities();
    if (priorityOverrides.empty()) return history(game, result, trayOffset);
    History messages;
    if (!history(game, messages)) return false;
    using ReadSetting = int (*)(const void*, const char*);
    const auto readSetting = read<ReadSetting>(host->exeBase, 0x8b10c8);
    if (!readSetting) return history(game, result, trayOffset);
    std::array<bool, std::size(priorities)> enabled{};
    for (std::size_t i = 0; i < enabled.size(); ++i)
        enabled[i] = readSetting(host->exeBase + 0xa07fd0, popupSettings[i]) != 0;
    static std::vector<Byte*> filtered;
    filtered.clear();
    filtered.reserve(messages.count);
    for (std::size_t i = 0; i < messages.count; ++i) {
        auto* message = read<Byte*>(messages.first, i * sizeof(void*));
        if (!accessible(message, messageSize) || read<int>(message, deletedOffset) == 1) continue;
        const int color = priority(message);
        if (color >= 0 && color < int(enabled.size()) && enabled[color]) filtered.push_back(message);
    }
    result = {reinterpret_cast<const Byte*>(filtered.data()), filtered.size()};
    return true;
}

bool removeMessage(const TsmHost* host, void* game, const void* target);

ImVec4 priorityColor(int priority)
{
    constexpr ImVec4 colors[]{{0.62f, 0.43f, 0.07f, 1}, {0.64f, 0.14f, 0.09f, 1},
                              {0.24f, 0.42f, 0.17f, 1}, {0.17f, 0.34f, 0.52f, 1}};
    return priority >= 0 && priority < 4 ? colors[priority] : ImGui::GetStyleColorVec4(ImGuiCol_Text);
}

void rowsTable(const TsmHost* host, void* game, std::vector<Row>& rows)
{
    constexpr auto tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                ImGuiTableFlags_Sortable | ImGuiTableFlags_ScrollY;
    const float minimum = ImGui::GetFrameHeightWithSpacing() * 4;
    const float height = std::clamp(ImGui::GetContentRegionAvail().y * 0.52f, minimum, minimum * 2.0f);
    if (!ImGui::BeginTable("Notification history", 4, tableFlags, {0, height})) return;
    ImGui::TableSetupColumn("Event", ImGuiTableColumnFlags_WidthStretch, 1.8f);
    ImGui::TableSetupColumn("Target", ImGuiTableColumnFlags_WidthStretch, 1.f);
    ImGui::TableSetupColumn("Date", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending |
                                     ImGuiTableColumnFlags_WidthStretch, 1.f);
    ImGui::TableSetupColumn("Priority", ImGuiTableColumnFlags_WidthStretch, .65f);
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();

    if (const auto* sort = ImGui::TableGetSortSpecs(); sort && sort->SpecsCount) {
        const auto& spec = sort->Specs[0];
        std::stable_sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) {
            int order = 0;
            switch (spec.ColumnIndex) {
            case 0: order = _wcsnicmp(a.title(), b.title(), 256); break;
            case 1: order = _wcsnicmp(a.target(), b.target(), 512); break;
            case 2:
                order = (a.year > b.year) - (a.year < b.year);
                if (!order) order = (a.day > b.day) - (a.day < b.day);
                break;
            case 3: order = (a.priority > b.priority) - (a.priority < b.priority); break;
            }
            return spec.SortDirection == ImGuiSortDirection_Descending ? order > 0 : order < 0;
        });
    }

    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const auto& row = rows[i];
            const auto title = utf8(row.title(), 256);
            const auto target = utf8(row.target(), 512);
            const auto date = stockDate(host, game, row);
            ImGui::PushID(row.message);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            const float line = ImGui::GetTextLineHeight();
            const auto position = ImGui::GetCursorScreenPos();
            const bool clicked = ImGui::Selectable("##message", state.selection == row.message,
                ImGuiSelectableFlags_SpanAllColumns, {0, line});
            review::nameItem(title.c_str());
            const auto color = ImGui::GetColorU32(row.seen ? ImGuiCol_TextDisabled : ImGuiCol_Text);
            ImGui::GetWindowDrawList()->AddText(position, color, title.c_str());
            if (clicked) state.selection = row.message;
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(target.empty() ? "—" : target.c_str());
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(date.c_str());
            ImGui::TableSetColumnIndex(3);
            if (row.priority >= 0 && row.priority < 4) ImGui::TextColored(priorityColor(row.priority), "%s", priorities[row.priority]);
            ImGui::PopID();
        }
    }
    ImGui::EndTable();
}

void actOnMessage(const TsmHost* host, void* game, const Row& row, TrayAction action)
{
    if (action == TrayAction::Read && accessible(row.message + seenOffset, sizeof(int), true)) {
        constexpr int seen = 1;
        std::memcpy(row.message + seenOffset, &seen, sizeof seen);
    } else if (action == TrayAction::Locate && hasLocation(row.message)) {
        using Locate = void (*)(void*, Byte*, int);
        reinterpret_cast<Locate>(host->exeBase + locateRva)(game, row.message, 5);
    } else if (action == TrayAction::Open && accessible(row.message + seenOffset, sizeof(int), true)) {
        using Open = void (*)(void*, Byte*);
        reinterpret_cast<Open>(host->exeBase + openMessageRva)(game, row.message);
    }
}

void selectedMessage(const TsmHost* host, void* game, const Row& row)
{
    ImGui::Separator();
    const auto title = utf8(row.title(), 256);
    const auto date = stockDate(host, game, row);
    ImGui::TextUnformatted(title.c_str());
    ImGui::TextDisabled("%s", date.c_str());
    editPriority(row);

    TrayAction action{};
    const bool canMark = accessible(row.message + seenOffset, sizeof(int), true);
    ImGui::BeginDisabled(row.seen || !canMark);
    if (framedIconButton("Mark read", messageIcon(host, game, row.priority, true), messageButtonSize()))
        action = TrayAction::Read;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!hasLocation(row.message));
    if (messageButton(host, game, "Locate", MessageArt::Locate)) action = TrayAction::Locate;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!canMark);
    if (messageButton(host, game, "Open notification details", MessageArt::Inspect)) action = TrayAction::Open;
    ImGui::EndDisabled();
    actOnMessage(host, game, row, action);

    const auto body = utf8(reinterpret_cast<const wchar_t*>(row.message + bodyOffset), 4096);
    if (!body.empty() && ImGui::BeginChild("Message text")) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(body.c_str());
        ImGui::PopTextWrapPos();
    }
    if (!body.empty()) ImGui::EndChild();
}

Row trayRow(const History& tray, std::size_t index)
{
    auto* message = read<Byte*>(tray.first, index * sizeof(void*));
    if (!accessible(message, messageSize) || read<int>(message, deletedOffset) == 1) return {};
    return {message, read<int>(message, dayOffset), read<int>(message, yearOffset),
            priority(message), read<int>(message, seenOffset) == 1};
}

std::size_t trayPage(const void* game, const History& tray)
{
    return tray.count ? std::min(std::size_t(std::max(0, read<int>(game, trayPageOffset))),
                                 (tray.count - 1) / trayPageSize) : 0;
}

void trayMessageButton(const TsmHost* host, void* game, const Row& row, Sprite icon, const char* label, float side)
{
    ImGui::PushID(row.message);
    if (ImGui::InvisibleButton(label, {side, side}, ImGuiButtonFlags_MouseButtonLeft |
                               ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_EnableNav)) {
        const auto action = ImGui::IsMouseReleased(ImGuiMouseButton_Right) ? TrayAction::Dismiss : TrayAction::Open;
        if (trayRequest.action != TrayAction::Dismiss) trayRequest = {row.message, action};
    }
    review::nameItem(label);
    const auto min = ImGui::GetItemRectMin();
    const auto max = ImGui::GetItemRectMax();
    if (icon.image) drawSpriteOverlay(icon, min, max, ImGui::GetColorU32(ImVec4{1, 1, 1, 1}));
    else ImGui::GetWindowDrawList()->AddRectFilled(min, max, ImGui::GetColorU32(priorityColor(row.priority)),
                                                   ImGui::GetStyle().FrameRounding);
    if (ImGui::IsItemHovered() || ImGui::IsItemFocused()) {
        const auto title = utf8(row.title(), 256);
        const auto date = stockDate(host, game, row);
        tooltip("%s\n%s", title.c_str(), date.c_str());
    }
    ImGui::PopID();
}

void drawExpandedTray(const TsmHost* host, void* game, const History& tray)
{
    const std::size_t page = trayPage(game, tray);
    const std::size_t pages = (tray.count - 1) / trayPageSize + 1;
    if (page != std::size_t(read<int>(game, trayPageOffset))) write(game, trayPageOffset, int(page));
    ImGui::BeginDisabled(page == 0);
    if (messageButton(host, game, notificationText(host, 0x3652, "Newer messages").c_str(), MessageArt::Previous))
        trayRequest = {nullptr, TrayAction::Newer};
    review::nameItem("Newer messages");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Page %zu of %zu", page + 1, pages);
    review::nameHoverRegion(("Page " + std::to_string(page + 1) + " of " + std::to_string(pages)).c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(page + 1 >= pages);
    if (messageButton(host, game, notificationText(host, 0x3653, "Older messages").c_str(), MessageArt::Next))
        trayRequest = {nullptr, TrayAction::Older};
    review::nameItem("Older messages");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!clearAvailable(host, game));
    if (messageButton(host, game, clearLabel(host).c_str(), MessageArt::Delete))
        clearRequest = {game, ImGui::GetCurrentContext(), ImGui::GetFrameCount()};
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (messageButton(host, game, notificationText(host, 0x3651, "Minimize").c_str(), MessageArt::Minimize))
        trayRequest = {nullptr, TrayAction::Minimize};
    review::nameItem("Minimize notifications");
    ImGui::Separator();
    const auto start = page * trayPageSize;
    const auto end = std::min(tray.count, start + trayPageSize);
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float side = std::clamp(ImGui::GetIO().DisplaySize.x * .087f - gap, 14.f, ImGui::GetFontSize() * 2.15f);
    for (std::size_t i = start; i < end; ++i) {
        const auto row = trayRow(tray, i);
        if (!row.message) continue;
        if (i != start) ImGui::SameLine();
        const auto title = utf8(row.title(), 256);
        trayMessageButton(host, game, row, messageIcon(host, game, row.priority, row.seen),
                          title.empty() ? "Open notification" : title.c_str(), side);
    }
    const auto first = trayRow(tray, start);
    const auto last = trayRow(tray, end - 1);
    const auto firstDate = first.message ? stockDate(host, game, first) : std::string{};
    if (!firstDate.empty()) ImGui::TextDisabled("%s", firstDate.c_str());
    if (last.message && end - start >= 7) {
        const auto date = stockDate(host, game, last);
        const float offset = float(end - start) * (side + gap) - gap - ImGui::CalcTextSize(date.c_str()).x;
        if (offset > ImGui::CalcTextSize(firstDate.c_str()).x + gap) {
            ImGui::SameLine(offset);
            ImGui::TextDisabled("%s", date.c_str());
        }
    }
}

} // namespace

void initializeNotificationPriorities(const char* configPath)
{
    priorityFile = configPath;
    loadPriorities();
}

bool drawNotifications(const TsmHost* host, void* game)
{
    History messages;
    if (!matchesGame(host, game) || !history(game, messages)) return false;
    loadPriorities();
    if (state.vector != messages.first) {
        state.vector = messages.first;
        state.selection = nullptr;
    }

    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
    live_ui::combo("Priority", &state.priority, "All\0Yellow\0Red\0Green\0Blue\0");
    review::nameItem("Notification priority filter");
    ImGui::SameLine();
    live_ui::checkbox("Unread only", &state.unreadOnly);
    ImGui::SameLine();
    ImGui::BeginDisabled(!messages.count || !clearAvailable(host, game));
    if (messageButton(host, game, clearLabel(host).c_str(), MessageArt::Delete))
        clearRequest = {game, ImGui::GetCurrentContext(), ImGui::GetFrameCount()};
    ImGui::EndDisabled();

    std::vector<Row> rows;
    rows.reserve(messages.count);
    Row selection;
    for (std::size_t i = 0; i < messages.count; ++i) {
        auto* message = read<Byte*>(messages.first, i * sizeof(void*));
        if (!accessible(message, messageSize) || read<int>(message, deletedOffset) == 1) continue;
        Row row{message, read<int>(message, dayOffset), read<int>(message, yearOffset),
                priority(message), read<int>(message, seenOffset) == 1};
        if (message == state.selection) selection = row;
        if ((!state.priority || row.priority == state.priority - 1) && (!state.unreadOnly || !row.seen)) rows.push_back(row);
    }
    if (!selection.message) state.selection = nullptr;
    if (rows.empty()) {
        ImGui::TextUnformatted(messages.count ? "No matching notifications" : "No notifications");
    } else {
        rowsTable(host, game, rows);
        if (selection.message != state.selection) {
            const auto found = std::find_if(rows.begin(), rows.end(), [&](const Row& row) { return row.message == state.selection; });
            if (found != rows.end()) selection = *found;
        }
    }
    if (selection.message) selectedMessage(host, game, selection);
    return true;
}

void applyNotificationHistoryRequest(const TsmHost* host, void* game)
{
    const auto request = std::exchange(clearRequest, ClearRequest{});
    if (!request.gui || request.game != game || request.gui != ImGui::GetCurrentContext() ||
        request.frame != ImGui::GetFrameCount() || !matchesGame(host, game) || !clearAvailable(host, game)) return;
    History messages, windows;
    if (!history(game, messages) || !messages.count || !worldWindows(game, windows)) return;
    using OpenWindow = void* (*)(void*, unsigned, void*, int, unsigned, int, int, const wchar_t*, void*);
    reinterpret_cast<OpenWindow>(host->exeBase + openWindowRva)(game, 1, nullptr, 4, 0, confirmationKind,
                                                               confirmationText, nullptr, nullptr);
}

bool confirmNotificationHistoryClear(const TsmHost* host, void* game, const void* window)
{
    if (!window || !matchesGame(host, game) || !clearAvailable(host, game)) return false;
    History windows, messages;
    if (!worldWindows(game, windows) || !windows.count || window != read<const void*>(windows.first, 0) ||
        read<Byte>(window, 0) || read<Byte>(window, 1) || read<int>(window, windowKindOffset) != confirmationKind ||
        read<int>(window, windowLanguageOffset) != confirmationText || read<const void*>(window, windowTargetOffset) ||
        read<int>(window, windowFamilyOffset) != 4 || !accessible(window, 1, true) || !history(game, messages)) return false;

    auto* slots = const_cast<Byte*>(messages.first);
    auto* gameBytes = static_cast<Byte*>(game);
    if ((messages.count && !accessible(slots, messages.count * sizeof(void*), true)) ||
        !accessible(gameBytes + mouseDelayOffset, sizeof(float), true) ||
        !accessible(gameBytes + messagesOffset + sizeof(void*), sizeof(void*), true) ||
        !accessible(gameBytes + trayOffset + sizeof(void*), sizeof(void*), true) ||
        !accessible(gameBytes + trayPageOffset, sizeof(int), true)) return false;

    std::unordered_set<const Byte*> owners;
    owners.reserve(messages.count);
    for (std::size_t i = 0; i < messages.count; ++i) {
        const auto* message = read<const Byte*>(slots, i * sizeof(void*));
        if (message && (!accessible(message, messageSize) || !owners.insert(message).second)) return false;
    }

    std::vector<Byte*> details;
    for (std::size_t i = 0; i < windows.count; ++i) {
        auto* child = read<Byte*>(windows.first, i * sizeof(void*));
        if (read<int>(child, windowFamilyOffset) != 5) continue;
        if (!accessible(child, 1, true)) return false;
        details.push_back(child);
    }

    // Stock kind 0x19 closes message windows before releasing their targets, then resets the derived tray.
    write<Byte>(const_cast<void*>(window), 0, 1);
    write(game, mouseDelayOffset, -0.5f);
    write(game, trayPageOffset, 0);
    for (auto* detail : details) write<Byte>(detail, 0, 1);
    using Release = void (*)(void*, std::size_t);
    const auto release = reinterpret_cast<Release>(host->exeBase + releaseMessageRva);
    for (std::size_t i = 0; i < messages.count; ++i) {
        const auto offset = i * sizeof(void*);
        if (auto* message = read<Byte*>(slots, offset)) release(message, messageSize);
        write<void*>(slots, offset, nullptr);
    }
    write(game, messagesOffset + sizeof(void*), read<void*>(game, messagesOffset));
    using RebuildTray = void (*)(void*);
    reinterpret_cast<RebuildTray>(host->exeBase + rebuildTrayRva)(game);
    trayRequest = {};
    state.selection = nullptr;
    return true;
}

void advanceNotificationTray(const TsmHost* host, void* game)
{
    constexpr Byte clockCall[]{0xff, 0x15, 0x6b, 0x5f, 0x3c, 0x00};
    if (!matchesGame(host, game) || read<Byte>(game, 0x10c0) || !bytesAt(host, 0x4eb0bf, clockCall)) return;
    const auto* engine = static_cast<const Byte*>(host->engineModule);
    const auto* entry = read<const Byte*>(host->exeBase, 0x8b1030);
    if (!engine || entry != engine + 0xfe1a0) return;
    const float age = read<float>(game, trayAgeOffset);
    using Clock = float (*)(const void*, float, bool, bool);
    const float elapsed = reinterpret_cast<Clock>(entry)(host->exeBase + 0xa1eef0, .001f, true, true);
    if (std::isfinite(age) && std::isfinite(elapsed) && elapsed >= 0.f && age < 100.f)
        write(game, trayAgeOffset, std::min(100.f, std::max(0.f, age) + elapsed));
}

void drawNotificationTray(const TsmHost* host, void* game)
{
    trayRequest = {};
    History tray;
    if (!matchesGame(host, game) || read<Byte>(game, 0x10c0) || !imGuiTray(host, game, tray) || !tray.count) return;
    const auto mode = read<Byte>(game, trayModeOffset);
    if (mode > 1) return;
    const auto display = ImGui::GetIO().DisplaySize;
    const float font = ImGui::GetFontSize();
    ImGui::SetNextWindowPos({display.x - font * .7f, font * 4.65f}, ImGuiCond_Always, {1, 0});
    ImGui::SetNextWindowBgAlpha(.97f);
    const auto padding = ImGui::GetStyle().WindowPadding;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {padding.x * .60f, padding.y * .60f});
    constexpr auto flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration |
                           ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                           ImGuiWindowFlags_NoFocusOnAppearing;
    const bool visible = ImGui::Begin("##Notification tray", nullptr, flags);
    ImGui::PopStyleVar();
    if (visible && mode == 1) {
        drawExpandedTray(host, game, tray);
    } else if (visible) {
        const auto row = trayRow(tray, 0);
        if (row.message) {
            const float age = read<float>(game, trayAgeOffset);
            const float reveal = std::isfinite(age) ? std::clamp(std::min(age, 6.f - age), 0.f, 1.f) : 0.f;
            const float alpha = reveal * reveal * reveal;
            if (alpha > .05f) {
                const auto title = utf8(row.title(), 256);
                auto portrait = advisorPortrait(host, game, row.message);
                if (!portrait.image) portrait = messageArtwork(host, row.message);
                ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * alpha);
                if (portrait.image) {
                    trayMessageButton(host, game, row, portrait, "Open notification preview", font * 3.8f);
                    ImGui::SameLine();
                }
                const float width = std::min(font * 18.f, display.x * .50f);
                ImGui::PushStyleColor(ImGuiCol_Text, priorityColor(row.priority));
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
                ImGui::TextUnformatted(title.c_str());
                ImGui::PopTextWrapPos();
                ImGui::PopStyleColor();
                review::nameHoverRegion("Notification preview headline");
                ImGui::PopStyleVar();
            }
            trayMessageButton(host, game, row, messageIcon(host, game, row.priority, row.seen),
                              "Open latest notification", font * 2.15f);
            ImGui::SameLine();
            if (messageButton(host, game, notificationText(host, 0x3657, "View all messages").c_str(), MessageArt::Inspect))
                trayRequest = {nullptr, TrayAction::Expand};
            review::nameItem("Recent notifications");
        }
    }
    ImGui::End();
}

void applyNotificationTray(const TsmHost* host, void* game)
{
    const auto request = std::exchange(trayRequest, {});
    if (request.action == TrayAction::None || !matchesGame(host, game)) return;
    History tray;
    if (!imGuiTray(host, game, tray) || !tray.count) return;
    switch (request.action) {
    case TrayAction::Expand:
        write<Byte>(game, trayModeOffset, 1);
        write<const void*>(game, 0xc980, nullptr);
        break;
    case TrayAction::Minimize:
        write<Byte>(game, trayModeOffset, 0);
        break;
    case TrayAction::Newer: {
        const auto page = trayPage(game, tray);
        if (page) write(game, trayPageOffset, int(page - 1));
        break;
    }
    case TrayAction::Older: {
        const auto page = trayPage(game, tray);
        if (page < (tray.count - 1) / trayPageSize) write(game, trayPageOffset, int(page + 1));
        break;
    }
    default: {
        auto* message = request.message;
        if (!message || !hasMessage(tray, message) || !accessible(message, messageSize) ||
            read<int>(message, deletedOffset) == 1) return;
        if (request.action == TrayAction::Dismiss) removeMessage(host, game, message);
        else actOnMessage(host, game, {message}, request.action);
        break;
    }
    }
}

const void* notificationDetailTarget(const TsmHost* host, void* game, const void* window)
{
    if (!matchesGame(host, game) || !accessible(window, windowModeOffset + sizeof(int)) ||
        read<Byte>(window, 0) || read<Byte>(window, 1) || read<int>(window, windowKindOffset) ||
        read<int>(window, windowLanguageOffset) || read<int>(window, windowFamilyOffset) != 5 ||
        read<int>(window, windowModeOffset) != 2) return nullptr;
    History windows, messages;
    if (!history(game, windows, windowsOffset, 4096) || !windows.count ||
        window != read<const void*>(windows.first, 0) || !history(game, messages)) return nullptr;
    const auto* target = read<const Byte*>(window, windowTargetOffset);
    return hasMessage(messages, target) && accessible(target, messageSize) &&
           read<int>(target, deletedOffset) != 1 ? target : nullptr;
}

bool notificationDetailHasLocation(const void* target)
{
    return target && hasLocation(static_cast<const Byte*>(target));
}

void drawNotificationDetail(const TsmHost* host, void* game, const void* target)
{
    const auto* message = static_cast<const Byte*>(target);
    const Row row{const_cast<Byte*>(message), read<int>(message, dayOffset), read<int>(message, yearOffset)};
    const auto* advisor = messageAdvisor(game, message);
    const auto portrait = gameSprite(host, advisor, 0);
    const auto artwork = messageArtwork(host, message);
    const auto lead = portrait.image ? portrait : artwork;
    const float font = ImGui::GetFontSize();
    const auto image = [](Sprite sprite, float size, const char* label) {
        ImGui::Image(sprite.image, {size, size}, sprite.min, sprite.max);
        review::nameHoverRegion(label);
    };
    if (lead.image) {
        image(lead, font * 5, portrait.image ? "Advisor portrait" : "Notification artwork");
        ImGui::SameLine(0, font * .8f);
    }
    ImGui::BeginGroup();
    const auto date = stockDate(host, game, row);
    ImGui::TextDisabled("%s", date.c_str());
    review::nameHoverRegion(date.c_str());
    ImGui::PushTextWrapPos(0);
    const auto title = utf8(row.title(), 256);
    ImGui::TextColored({.66f, .18f, .13f, 1.f}, "%s", title.c_str());
    review::nameHoverRegion(title.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();

    ImGui::Spacing();
    const bool tallArtwork = read<int>(message, tallArtworkOffset) != 0;
    const float artworkSide = font * (tallArtwork ? 8 : 6);
    const bool haveTable = portrait.image && artwork.image &&
                           ImGui::BeginTable("Notification metadata", 2, ImGuiTableFlags_SizingStretchProp);
    if (haveTable) {
        ImGui::TableSetupColumn("Event", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Artwork", ImGuiTableColumnFlags_WidthFixed, artworkSide);
        ImGui::TableNextColumn();
    }
    for (std::size_t i = 0; i < 4; ++i) {
        const auto label = utf8(reinterpret_cast<const wchar_t*>(message + firstLabelOffset + fieldSize * i),
                                fieldSize / sizeof(wchar_t));
        if (label.empty()) continue;
        const auto value = utf8(reinterpret_cast<const wchar_t*>(message + firstValueOffset + fieldSize * i),
                                fieldSize / sizeof(wchar_t));
        const auto field = value.empty() ? label : label + ": " + value;
        ImGui::TextWrapped("%s", field.c_str());
        review::nameHoverRegion(field.c_str());
    }
    if (haveTable) {
        ImGui::TableNextColumn();
        const float side = std::min(ImGui::GetContentRegionAvail().x, artworkSide);
        if (side > 0) image(artwork, side, "Notification artwork");
        ImGui::EndTable();
    }

    const auto body = utf8(reinterpret_cast<const wchar_t*>(message + bodyOffset),
                           (firstLabelOffset - bodyOffset) / sizeof(wchar_t));
    if (!body.empty()) {
        ImGui::Separator();
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(body.c_str());
        ImGui::PopTextWrapPos();
        review::nameHoverRegion("Notification message body");
    }
    if (advisor) {
        const auto name = notificationText(host, read<int>(advisor, 0xc));
        const auto role = notificationText(host, read<int>(advisor, 8));
        if (!name.empty() || !role.empty()) ImGui::Spacing();
        if (!name.empty()) {
            ImGui::TextColored({.66f, .18f, .13f, 1.f}, "%s", name.c_str());
            review::nameHoverRegion(name.c_str());
        }
        if (!role.empty()) {
            ImGui::TextDisabled("%s", role.c_str());
            review::nameHoverRegion(role.c_str());
        }
    }
}

bool locateNotificationDetail(const TsmHost* host, void* game, const void* window)
{
    const auto* target = notificationDetailTarget(host, game, window);
    if (!notificationDetailHasLocation(target)) return false;
    actOnMessage(host, game, {const_cast<Byte*>(static_cast<const Byte*>(target))}, TrayAction::Locate);
    return true;
}

namespace {

bool removeMessage(const TsmHost* host, void* game, const void* target)
{
    if (!target || !clearAvailable(host, game)) return false;
    History messages, windows;
    if (!history(game, messages) || !worldWindows(game, windows) ||
        !accessible(messages.first, messages.count * sizeof(void*), true)) return false;
    auto* slots = const_cast<Byte*>(messages.first);
    auto* end = slots + messages.count * sizeof(void*);
    Byte* slot = nullptr;
    for (auto* candidate = slots; candidate < end; candidate += sizeof(void*)) {
        if (read<const void*>(candidate, 0) != target) continue;
        if (slot) return false;
        slot = candidate;
    }
    if (!slot) return false;
    std::vector<Byte*> affected;
    for (std::size_t i = 0; i < windows.count; ++i) {
        auto* detail = read<Byte*>(windows.first, i * sizeof(void*));
        if (read<const void*>(detail, windowTargetOffset) != target) continue;
        if (!accessible(detail, 1, true)) return false;
        affected.push_back(detail);
    }
    for (auto* detail : affected) write<Byte>(detail, 0, 1);
    for (auto* detail : affected) native::releaseDetachedWindow(game, detail);

    // Apply the stock tray pump's history erase and rebuild without painting its HUD.
    if (slot == slots) write(game, trayAgeOffset, 100.f);
    std::memmove(slot, slot + sizeof(void*), end - slot - sizeof(void*));
    write(game, messagesOffset + sizeof(void*), end - sizeof(void*));
    const int page = read<int>(game, trayPageOffset);
    if (page > 0 && messages.count - 1 <= std::size_t(page) * 10) write(game, trayPageOffset, page - 1);
    if (state.selection == target) state.selection = nullptr;
    if (trayRequest.message == target) trayRequest = {};
    using Release = void (*)(const void*, std::size_t);
    reinterpret_cast<Release>(host->exeBase + releaseMessageRva)(target, messageSize);
    reinterpret_cast<void (*)(void*)>(host->exeBase + rebuildTrayRva)(game);
    write(game, mouseDelayOffset, -0.5f);
    return true;
}

} // namespace

bool removeNotificationDetail(const TsmHost* host, void* game, const void* window)
{
    return removeMessage(host, game, notificationDetailTarget(host, game, window));
}

} // namespace live_ui
