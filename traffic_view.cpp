#include "traffic_view.h"

#include "compact_widgets.h"
#include "native_actions.h"
#include "native_render.h"
#include "object_view.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace live_ui::traffic {
namespace {

using Byte = unsigned char;
constexpr std::size_t gameRva = 0xa1ef20, activeTool = 0xd4c8, toolTarget = 0xd338, toolWindow = 0xd340;
constexpr std::size_t objectOffset = 0x240, draftOffset = 0x270, intervalOffset = 0x278;
constexpr std::size_t nodeOffset = 0x88, approachOffset = 0xa0, cycleOffset = 0xb8;
constexpr std::size_t approachSize = 0x1d8, crossingSize = 0x148, nameLength = 64;
constexpr auto addNodesTool = "crossroad_add";
constexpr std::array modeNames{"Uncontrolled", "Road signs", "Traffic lights"};
const void* closeRequest{};

template<class T> T read(const void* object, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const Byte*>(object) + offset, sizeof value);
    return value;
}

template<class T> void write(void* object, std::size_t offset, const T& value)
{
    std::memcpy(static_cast<Byte*>(object) + offset, &value, sizeof value);
}

template<class T> T function(const TsmHost* host, std::size_t rva)
{
    return reinterpret_cast<T>(host->exeBase + rva);
}

bool available(const TsmHost* host)
{
    constexpr Byte body[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
    constexpr Byte cloneCall[]{0xe8, 0x2c, 0x81, 0xaa, 0xff};
    constexpr Byte commitCall[]{0xe8, 0x9e, 0xab, 0xaa, 0xff};
    return host && host->exeBase && host->readablePtr && host->exeSize == 0xae9000 &&
           std::memcmp(host->exeBase + 0x795810, body, sizeof body) == 0 &&
           std::memcmp(host->exeBase + 0x79597f, cloneCall, sizeof cloneCall) == 0 &&
           std::memcmp(host->exeBase + 0x7969ed, commitCall, sizeof commitCall) == 0;
}

bool world(const TsmHost* host, const void* game)
{
    return available(host) && game == host->exeBase + gameRva &&
           read<Byte>(host->exeBase, 0x9dec98) && read<Byte>(game, 0x14509);
}

struct Span {
    Byte* first{};
    std::size_t count{};
    bool valid{};
    Byte* operator[](std::size_t index) const { return first + index; }
};

Span items(const TsmHost* host, const void* object, std::size_t offset, std::size_t stride, std::size_t limit)
{
    const auto first = read<std::uintptr_t>(object, offset);
    const auto end = read<std::uintptr_t>(object, offset + 8);
    const auto capacity = read<std::uintptr_t>(object, offset + 16);
    if (end < first || capacity < end || (end - first) % stride || (capacity - first) % stride ||
        (end - first) / stride > limit || (end != first && !host->readablePtr(reinterpret_cast<void*>(first), end - first)))
        return {};
    return {reinterpret_cast<Byte*>(first), (end - first) / stride, true};
}

struct Cycle {
    int first, second;
    float duration;
};
static_assert(sizeof(Cycle) == 12);

bool validRecord(const TsmHost* host, const void* record)
{
    if (!host->readablePtr(record, crossingSize)) return false;
    const auto mode = static_cast<unsigned>(read<int>(record, 0));
    return mode < modeNames.size() && items(host, record, nodeOffset, 8, 256).valid &&
           items(host, record, approachOffset, approachSize, 256).valid &&
           items(host, record, cycleOffset, sizeof(Cycle), 4096).valid;
}

bool currentWindow(const TsmHost* host, const void* game, const void* window)
{
    if (!world(host, game) || !validWindow(host, window)) return false;
    const auto windows = items(host, game, 0xcb60, sizeof(void*), 1024);
    for (std::size_t i = 0; i < windows.count; ++i)
        if (read<const void*>(windows.first, i * sizeof(void*)) == window) return true;
    return false;
}

bool picking(const TsmHost* host, const void* game, const void* window)
{
    if (read<const void*>(game, toolWindow) != window) return false;
    const auto* tool = read<const char*>(game, activeTool);
    constexpr auto length = sizeof("crossroad_add");
    const auto* draft = read<const void*>(window, draftOffset);
    return draft && draft == read<const void*>(game, toolTarget) && host->readablePtr(tool, length) &&
           std::memcmp(tool, addNodesTool, length) == 0;
}

void clearPicker(const TsmHost* host, void* game, const void* window)
{
    if (read<const void*>(game, toolWindow) != window) return;
    if (picking(host, game, window)) write<const void*>(game, activeTool, nullptr);
    write<const void*>(game, toolTarget, nullptr);
    write<const void*>(game, toolWindow, nullptr);
}

bool changed(const TsmHost* host, const void* live, const void* draft)
{
    return validRecord(host, draft) && !function<bool (*)(const void*, const void*)>(host, 0x240000)(live, draft);
}

void disposeDraft(const TsmHost* host, void* game, void* window)
{
    clearPicker(host, game, window);
    auto* draft = read<void*>(window, draftOffset);
    if (!draft || draft == read<void*>(window, objectOffset) || !validRecord(host, draft)) return;
    write<void*>(window, draftOffset, nullptr);
    write(window, 0x264, 0);
    function<void (*)(void*)>(host, 0x2431f0)(draft);
    function<void (*)(void*, std::size_t)>(host, 0x890c04)(draft, crossingSize);
}

bool commit(const TsmHost* host, void* game, void* window, void* live, void* draft)
{
    auto* manager = read<Byte*>(game, 0x128c0);
    int error = -1;
    if (!host->readablePtr(manager, 0x50) || read<int>(window, 0x264) == 1 ||
        !function<bool (*)(const void*, int*)>(host, 0x2402e0)(draft, &error)) return false;
    clearPicker(host, game, window);
    function<void (*)(void*)>(host, 0x23f360)(live);
    function<void (*)(void*, const void*, bool)>(host, 0x241590)(live, draft, false);
    if (read<int>(live, 0) == 2) function<void (*)(void*, void*)>(host, 0x245730)(live, manager + 0x38);
    else function<void (*)(void*, void*)>(host, 0x111350)(live, manager + 0x38);
    disposeDraft(host, game, window);
    write(window, 0x258, 0);
    write(game, 0xc758, read<const void*>(game, 0xc750));
    return true;
}

void changeMode(const TsmHost* host, void* draft, int mode, int interval)
{
    function<void (*)(void*, int, bool)>(host, 0x2414b0)(draft, mode, true);
    if (mode == 0) return;
    function<void (*)(void*, bool)>(host, 0x2424e0)(draft, false);
    if (mode == 2) function<void (*)(void*, float, bool)>(host, 0x242020)(draft, float(interval), true);
}

int defaultInterval(const TsmHost* host, void* window, const void* live)
{
    auto result = read<int>(window, intervalOffset);
    if (result >= 5 && result <= 60) return result;
    const auto cycles = items(host, live, cycleOffset, sizeof(Cycle), 4096);
    if (cycles.count) {
        const auto first = read<Cycle>(cycles.first, 0).duration;
        if (first >= 5 && first <= 60) {
            result = static_cast<int>(first);
            for (std::size_t i = 1; i < cycles.count; ++i)
                if (read<Cycle>(cycles.first, i * sizeof(Cycle)).duration != first) result = 10;
        }
    }
    if (result < 5 || result > 60) result = 10;
    write(window, intervalOffset, result);
    return result;
}

using Position = std::array<float, 3>;

const void* endpoint(const TsmHost* host, const void* approach)
{
    const auto* road = read<const void*>(approach, 8);
    const auto index = static_cast<std::size_t>(read<int>(approach, 0));
    if (!host->readablePtr(road, 0x40)) return nullptr;
    const auto ends = items(host, road, 0x28, sizeof(void*), 64);
    if (index >= ends.count) return nullptr;
    const auto* entry = read<const void*>(ends.first, index * sizeof(void*));
    return host->readablePtr(entry, 0x10) ? entry : nullptr;
}

void locate(const TsmHost* host, void* game, const void* approach)
{
    const auto* edge = endpoint(host, approach);
    auto* camera = read<void*>(game, 0x40);
    if (!host->readablePtr(edge, 0x20) || !host->readablePtr(camera, 0x10c)) return;
    const auto samples = items(host, edge, 8, 0x18, 4096);
    if (!samples.count) return;
    const auto pos = read<Position>(samples[(samples.count / 2) * 0x18], 0);
    if (std::all_of(pos.begin(), pos.end(), [](float v) { return std::isfinite(v); }))
        function<void (*)(void*, const Position*, bool, float)>(host, 0x017bb0)(camera, &pos, false, 40.f);
}

void showMarkers(const TsmHost* host, void* game, const void* record, bool pending)
{
    const std::array<float, 4> color = pending ? std::array<float, 4>{0, 0, 1, 1}
                                               : std::array<float, 4>{1, 1, 0, 1};
    function<void (*)(const void*, const float*, float)>(host, 0x240650)(record, color.data(), 1.f);
    if (read<int>(game, 0x14) >= 0) return;
    struct Marker {
        const void* node;
        int kind;
        float r, g, b, opacity;
        int padding = 0;
    };
    static_assert(sizeof(Marker) == 32);
    const auto approaches = items(host, record, approachOffset, approachSize, 256);
    for (std::size_t i = 0; i < approaches.count; ++i) {
        const auto* node = endpoint(host, approaches[i * approachSize]);
        if (!node) continue;
        const Marker marker{node, 20, 0, 0, pending ? .7f : 1.f, .8f};
        function<void (*)(void*, const Marker*)>(host, 0x46c680)(static_cast<Byte*>(game) + 0x12ea8, &marker);
    }
}

void warning(const char* label)
{
    ImGui::TextColored({.66f, .20f, .12f, 1.f}, "%s", label);
    review::nameHoverRegion(label);
}

const char* validationWarning(int error, int mode)
{
    switch (error) {
    case 0: return mode == 2 ? "Traffic lights require asphalt on every approach."
                              : "At least one approach must be gravel or better.";
    case 1: return "The intersection needs two main roads.";
    case 2: return "An entrance never receives a green signal.";
    case 3: return "Some roads are too short.";
    default: return "Some roads connect to the same node.";
    }
}

void rename(void* live, void* draft)
{
    static std::array<char, nameLength * 4> input{};
    if (ImGui::Button("Rename intersection")) {
        const auto existing = title(live);
        std::snprintf(input.data(), input.size(), "%s", existing.c_str());
        ImGui::OpenPopup("Intersection name");
    }
    if (!ImGui::BeginPopup("Intersection name")) return;
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool enter = ImGui::InputText("Name", input.data(), input.size(), ImGuiInputTextFlags_EnterReturnsTrue);
    const bool apply = ImGui::Button("Save name");
    if (enter || apply) {
        std::array<wchar_t, nameLength> name{};
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), -1, name.data(), name.size())) {
            write(live, 4, name);
            write(draft, 4, name);
            write(live, 0xd0, Byte(name[0] != 0));
            write(draft, 0xd0, Byte(name[0] != 0));
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndPopup();
}

void approachControls(const TsmHost* host, void* game, void* draft)
{
    if (ImGui::Button("Set priority roads")) {
        function<void (*)(void*)>(host, 0x242800)(draft);
        function<void (*)(void*, bool)>(host, 0x2424e0)(draft, false);
    }
    ImGui::SameLine();
    if (ImGui::Button("Shift priority left")) function<void (*)(void*, bool)>(host, 0x242640)(draft, true);
    ImGui::SameLine();
    if (ImGui::Button("Shift priority right")) function<void (*)(void*, bool)>(host, 0x242640)(draft, false);
    const auto approaches = items(host, draft, approachOffset, approachSize, 256);
    if (!ImGui::BeginTable("Approaches", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) return;
    ImGui::TableSetupColumn("Approach", ImGuiTableColumnFlags_WidthStretch, .8f);
    ImGui::TableSetupColumn("Sign", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Map", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableHeadersRow();
    constexpr std::array signs{"None", "Priority", "Yield", "Stop"};
    for (std::size_t i = 0; i < approaches.count; ++i) {
        auto* approach = approaches[i * approachSize];
        const int sign = std::clamp(read<int>(approach, 0x14), 0, 3);
        const bool exitsOnly = read<Byte>(approach, 0x10) != 0;
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%zu%s", i + 1, exitsOnly ? " (exit)" : "");
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool open = live_ui::beginCombo("##Sign", signs[sign]);
        char label[32]{};
        std::snprintf(label, sizeof label, "Sign on approach %zu", i + 1);
        review::nameItem(label);
        if (open) {
            for (int value = 1; value <= (exitsOnly ? 2 : 3); ++value)
                if (ImGui::Selectable(signs[value], value == sign)) write(approach, 0x14, value);
            ImGui::EndCombo();
        }
        ImGui::TableNextColumn();
        if (ImGui::SmallButton("Locate")) locate(host, game, approach);
        std::snprintf(label, sizeof label, "Locate approach %zu", i + 1);
        review::nameItem(label);
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void cycleControls(const TsmHost* host, void* window, void* live, void* draft, int interval)
{
    using Generate = void (*)(void*, float, bool);
    const auto generate = function<Generate>(host, 0x242020);
    ImGui::SeparatorText("Signal cycles");
    if (ImGui::Button("Generate one green approach")) generate(draft, float(interval), false);
    ImGui::SameLine();
    if (ImGui::Button("Generate two green approaches")) generate(draft, float(interval), true);
    if (ImGui::Button("Add cycle")) function<void (*)(void*, float)>(host, 0x240d90)(draft, float(interval));
    ImGui::SameLine();
    if (ImGui::Button("Remove all cycles")) write(draft, cycleOffset + 8, read<void*>(draft, cycleOffset));
    const auto cycles = items(host, draft, cycleOffset, sizeof(Cycle), 4096);
    const auto approaches = items(host, draft, approachOffset, approachSize, 256);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
    if (ImGui::SliderInt("Default interval", &interval, 5, 60, "%d s", ImGuiSliderFlags_AlwaysClamp))
        write(window, intervalOffset, interval);
    ImGui::SameLine();
    if (ImGui::Button("Set all intervals"))
        for (std::size_t i = 0; i < cycles.count; ++i) write(cycles[i * sizeof(Cycle)], 8, float(interval));
    if (!cycles.count) ImGui::TextDisabled("No signal cycles.");
    std::size_t remove = cycles.count;
    const bool running = read<int>(live, 0) == 2 && read<Byte>(live, 0xd1) && read<Byte>(live, 0xd2);
    const auto configured = items(host, live, cycleOffset, sizeof(Cycle), 4096);
    for (std::size_t i = 0; i < cycles.count; ++i) {
        ImGui::PushID(static_cast<int>(i));
        auto* row = cycles[i * sizeof(Cycle)];
        auto cycle = read<Cycle>(row, 0);
        char heading[40]{};
        const bool active = running && static_cast<int>(i) == read<int>(live, 0xd8);
        std::snprintf(heading, sizeof heading, "Cycle %zu%s", i + 1, active ? "  ·  Active" : "");
        ImGui::SeparatorText(heading);
        if (active) {
            std::snprintf(heading, sizeof heading, "Cycle %zu is active", i + 1);
            review::nameHoverRegion(heading);
        }
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
        if (ImGui::SliderFloat("##Interval", &cycle.duration, 5, 60, "%.0f s", ImGuiSliderFlags_AlwaysClamp))
            write(row, 8, std::round(cycle.duration));
        std::snprintf(heading, sizeof heading, "Cycle %zu interval (%.0f s)", i + 1, double(read<float>(row, 8)));
        review::nameItem(heading);
        ImGui::SameLine();
        ImGui::BeginDisabled(!running || i >= configured.count);
        if (ImGui::SmallButton("Jump to cycle")) {
            write(live, 0xd8, static_cast<int>(i));
            write(live, 0xdc, 0);
        }
        std::snprintf(heading, sizeof heading, "Jump to cycle %zu", i + 1);
        review::nameItem(heading);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::SmallButton("Remove cycle")) remove = i;
        std::snprintf(heading, sizeof heading, "Remove cycle %zu", i + 1);
        review::nameItem(heading);
        std::size_t shown = 0;
        for (std::size_t j = 0; j < approaches.count; ++j) {
            if (read<Byte>(approaches[j * approachSize], 0x10)) continue;
            char approach[32]{};
            std::snprintf(approach, sizeof approach, "Approach %zu", j + 1);
            const auto leg = static_cast<int>(j);
            if (shown++ % 4) ImGui::SameLine();
            const bool clicked = ImGui::Selectable(approach, cycle.first == leg || cycle.second == leg, 0,
                                                    {ImGui::GetFontSize() * 6.2f, 0});
            std::snprintf(heading, sizeof heading, "Cycle %zu approach %zu", i + 1, j + 1);
            review::nameItem(heading);
            if (!clicked) continue;
            if (cycle.first == leg) cycle.first = -1;
            else if (cycle.second == leg) cycle.second = -1;
            else if (cycle.first < 0) cycle.first = leg;
            else {
                if (cycle.second >= 0) cycle.first = cycle.second;
                cycle.second = leg;
            }
            write(row, 0, cycle);
        }
        ImGui::PopID();
    }
    if (remove < cycles.count) {
        auto* row = cycles[remove * sizeof(Cycle)];
        std::memmove(row, row + sizeof(Cycle), (cycles.count - remove - 1) * sizeof(Cycle));
        write(draft, cycleOffset + 8, cycles[(cycles.count - 1) * sizeof(Cycle)]);
    }
}

void drawDiagnostics(const TsmHost* host, void* game, const void* window, const void* live, bool actionable)
{
    if (!ImGui::CollapsingHeader("Traffic diagnostics")) return;
    ImGui::SeparatorText("Blocking vehicle");
    const auto* blocker = read<const void*>(live, 0xe0);
    if (!drawVehicleLink(host, game, window, blocker, actionable)) {
        ImGui::TextDisabled("No blocking vehicle.");
        review::nameHoverRegion("No blocking vehicle.");
    }

    ImGui::SeparatorText("Approaching vehicles");
    const auto approaches = items(host, live, approachOffset, approachSize, 256);
    bool queued = false;
    for (std::size_t i = 0; i < approaches.count; ++i) {
        // The stock collector copies the first pointer from each 16-byte queue record.
        const auto queue = items(host, approaches[i * approachSize], 0x1a8, 0x10, 65536);
        if (!queue.count) continue;
        queued = true;
        ImGui::PushID(static_cast<int>(i));
        char heading[40]{};
        std::snprintf(heading, sizeof heading, "Approach %zu (%zu)", i + 1, queue.count);
        const bool open = ImGui::TreeNode("##queue", "%s", heading);
        review::nameItem(heading);
        if (open) {
            for (std::size_t j = 0; j < queue.count; ++j) {
                ImGui::PushID(static_cast<int>(j));
                drawVehicleLink(host, game, window, read<const void*>(queue[j * 0x10], 0), actionable);
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (!queued) {
        ImGui::TextDisabled("No approaching vehicles.");
        review::nameHoverRegion("No approaching vehicles.");
    }
}

} // namespace

bool validWindow(const TsmHost* host, const void* window)
{
    return available(host) && host->readablePtr(window, 0x28c) && !read<Byte>(window, 0) &&
           read<int>(window, 0x34) == 0 && read<int>(window, 0x23c) == 0 &&
           read<int>(window, 0x248) == 0xa && validRecord(host, read<const void*>(window, objectOffset));
}

bool mapToolActive(const TsmHost* host, void* game)
{
    if (!world(host, game)) return false;
    const auto* window = read<const void*>(game, toolWindow);
    return currentWindow(host, game, window) && picking(host, game, window);
}

bool signalControlsVisible(const TsmHost* host, const void* window)
{
    const auto* draft = read<const void*>(window, draftOffset);
    const auto* live = read<const void*>(window, objectOffset);
    return read<int>(validRecord(host, draft) ? draft : live, 0) == 2;
}

bool keepDraft(const TsmHost* host, void* game, const void* window)
{
    return world(host, game) && validWindow(host, window) &&
           changed(host, read<const void*>(window, objectOffset), read<const void*>(window, draftOffset));
}

bool prepareClose(const TsmHost* host, void* game, const void* window, bool confirm)
{
    if (!currentWindow(host, game, window)) return true;
    auto* entry = const_cast<void*>(window);
    if (confirm && keepDraft(host, game, window)) {
        closeRequest = window;
        write(entry, 1, Byte(0));
        return false;
    }
    clearPicker(host, game, window);
    write(entry, 0x288, 1);
    return true;
}

std::string title(const void* crossing)
{
    std::array<wchar_t, nameLength + 1> name{};
    std::memcpy(name.data(), static_cast<const Byte*>(crossing) + 4, nameLength * sizeof(wchar_t));
    std::array<char, nameLength * 4> utf8{};
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name.data(), -1, utf8.data(), utf8.size(), nullptr, nullptr);
    return utf8.data();
}

void draw(const TsmHost* host, void* game, const void* selected, bool front, bool diagnostics)
{
    if (!currentWindow(host, game, selected)) return;
    auto* window = const_cast<void*>(selected);
    auto* live = read<void*>(window, objectOffset);
    auto* draft = read<void*>(window, draftOffset);
    if (!draft) {
        draft = function<void* (*)(const void*)>(host, 0x23dab0)(live);
        write(window, draftOffset, draft);
    }
    if (!validRecord(host, draft)) return;
    const bool map = picking(host, game, window);
    const auto mode = read<int>(live, 0);
    const auto interval = defaultInterval(host, window, live);
    const bool wasDirty = changed(host, live, draft);
    if (front) showMarkers(host, game, draft, wasDirty);

    const auto nodes = items(host, draft, nodeOffset, sizeof(void*), 256);
    char nodeCount[32]{};
    std::snprintf(nodeCount, sizeof nodeCount, "%zu road %s", nodes.count, nodes.count == 1 ? "node" : "nodes");
    ImGui::TextDisabled("In service  ·  %s  ·  %s", modeNames[mode], nodeCount);
    review::nameHoverRegion(nodeCount);
    if (read<void*>(live, 0xe0)) warning("The intersection is blocked.");
    if (mode == 2 && read<int>(game, 0x5d8) > 0 && !read<Byte>(live, 0xd2)) warning("Traffic lights have no power.");
    ImGui::BeginDisabled(!front || map);
    rename(live, draft);
    if (mode == 2) {
        const bool running = read<Byte>(live, 0xd1) != 0;
        ImGui::SameLine();
        if (ImGui::Button(running ? "Stop traffic lights" : "Start traffic lights")) {
            write(live, 0xd1, Byte(!running));
            write(live, 0xdc, 0);
        }
        if (read<int>(game, 0x5d8) > 0 && ImGui::SmallButton("View electrical connections"))
            function<void (*)(void*, const void*)>(host, 0x468010)(static_cast<Byte*>(game) + 0x130d0, live);
    }
    ImGui::EndDisabled();

    if (mode != 2) ImGui::SameLine();
    ImGui::BeginDisabled(!front || (!map && read<const void*>(game, activeTool)));
    if (ImGui::Button(map ? "Finish editing nodes" : "Add or remove nodes on map")) {
        if (map) clearPicker(host, game, window);
        else if (const auto* tool = function<const void* (*)(void*, const char*)>(host, 0x03d8d0)(game, addNodesTool)) {
            write(game, toolTarget, draft);
            write(game, toolWindow, window);
            write(game, activeTool, tool);
        }
    }
    ImGui::EndDisabled();
    if (map) ImGui::TextWrapped("Click nearby road nodes to add or remove them.");

    int proposed = read<int>(draft, 0);
    const float footer = wasDirty ? ImGui::GetTextLineHeightWithSpacing() * 2 + ImGui::GetFrameHeightWithSpacing() * 1.5f : 0;
    if (ImGui::BeginChild("Intersection rules", {0, -footer})) {
        if (diagnostics || (read<Byte>(game, 9) && read<Byte>(host->exeBase, 0xa9ec76)))
            drawDiagnostics(host, game, window, live, front && !map);
        ImGui::BeginDisabled(!front || map);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12);
        const bool openMode = live_ui::beginCombo("Control mode", modeNames[proposed]);
        review::nameItem("Control mode");
        if (openMode) {
            for (int modeChoice = 0; modeChoice < static_cast<int>(modeNames.size()); ++modeChoice) {
                if (!ImGui::Selectable(modeNames[modeChoice], proposed == modeChoice) || proposed == modeChoice) continue;
                proposed = modeChoice;
                changeMode(host, draft, proposed, interval);
            }
            ImGui::EndCombo();
        }
        if (proposed == 1) approachControls(host, game, draft);
        if (proposed == 2) {
            if (ImGui::CollapsingHeader("Approach signs")) approachControls(host, game, draft);
            cycleControls(host, window, live, draft, interval);
        }
        ImGui::EndDisabled();
    }
    ImGui::EndChild();

    const bool dirty = changed(host, live, draft);
    if (wasDirty && dirty) {
        int error = -1;
        const bool valid = read<int>(window, 0x264) != 1 &&
                           function<bool (*)(const void*, int*)>(host, 0x2402e0)(draft, &error);
        ImGui::SeparatorText("Unsaved changes");
        if (!valid) warning(validationWarning(error, proposed));
        ImGui::BeginDisabled(!front || map || !valid);
        const bool accept = ImGui::Button("Accept changes");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!front);
        const bool discard = ImGui::Button("Discard changes");
        ImGui::EndDisabled();
        if (accept) commit(host, game, window, live, draft);
        else if (discard) disposeDraft(host, game, window);
    }
    if (closeRequest == window) {
        closeRequest = nullptr;
        ImGui::OpenPopup("Discard intersection changes?");
    }
    if (ImGui::BeginPopupModal("Discard intersection changes?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("The intersection has unsaved changes.");
        if (ImGui::Button("Discard and close")) {
            ImGui::CloseCurrentPopup();
            if (prepareClose(host, game, window, false)) native::closeInspector(game, window);
        }
        ImGui::SameLine();
        if (ImGui::Button("Keep editing")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

} // namespace live_ui::traffic
