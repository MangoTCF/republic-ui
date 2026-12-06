#include "progression_views.h"
#include "compact_widgets.h"

#include "construction_actions.h"
#include "native_actions.h"
#include "native_render.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include "imgui_internal.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace live_ui {
namespace {

using Byte = unsigned char;
constexpr auto gameRva = 0xa1ef20;
constexpr auto worldLoadedRva = 0x9dec98;
constexpr auto windowOpenRva = 0x7242f0;
constexpr auto scriptRunningRva = 0x5f2d10;
constexpr auto languageRva = 0x9e15a0;
constexpr auto configRva = 0xa07fd0;
constexpr auto cameraRva = 0xa33d50;
constexpr auto helpCategories = 0xcdb0;
constexpr auto helpTopics = 0xcd98;
constexpr auto worldWindows = 0xcb60;
constexpr auto windowAutoClose = 0x5f0;
constexpr auto availableScripts = 0x13790;
constexpr auto runningScripts = 0x13c70;
constexpr auto scenarioTasks = 0x137a8;
constexpr auto objectivePages = 0x13888;
constexpr auto objectivePageIndex = 0x138a0;
constexpr auto sidebarRecords = 0xc6a8;
constexpr auto activeSidebarPanel = 0xc6f0;
constexpr auto scenarioTallies = 0x13710;
constexpr auto tutorialStep = 0x13230;
constexpr auto tutorialDelay = 0x13234;
constexpr auto tutorialText = 0x13238;
constexpr auto tutorialStart = 0x1323c;
constexpr auto tutorialEnd = 0x13248;
constexpr auto tutorialTool = 0x1336c;
constexpr auto tutorialSuccessTimer = 0x136d8;
constexpr auto tutorialSuccessText = 0x136e0;
constexpr auto tutorialPlacementMode = 0x136e4;
constexpr auto captureMode = 0xbea8;
constexpr auto captureRestore = 0xbeac;
constexpr auto captureTimer = 0xbeb0;
constexpr auto captureCamera = 0xbeb4;
constexpr std::array cameraKeys{"SCREENSHOT_CAMX", "SCREENSHOT_CAMY", "SCREENSHOT_CAMZ",
                                "SCREENSHOT_CAM_VX", "SCREENSHOT_CAM_VY", "SCREENSHOT_CAM_VZ"};
constexpr auto prefixKey = "SCREENSHOT_PREFIX";
constexpr auto frequencyKey = "SCREENSHOT_FREQUENCY";
constexpr auto enabledKey = "SCREENSHOT_TIMELAPSE";

template<typename T> T read(const void* ptr, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const Byte*>(ptr) + offset, sizeof value);
    return value;
}

template<typename T> void write(void* ptr, std::size_t offset, const T& value)
{
    std::memcpy(static_cast<Byte*>(ptr) + offset, &value, sizeof value);
}

std::size_t memoryBytes(const void* ptr, bool writable = false)
{
    MEMORY_BASIC_INFORMATION memory{};
    if (!ptr || !VirtualQuery(ptr, &memory, sizeof memory) || memory.State != MEM_COMMIT ||
        (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return 0;
    if (writable && !(memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE |
                                       PAGE_EXECUTE_WRITECOPY))) return 0;
    const auto offset = reinterpret_cast<std::uintptr_t>(ptr) - reinterpret_cast<std::uintptr_t>(memory.BaseAddress);
    return offset < memory.RegionSize ? memory.RegionSize - offset : 0;
}

template<std::size_t N> bool bytesAt(const TsmHost* host, std::size_t rva, const Byte (&expected)[N])
{
    return rva < host->exeSize && N <= host->exeSize - rva &&
           std::memcmp(host->exeBase + rva, expected, N) == 0;
}

bool matchesGame(const TsmHost* host, const void* game)
{
    if (!host || !host->exeBase || !host->readablePtr || host->exeSize != 0xae9000 ||
        game != host->exeBase + gameRva || !read<Byte>(host->exeBase, worldLoadedRva) ||
        read<std::uint16_t>(host->exeBase, 0) != IMAGE_DOS_SIGNATURE) return false;
    const auto pe = read<std::uint32_t>(host->exeBase, 0x3c);
    return pe <= host->exeSize - 0x58 &&
           read<std::uint32_t>(host->exeBase, pe) == IMAGE_NT_SIGNATURE &&
           read<std::uint16_t>(host->exeBase, pe + 4) == IMAGE_FILE_MACHINE_AMD64 &&
           read<std::uint32_t>(host->exeBase, pe + 8) == 0x6b05a574 &&
           read<std::uint32_t>(host->exeBase, pe + 0x50) == host->exeSize;
}

bool helpBuild(const TsmHost* host)
{
    constexpr Byte draw[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x70, 0x18};
    constexpr Byte topic[]{0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
    constexpr Byte choice[]{0x41, 0xb9, 0x07, 0x00, 0x00, 0x00, 0x89, 0x74, 0x24, 0x28};
    return bytesAt(host, 0x4b5680, draw) && bytesAt(host, 0x4b3a80, topic) && bytesAt(host, 0x4b61e6, choice);
}

bool objectivesBuild(const TsmHost* host)
{
    constexpr Byte draw[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x70, 0x18};
    constexpr Byte choice[]{0x49, 0x8b, 0xce, 0x4c, 0x89, 0x7c, 0x24, 0x38, 0x44, 0x89, 0x7c, 0x24, 0x30};
    return bytesAt(host, 0x3a6370, draw) && bytesAt(host, 0x3a6534, choice);
}

bool scenarioObjectivesBuild(const TsmHost* host)
{
    constexpr Byte open[]{0x48, 0x89, 0x81, 0xf0, 0xc6, 0x00, 0x00};
    constexpr Byte close[]{0x48, 0xc7, 0x80, 0xf0, 0xc6, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    return objectivesBuild(host) && bytesAt(host, 0x5d1a17, open) && bytesAt(host, 0x5d1a5e, close);
}

bool scriptsBuild(const TsmHost* host)
{
    constexpr Byte draw[]{0x48, 0x8b, 0xc4, 0x53, 0x55, 0x57, 0x41, 0x57, 0x48, 0x81, 0xec, 0x48, 0x01};
    constexpr Byte running[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x81, 0xec, 0x50, 0x06, 0x00, 0x00};
    return bytesAt(host, 0x3a2ea0, draw) && bytesAt(host, scriptRunningRva, running);
}

bool captureBuild(const TsmHost* host)
{
    constexpr Byte draw[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x70, 0x18};
    constexpr Byte request[]{0xc7, 0x87, 0xa8, 0xbe, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00};
    return bytesAt(host, 0x3a35b0, draw) && bytesAt(host, 0x3a3990, request);
}

struct Span {
    const Byte* first{};
    std::size_t count{};
    std::size_t stride{};

    const Byte* at(std::size_t index) const { return index < count ? first + index * stride : nullptr; }
    const Byte* pointer(std::size_t index) const { return index < count ? read<const Byte*>(at(index), 0) : nullptr; }

    bool containsPointer(const void* pointer) const
    {
        for (std::size_t i = 0; i < count; ++i) if (this->pointer(i) == pointer) return true;
        return false;
    }

    bool containsRecord(const void* record) const
    {
        const auto address = reinterpret_cast<std::uintptr_t>(record);
        const auto start = reinterpret_cast<std::uintptr_t>(first);
        return first && address >= start && (address - start) < count * stride && (address - start) % stride == 0;
    }
};

Span span(const TsmHost* host, const void* owner, std::size_t offset, std::size_t stride, std::size_t limit)
{
    const auto first = read<std::uintptr_t>(owner, offset);
    const auto end = read<std::uintptr_t>(owner, offset + sizeof(void*));
    if (!first || end < first || (end - first) % stride || (end - first) / stride > limit) return {};
    const auto* data = reinterpret_cast<const Byte*>(first);
    return host->readablePtr(data, end - first) ? Span{data, (end - first) / stride, stride} : Span{};
}

template<typename Character> std::basic_string_view<Character> boundedText(const Character* text, std::size_t maxLength)
{
    const auto count = std::min(maxLength, memoryBytes(text) / sizeof(Character));
    if (!count) return {};
    const auto* stop = std::char_traits<Character>::find(text, count, 0);
    return stop ? std::basic_string_view<Character>(text, stop - text) : std::basic_string_view<Character>{};
}

std::string utf8(std::wstring_view text)
{
    if (text.empty()) return {};
    const auto count = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    if (count < 1) return {};
    std::string result(std::size_t(count), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), result.data(), count, nullptr, nullptr);
    return result;
}

std::string localized(const TsmHost* host, int id, const char* fallback = "")
{
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Lookup>(host->exeBase, 0x8b1930);
    if (!lookup || id <= 0) return fallback;
    auto text = utf8(boundedText(lookup(host->exeBase + languageRva, id), 16384));
    return text.empty() ? std::string(fallback) : text;
}

std::string objectString(const TsmHost* host, const Byte* string)
{
    const auto length = read<std::size_t>(string, 0x10);
    const auto capacity = read<std::size_t>(string, 0x18);
    if (!length || length > capacity || length > 16384) return {};
    const auto* data = capacity < 8 ? reinterpret_cast<const wchar_t*>(string) : read<const wchar_t*>(string, 0);
    return host->readablePtr(data, length * sizeof(wchar_t)) ? utf8({data, length}) : std::string{};
}

void textBlock(const std::string& value)
{
    if (value.empty()) return;
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(value.c_str());
    ImGui::PopTextWrapPos();
}

using WorldPoint = std::array<float, 3>;
using CameraMatrix = std::array<float, 16>;

std::array<float, 4> transformPoint(const WorldPoint& point, const CameraMatrix& matrix)
{
    std::array<float, 4> result{};
    for (std::size_t column = 0; column < result.size(); ++column)
        result[column] = point[0] * matrix[column] + point[1] * matrix[4 + column] +
                         point[2] * matrix[8 + column] + matrix[12 + column];
    return result;
}

void drawTutorialEdgeCue(const ImVec2& target, const ImVec2& display, float radius)
{
    const float clearance = radius + ImGui::GetFontSize() * .45f;
    const ImVec2 origin{display.x * .5f, display.y * .5f};
    if (origin.x <= clearance || origin.y <= clearance) return;
    const ImVec2 delta{target.x - origin.x, target.y - origin.y};
    const float distance = std::hypot(delta.x, delta.y);
    if (!std::isfinite(distance) || distance <= 0.f) return;
    const ImVec2 direction{delta.x / distance, delta.y / distance};
    float reach = distance;
    if (direction.x != 0.f) reach = std::min(reach, (origin.x - clearance) / std::abs(direction.x));
    if (direction.y != 0.f) reach = std::min(reach, (origin.y - clearance) / std::abs(direction.y));

    // Retreat along the same ray when a HUD panel covers the edge of the world view.
    const auto& context = *ImGui::GetCurrentContext();
    ImVec2 center;
    for (bool blocked = true; blocked;) {
        blocked = false;
        if (reach <= 0.f) return;
        center = {origin.x + direction.x * reach, origin.y + direction.y * reach};
        for (const auto* window : context.Windows) {
            if (!window->Active || window->Hidden || window->IsFallbackWindow ||
                (window->Flags & ImGuiWindowFlags_ChildWindow)) continue;
            auto bounds = window->Rect();
            bounds.Expand(clearance);
            if (!bounds.Contains(center)) continue;
            const auto entry = [](float start, float axis, float min, float max) {
                if (axis == 0.f) return 0.f;
                return ((axis > 0.f ? min : max) - start) / axis;
            };
            reach = std::max(entry(origin.x, direction.x, bounds.Min.x, bounds.Max.x),
                             entry(origin.y, direction.y, bounds.Min.y, bounds.Max.y)) - 1.f;
            blocked = true;
            break;
        }
    }

    auto* draw = ImGui::GetBackgroundDrawList();
    constexpr auto gold = IM_COL32(246, 198, 111, 255);
    draw->AddCircleFilled(center, radius, IM_COL32(44, 27, 16, 235));
    draw->AddCircle(center, radius, gold, 0, 1.5f);
    const ImVec2 tip{center.x + direction.x * radius * .65f, center.y + direction.y * radius * .65f};
    const ImVec2 base{center.x - direction.x * radius * .35f, center.y - direction.y * radius * .35f};
    const ImVec2 wing{-direction.y * radius * .45f, direction.x * radius * .45f};
    draw->AddTriangleFilled(tip, {base.x + wing.x, base.y + wing.y}, {base.x - wing.x, base.y - wing.y}, gold);
    review::nameDisplayRegion("Tutorial map cue", "Placement target off screen",
                              {center.x - radius, center.y - radius}, {center.x + radius, center.y + radius});
}

bool projectTutorialMapTarget(const TsmHost* host, const void* game, const ImVec2& display, ImVec2& screen)
{
    constexpr auto renderCamera = 0xa34dd0;
    constexpr auto projectionMatrix = 0xc8;
    constexpr auto selectingSecondEndpoint = 0xd34c;
    const auto* key = reinterpret_cast<const char*>(static_cast<const Byte*>(game) + tutorialTool);
    const auto tool = boundedText(key, 0x80);
    const int mode = read<int>(game, tutorialPlacementMode);
    const bool trackSignal = mode == 0 && tool.find("semaphore") != std::string_view::npos;
    const auto* active = read<const char*>(game, 0xd4c8);
    const bool scheduleStop = mode == 0 && read<const void*>(game, 0x133f0) &&
        read<const void*>(game, 0x133f0) == read<const void*>(game, 0xd338) &&
        boundedText(reinterpret_cast<const char*>(static_cast<const Byte*>(game) + 0x13400), 0x80) == "AddVehicleStop" &&
        active && host->readablePtr(active, sizeof "vehicle_addstop") &&
        std::memcmp(active, "vehicle_addstop", sizeof "vehicle_addstop") == 0;
    if (tool.empty() || (mode != 1 && mode != 2 && !trackSignal && !scheduleStop)) return false;
    // The construction lesson changes the highlighted endpoint as the player drags the segment.
    const auto offset = mode == 1 && read<Byte>(game, selectingSecondEndpoint) ? tutorialEnd : tutorialStart;
    const auto point = read<WorldPoint>(game, offset);
    if (point[0] == 0.f && point[2] == 0.f) return false;
    const auto* camera = read<const Byte*>(host->exeBase, renderCamera);
    if (!host->readablePtr(camera, projectionMatrix + sizeof(CameraMatrix))) return false;
    const auto view = transformPoint(point, read<CameraMatrix>(camera, 0));
    if (!std::isfinite(view[3]) || std::abs(view[3]) < .00001f) return false;
    const auto clip = transformPoint({view[0] / view[3], view[1] / view[3], view[2] / view[3]},
                                     read<CameraMatrix>(camera, projectionMatrix));
    if (!std::all_of(clip.begin(), clip.end(), [](float value) { return std::isfinite(value); }) ||
        clip[3] <= .00001f || clip[2] < 0.f || clip[2] > clip[3]) return false;
    screen = {(clip[0] / clip[3] + 1.f) * display.x * .5f, (1.f - clip[1] / clip[3]) * display.y * .5f};
    return std::isfinite(screen.x) && std::isfinite(screen.y);
}

void positionTutorialGuide(ImVec2& position, ImVec2& size, ImVec2 target, ImVec2 display,
                           float railWidth, float clearance, const ImRect* quickTools)
{
    const ImRect targetArea({target.x - clearance, target.y - clearance},
                            {target.x + clearance, target.y + clearance});
    const auto guide = [&] { return ImRect(position, {position.x + size.x, position.y + size.y}); };
    if (!guide().Overlaps(targetArea)) return;

    // Keep an interactive quick-tool strip above a relocated guide.
    if (quickTools && quickTools->Min.y <= position.y && guide().Overlaps(*quickTools))
        position.y = quickTools->Max.y + clearance * .25f;
    size.y = std::min(size.y, display.y - position.y - clearance * .5f);
    if (!guide().Overlaps(targetArea)) return;

    const float left = targetArea.Min.x - size.x;
    const float right = targetArea.Max.x;
    const bool fitsLeft = left >= railWidth + clearance * .5f;
    const bool fitsRight = right + size.x <= display.x - clearance * .5f;
    if (fitsLeft || fitsRight) {
        position.x = fitsLeft && (!fitsRight || position.x - left < right - position.x) ? left : right;
        return;
    }

    const float above = targetArea.Min.y - position.y;
    const float below = display.y - clearance * .5f - targetArea.Max.y;
    if (below > above) position.y = targetArea.Max.y;
    size.y = std::min(size.y, std::max(above, below));
}

void drawTutorialMapTarget(const ImVec2& screen, const ImVec2& display)
{
    const float radius = ImGui::GetFontSize() * .62f;
    if (!(screen.x >= radius && screen.y >= radius && screen.x < display.x - radius &&
          screen.y < display.y - radius)) {
        drawTutorialEdgeCue(screen, display, radius * 1.3f);
        return;
    }
    auto* draw = ImGui::GetBackgroundDrawList();
    draw->AddCircleFilled(screen, radius, IM_COL32(44, 27, 16, 215));
    draw->AddCircle(screen, radius, IM_COL32(246, 198, 111, 255), 0, 2.f);
    draw->AddCircleFilled(screen, radius * .26f, IM_COL32(246, 198, 111, 255));
    review::nameDisplayRegion("Tutorial map cue", "Placement target",
                              {screen.x - radius, screen.y - radius}, {screen.x + radius, screen.y + radius});
}

enum class Request { None, Help, CloseHelp, Objective, ObjectivePage, ReadObjectives, ScriptStart, ScriptStop, ScriptStopAll,
                     Screenshot, SaveCamera, RestoreCamera };
struct Command {
    Request request{};
    const Byte* target{};
    int number{};
} pending;

struct CaptureSettings {
    int enabled = -1;
    int frequency{};
    std::array<char, 64> prefix{};
} captureSettings;

void request(Request value, const Byte* target = nullptr, int number = 0)
{
    pending = {};
    pending.request = value;
    pending.target = target;
    pending.number = number;
}

bool openWindow(const TsmHost* host, void* game, unsigned mode, const Byte* target, int family, int kind, int locale = 0)
{
    constexpr Byte entry[]{0x48, 0x8b, 0xc4, 0x44, 0x89, 0x48, 0x20, 0x89, 0x50, 0x10, 0x48, 0x89, 0x48};
    if (!bytesAt(host, windowOpenRva, entry)) return false;
    using Open = void* (*)(void*, unsigned, const void*, int, unsigned, int, int, const wchar_t*, void*);
    return reinterpret_cast<Open>(host->exeBase + windowOpenRva)(game, mode, target, family, 0, kind, locale, nullptr, nullptr) != nullptr;
}

std::string prettyKey(std::string_view key)
{
    const auto slash = key.find_last_of("/\\");
    if (slash != std::string_view::npos) key.remove_prefix(slash + 1);
    const auto extension = key.find_last_of('.');
    if (extension != std::string_view::npos) key = key.substr(0, extension);
    std::string result(key);
    std::replace(result.begin(), result.end(), '_', ' ');
    return result;
}

struct ArticlePart {
    std::string text;
    Sprite image;
    ImVec2 dimensions{};
    float lineHeight = 1.8f;
    construction::GuideLink link;
    std::string sidebar;
};

struct Article {
    const Byte* topic{};
    std::string title;
    std::vector<ArticlePart> parts;
};

Article guide;
const void* guideRegistry = nullptr;
bool guideFocus = false;
construction::GuideLink guideLink;
std::string helpSidebarLink;
const Byte* focusedHelpTopic = nullptr;

std::string_view helpArtworkPath(std::string_view path)
{
    constexpr std::pair<std::string_view, std::string_view> aliases[]{
        {"editor/rail_eletric.png", "editor/tool_rail_eletric.png"},
        {"Editor/rail_eletric.png", "editor/tool_rail_eletric.png"},
        {"editor/infrastructure_electric_high.png", "editor/infrastructure_eletric_high.png"},
        {"editor/infrastructure_electric_low.png", "editor/infrastructure_eletric_low.png"},
        {"editor/vehiclewarning_airplanplanefull.png", "editor/vehiclewarning_airplanefull.png"},
    };
    for (const auto& alias : aliases) if (path == alias.first) return alias.second;
    return path;
}

ArticlePart helpTag(const TsmHost* host, void* game, std::string_view tag)
{
    ArticlePart part;
    const auto gap = tag.find(' ');
    if (gap == std::string_view::npos) {
        part.text = "[" + std::string(tag) + "]";
        return part;
    }
    const auto type = tag.substr(0, gap);
    std::string key(tag.substr(gap + 1));
    key.erase(std::remove(key.begin(), key.end(), ' '), key.end());
    part.text = prettyKey(key);
    if (type == "LANGSTR") {
        int id{};
        const auto parsed = std::from_chars(key.data(), key.data() + key.size(), id);
        if (parsed.ec == std::errc{} && parsed.ptr == key.data() + key.size())
            part.text = localized(host, id, part.text.c_str());
    } else if (type == "TOOL") {
        construction::Tool tool;
        if (construction::readGuideTool(game, key, tool, part.link)) {
            part.text = tool.name;
            part.image = managedSprite(host, tool.texture);
            if (!part.image.image && part.link.category >= 0) part.image = sprite(Art::building);
        }
    } else if (type == "CATEGORY") {
        for (int i = 0, count = construction::categoryCount(game); i < count; ++i) {
            construction::Category category;
            if (!construction::readCategory(game, i, category) || category.key != key) continue;
            part.text = category.name;
            part.image = managedSprite(host, category.texture);
            if (!part.image.image) part.image = sprite(Art::building);
            part.link.category = i;
            break;
        }
    } else if (type == "MAINTAB") {
        const auto entries = span(host, game, sidebarRecords, 0x68, 128);
        for (std::size_t i = entries.count; i > 0; --i) {
            const auto* entry = entries.at(i - 1);
            if (boundedText(reinterpret_cast<const char*>(entry + 1), 64) != key) continue;
            part.text = localized(host, read<int>(entry, 0x44), part.text.c_str());
            part.image = managedSprite(host, read<const void*>(entry, 0x60));
            if (!part.image.image) part.image = sprite(Art::help);
            part.sidebar = key;
            break;
        }
    } else if (type == "IMG" || type == "IMA") {
        part.image = stockArtworkSprite(host, helpArtworkPath(key), &part.dimensions);
        part.lineHeight = type == "IMA" ? 2.6f : 1.8f;
    } else {
        part.text = "[" + std::string(tag) + "]";
    }
    return part;
}

void addArticleText(std::vector<ArticlePart>& parts, std::string text)
{
    if (text.empty()) return;
    if (!parts.empty() && !parts.back().image.image) {
        parts.back().text += text;
        return;
    }
    ArticlePart part;
    part.text = std::move(text);
    parts.push_back(std::move(part));
}

struct HelpState {
    const Byte* groups{};
    int category = -1;
} help;

struct HelpWindow {
    const Byte* window{};
    Article article;
};

std::vector<HelpWindow> helpWindows;
const Byte* helpWindowRegistry = nullptr;

bool topicOwned(const TsmHost* host, void* game, const Byte* topic)
{
    return span(host, game, helpTopics, 0x20, 1024).containsRecord(topic);
}

const Byte* helpWindowTopic(const TsmHost* host, const void* game, const Byte* window)
{
    if (!host->readablePtr(window, 0x250) || window[0] || read<int>(window, 0x34) ||
        read<int>(window, 0x38) || read<int>(window, 0x23c) || read<int>(window, 0x248) != 7 ||
        read<int>(window, 0x24c) != 2) return nullptr;
    const auto* topic = read<const Byte*>(window, 0x240);
    return span(host, game, helpTopics, 0x20, 1024).containsRecord(topic) ? topic : nullptr;
}

Article readArticle(const TsmHost* host, void* game, const Byte* topic)
{
    if (!topicOwned(host, game, topic)) return {};
    Article article;
    article.topic = topic;
    article.title = localized(host, read<int>(topic, 0), "Help topic");
    const auto rows = span(host, topic, 8, sizeof(int), 128);
    for (std::size_t row = 0; row < rows.count; ++row) {
        const auto raw = localized(host, read<int>(rows.at(row), 0));
        if (raw.empty()) continue;
        if (!article.parts.empty()) addArticleText(article.parts, "\n\n");
        std::string prose;
        for (std::size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '[') {
                const auto end = raw.find_first_of("]\n", i + 1);
                if (end != std::string::npos && raw[end] == ']') {
                    addArticleText(article.parts, std::exchange(prose, {}));
                    auto part = helpTag(host, game, std::string_view(raw).substr(i + 1, end - i - 1));
                    if (part.image.image) article.parts.push_back(std::move(part));
                    else addArticleText(article.parts, std::move(part.text));
                    i = end;
                    continue;
                }
            }
            if (raw[i] != '\r') prose += raw[i];
            if (raw[i] == '%' && i + 1 < raw.size() && raw[i + 1] == '%') ++i;
        }
        addArticleText(article.parts, std::move(prose));
    }
    return article;
}

class ArticleLayout {
public:
    void draw(const Article& article)
    {
        for (const auto& part : article.parts) {
            if (part.image.image) illustration(part);
            else prose(part.text);
        }
        if (!line.empty()) nextLine();
        ImGui::SetCursorScreenPos(origin);
        ImGui::Dummy({width, top - origin.y});
    }

private:
    struct Run {
        std::string_view text;
        const ArticlePart* illustration = nullptr;
        float width = 0;
        float height = 0;
    };

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    const float fontHeight = ImGui::GetTextLineHeight();
    float top = origin.y;
    float used = 0;
    float height = fontHeight;
    int illustrations = 0;
    std::vector<Run> line;

    void nextLine()
    {
        auto* draw = ImGui::GetWindowDrawList();
        float x = origin.x;
        for (const auto& run : line) {
            const ImVec2 min{x, top + (height - run.height) * .5f};
            const ImVec2 max{min.x + run.width, min.y + run.height};
            if (const auto* part = run.illustration) {
                if (part->link.category >= 0 || !part->sidebar.empty()) {
                    ImGui::PushID(illustrations);
                    ImGui::SetCursorScreenPos(min);
                    if (ImGui::InvisibleButton("##follow help link", {run.width, run.height}, ImGuiButtonFlags_EnableNav)) {
                        if (part->sidebar.empty()) guideLink = part->link;
                        else helpSidebarLink = part->sidebar;
                    }
                    review::nameItem(part->text.c_str());
                    const auto bright = ImGui::IsItemHovered() || ImGui::IsItemFocused();
                    drawSpriteOverlay(part->image, min, max, bright ? IM_COL32_WHITE : IM_COL32(255, 255, 255, 215));
                    if (part->sidebar.empty()) itemTooltip("Show %s on the construction shelf", part->text.c_str());
                    else itemTooltip("%s", part->text.c_str());
                    ImGui::PopID();
                } else {
                    drawSpriteOverlay(part->image, min, max);
                    if (ImGui::IsRectVisible(min, max))
                        review::nameDisplayRegion(ImGui::GetCurrentWindowRead()->Name, part->text.c_str(), min, max);
                }
                ++illustrations;
            } else {
                draw->AddText(min, ImGui::GetColorU32(ImGuiCol_Text), run.text.data(), run.text.data() + run.text.size());
            }
            x += run.width;
        }
        top += height + fontHeight * .15f;
        used = 0;
        height = fontHeight;
        line.clear();
    }

    void illustration(const ArticlePart& part)
    {
        const float side = fontHeight * part.lineHeight;
        const float aspect = part.dimensions.y > 0 ? part.dimensions.x / part.dimensions.y : 1.f;
        const float iconHeight = std::min(side, width / aspect);
        const float iconWidth = iconHeight * aspect;
        if (used && used + iconWidth > width) nextLine();
        line.push_back({{}, &part, iconWidth, iconHeight});
        used += iconWidth;
        height = std::max(height, iconHeight);
    }

    void prose(std::string_view remaining)
    {
        auto* font = ImGui::GetFont();
        const float size = ImGui::GetFontSize();
        while (!remaining.empty()) {
            const auto newline = remaining.find('\n');
            auto text = remaining.substr(0, newline);
            while (!text.empty()) {
                const auto* stop = font->CalcWordWrapPosition(size, text.data(), text.data() + text.size(),
                                                              std::max(1.f, width - used));
                const auto pixels = ImGui::CalcTextSize(text.data(), stop);
                if (used && (stop == text.data() || pixels.x > width - used)) {
                    nextLine();
                    continue;
                }
                if (stop == text.data()) break;
                line.push_back({std::string_view(text.data(), stop - text.data()), nullptr, pixels.x, fontHeight});
                used += pixels.x;
                text.remove_prefix(stop - text.data());
                if (!text.empty()) {
                    nextLine();
                    const auto first = text.find_first_not_of(' ');
                    text.remove_prefix(first == std::string_view::npos ? text.size() : first);
                }
            }
            if (newline == std::string_view::npos) break;
            nextLine();
            remaining.remove_prefix(newline + 1);
        }
    }
};

bool specialTopic(int id)
{
    return id == 0x4a76 || id == 0x4a77;
}

void helpImage(const TsmHost* host, const void* texture, float size)
{
    const auto image = managedSprite(host, texture);
    if (image.image) {
        ImGui::Image(image.image, {size, size}, image.min, image.max);
        ImGui::SameLine();
    }
}

bool scriptDescriptor(const TsmHost* host, const Byte* descriptor)
{
    if (!host->readablePtr(descriptor, 0x20)) return false;
    const auto* name = read<const char*>(descriptor, 0x10);
    const auto* package = read<const Byte*>(descriptor, 0x18);
    return !boundedText(name, 240).empty() && host->readablePtr(package, 0x4101) &&
           !boundedText(reinterpret_cast<const char*>(package + 0x4100), 240).empty();
}

bool isScriptRunning(const TsmHost* host, void* game, const Byte* descriptor)
{
    using IsRunning = bool (*)(void*, const void*);
    return reinterpret_cast<IsRunning>(host->exeBase + scriptRunningRva)(game, descriptor);
}

std::string scriptLabel(const Byte* descriptor)
{
    auto label = utf8(boundedText(read<const wchar_t*>(descriptor, 0x8), 1024));
    if (label.empty()) label = prettyKey(boundedText(read<const char*>(descriptor, 0x10), 240));
    return label;
}

bool nativeScriptStart(const TsmHost* host, void* game, const Byte* descriptor)
{
    constexpr auto entry = 0x5f29c0;
    constexpr Byte signature[]{0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x57, 0xb8, 0x78, 0x10, 0, 0};
    if (!bytesAt(host, entry, signature)) return false;
    const auto* package = read<const Byte*>(descriptor, 0x18);
    auto folder = boundedText(reinterpret_cast<const char*>(package + 0x4100), 240);
    const auto name = std::string(boundedText(read<const char*>(descriptor, 0x10), 240)) + ".txt";
    std::array<char, 512> fullPath{};
    std::string localPath;
    if (package[0]) {
        using FullPath = void (*)(char*, const char*);
        const auto absolute = read<FullPath>(host->exeBase, 0x8b13d0);
        if (!absolute) return false;
        absolute(fullPath.data(), folder.data());
        folder = boundedText(fullPath.data(), fullPath.size());
    } else {
        localPath = "media_soviet/";
        localPath += folder;
        folder = localPath;
    }
    if (folder.empty()) return false;
    std::array<wchar_t, MAX_PATH> wideName{}, widePath{};
    if (!MultiByteToWideChar(CP_ACP, 0, name.data(), int(name.size()), wideName.data(), int(wideName.size()) - 1) ||
        !MultiByteToWideChar(CP_ACP, 0, folder.data(), int(folder.size()), widePath.data(), int(widePath.size()) - 1))
        return false;
    using Start = void (*)(void*, const wchar_t*, const wchar_t*, const void*);
    reinterpret_cast<Start>(host->exeBase + entry)(game, wideName.data(), widePath.data(), package);
    return true;
}

void objectiveProgress(const TsmHost* host, void* game)
{
    const auto heading = localized(host, read<int>(game, 0x13838));
    if (!heading.empty()) ImGui::SeparatorText(heading.c_str());
    const auto labels = span(host, game, 0x13840, sizeof(int), 512);
    const auto current = span(host, game, 0x13858, sizeof(float), 512);
    const auto targets = span(host, game, 0x13870, sizeof(float), 512);
    const auto count = std::min({labels.count, targets.count, current.count});
    for (std::size_t i = 0; i < count; ++i) {
        const float value = read<float>(current.at(i), 0);
        const float target = read<float>(targets.at(i), 0);
        const auto label = localized(host, read<int>(labels.at(i), 0));
        if (!std::isfinite(value) || !std::isfinite(target) || label.empty()) continue;
        if (target != 0) ImGui::Text("%.2f / %.2f", double(value), double(target));
        else ImGui::Text("%.2f", double(value));
        ImGui::SameLine();
        textBlock(label);
    }
}

std::string tallyAmount(float current, float target)
{
    if (!std::isfinite(current) || !std::isfinite(target)) return {};
    char value[96]{};
    if (target == 0.f) std::snprintf(value, sizeof value, current < 0.f ? "%.1f" : "%.0f", double(std::abs(current)));
    else if (target < 0.f) std::snprintf(value, sizeof value, "%.1f / %.1f", double(std::abs(current)), double(-target));
    else if (target >= .01f) std::snprintf(value, sizeof value, "%.0f / %.0f", double(current), double(target));
    return value;
}

void visitObjectives(const TsmHost* host, void* game)
{
    const auto unread = read<int>(game, 0x13834);
    if (unread > 0) write(game, 0x13834, unread - 1);
    if (read<void*>(game, 0x13788)) return;
    const auto tasks = span(host, game, scenarioTasks, sizeof(void*), 512);
    const auto* task = tasks.pointer(0);
    if (!host->readablePtr(task, 0x48) || !openWindow(host, game, 4, task, 4, 0x29)) return;
    constexpr Byte start[]{0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x57, 0xb8, 0x78, 0x10, 0x00, 0x00};
    constexpr Byte call[]{0xe8, 0xd6, 0x43, 0x2b, 0x00};
    if (!bytesAt(host, 0x5f29c0, start) || !bytesAt(host, 0x33e5e5, call)) return;
    const auto name = boundedText(read<const char*>(task, 0x40), 220);
    const auto path = boundedText(read<const char*>(task, 0x38), 220);
    if (name.empty() || path.empty()) return;
    std::array<wchar_t, 260> wideName{};
    constexpr std::wstring_view root = L"media_soviet/scenarios/";
    std::array<wchar_t, 260> widePath{};
    std::copy(root.begin(), root.end(), widePath.begin());
    if (MultiByteToWideChar(CP_ACP, 0, name.data(), int(name.size()), wideName.data(), int(wideName.size()) - 1) <= 0 ||
        MultiByteToWideChar(CP_ACP, 0, path.data(), int(path.size()), widePath.data() + root.size(),
                            int(widePath.size() - root.size()) - 1) <= 0) return;
    const auto running = span(host, game, runningScripts, sizeof(void*), 1024);
    for (std::size_t i = 0; i < running.count; ++i) {
        const auto* instance = running.pointer(i);
        if (!host->readablePtr(instance, 0xc8)) continue;
        if (boundedText(read<const wchar_t*>(instance, 0xb8), 260) == wideName.data() &&
            boundedText(read<const wchar_t*>(instance, 0xc0), 260) == widePath.data()) return;
    }
    using Start = void (*)(void*, const wchar_t*, const wchar_t*, void*);
    reinterpret_cast<Start>(host->exeBase + 0x5f29c0)(game, wideName.data(), widePath.data(), nullptr);
}

using View = std::array<float, 6>;

bool validView(const View& view)
{
    if (!std::all_of(view.begin(), view.end(), [](float value) { return std::isfinite(value); })) return false;
    return std::any_of(view.begin(), view.begin() + 3, [](float value) { return value != 0; }) &&
           std::any_of(view.begin() + 3, view.end(), [](float value) { return value != 0; });
}

View savedView(const TsmHost* host)
{
    using ReadFloat = float (*)(void*, const char*);
    const auto get = read<ReadFloat>(host->exeBase, 0x8b1cb0);
    View view{};
    if (get) for (std::size_t i = 0; i < view.size(); ++i) view[i] = get(host->exeBase + configRva, cameraKeys[i]);
    return view;
}

View currentView(const TsmHost* host)
{
    View result{};
    const auto position = read<std::array<float, 3>>(host->exeBase, 0xa33dd0);
    const auto direction = read<std::array<float, 3>>(host->exeBase, 0xa33e00);
    std::copy(position.begin(), position.end(), result.begin());
    std::copy(direction.begin(), direction.end(), result.begin() + 3);
    return result;
}

void saveConfig(const TsmHost* host)
{
    using Save = int (*)(void*);
    if (const auto save = read<Save>(host->exeBase, 0x8b19c8)) save(host->exeBase + configRva);
}

void applyCapture(const TsmHost* host, void* game, const Command& command)
{
    auto* config = host->exeBase + configRva;
    if (command.request == Request::Screenshot) {
        if (!read<int>(game, captureMode) && !read<Byte>(game, captureRestore)) write(game, captureMode, 3);
    } else if (command.request == Request::SaveCamera || command.request == Request::RestoreCamera) {
        if (read<int>(game, captureMode) || read<Byte>(game, captureRestore)) return;
        const bool saving = command.request == Request::SaveCamera;
        const auto view = saving ? currentView(host) : savedView(host);
        if (!validView(view)) return;
        if (saving) {
            using Value = float* (*)(void*, const char*);
            const auto get = read<Value>(host->exeBase, 0x8b2290);
            if (!get) return;
            std::array<float*, 6> settings{};
            for (std::size_t i = 0; i < settings.size(); ++i) {
                settings[i] = get(config, cameraKeys[i]);
                if (memoryBytes(settings[i], true) < sizeof(float)) return;
            }
            for (std::size_t i = 0; i < settings.size(); ++i) *settings[i] = view[i];
            saveConfig(host);
        } else {
            using SetVector = void (*)(void*, const float*);
            using Calculate = void (*)(void*, void*, void*);
            const auto setPosition = read<SetVector>(host->exeBase, 0x8b1550);
            const auto setLookAt = read<SetVector>(host->exeBase, 0x8b1548);
            const auto calculate = read<Calculate>(host->exeBase, 0x8b1538);
            if (!setPosition || !setLookAt || !calculate) return;
            const std::array lookAt{view[0] + view[3], view[1] + view[4], view[2] + view[5]};
            if (!std::all_of(lookAt.begin(), lookAt.end(), [](float value) { return std::isfinite(value); })) return;
            setPosition(host->exeBase + cameraRva, view.data());
            setLookAt(host->exeBase + cameraRva, lookAt.data());
            calculate(host->exeBase + cameraRva, nullptr, nullptr);
        }
        write(game, captureCamera, view);
    }
}

void applyCaptureSettings(const TsmHost* host, void* game, const CaptureSettings& settings)
{
    auto* config = host->exeBase + configRva;
    bool changed = false;
    if (settings.enabled >= 0 || settings.frequency) {
        using Value = int* (*)(void*, const char*);
        const auto get = read<Value>(host->exeBase, 0x8b19c0);
        if (get && settings.enabled >= 0) {
            auto* enabled = get(config, enabledKey);
            if (memoryBytes(enabled, true) >= sizeof(int)) {
                *enabled = settings.enabled;
                changed = true;
            }
        }
        if (get && settings.frequency) {
            auto* frequency = get(config, frequencyKey);
            if (memoryBytes(frequency, true) >= sizeof(int)) {
                *frequency = settings.frequency;
                write(game, captureTimer, float(*frequency));
                changed = true;
            }
        }
    }
    if (settings.prefix[0]) {
        using Value = char* (*)(void*, const char*);
        const auto get = read<Value>(host->exeBase, 0x8b1d60);
        auto* prefix = get ? get(config, prefixKey) : nullptr;
        if (memoryBytes(prefix, true) >= settings.prefix.size()) {
            std::memcpy(prefix, settings.prefix.data(), settings.prefix.size());
            changed = true;
        }
    }
    if (changed) saveConfig(host);
}

int prefixCharacter(ImGuiInputTextCallbackData* edit)
{
    const auto value = edit->EventChar;
    return !((value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z') ||
             (value >= '0' && value <= '9') || value == '_' || value == '-');
}

} // namespace

bool drawHelp(const TsmHost* host, void* game)
{
    if (!matchesGame(host, game) || !helpBuild(host)) return false;
    const auto groups = span(host, game, helpCategories, 0x28, 64);
    if (help.groups != groups.first) {
        help = {};
        help.groups = groups.first;
    }
    if (!groups.count) {
        ImGui::TextDisabled("No help topics available");
        return true;
    }
    const auto* group = help.category < 0 ? nullptr : groups.at(std::size_t(help.category));
    if (!group) {
        const float font = ImGui::GetTextLineHeight();
        const int columns = ImGui::GetContentRegionAvail().x > font * 31 ? 2 : 1;
        if (ImGui::BeginTable("Help categories", columns, ImGuiTableFlags_SizingStretchSame)) {
            for (std::size_t i = 0; i < groups.count; ++i) {
                ImGui::TableNextColumn();
                const auto* entry = groups.at(i);
                ImGui::PushID(entry);
                const float side = font * 3.8f;
                helpImage(host, read<const void*>(entry, 0), side);
                const auto label = localized(host, read<int>(entry, 0xc), "Help category");
                if (ImGui::Selectable(label.c_str(), false, 0, {0, side})) help.category = int(i);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        return true;
    }
    if (ImGui::SmallButton("Back to categories")) {
        help.category = -1;
        return true;
    }
    const auto topics = span(host, group, 0x10, sizeof(void*), 256);
    helpImage(host, read<const void*>(group, 0), ImGui::GetTextLineHeight() * 4.5f);
    ImGui::BeginGroup();
    ImGui::SeparatorText(localized(host, read<int>(group, 0xc), "Questions and answers").c_str());
    textBlock(localized(host, read<int>(group, 0x8)));
    ImGui::EndGroup();
    if (ImGui::BeginChild("Questions", {0, 0})) {
        for (std::size_t i = 0; i < topics.count; ++i) {
            const auto* entry = topics.pointer(i);
            if (!topicOwned(host, game, entry)) continue;
            const auto id = read<int>(entry, 0);
            const auto label = localized(host, id, "Help topic");
            ImGui::PushID(entry);
            if (ImGui::Selectable(label.c_str())) request(Request::Help, entry);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    return true;
}

bool helpArticleWindowSupported(const TsmHost* host, const void* game, const void* window)
{
    return matchesGame(host, game) && helpBuild(host) &&
           helpWindowTopic(host, game, static_cast<const Byte*>(window));
}

bool drawHelpArticles(const TsmHost* host, void* game, bool closeRequested)
{
    if (!matchesGame(host, game) || !helpBuild(host)) return false;
    const auto topics = span(host, game, helpTopics, 0x20, 1024);
    if (topics.first != helpWindowRegistry) {
        helpWindowRegistry = topics.first;
        helpWindows.clear();
    }
    const auto* focusTopic = std::exchange(focusedHelpTopic, nullptr);
    const auto windows = span(host, game, worldWindows, sizeof(void*), 4096);
    helpWindows.erase(std::remove_if(helpWindows.begin(), helpWindows.end(), [&](const HelpWindow& entry) {
        return !windows.containsPointer(entry.window) || helpWindowTopic(host, game, entry.window) != entry.article.topic;
    }), helpWindows.end());

    const auto* viewport = ImGui::GetMainViewport();
    const float line = ImGui::GetTextLineHeight();
    const auto heading = localized(host, 19000, "Questions and answers");
    const auto& colors = ImGui::GetStyle().Colors;
    ImGui::PushStyleColor(ImGuiCol_TitleBg, colors[ImGuiCol_Header]);
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive, colors[ImGuiCol_HeaderActive]);
    ImGui::PushStyleColor(ImGuiCol_TitleBgCollapsed, colors[ImGuiCol_Header]);
    bool consumedClose = false;
    int displayed = 0;
    // The native registry is front-first. Lay it out back-first so a newly focused article draws on top.
    for (std::size_t i = windows.count; i > 0; --i) {
        const auto* window = windows.pointer(i - 1);
        const auto* topic = helpWindowTopic(host, game, window);
        if (!topic) continue;
        auto found = std::find_if(helpWindows.begin(), helpWindows.end(),
                                  [window](const HelpWindow& entry) { return entry.window == window; });
        if (found == helpWindows.end()) {
            helpWindows.push_back({window, readArticle(host, game, topic)});
            found = std::prev(helpWindows.end());
            if (window[1]) ImGui::SetNextWindowCollapsed(true, ImGuiCond_Once);
            else ImGui::SetNextWindowFocus();
        }
        if (focusTopic == topic) {
            ImGui::SetNextWindowCollapsed(false);
            ImGui::SetNextWindowFocus();
        }
        char id[48]{};
        std::snprintf(id, sizeof id, "###Help answer %p", static_cast<const void*>(window));
        const auto title = heading + id;
        const float stagger = (displayed++ % 5) * line;
        const float width = std::min(line * 31, viewport->WorkSize.x * .52f);
        const float left = std::max(0.f, std::min(viewport->WorkSize.x * .52f + stagger,
                                                  viewport->WorkSize.x - width - line));
        ImGui::SetNextWindowPos({viewport->WorkPos.x + left,
                                viewport->WorkPos.y + viewport->WorkSize.y * .14f + stagger}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({width,
                                 std::min(line * 24, viewport->WorkSize.y * .70f)}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowBgAlpha(1.f);
        bool open = true;
        if (ImGui::Begin(title.c_str(), &open, ImGuiWindowFlags_NoSavedSettings)) {
            const auto& article = found->article;
            textBlock(article.title);
            review::nameHoverRegion(article.title.c_str());
            if (ImGui::SmallButton("Close answer")) open = false;
            if (memoryBytes(window + windowAutoClose, true)) {
                ImGui::SameLine();
                const bool pinned = !window[windowAutoClose];
                if (framedIconButton(pinned ? "Unpin answer" : "Pin answer",
                                     gameSprite(host, game, pinned ? 0xb038 : 0xb030), line))
                    write<Byte>(const_cast<Byte*>(window), windowAutoClose, pinned);
            }
            ImGui::Separator();
            ImGui::PushID(article.topic);
            if (ImGui::BeginChild("Answer")) {
                if (article.parts.empty()) ImGui::TextDisabled("Answer unavailable");
                else ArticleLayout{}.draw(article);
            }
            ImGui::EndChild();
            ImGui::PopID();
        }
        if (closeRequested && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
            open = false;
            consumedClose = true;
        }
        const bool minimized = ImGui::IsWindowCollapsed();
        if (minimized != bool(window[1]) && memoryBytes(window + 1, true))
            write<Byte>(const_cast<Byte*>(window), 1, minimized);
        ImGui::End();
        if (!open) request(Request::CloseHelp, window);
    }
    ImGui::PopStyleColor(3);
    return consumedClose;
}

std::string takeHelpSidebarLink()
{
    return std::exchange(helpSidebarLink, {});
}

bool openConstructionGuide(const TsmHost* host, void* game, int category, int group)
{
    if (!matchesGame(host, game) || !helpBuild(host)) return false;
    const auto* topic = static_cast<const Byte*>(construction::constructionGuide(game, category, group));
    auto article = readArticle(host, game, topic);
    if (article.parts.empty()) return false;
    guide = std::move(article);
    guideRegistry = construction::catalogueRegistry(game);
    guideFocus = true;
    return true;
}

bool drawConstructionGuide(const TsmHost* host, void* game, bool closeRequested)
{
    if (!guide.topic) return false;
    if (!matchesGame(host, game) || guideRegistry != construction::catalogueRegistry(game) ||
        !topicOwned(host, game, guide.topic)) {
        guide = {};
        return false;
    }
    if (closeRequested) {
        guide = {};
        return true;
    }
    if (std::exchange(guideFocus, false)) ImGui::SetNextWindowFocus();
    const auto viewport = ImGui::GetMainViewport();
    const float line = ImGui::GetTextLineHeight();
    ImGui::SetNextWindowPos({viewport->WorkPos.x + viewport->WorkSize.x * .27f,
                             viewport->WorkPos.y + viewport->WorkSize.y * .14f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({std::min(line * 28, viewport->WorkSize.x * .7f),
                              std::min(line * 25, viewport->WorkSize.y * .7f)}, ImGuiCond_FirstUseEver);
    bool open = true;
    if (ImGui::Begin("Construction guide", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
        textBlock(guide.title);
        if (ImGui::SmallButton("Close construction guide")) open = false;
        ImGui::Separator();
        ImGui::PushID(guide.topic);
        if (ImGui::BeginChild("Illustrated guide", {0, 0}, 0, ImGuiWindowFlags_AlwaysVerticalScrollbar))
            ArticleLayout{}.draw(guide);
        ImGui::EndChild();
        ImGui::PopID();
    }
    ImGui::End();
    if (!open) guide = {};
    return true;
}

void takeConstructionGuideLink(int& category, int& group, int& tool)
{
    const auto link = std::exchange(guideLink, {});
    category = link.category;
    group = link.group;
    tool = link.tool;
}

bool drawObjectives(const TsmHost* host, void* game)
{
    if (!matchesGame(host, game) || !objectivesBuild(host)) return false;
    const auto pages = span(host, game, objectivePages, sizeof(void*), 512);
    if (pages.count) {
        const int page = std::clamp(read<int>(game, objectivePageIndex), 0, int(pages.count) - 1);
        ImGui::BeginDisabled(page == 0);
        if (ImGui::SmallButton("Previous")) request(Request::ObjectivePage, nullptr, page - 1);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::Text("%d / %zu", page + 1, pages.count);
        ImGui::SameLine();
        ImGui::BeginDisabled(page + 1 >= int(pages.count));
        if (ImGui::SmallButton("Next")) request(Request::ObjectivePage, nullptr, page + 1);
        ImGui::EndDisabled();
        const auto* item = pages.pointer(std::size_t(page));
        if (!host->readablePtr(item, 0x98)) return true;
        const auto title = objectString(host, item + 0x40);
        if (!title.empty()) {
            ImGui::SeparatorText(title.c_str());
            review::nameHoverRegion(title.c_str());
        }
        const auto requirements = span(host, item, 0x60, sizeof(void*), 512);
        if (ImGui::BeginChild("Objective checklist", {0, 0})) {
            for (std::size_t i = 0; i < requirements.count; ++i) {
                const auto* row = requirements.pointer(i);
                if (!host->readablePtr(row, 0x21)) continue;
                helpImage(host, read<const void*>(game, read<Byte>(row, 0x20) ? 0xb4d8 : 0xb4d0), ImGui::GetTextLineHeight());
                const auto description = objectString(host, row);
                textBlock(description);
                review::nameHoverRegion(description.c_str());
            }
            const auto body = objectString(host, item + 0x78);
            textBlock(body);
            review::nameHoverRegion(body.c_str());
        }
        ImGui::EndChild();
        return true;
    }
    const auto tasks = span(host, game, scenarioTasks, sizeof(void*), 512);
    if (read<void*>(game, 0x13788) || !tasks.count) {
        textBlock(localized(host, 0xafc9, "No active objectives"));
    } else {
        for (std::size_t i = 0; i < tasks.count; ++i) {
            const auto* task = tasks.pointer(i);
            if (!host->readablePtr(task, 0x48)) continue;
            auto title = utf8(boundedText(read<const wchar_t*>(task, 0x28), 4096));
            if (title.empty()) title = localized(host, read<int>(task, 0x14), "Scenario objective");
            ImGui::PushID(task);
            if (ImGui::Selectable(title.c_str())) request(Request::Objective, task);
            ImGui::PopID();
        }
    }
    if (!read<void*>(game, 0x13788)) objectiveProgress(host, game);
    return true;
}

bool scenarioObjectivesOpen(const TsmHost* host, const void* game)
{
    if (!matchesGame(host, game) || !scenarioObjectivesBuild(host)) return false;
    const auto* active = read<const Byte*>(game, activeSidebarPanel);
    if (!active || !span(host, game, sidebarRecords, 0x68, 128).containsRecord(active) ||
        boundedText(reinterpret_cast<const char*>(active + 1), 0x43) != "objectives") return false;
    const auto pages = span(host, game, objectivePages, sizeof(void*), 512);
    if (!pages.count) return false;
    const int page = std::clamp(read<int>(game, objectivePageIndex), 0, int(pages.count) - 1);
    return host->readablePtr(pages.pointer(std::size_t(page)), 0x98);
}

bool closeScenarioObjectives(const TsmHost* host, void* game)
{
    if (!scenarioObjectivesOpen(host, game) || memoryBytes(static_cast<Byte*>(game) + activeSidebarPanel, true) < sizeof(void*))
        return false;
    write(game, activeSidebarPanel, static_cast<const void*>(nullptr));
    return true;
}

float drawScenarioRequirementTally(const TsmHost* host, const void* game, float top, bool textured)
{
    constexpr Byte draw[]{0x4c, 0x8b, 0xdc, 0x57, 0x41, 0x57, 0x48, 0x81, 0xec, 0xe8, 0x01, 0x00, 0x00};
    if (!matchesGame(host, game) || !bytesAt(host, 0x5f5c80, draw)) return top;
    const auto tallies = span(host, game, scenarioTallies, sizeof(void*), 128);
    if (!tallies.count) return top;
    const float topBeforeTallies = top;
    const auto paper = textured ? gameSprite(host, game, 0xaf78) : Sprite{};
    const auto display = ImGui::GetIO().DisplaySize;
    const float font = ImGui::GetFontSize();
    const float margin = font * .3f;
    constexpr auto flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration |
                           ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                           ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing;
    for (std::size_t i = 0; i < tallies.count && top < display.y / 2.f; ++i) {
        const auto* tally = tallies.pointer(i);
        if (!host->readablePtr(tally, 0xd8)) continue;
        const auto title = utf8(boundedText(read<const wchar_t*>(tally, 0x80), 4096));
        if (title.empty()) continue;
        const auto pictures = span(host, tally, 0x90, sizeof(void*), 64);
        const auto current = span(host, tally, 0xa8, sizeof(float), 64);
        const auto targets = span(host, tally, 0xc0, sizeof(float), 64);
        if (current.count != targets.count || current.count != pictures.count) continue;
        char window[48];
        std::snprintf(window, sizeof window, "##Scenario requirement %zu", i);
        ImGui::SetNextWindowPos({display.x * .5f, top + margin}, ImGuiCond_Always, {.5f, 0.f});
        ImGui::SetNextWindowSizeConstraints({0.f, 0.f}, {display.x * .75f, display.y * .45f});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {font * .8f, margin});
        if (ImGui::Begin(window, nullptr, flags | (paper.image ? ImGuiWindowFlags_NoBackground : 0))) {
            const auto pos = ImGui::GetWindowPos();
            const auto size = ImGui::GetWindowSize();
            const float edge = std::min(size.y * .5f, size.x * .5f);
            if (paper.image) drawNineSlice(paper, pos, size, {edge, edge, {0.f, .25f, .75f, 1.f}, font * 4.f},
                                          {0.f, 0.f, {0.f, 0.f, 1.f, 1.f}});
            std::string reviewLabel;
            const auto color = read<Byte>(tally, 0x89) ? ImVec4{0.f, .6f, 0.f, 1.f} : ImVec4{.6f, 0.f, 0.f, 1.f};
            for (std::size_t n = 0; n < current.count; ++n) {
                const auto amount = tallyAmount(read<float>(current.at(n), 0), read<float>(targets.at(n), 0));
                if (!amount.empty()) {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(amount.c_str());
                    ImGui::SameLine();
                    reviewLabel += amount + " ";
                }
                const float iconSize = ImGui::GetFrameHeight();
                const auto picture = managedSprite(host, pictures.pointer(n));
                if (picture.image) ImGui::Image(picture.image, {iconSize, iconSize}, picture.min, picture.max);
                else ImGui::Dummy({iconSize, iconSize});
                ImGui::SameLine();
            }
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::PushTextWrapPos(display.x * .72f);
            ImGui::TextUnformatted(title.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
            reviewLabel += title;
            review::nameDisplayRegion("Scenario requirement tally", reviewLabel.c_str(), pos, {pos.x + size.x, pos.y + size.y});
            top = pos.y + size.y;
        }
        ImGui::End();
        ImGui::PopStyleVar();
    }
    return top > topBeforeTallies ? top + margin : top;
}

bool drawScripts(const TsmHost* host, void* game)
{
    if (!matchesGame(host, game) || !scriptsBuild(host)) return false;
    const auto active = span(host, game, runningScripts, sizeof(void*), 1024);
    const auto available = span(host, game, availableScripts, sizeof(void*), 4096);
    ImGui::Text("%s %zu", localized(host, 0x9098, "Currently running scripts").c_str(), active.count);
    ImGui::SameLine();
    ImGui::BeginDisabled(!active.count);
    if (ImGui::SmallButton(localized(host, 0x9099, "Stop all scripts").c_str())) request(Request::ScriptStopAll);
    review::nameItem("Stop all scripts");
    ImGui::EndDisabled();
    if (!available.count) {
        ImGui::TextDisabled("No scripts are available for this republic");
        return true;
    }
    if (ImGui::BeginChild("Available scripts", {0, 0}) &&
        ImGui::BeginTable("Script list", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Script", ImGuiTableColumnFlags_WidthStretch, 1.f);
        ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 5.f);
        ImGuiListClipper clipper;
        const float side = ImGui::GetTextLineHeight() * 1.8f;
        clipper.Begin(int(available.count));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                ImGui::TableNextRow(ImGuiTableRowFlags_None, side);
                const auto* item = available.pointer(std::size_t(i));
                if (!scriptDescriptor(host, item)) continue;
                ImGui::PushID(item);
                const auto name = scriptLabel(item);
                const auto* package = read<const Byte*>(item, 0x18);
                const bool running = isScriptRunning(host, game, item);
                ImGui::TableNextColumn();
                const auto image = managedSprite(host, read<const void*>(item, 0));
                if (image.image) {
                    ImGui::Image(image.image, {side, side}, image.min, image.max);
                    drawSpriteOverlay(gameSprite(host, game, package[0] ? 0xb838 : 0xb830),
                                      ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
                } else {
                    ImGui::Dummy({side, side});
                }
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(name.c_str());
                if (running) itemTooltip("%s", localized(host, 0x9097, "Running").c_str());
                ImGui::TableNextColumn();
                const auto action = running ? localized(host, 0x909b, "Stop script") : std::string("Start");
                if (ImGui::SmallButton(action.c_str())) request(running ? Request::ScriptStop : Request::ScriptStart, item);
                review::nameItem((std::string(running ? "Stop " : "Start ") + name).c_str());
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    return true;
}

bool readScriptConfirmation(const TsmHost* host, void* game, ScriptOperation operation,
                            const void* descriptor, std::string& name)
{
    if (!matchesGame(host, game) || !scriptsBuild(host)) return false;
    if (operation == ScriptOperation::StopAll)
        return !descriptor && span(host, game, runningScripts, sizeof(void*), 1024).count != 0;
    const auto* item = static_cast<const Byte*>(descriptor);
    if (!span(host, game, availableScripts, sizeof(void*), 4096).containsPointer(item) ||
        !scriptDescriptor(host, item) || isScriptRunning(host, game, item) != (operation == ScriptOperation::Stop))
        return false;
    name = scriptLabel(item);
    return !name.empty();
}

bool confirmScriptOperation(const TsmHost* host, void* game, ScriptOperation operation, const void* descriptor)
{
    std::string name;
    if (!readScriptConfirmation(host, game, operation, descriptor, name)) return false;
    switch (operation) {
    case ScriptOperation::Start:
        return nativeScriptStart(host, game, static_cast<const Byte*>(descriptor));
    case ScriptOperation::Stop: {
        constexpr Byte stop[]{0x40, 0x53, 0x56, 0x48, 0x81, 0xec, 0x58, 0x06, 0, 0};
        if (!bytesAt(host, 0x5f2e70, stop)) return false;
        reinterpret_cast<void (*)(void*, const void*)>(host->exeBase + 0x5f2e70)(game, descriptor);
        break;
    }
    case ScriptOperation::StopAll: {
        constexpr Byte stopAll[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0x81, 0x78, 0x3c, 1, 0};
        if (!bytesAt(host, 0x5f50e0, stopAll)) return false;
        reinterpret_cast<void (*)(void*)>(host->exeBase + 0x5f50e0)(game);
        break;
    }
    }
    return true;
}

bool drawTimeLapse(const TsmHost* host, void* game)
{
    if (!matchesGame(host, game) || !captureBuild(host)) return false;
    using ReadInt = int (*)(void*, const char*);
    using ReadString = const char* (*)(void*, const char*);
    const auto integer = read<ReadInt>(host->exeBase, 0x8b10c8);
    const auto string = read<ReadString>(host->exeBase, 0x8b1d60);
    if (!integer || !string) return false;
    auto* config = host->exeBase + configRva;
    const bool capturing = read<int>(game, captureMode) != 0 || read<Byte>(game, captureRestore) != 0;
    const bool hasCamera = validView(savedView(host));
    const auto cameraAction = [&](std::size_t texture, const char* name, int help, Request action) {
        const auto icon = gameSprite(host, game, texture);
        const auto caption = localized(host, help, name);
        const float side = ImGui::GetTextLineHeight() * 1.65f;
        const float inset = std::round(side * .10f);
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, {0.f, .5f});
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {icon.image ? side + inset : inset, inset});
        if (ImGui::Button(name, {-1.f, side})) request(action);
        ImGui::PopStyleVar(2);
        review::nameItem(name);
        if (icon.image) {
            const auto corner = ImGui::GetItemRectMin();
            drawSpriteOverlay(icon, {corner.x + inset, corner.y + inset},
                              {corner.x + side - inset, corner.y + side - inset});
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
            tooltip("%s", caption.c_str());
    };
    ImGui::BeginDisabled(capturing);
    cameraAction(0xbea0, "Take screenshot", 0x13881, Request::Screenshot);
    cameraAction(0xbe90, "Save this camera position", 0x13882, Request::SaveCamera);
    ImGui::BeginDisabled(!hasCamera);
    cameraAction(0xbe98, "Restore saved position", hasCamera ? 0x13883 : 0x13887, Request::RestoreCamera);
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::Separator();
    bool enabled = integer(config, enabledKey) != 0;
    if (live_ui::checkbox(localized(host, 0x13885, "Enable time-lapse").c_str(), &enabled))
        captureSettings.enabled = int(enabled);
    review::nameItem("Enable time-lapse");
    const float timer = read<float>(game, captureTimer);
    if (capturing) {
        ImGui::TextDisabled("Capturing screenshot");
        review::nameHoverRegion("Capturing screenshot");
    } else if (enabled) {
        if (timer > 0 && std::isfinite(timer)) ImGui::TextDisabled("Next capture in %.0f seconds", std::ceil(timer));
        else ImGui::TextDisabled("Waiting for next capture");
        review::nameHoverRegion("Time-lapse recording");
    }

    static int lastFrame{};
    static bool editingPrefix{};
    static bool editingFrequency{};
    static const char* frequencyError{};
    static std::array<char, 64> prefix{};
    static std::array<char, 16> frequency{};
    const int frame = ImGui::GetFrameCount();
    const bool opening = lastFrame + 1 != frame;
    const bool cancelEdit = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (opening || !editingPrefix) {
        const auto value = boundedText(string(config, prefixKey), prefix.size());
        prefix = {};
        if (!value.empty()) std::memcpy(prefix.data(), value.data(), value.size());
    }
    if (opening || !editingFrequency)
        std::snprintf(frequency.data(), frequency.size(), "%d", std::max(1, integer(config, frequencyKey)));
    if (opening || cancelEdit) frequencyError = nullptr;
    lastFrame = frame;
    ImGui::TextUnformatted(localized(host, 0x13884, "Image prefix").c_str());
    ImGui::SetNextItemWidth(-1.f);
    const bool prefixEnter = ImGui::InputText("##time-lapse prefix", prefix.data(), prefix.size(),
                                             ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackCharFilter,
                                             prefixCharacter);
    review::nameItem("Image prefix");
    if (!cancelEdit && (prefixEnter || ImGui::IsItemDeactivatedAfterEdit()) && prefix[0])
        captureSettings.prefix = prefix;
    editingPrefix = ImGui::IsItemActive();

    ImGui::TextUnformatted(localized(host, 0x13886, "Frequency (seconds)").c_str());
    ImGui::SetNextItemWidth(-1.f);
    const bool frequencyEnter = ImGui::InputText("##time-lapse interval", frequency.data(), frequency.size(),
                                                ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsDecimal);
    review::nameItem("Frequency (seconds)");
    if (ImGui::IsItemEdited()) frequencyError = nullptr;
    if (!cancelEdit && (frequencyEnter || ImGui::IsItemDeactivatedAfterEdit())) {
        auto* end = frequency.data() + std::strlen(frequency.data());
        std::replace(frequency.data(), end, ',', '.');
        const auto* first = frequency.data();
        if (*first == '+' && first[1] != '-') ++first;
        double seconds{};
        const auto result = std::from_chars(first, end, seconds, std::chars_format::fixed);
        frequencyError = nullptr;
        if (result.ec == std::errc::result_out_of_range || seconds >= double(std::numeric_limits<int>::max()) + 1.)
            frequencyError = "Interval is too large.";
        else if (result.ec != std::errc{} || result.ptr != end)
            frequencyError = "Enter a number of seconds.";
        else
            captureSettings.frequency = int(std::max(seconds, 1.));
    }
    editingFrequency = ImGui::IsItemActive();
    if (frequencyError) {
        ImGui::TextWrapped("%s", frequencyError);
        review::nameHoverRegion("Invalid time-lapse interval");
    }
    ImGui::TextDisabled("Images are saved in media_soviet/screenshots.");
    return true;
}

void pollScreenshotBinding(const TsmHost* host, void* game)
{
    constexpr Byte hotkey[]{0xff, 0x15, 0xe2, 0x5a, 0x57, 0x00, 0x84, 0xc0, 0x74, 0x07,
                            0x45, 0x89, 0xae, 0xa8, 0xbe, 0x00, 0x00};
    if (capturesTextInput() || !matchesGame(host, game) || !bytesAt(host, 0x33c1d8, hotkey)) return;
    using ButtonPress = bool (*)(void*, const char*);
    const auto pressed = read<ButtonPress>(host->exeBase, 0x8b1cc0);
    if (pressed && pressed(host->exeBase + 0xa9ec50, "SCREENSHOT")) write(game, captureMode, 1);
}

construction::GuideLink tutorialConstructionHint(const TsmHost* host, void* game, const char* activeTool)
{
    constexpr Byte cue[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x70, 0x83, 0xb9, 0x30, 0x32, 0x01, 0x00, 0x00};
    if (!matchesGame(host, game) || !bytesAt(host, 0x650350, cue) ||
        read<int>(game, tutorialStep) < 0 || read<float>(game, tutorialDelay) > 0.f ||
        read<float>(game, tutorialSuccessTimer) > 0.f) return {};
    const auto key = boundedText(reinterpret_cast<const char*>(static_cast<const Byte*>(game) + tutorialTool), 0x80);
    if (key.empty() || key == activeTool) return {};
    const auto* registry = construction::catalogueRegistry(game);
    if (!registry) return {};

    static const void* previousRegistry{};
    static std::string previousKey;
    static construction::GuideLink link;
    if (registry != previousRegistry || key != previousKey) {
        previousRegistry = registry;
        previousKey = key;
        construction::Tool tool;
        construction::readGuideTool(game, key, tool, link);
    }
    return link;
}

void drawTutorialConstructionCue(TutorialConstructionCue cue)
{
    const char* label = "Choose tutorial construction tool";
    if (cue == TutorialConstructionCue::Category) label = "Open tutorial construction category";
    if (cue == TutorialConstructionCue::Group) label = "Open tutorial construction group";
    drawTutorialControlCue("Tutorial construction cue", label);
}

void drawTutorialControlCue(const char* region, const char* label)
{
    if (!ImGui::IsItemVisible()) return;
    ImRect bounds(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    bounds.ClipWith(ImGui::GetCurrentWindowRead()->ClipRect);
    if (bounds.GetWidth() < 4.f || bounds.GetHeight() < 4.f) return;
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRect(bounds.Min, bounds.Max, IM_COL32(44, 27, 16, 255), 3.f, 0, 4.f);
    draw->AddRect(bounds.Min, bounds.Max, IM_COL32(246, 198, 111, 255), 3.f, 0, 2.f);
    review::nameDisplayRegion(region, label, bounds.Min, bounds.Max);
}

bool readTutorialMapTarget(const TsmHost* host, const void* game, const ImVec2& display, ImVec2& screen)
{
    constexpr Byte marker[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x18, 0x55};
    return matchesGame(host, game) && bytesAt(host, 0x650670, marker) &&
           read<int>(game, tutorialStep) >= 0 && read<float>(game, tutorialDelay) <= 0.f &&
           read<float>(game, tutorialSuccessTimer) <= 0.f && projectTutorialMapTarget(host, game, display, screen);
}

void drawTutorialGuide(const TsmHost* host, const void* game, float hudHeight, float railWidth)
{
    constexpr Byte prompt[]{0x40, 0x53, 0xb8, 0x90, 0x10, 0x00, 0x00, 0xe8};
    static int previousStep = -1;
    if (!matchesGame(host, game) || !bytesAt(host, 0x651640, prompt) ||
        read<int>(game, tutorialStep) < 0 || read<float>(game, tutorialDelay) > 0.f) {
        previousStep = -1;
        return;
    }

    const auto step = read<int>(game, tutorialStep);
    const bool success = read<float>(game, tutorialSuccessTimer) > 0.f;
    auto message = localized(host, read<int>(game, success ? tutorialSuccessText : tutorialText));
    if (message.empty()) return;
    message.erase(std::remove(message.begin(), message.end(), '\r'), message.end());

    const auto display = ImGui::GetIO().DisplaySize;
    const float em = ImGui::GetFontSize();
    const float width = std::min(em * 27.f, display.x - railWidth - 2.f * em);
    if (width <= 4.f * em || display.y <= hudHeight + 4.f * em) return;
    const auto& style = ImGui::GetStyle();
    const float bodyWidth = width - 2.f * style.WindowPadding.x - style.ScrollbarSize;
    const float bodyHeight = ImGui::CalcTextSize(message.c_str(), nullptr, false, bodyWidth).y;
    ImVec2 position{(display.x + railWidth - width) * .5f, hudHeight + .5f * em};
    ImVec2 size{width, std::min(bodyHeight + 2.f * style.WindowPadding.y + 2.f * ImGui::GetTextLineHeightWithSpacing(),
                                (display.y - hudHeight) * .46f)};
    ImVec2 target;
    const bool hasTarget = readTutorialMapTarget(host, game, display, target);
    if (hasTarget) {
        // ImGui captures the whole window, including padding outside the text and scrollbar.
        const auto* quickTools = ImGui::FindWindowByName("##Construction quick tools");
        const bool quickToolsVisible = quickTools && quickTools->Active && !quickTools->Hidden;
        const auto bounds = quickToolsVisible ? quickTools->Rect() : ImRect{};
        const float clearance = em + std::max(style.TouchExtraPadding.x, style.TouchExtraPadding.y);
        positionTutorialGuide(position, size, target, display, railWidth, clearance,
                              quickToolsVisible ? &bounds : nullptr);
        if (size.y < style.WindowMinSize.y) {
            drawTutorialMapTarget(target, display);
            return;
        }
    }
    ImGui::SetNextWindowPos(position, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size);
    if (step != previousStep) ImGui::SetNextWindowScroll({-1.f, 0.f});
    previousStep = step;
    constexpr auto flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                           ImGuiWindowFlags_NoNavFocus;
    if (ImGui::Begin("Tutorial guide", nullptr, flags)) {
        const auto bounds = ImGui::GetCurrentWindowRead()->Rect();
        review::nameDisplayRegion("HUD bounds", "Tutorial guide", bounds.Min, bounds.Max);
        const auto title = localized(host, 0x9ab5, "Tutorial");
        ImGui::TextColored(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram), "%s", title.c_str());
        ImGui::Separator();
        textBlock(message);
        review::nameHoverRegion(message.c_str());
    }
    ImGui::End();
    if (hasTarget) drawTutorialMapTarget(target, display);
}

void requestObjectivesVisit()
{
    request(Request::ReadObjectives);
}

void applyProgressionViews(const TsmHost* host, void* game)
{
    const auto command = pending;
    const auto settings = captureSettings;
    pending = {};
    captureSettings = {};
    if (!matchesGame(host, game) || read<Byte>(game, 0xffe)) return;
    if ((settings.enabled >= 0 || settings.frequency || settings.prefix[0]) && captureBuild(host))
        applyCaptureSettings(host, game, settings);
    switch (command.request) {
    case Request::None: break;
    case Request::Help:
        if (helpBuild(host) && topicOwned(host, game, command.target)) {
            const auto id = read<int>(command.target, 0);
            if (specialTopic(id)) {
                write<const void*>(game, 0x11850, nullptr);
                openWindow(host, game, 4, nullptr, 4, id == 0x4a76 ? 0x24 : 0x22);
            } else {
                openWindow(host, game, 2, command.target, 7, 0);
                // The allocator can keep the existing window for the same topic.
                focusedHelpTopic = command.target;
            }
        }
        break;
    case Request::CloseHelp:
        if (helpArticleWindowSupported(host, game, command.target) &&
            span(host, game, worldWindows, sizeof(void*), 4096).containsPointer(command.target))
            native::releaseDetachedWindow(game, command.target);
        break;
    case Request::Objective:
        if (objectivesBuild(host) && !read<void*>(game, 0x13788) &&
            span(host, game, scenarioTasks, sizeof(void*), 512).containsPointer(command.target) &&
            host->readablePtr(command.target, 0x48))
            openWindow(host, game, 4, command.target, 4, 0x29);
        break;
    case Request::ObjectivePage:
        if (objectivesBuild(host) && command.number >= 0 &&
            std::size_t(command.number) < span(host, game, objectivePages, sizeof(void*), 512).count)
            write(game, objectivePageIndex, command.number);
        break;
    case Request::ReadObjectives:
        if (objectivesBuild(host)) visitObjectives(host, game);
        break;
    case Request::ScriptStart:
    case Request::ScriptStop:
        if (scriptsBuild(host) && span(host, game, availableScripts, sizeof(void*), 4096).containsPointer(command.target) &&
            scriptDescriptor(host, command.target)) {
            const bool stopping = command.request == Request::ScriptStop;
            if (isScriptRunning(host, game, command.target) == stopping)
                openWindow(host, game, 1, command.target, 4, stopping ? 0x25 : 0x1c, stopping ? 0x909b : 0x9094);
        }
        break;
    case Request::ScriptStopAll:
        if (scriptsBuild(host) && span(host, game, runningScripts, sizeof(void*), 1024).count)
            openWindow(host, game, 1, nullptr, 4, 0x26, 0x9099);
        break;
    default:
        if (captureBuild(host)) applyCapture(host, game, command);
        break;
    }
}

} // namespace live_ui
