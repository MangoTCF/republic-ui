#include "quick_tools.h"

#include "construction_actions.h"
#include "imgui_internal.h"
#include "native_render.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>

namespace live_ui {
namespace {

using Byte = unsigned char;
constexpr auto gameRva = 0xa1ef20;
constexpr auto worldLoadedRva = 0x9dec98;
constexpr auto toolbarOffset = 0xd4a8;
constexpr auto activeToolOffset = 0xd4c8;
constexpr auto assignRva = 0x4ff6a0;
constexpr auto resolveRva = 0x4ff750;
constexpr int slotCount = 10;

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

bool writable(void* ptr, std::size_t size)
{
    MEMORY_BASIC_INFORMATION memory{};
    if (!ptr || !VirtualQuery(ptr, &memory, sizeof memory) || memory.State != MEM_COMMIT ||
        (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
        !(memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
    const auto offset = reinterpret_cast<std::uintptr_t>(ptr) - reinterpret_cast<std::uintptr_t>(memory.BaseAddress);
    return offset <= memory.RegionSize && size <= memory.RegionSize - offset;
}

template<std::size_t N> bool bytesAt(const TsmHost* host, std::size_t rva, const Byte (&expected)[N])
{
    return rva < host->exeSize && N <= host->exeSize - rva &&
           std::memcmp(host->exeBase + rva, expected, N) == 0;
}

bool matchesGame(const TsmHost* host, void* game)
{
    if (!host || !host->exeBase || !host->readablePtr || host->exeSize != 0xae9000 ||
        game != host->exeBase + gameRva || !read<Byte>(host->exeBase, worldLoadedRva) ||
        read<std::uint16_t>(host->exeBase, 0) != IMAGE_DOS_SIGNATURE) return false;
    const auto pe = read<std::uint32_t>(host->exeBase, 0x3c);
    if (pe > host->exeSize - 0x58 || read<std::uint32_t>(host->exeBase, pe) != IMAGE_NT_SIGNATURE ||
        read<std::uint16_t>(host->exeBase, pe + 4) != IMAGE_FILE_MACHINE_AMD64 ||
        read<std::uint32_t>(host->exeBase, pe + 8) != 0x6b05a574 ||
        read<std::uint32_t>(host->exeBase, pe + 0x50) != host->exeSize) return false;
    constexpr Byte display[]{0x48, 0x8b, 0xc4, 0x55, 0x53, 0x48, 0x8d, 0x68, 0xe8, 0x48, 0x81, 0xec, 0x08, 0x01, 0x00, 0x00};
    constexpr Byte input[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x80, 0x3d, 0x93, 0x2b, 0x52, 0x00, 0x00, 0x48, 0x8b, 0xd9};
    constexpr Byte assign[]{0x48, 0x83, 0xec, 0x38, 0x4c, 0x8b, 0xd9, 0x45, 0x33, 0xd2, 0x48, 0x8b, 0x49, 0x38, 0x45, 0x33};
    constexpr Byte resolve[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x56, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0x51, 0x40, 0x33, 0xf6};
    return bytesAt(host, 0x4fd910, display) && bytesAt(host, 0x4fd440, input) &&
           bytesAt(host, assignRva, assign) && bytesAt(host, resolveRva, resolve);
}

struct Toolbar {
    Byte* owner{};
    const Byte* banks{};
    Byte* current{};
    int bank{};
};

Byte* bankAt(const TsmHost* host, const Byte* banks, int index)
{
    if (index < 0 || index >= slotCount) return nullptr;
    auto* entry = read<Byte*>(banks, index * sizeof(void*));
    if (!host->readablePtr(entry, 0x54) || read<int>(entry, 0x50) != index) return nullptr;
    return entry;
}

Toolbar toolbar(const TsmHost* host, void* game)
{
    auto* owner = read<Byte*>(game, toolbarOffset);
    if (!host->readablePtr(owner, 0x8a)) return {};
    const auto* banks = read<const Byte*>(owner, 0x20);
    auto* current = read<Byte*>(owner, 0x38);
    if (!host->readablePtr(banks, slotCount * sizeof(void*)) || !host->readablePtr(current, 0x54)) return {};
    const int bank = read<int>(current, 0x50);
    return bankAt(host, banks, bank) == current ? Toolbar{owner, banks, current, bank} : Toolbar{};
}

const char* toolKey(const TsmHost* host, const Byte* tool)
{
    return host->readablePtr(tool, 0x2d0) && tool[0] && std::memchr(tool, 0, 64)
        ? reinterpret_cast<const char*>(tool) : nullptr;
}

void toolTooltip(const TsmHost* host, const char* key, const Byte* tool)
{
    if (!key) return;
    using Lookup = const wchar_t* (*)(void*, int);
    const auto getString = read<Lookup>(host->exeBase, 0x8b1930);
    const auto id = read<int>(tool, 0x40);
    if (getString && id > 0) {
        const auto* localized = getString(host->exeBase + 0x9e15a0, id);
        constexpr int maxLength = 96;
        if (host->readablePtr(localized, maxLength * sizeof(wchar_t))) {
            int length = 0;
            while (length < maxLength && localized[length]) ++length;
            char text[maxLength * 4 + 1]{};
            if (WideCharToMultiByte(CP_UTF8, 0, localized, length, text, sizeof text - 1, nullptr, nullptr) > 0) {
                live_ui::tooltip("%s", text);
                return;
            }
        }
    }
    live_ui::tooltip("%s", key);
}

enum class SlotAction { None, Select, Assign, Remove };
struct Commands {
    Byte* toolbar{};
    Byte* bank{};
    const Byte* tool{};
    const Byte* previous{};
    int nextBank = -1;
    int collapse = -1;
    int slot = -1;
    SlotAction action = SlotAction::None;
} pending;

void slotAction(const Byte* tool, const Byte* previous, int slot, SlotAction action)
{
    pending.tool = tool;
    pending.previous = previous;
    pending.slot = slot;
    pending.action = action;
}

void drawSlots(const TsmHost* host, const Toolbar& bar, const Byte* active, float size)
{
    const auto* activeKey = toolKey(host, active);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{size * .08f, size * .08f});
    for (int i = 0; i < slotCount; ++i) {
        ImGui::SameLine();
        ImGui::PushID(i);
        const auto* tool = read<const Byte*>(bar.current, i * sizeof(void*));
        const auto* key = toolKey(host, tool);
        const auto image = key ? managedSprite(host, read<const void*>(tool, 0x58)) : Sprite{};
        const bool selected = key && tool == active;
        if (selected) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        const auto digit = (i + 1) % slotCount;
        char number[18];
        std::snprintf(number, sizeof number, "%d##quick", digit);
        const auto position = ImGui::GetCursorScreenPos();
        const bool clicked = image.image ? ImGui::ImageButton("Quick tool", image.image, {size, size}, image.min, image.max)
                                         : ImGui::Button(number, {size + ImGui::GetStyle().FramePadding.x * 2,
                                                                  size + ImGui::GetStyle().FramePadding.y * 2});
        if (image.image) {
            number[1] = '\0';
            auto* list = ImGui::GetWindowDrawList();
            list->AddText(nullptr, size * .72f, {position.x + 3, position.y + 2}, IM_COL32(0, 0, 0, 255), number);
            list->AddText(nullptr, size * .72f, {position.x + 2, position.y + 1}, IM_COL32(255, 246, 204, 255), number);
        }
        if (selected) ImGui::PopStyleColor();
        if (clicked && key) slotAction(tool, tool, i, SlotAction::Select);
        if (clicked && !tool && activeKey) slotAction(active, nullptr, i, SlotAction::Assign);
        if (ImGui::IsItemHovered()) {
            if (key) toolTooltip(host, key, tool);
            else if (activeKey) live_ui::tooltip("Assign active tool to %d", digit);
            else live_ui::tooltip("Slot %d is empty", digit);
        }
        if (ImGui::BeginPopupContextItem("Quick tool slot")) {
            if (activeKey && ImGui::MenuItem("Assign active tool", nullptr, false, active != tool))
                slotAction(active, tool, i, SlotAction::Assign);
            if (key && ImGui::MenuItem("Remove")) slotAction(nullptr, tool, i, SlotAction::Remove);
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
}

ImVec2 quickToolsAnchor(ImVec2 preferred, ImVec2 size, ImVec2 display, float leftInset,
                        const ImRect* inspectors, std::size_t count)
{
    constexpr float gap = 4;
    const float right = display.x - size.x - gap;
    const float left = leftInset + gap;
    if (right < left) return preferred;
    const float centered = preferred.x - size.x * .5f;
    const float start = std::clamp(centered, left, right);
    const auto* end = inspectors + count;
    for (float y = preferred.y; y + size.y <= display.y; ) {
        float chosen = start;
        float distance = std::numeric_limits<float>::infinity();
        const auto place = [&](float x) {
            if (x < left || x > right || std::abs(x - centered) >= distance) return;
            const ImRect footprint{{x - gap, y - gap}, {x + size.x + gap, y + size.y + gap}};
            if (std::any_of(inspectors, end, [&](const ImRect& inspector) {
                return footprint.Overlaps(inspector);
            })) return;
            chosen = x;
            distance = std::abs(x - centered);
        };
        place(start);
        float nextY = display.y;
        for (auto* inspector = inspectors; inspector != end; ++inspector) {
            if (y + size.y + gap <= inspector->Min.y || y - gap >= inspector->Max.y) continue;
            place(inspector->Min.x - size.x - gap);
            place(inspector->Max.x + gap);
            nextY = std::min(nextY, inspector->Max.y + gap);
        }
        if (std::isfinite(distance)) return {chosen + size.x * .5f, y};
        y = nextY;
    }
    return preferred;
}

} // namespace

void drawQuickTools(const TsmHost* host, void* game, float topBarBottom, bool textured,
                    const ImRect* inspectorBounds, std::size_t inspectorCount, float leftInset)
{
    pending = {};
    if (!matchesGame(host, game)) return;
    const auto bar = toolbar(host, game);
    if (!bar.owner) return;
    pending.toolbar = bar.owner;
    pending.bank = bar.current;
    const auto display = ImGui::GetIO().DisplaySize;
    const float font = ImGui::GetFontSize();
    const float slotSize = std::clamp(display.x / 34.f, font, font * 1.65f);
    const auto paper = textured ? stockSprite(Art::hudPaper, host, game) : Sprite{};
    const ImVec2 padding{font * .4f, font * .18f};
    const bool collapse = read<Byte>(bar.owner, 0x89) != 0;
    const char* toggle = collapse ? "Quick tools  +" : "Quick tools  -";
    ImVec2 anchor{display.x * .5f, std::floor(topBarBottom) - 1};
    if (inspectorCount) {
        const auto& style = ImGui::GetStyle();
        const auto smallButton = [&](const char* label) {
            return ImGui::CalcTextSize(label).x + style.FramePadding.x * 2;
        };
        float width = smallButton(toggle);
        float height = ImGui::GetTextLineHeight();
        if (!collapse) {
            char bank[16];
            std::snprintf(bank, sizeof bank, "%d / %d", bar.bank + 1, slotCount);
            height = slotSize * 1.16f;
            width += smallButton("<") + ImGui::CalcTextSize(bank).x + smallButton(">") +
                     height * slotCount + style.ItemSpacing.x * (slotCount + 3);
        }
        const ImVec2 size{std::ceil(width + padding.x * 2), std::ceil(height + padding.y * 2)};
        anchor = quickToolsAnchor(anchor, size, display, leftInset, inspectorBounds, inspectorCount);
    }
    ImGui::SetNextWindowPos(anchor, ImGuiCond_Always, {.5f, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
    constexpr auto flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration |
                           ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                           ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNavFocus;
    if (ImGui::Begin("##Construction quick tools", nullptr, flags | (paper.image ? ImGuiWindowFlags_NoBackground : 0))) {
        const auto pos = ImGui::GetWindowPos();
        const auto size = ImGui::GetWindowSize();
        review::nameDisplayRegion("HUD bounds", "Quick tools", pos, {pos.x + size.x, pos.y + size.y});
        if (paper.image) {
            // Repeat the plain left wing of the HUD texture, keeping the red center artwork above.
            constexpr ImVec2 uvMin{.035f, .195f}, uvMax{563.f / 2048, 92.f / 128.f};
            const float tileWidth = font * 10;
            for (float x = 0; x < size.x; x += tileWidth) {
                const float width = std::min(tileWidth, size.x - x);
                const float u = uvMin.x + (uvMax.x - uvMin.x) * width / tileWidth;
                drawSpriteOverlay({paper.image, uvMin, {u, uvMax.y}}, {pos.x + x, pos.y},
                                  {pos.x + x + width, pos.y + size.y});
            }
        }
        static bool f6Down = false;
        const bool shortcut = takeToggle(VK_F6, f6Down) && !capturesTextInput();
        if (ImGui::SmallButton(toggle) || shortcut) pending.collapse = !collapse;
        if (!collapse) {
            ImGui::SameLine();
            ImGui::BeginDisabled(bar.bank == 0);
            if (ImGui::SmallButton("<")) pending.nextBank = bar.bank - 1;
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::Text("%d / %d", bar.bank + 1, slotCount);
            ImGui::SameLine();
            ImGui::BeginDisabled(bar.bank + 1 == slotCount);
            if (ImGui::SmallButton(">")) pending.nextBank = bar.bank + 1;
            ImGui::EndDisabled();
            drawSlots(host, bar, read<const Byte*>(game, activeToolOffset), slotSize);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void applyQuickTools(const TsmHost* host, void* game)
{
    const auto command = pending;
    pending = {};
    if (!command.toolbar || !matchesGame(host, game)) return;
    if (command.collapse < 0 && command.nextBank < 0 && command.action == SlotAction::None) return;
    const auto bar = toolbar(host, game);
    if (bar.owner != command.toolbar || bar.current != command.bank || !writable(bar.owner, 0x8a)) return;
    if (command.collapse >= 0) write(bar.owner, 0x89, Byte(command.collapse));
    if (command.nextBank >= 0) {
        if (auto* bank = bankAt(host, bar.banks, command.nextBank)) {
            write(bar.owner, 0x38, bank);
            write(bar.owner, 0x68, -1);
        }
    }
    if (command.action == SlotAction::None || command.nextBank >= 0 || read<Byte>(game, 0xffe) ||
        command.slot < 0 || command.slot >= slotCount || !writable(bar.current, 0x54)) return;
    const auto offset = command.slot * sizeof(void*);
    if (read<const Byte*>(bar.current, offset) != command.previous) return;
    if (command.action == SlotAction::Remove) {
        write<const Byte*>(bar.current, offset, nullptr);
        write(bar.owner, 0, Byte(1));
        write(bar.owner, 0x68, -1);
        return;
    }
    const auto* active = read<const Byte*>(game, activeToolOffset);
    const auto* key = toolKey(host, command.tool);
    if (!key) return;
    if (command.action == SlotAction::Assign) {
        // Stock persistence treats this key as a printf format when storing the bank.
        if (command.tool != active || std::strchr(key, '%')) return;
        using Assign = void (*)(void*, const void*, int);
        reinterpret_cast<Assign>(host->exeBase + assignRva)(bar.owner, command.tool, command.slot);
        return;
    }
    if (active && active != command.tool && !construction::cancelPlacement(game)) return;
    write(bar.owner, 0x68, command.slot);
    write(bar.owner, 0x40, command.tool);
    const auto resolve = reinterpret_cast<void (*)(void*)>(host->exeBase + resolveRva);
    resolve(bar.owner);
}

} // namespace live_ui
