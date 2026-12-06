#include "review_capture.h"

#include <windows.h>

#include "imgui_internal.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>

namespace {

struct Item {
    std::string window;
    std::string label;
    ImRect bounds;
    ImGuiItemStatusFlags status = 0;
    bool visible = false;
    bool disabled = false;
};

constexpr auto requestPath = "tesmioloader/review.request";
constexpr auto claimedPath = "tesmioloader/review.active";
constexpr auto temporaryPath = "tesmioloader/review-items.tmp";
constexpr auto outputPath = "tesmioloader/review-items.tsv";
bool enabled = false;
ULONGLONG nextPoll = 0;
ImGuiContext* captured = nullptr;
char nonce[48]{};
std::unordered_map<ImGuiID, Item> items;

std::string plain(const char* source, bool widget = false)
{
    if (!source) return {};
    const auto* limit = widget ? ImGui::FindRenderedTextEnd(source) : source + std::strlen(source);
    std::string label(source, limit);
    for (auto& ch : label) if (ch == '\t' || ch == '\r' || ch == '\n') ch = ' ';
    return label;
}

std::string reviewWindow(const char* name)
{
    auto label = plain(name);
    const auto body = label.find("/##inspector body_");
    if (body != std::string::npos) {
        const auto child = label.find('/', body + 1);
        label.erase(body, child == std::string::npos ? std::string::npos : child - body);
    }
    return label;
}

bool readRequest()
{
    if (!MoveFileExA(requestPath, claimedPath, MOVEFILE_REPLACE_EXISTING)) return false;
    auto* file = std::fopen(claimedPath, "rb");
    const bool read = file && std::fgets(nonce, sizeof nonce, file);
    if (file) std::fclose(file);
    std::remove(claimedPath);
    if (!read) return false;
    nonce[std::strcspn(nonce, "\r\n")] = '\0';
    const char* begin = nonce;
    const auto* end = begin + std::strlen(begin);
    return begin != end && std::all_of(begin, end, [](char value) {
        return (value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') || value == '-';
    });
}

} // namespace

namespace review {

void initialize(const char* preferencesFile)
{
    enabled = GetPrivateProfileIntA("Review", "Enabled", 0, preferencesFile) != 0;
}

void beginFrame()
{
    if (!enabled) return;
    const auto time = GetTickCount64();
    if (time < nextPoll) return;
    nextPoll = time + 125;
    if (!readRequest()) return;
    items.clear();
    captured = ImGui::GetCurrentContext();
    captured->TestEngineHookItems = true;
}

void endFrame()
{
    if (!captured || captured != ImGui::GetCurrentContext()) return;
    captured->TestEngineHookItems = false;
    const auto size = ImGui::GetIO().DisplaySize;
    if (auto* file = std::fopen(temporaryPath, "wb")) {
        std::fprintf(file, "%s\t%.0f\t%.0f\n", nonce, double(size.x), double(size.y));
        std::fputs("id\twindow\tlabel\tleft\ttop\tright\tbottom\tflags\tdisabled\n", file);
        for (const auto& pair : items) {
            const auto& item = pair.second;
            if (!item.visible || item.label.empty()) continue;
            const auto& box = item.bounds;
            std::fprintf(file, "%08x\t%s\t%s\t%.1f\t%.1f\t%.1f\t%.1f\t%u\t%d\n", pair.first,
                item.window.c_str(), item.label.c_str(), double(box.Min.x), double(box.Min.y),
                double(box.Max.x), double(box.Max.y), unsigned(item.status), int(item.disabled));
        }
        std::fclose(file);
        MoveFileExA(temporaryPath, outputPath, MOVEFILE_REPLACE_EXISTING);
    }
    captured = nullptr;
}

void nameItem(const char* label)
{
    if (!captured || captured != ImGui::GetCurrentContext()) return;
    const auto item = items.find(ImGui::GetItemID());
    if (item != items.end()) item->second.label = plain(label);
}

void nameHoverRegion(const char* label)
{
    if (!captured || captured != ImGui::GetCurrentContext() || !label || !*label) return;
    auto* window = ImGui::GetCurrentWindowRead();
    ImRect bounds(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    if (!window || window->SkipItems || !bounds.Overlaps(window->ClipRect) || items.size() >= 8192) return;
    bounds.ClipWith(window->ClipRect);
    auto& item = items[window->GetID(label)];
    item = {reviewWindow(window->Name), plain(label), bounds, 0, true, false};
}

void nameDisplayRegion(const char* group, const char* label, const ImVec2& min, const ImVec2& max)
{
    if (!captured || captured != ImGui::GetCurrentContext() || !group || !label || items.size() >= 8192) return;
    ImRect bounds(min, max);
    const ImRect display(ImVec2{}, ImGui::GetIO().DisplaySize);
    if (!bounds.Overlaps(display)) return;
    bounds.ClipWith(display);
    items[ImHashStr(label, 0, ImHashStr(group))] = {plain(group), plain(label), bounds, 0, true, true};
}

} // namespace review

void ImGuiTestEngineHook_ItemAdd(ImGuiContext* context, ImGuiID id, const ImRect& bounds, const ImGuiLastItemData* data)
{
    auto* window = context->CurrentWindow;
    if (context != captured || !id || !window || window->SkipItems || !bounds.Overlaps(window->ClipRect) ||
        (id == window->ID && (window->Flags & ImGuiWindowFlags_NoTitleBar)) ||
        (items.size() >= 8192 && items.find(id) == items.end())) return;
    auto& item = items[id];
    item.window = reviewWindow(window->Name);
    item.bounds = bounds;
    item.bounds.ClipWith(window->ClipRect);
    item.visible = true;
    item.disabled = data && (data->ItemFlags & ImGuiItemFlags_Disabled);
}

void ImGuiTestEngineHook_ItemInfo(ImGuiContext* context, ImGuiID id, const char* label, ImGuiItemStatusFlags flags)
{
    if (context != captured || !id || (items.size() >= 8192 && items.find(id) == items.end())) return;
    // Tab headers and some compound widgets announce their labels before ItemAdd.
    auto& item = items[id];
    const auto visible = plain(label, true);
    if (!visible.empty()) item.label = visible;
    item.status = flags;
}

const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext* context, ImGuiID id)
{
    if (context != captured) return nullptr;
    const auto item = items.find(id);
    return item != items.end() ? item->second.label.c_str() : nullptr;
}

void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
