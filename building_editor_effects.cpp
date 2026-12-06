#include "building_editor_effects.h"

#include "native_render.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace live_ui::building_editor_effects {
namespace {

using Byte = unsigned char;
using Address = std::uintptr_t;
using Position = std::array<float, 3>;
using Lookup = const wchar_t* (*)(const void*, int);
using Sound = void (*)(void*, const char*, bool);

constexpr std::size_t gameRva = 0xa1ef20, ownerRva = 0x9e0360, panelRva = 0xa2b610;
constexpr std::size_t languageRva = 0x9e15a0, lookupRva = 0x8b1930;
constexpr std::size_t soundRva = 0x422e60, placementCueRva = 0x8cc8d8, pushItemRva = 0x020c00;
constexpr std::size_t modelVtableRva = 0x950ae0, getPositionRva = 0x8b1858;
constexpr std::size_t setPositionRva = 0x8b1a98, updateNodeRva = 0x8b1a80;
constexpr std::size_t sections = 0x18, sectionItems = 0x20, placedEffects = 0x560;
constexpr std::size_t activePart = 0x4c, partList = 0x30, activeFloor = 0x18;
constexpr std::size_t equipped = 0x1c8, pointMode = 0x1d0, selected = 0x1d8;
constexpr std::size_t tool = 0x238, dragMode = 0x7f0, selectionCycle = 0x578, variant = 0x80c;
constexpr std::size_t node = 8, descriptor = 0xe0, parentFloor = 0x130, effect = 0x140;
constexpr std::size_t templateKind = 0x20;
constexpr int particleKind = 0x17;

template<class T> T read(const void* ptr, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const Byte*>(ptr) + offset, sizeof value);
    return value;
}

template<class T> void write(void* ptr, std::size_t offset, const T& value)
{
    std::memcpy(static_cast<Byte*>(ptr) + offset, &value, sizeof value);
}

template<std::size_t N> bool bytesAt(const TsmHost* host, std::size_t rva, const Byte (&bytes)[N])
{
    return host->exeSize >= rva + N && std::memcmp(host->exeBase + rva, bytes, N) == 0;
}

bool current(const TsmHost* host, const void* editor)
{
    if (!host->readablePtr(editor, variant + sizeof(float)) || read<void*>(host->exeBase, ownerRva) != editor)
        return false;
    const auto* panel = read<const char*>(host->exeBase, panelRva);
    return host->readablePtr(panel, 1 + sizeof "buildingparticles") &&
        std::memcmp(panel + 1, "buildingparticles", sizeof "buildingparticles") == 0;
}

struct PointerList {
    Address begin = 0;
    std::size_t count = 0;
    bool valid = false;

    void* at(std::size_t index) const { return read<void*>(reinterpret_cast<void*>(begin), index * sizeof(void*)); }

    bool contains(const void* item) const
    {
        for (std::size_t index = 0; index < count; ++index)
            if (at(index) == item) return true;
        return false;
    }
};

PointerList list(const TsmHost* host, const void* object, std::size_t offset)
{
    if (!host->readablePtr(object, offset + 3 * sizeof(void*))) return {};
    const auto begin = read<Address>(object, offset);
    const auto end = read<Address>(object, offset + sizeof(void*));
    const auto limit = read<Address>(object, offset + 2 * sizeof(void*));
    if (end < begin || limit < end || (end - begin) % sizeof(void*) || (limit - begin) % sizeof(void*) ||
        (limit - begin) / sizeof(void*) > 65536 || (!begin && limit) ||
        (end != begin && !host->readablePtr(reinterpret_cast<const void*>(begin), end - begin))) return {};
    return {begin, (end - begin) / sizeof(void*), true};
}

PointerList particleTemplates(const TsmHost* host, const void* editor)
{
    const auto groups = list(host, editor, sections);
    for (auto index = groups.count; index > 0; --index) {
        const auto* group = groups.at(index - 1);
        if (!host->readablePtr(group, sizeof(void*))) continue;
        const auto* name = read<const char*>(group, 0);
        if (host->readablePtr(name, sizeof "particles") && !std::memcmp(name, "particles", sizeof "particles"))
            return list(host, group, sectionItems);
    }
    return {};
}

const char* templateName(const TsmHost* host, const void* entry)
{
    if (!host->readablePtr(entry, templateKind + sizeof(int)) || read<int>(entry, templateKind) != particleKind)
        return nullptr;
    const auto* name = read<const char*>(entry, 0);
    if (host->readablePtr(name, 128)) return *name && std::memchr(name, '\0', 128) ? name : nullptr;
    for (std::size_t index = 0; index < 128 && host->readablePtr(name ? name + index : nullptr, 1); ++index)
        if (!name[index]) return index ? name : nullptr;
    return nullptr;
}

const char* objectName(const TsmHost* host, const void* object)
{
    if (!host->readablePtr(object, effect + sizeof(void*)) || read<void*>(object, 0) != host->exeBase + modelVtableRva ||
        read<void*>(object, parentFloor)) return nullptr;
    return templateName(host, read<void*>(object, descriptor));
}

std::array<char, 128> heading(const TsmHost* host)
{
    std::array<char, 128> result{};
    const auto lookup = read<Lookup>(host->exeBase, lookupRva);
    const auto* name = lookup ? lookup(host->exeBase + languageRva, 0x111ca) : nullptr;
    if (host->readablePtr(name, 64 * sizeof(wchar_t))) {
        const auto* end = std::wmemchr(name, L'\0', 64);
        if (end && end != name && WideCharToMultiByte(CP_UTF8, 0, name, int(end - name), result.data(),
                                                     int(result.size()) - 1, nullptr, nullptr)) return result;
    }
    std::strcpy(result.data(), "Particle types");
    return result;
}

void armPlacement(const TsmHost* host, void* editor, void* entry)
{
    const auto selection = list(host, editor, selected);
    if (!selection.valid || !current(host, editor)) return;
    // Position, snapping, template lookup, and registration of the new emitter belong to the stock scene.
    reinterpret_cast<Sound>(host->exeBase + soundRva)(host->exeBase + gameRva,
        reinterpret_cast<const char*>(host->exeBase + placementCueRva), true);
    write(editor, equipped, entry);
    write(editor, variant, 0.0f);
    write(editor, selected + sizeof(void*), selection.begin);
    write(editor, tool, 0);
}

void cancelPlacement(void* editor)
{
    write(editor, equipped, Address{0});
    write(editor, pointMode, 0);
}

void drawPalette(const TsmHost* host, void* editor)
{
    const auto entries = particleTemplates(host, editor);
    const auto* armed = read<void*>(editor, equipped);
    const auto* armedName = armed && entries.contains(armed) ? templateName(host, armed) : nullptr;
    if (!entries.count) {
        ImGui::TextDisabled("No particle templates available");
        return;
    }

    ImGui::TextUnformatted("Particle type");
    ImGui::SetNextItemWidth(-1.f);
    const bool open = ImGui::BeginCombo("##Particle type", armedName ? armedName : "Choose a particle");
    review::nameItem("Particle type");
    if (open) {
        for (std::size_t index = 0; index < entries.count; ++index) {
            auto* entry = entries.at(index);
            const auto* name = templateName(host, entry);
            if (!name) continue;
            ImGui::PushID(static_cast<int>(index));
            const bool chosen = ImGui::Selectable(name, armed == entry);
            review::nameItem(name);
            if (armed == entry) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
            if (chosen) armPlacement(host, editor, entry);
        }
        ImGui::EndCombo();
    }
    if (armedName) {
        ImGui::TextDisabled("Click in the preview to place the particle");
        if (ImGui::SmallButton("Cancel placement") && current(host, editor)) cancelPlacement(editor);
        review::nameItem("Cancel placement");
    }
}

void selectEffect(const TsmHost* host, void* editor, void* object)
{
    const auto selection = list(host, editor, selected);
    if (!selection.valid || !current(host, editor) || (selection.count == 1 && selection.at(0) == object)) return;
    if (read<void*>(editor, equipped)) cancelPlacement(editor);
    if (!selection.count) {
        // A first click on an unparented object resets the current part's floor to zero.
        const auto parts = list(host, editor, partList);
        if (parts.count) {
            auto index = read<unsigned>(editor, activePart);
            if (index >= parts.count) {
                index = 0;
                write(editor, activePart, index);
            }
            auto* part = parts.at(index);
            if (host->readablePtr(part, activeFloor + sizeof(unsigned))) write(part, activeFloor, 0u);
        }
    }
    write(editor, dragMode, -1);
    write(editor, selectionCycle, std::uint64_t{0});
    write(editor, selected + sizeof(void*), selection.begin);
    reinterpret_cast<void (*)(void*, void* const*)>(host->exeBase + pushItemRva)(static_cast<Byte*>(editor) + selected, &object);
}

void drawPosition(const TsmHost* host, void* editor, void* object)
{
    const auto getPosition = read<Position* (*)(const void*, Position*)>(host->exeBase, getPositionRva);
    const auto setPosition = read<void (*)(void*, const Position*)>(host->exeBase, setPositionRva);
    const auto updateNode = read<void (*)(void*)>(host->exeBase, updateNodeRva);
    if (!getPosition || !setPosition || !updateNode) return;

    auto* objectNode = static_cast<Byte*>(object) + node;
    Position position{};
    getPosition(objectNode, &position);
    ImGui::PushID(object);
    ImGui::TextUnformatted("Particle position");
    constexpr const char* axes[]{"X", "Y", "Z"};
    constexpr const char* reviewAxes[]{"Particle X", "Particle Y", "Particle Z"};
    const auto& style = ImGui::GetStyle();
    const float cell = (ImGui::GetContentRegionAvail().x - 2.f * style.ItemSpacing.x) / 3.f;
    bool changed = false;
    for (std::size_t axis = 0; axis < position.size(); ++axis) {
        if (axis) ImGui::SameLine();
        ImGui::SetNextItemWidth(cell - ImGui::CalcTextSize(axes[axis]).x - style.ItemInnerSpacing.x);
        changed |= ImGui::InputFloat(axes[axis], &position[axis], 0.f, 0.f, "%.2f", ImGuiInputTextFlags_EnterReturnsTrue);
        review::nameItem(reviewAxes[axis]);
    }
    if (changed && current(host, editor) && std::all_of(position.begin(), position.end(), [](float value) {
        return std::isfinite(value);
    })) {
        // This is the same transform update as moving an unparented particle in the viewport.
        setPosition(objectNode, &position);
        updateNode(objectNode);
    }
    ImGui::PopID();
    if (!read<void*>(object, effect)) ImGui::TextDisabled("No preview effect loaded for this particle");
}

void drawPlaced(const TsmHost* host, void* editor)
{
    const auto objects = list(host, editor, placedEffects);
    const auto selection = list(host, editor, selected);
    if (!objects.valid || !selection.valid) return;

    ImGui::SeparatorText("Placed particles");
    if (!objects.count) {
        ImGui::TextDisabled("No particles placed");
        return;
    }

    auto* active = selection.count == 1 ? selection.at(0) : nullptr;
    if (!active || !objects.contains(active) || !objectName(host, active)) active = nullptr;
    if (ImGui::BeginListBox("##placed particles", {-1.f, 7.f * ImGui::GetTextLineHeightWithSpacing()})) {
        std::size_t visibleCount = 0;
        for (std::size_t index = 0; index < objects.count; ++index) {
            auto* object = objects.at(index);
            const auto* name = objectName(host, object);
            if (!name) continue;
            ImGui::PushID(object);
            const bool chosen = ImGui::Selectable(name, active == object);
            char reviewName[48];
            std::snprintf(reviewName, sizeof reviewName, "Placed particle %zu", ++visibleCount);
            review::nameItem(reviewName);
            ImGui::PopID();
            if (chosen) selectEffect(host, editor, object);
        }
        if (!visibleCount) ImGui::TextDisabled("No particles placed");
        ImGui::EndListBox();
    }
    if (active) {
        drawPosition(host, editor, active);
        ImGui::TextDisabled("Drag in the preview to move. Press Delete to remove.");
    }
}

} // namespace

bool available(const TsmHost* host)
{
    constexpr Byte branch[]{0x48,0x8d,0x15,0x65,0x71,0x7d,0x00};
    constexpr Byte lookup[]{0xff,0x15,0x13,0xc2,0x7b,0x00};
    constexpr Byte selectTemplate[]{0x48,0x89,0x8e,0xc8,0x01,0x00,0x00,0x44,0x89,0xa6,0x0c,0x08,0x00,0x00};
    constexpr Byte cancel[]{0x4d,0x89,0xbc,0x24,0xc8,0x01,0x00,0x00,0x45,0x89,0xbc,0x24,0xd0,0x01,0x00,0x00};
    constexpr Byte buildParticle[]{0xe8,0xb8,0xed,0xfe,0xff};
    constexpr Byte resetSelection[]{0x45,0x89,0xac,0x24,0xf0,0x07,0x00,0x00,0x48,0x8b,0x07,0x48,0x89,0x47,0x08};
    constexpr Byte append[]{0xe8,0x91,0xb5,0xf5,0xff};
    constexpr Byte sound[]{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18};
    constexpr Byte getNode[]{0xff,0x15,0x24,0xc1,0x7e,0x00};
    constexpr Byte moveNode[]{0xff,0x15,0xa6,0xa0,0x7e,0x00};
    constexpr Byte refreshNode[]{0xff,0x15,0x7e,0xa0,0x7e,0x00};
    return host && host->exeBase && host->readablePtr && host->exeSize >= panelRva + sizeof(void*) &&
        bytesAt(host, 0xf56cc, branch) && bytesAt(host, 0xf5717, lookup) &&
        bytesAt(host, 0xf588c, selectTemplate) && bytesAt(host, 0xc1412, cancel) && bytesAt(host, 0xc3ab3, buildParticle) &&
        bytesAt(host, 0xc5583, resetSelection) && bytesAt(host, 0xc566a, append) && bytesAt(host, soundRva, sound) &&
        bytesAt(host, 0xc572e, getNode) && bytesAt(host, 0xc79ec, moveNode) && bytesAt(host, 0xc79fc, refreshNode);
}

bool draw(const TsmHost* host, void* editor)
{
    if (!host || !current(host, editor)) return true;
    const auto title = heading(host);
    ImGui::TextUnformatted(title.data());
    ImGui::SameLine();
    if (ImGui::SmallButton("Stock controls")) return true;
    review::nameItem("Stock controls");
    drawPalette(host, editor);
    drawPlaced(host, editor);
    return false;
}

} // namespace live_ui::building_editor_effects
