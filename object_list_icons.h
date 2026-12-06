#pragma once

#include "construction_actions.h"
#include "native_render.h"
#include "tesmio_api.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <unordered_map>

namespace live_ui {

inline Sprite buildingListIcon(const TsmHost* host, const void* game, const void* definition)
{
    if (!host || !host->exeBase || host->exeSize != 0xae9000 || !host->readablePtr ||
        game != host->exeBase + 0xa1ef20 || !definition) return sprite(Art::building);

    // The construction catalogue owns the matching thumbnail for a building definition.
    constexpr std::size_t toolSize = 0x2d0;
    static std::unordered_map<const void*, const void*> icons;
    static const void* first = nullptr;
    static std::uintptr_t last = 0;
    static double refreshAt = 0;
    static ImGuiContext* gui = nullptr;
    auto* context = ImGui::GetCurrentContext();
    const auto* registry = static_cast<const unsigned char*>(construction::catalogueRegistry(const_cast<void*>(game)));
    const auto start = reinterpret_cast<std::uintptr_t>(registry);
    std::uintptr_t end;
    std::memcpy(&end, static_cast<const unsigned char*>(game) + 0xd328, sizeof end);
    const auto now = ImGui::GetTime();
    if (gui != context || first != registry || last != end || now >= refreshAt) {
        gui = context;
        first = registry;
        last = end;
        refreshAt = now + 1.0;
        icons.clear();
        if (start && end >= start && (end - start) % toolSize == 0 && (end - start) / toolSize <= 16384 &&
            host->readablePtr(registry, end - start)) {
            for (std::size_t offset = 0; offset < end - start; offset += toolSize) {
                const void* model;
                const void* texture;
                std::memcpy(&model, registry + offset + 0x48, sizeof model);
                std::memcpy(&texture, registry + offset + 0x58, sizeof texture);
                if (model && texture) icons.emplace(model, texture);
            }
        }
    }
    const auto found = icons.find(definition);
    const auto icon = found == icons.end() ? Sprite{} : managedSprite(host, found->second);
    return icon.image ? icon : sprite(Art::building);
}

// Stock vehicle previews are shared managed textures on the live model definition.
inline Sprite vehicleListIcon(const TsmHost* host, const void* definition, int variant = 0, bool railSide = false)
{
    constexpr std::size_t catalogueRva = 0xa31818;
    constexpr std::size_t definitionSize = 0xa0c8;
    constexpr std::size_t previewOffset = 0x7880;
    constexpr std::size_t previewPathOffset = 0x2670;
    constexpr std::size_t railSidePathOffset = 0x4670;
    constexpr std::size_t pathSize = 0x100;
    constexpr int variantCount = 32;
    constexpr std::size_t loadPreviewRva = 0x409dc0;
    constexpr unsigned char loader[]{0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xec, 0x30,
                                      0x49, 0x63, 0xf0, 0x48, 0x8b, 0xfa};
    if (!host || !host->exeBase || host->exeSize != 0xae9000 || !host->readablePtr || !definition ||
        variant < 0 || variant >= variantCount) return {};
    const auto previewSlot = (railSide ? 0x7980 : previewOffset) + std::size_t(variant) * sizeof(void*);
    std::uintptr_t catalogue[2];
    std::memcpy(catalogue, host->exeBase + catalogueRva, sizeof catalogue);
    const auto address = reinterpret_cast<std::uintptr_t>(definition);
    if (!catalogue[0] || catalogue[1] < catalogue[0] || (catalogue[1] - catalogue[0]) % definitionSize ||
        address < catalogue[0] || address >= catalogue[1] || (address - catalogue[0]) % definitionSize ||
        !host->readablePtr(definition, previewSlot + sizeof(void*))) return {};

    const auto* bytes = static_cast<const unsigned char*>(definition);
    const void* texture = nullptr;
    std::memcpy(&texture, bytes + previewSlot, sizeof texture);
    if (!texture) {
        // The stock list lazily loads previews. Bound the number of I/O requests in a drawn frame.
        static int frame = -1;
        static int loaded = 0;
        const int current = ImGui::GetFrameCount();
        if (current != frame) {
            frame = current;
            loaded = 0;
        }
        const auto pathVariant = std::size_t(variant) * pathSize;
        const auto* previewPath = bytes + previewPathOffset + pathVariant;
        int category = 0;
        std::memcpy(&category, bytes + 0x2b8, sizeof category);
        const auto* railSidePath = bytes + railSidePathOffset + pathVariant;
        if (loaded == 6 || !*previewPath || !std::memchr(previewPath, 0, pathSize) ||
            (category >= 3 && category <= 5 && (!*railSidePath || !std::memchr(railSidePath, 0, pathSize))) ||
            std::memcmp(host->exeBase + loadPreviewRva, loader, sizeof loader)) return {};
        ++loaded;
        using LoadPreview = void (*)(void*, const void*, int);
        reinterpret_cast<LoadPreview>(host->exeBase + loadPreviewRva)(host->exeBase + 0xa1ef20, definition, variant);
        std::memcpy(&texture, bytes + previewSlot, sizeof texture);
    }
    return managedSprite(host, texture);
}

inline bool objectListName(Sprite icon, const char* label, bool selected = false,
                           ImGuiSelectableFlags flags = ImGuiSelectableFlags_None)
{
    const auto origin = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetTextLineHeight();
    const float width = ImGui::GetContentRegionAvail().x;
    const bool clicked = ImGui::Selectable("##Name", selected, flags, {0, height});
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(origin, {origin.x + width, origin.y + height}, true);
    if (icon.image)
        draw->AddImage(icon.image, origin, {origin.x + height, origin.y + height}, icon.min, icon.max);
    draw->AddText({origin.x + height + ImGui::GetStyle().ItemInnerSpacing.x, origin.y},
                  ImGui::GetColorU32(ImGuiCol_Text), label);
    draw->PopClipRect();
    return clicked;
}

inline void objectListIcon(Sprite icon)
{
    if (!icon.image) return;
    const auto side = ImGui::GetTextLineHeight();
    ImGui::Image(icon.image, {side, side}, icon.min, icon.max);
    ImGui::SameLine();
}

} // namespace live_ui
