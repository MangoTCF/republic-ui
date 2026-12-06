#include "building_editor_misc.h"

#include "compact_widgets.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <vector>

namespace live_ui::building_editor_misc {
namespace {

using Byte = unsigned char;
using Address = std::uintptr_t;
using Lookup = const wchar_t* (*)(const void*, int);
using Sound = void (*)(void*, const char*, bool);

constexpr std::size_t gameRva = 0xa1ef20, ownerRva = 0x9e0360, panelRva = 0xa2b610;
constexpr std::size_t languageRva = 0x9e15a0, lookupRva = 0x8b1930;
constexpr std::size_t soundRva = 0x422e60, toolSoundRva = 0x8cc8b8, clickSoundRva = 0x90ac58;
constexpr std::size_t setKnobRva = 0x0a8240, appendSelectionRva = 0x020c00;
constexpr std::size_t sceneObjects = 0, catalogGroups = 0x18, groupItems = 0x20;
constexpr std::size_t pickedTemplate = 0x1c8, highlights = 0x1d8, toolMode = 0x238, placementOffset = 0x80c;
constexpr std::size_t captionEnabled = 0x3c0, captionArm = 0x3c1, blink = 0x3c2;
constexpr std::array<std::size_t, 4> knobOffsets{0x3c8, 0x3d0, 0x3d8, 0x3e0};
constexpr std::size_t knobValue = 0x10, templateSlot = 0xe0, templateType = 0x20;
constexpr std::size_t lightPosition = 0x88, lightColor = 0xe8, lightSteady = 0xf4, lightSize = 0xf8;
constexpr int lightType = 0x18;
constexpr std::size_t maxRecords = 65536;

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
    return rva < host->exeSize && N <= host->exeSize - rva && std::memcmp(host->exeBase + rva, bytes, N) == 0;
}

bool writable(void* owner, std::size_t offset, std::size_t size)
{
    auto* address = static_cast<Byte*>(owner) + offset;
    MEMORY_BASIC_INFORMATION memory{};
    if (!VirtualQuery(address, &memory, sizeof memory) || memory.State != MEM_COMMIT || memory.Protect & PAGE_GUARD ||
        !(memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
    const auto position = reinterpret_cast<Address>(address) - reinterpret_cast<Address>(memory.BaseAddress);
    return position < memory.RegionSize && size <= memory.RegionSize - position;
}

bool current(const TsmHost* host, const void* editor)
{
    if (!host->readablePtr(editor, placementOffset + sizeof(float)) ||
        read<const void*>(host->exeBase, ownerRva) != editor) return false;
    const auto* panel = read<const char*>(host->exeBase, panelRva);
    return host->readablePtr(panel, 1 + sizeof "buildingvarious") &&
           std::memcmp(panel + 1, "buildingvarious", sizeof "buildingvarious") == 0;
}

struct PointerList {
    const Address* first = nullptr;
    std::size_t count = 0;
    bool valid = false;

    void* at(std::size_t index) const { return reinterpret_cast<void*>(first[index]); }
};

PointerList list(const TsmHost* host, const void* object, std::size_t offset)
{
    if (!host->readablePtr(object, offset + 3 * sizeof(Address))) return {};
    const auto first = read<Address>(object, offset);
    const auto end = read<Address>(object, offset + sizeof(Address));
    const auto capacity = read<Address>(object, offset + 2 * sizeof(Address));
    const auto* data = reinterpret_cast<const Address*>(first);
    if (end < first || capacity < end || (end - first) % sizeof(Address) || (capacity - first) % sizeof(Address) ||
        (capacity - first) / sizeof(Address) > maxRecords || (!first && capacity) ||
        (end != first && !host->readablePtr(data, end - first))) return {};
    return {data, (end - first) / sizeof(Address), true};
}

PointerList lightTemplates(const TsmHost* host, const void* editor)
{
    const auto groups = list(host, editor, catalogGroups);
    for (auto index = groups.count; index > 0; --index) {
        const auto* group = groups.at(index - 1);
        if (!host->readablePtr(group, sizeof(void*))) continue;
        const auto* name = read<const char*>(group, 0);
        if (host->readablePtr(name, sizeof "lights") && std::memcmp(name, "lights", sizeof "lights") == 0)
            return list(host, group, groupItems);
    }
    return {};
}

bool isLightTemplate(const TsmHost* host, const void* object)
{
    return host->readablePtr(object, templateType + sizeof(int)) && read<int>(object, templateType) == lightType;
}

bool isLight(const TsmHost* host, const void* object)
{
    return host->readablePtr(object, lightSize + sizeof(float)) &&
           isLightTemplate(host, read<const void*>(object, templateSlot));
}

std::array<char, 256> caption(const TsmHost* host, int id, const char* fallback)
{
    std::array<char, 256> result{};
    const auto lookup = read<Lookup>(host->exeBase, lookupRva);
    const auto* wide = id && lookup ? lookup(host->exeBase + languageRva, id) : nullptr;
    if (host->readablePtr(wide, 128 * sizeof(wchar_t))) {
        const auto* end = std::wmemchr(wide, L'\0', 128);
        if (end && end != wide && std::wcscmp(wide, L"None") != 0 &&
            WideCharToMultiByte(CP_UTF8, 0, wide, int(end - wide), result.data(), int(result.size()) - 1, nullptr, nullptr))
            return result;
    }
    std::snprintf(result.data(), result.size(), "%s", fallback);
    return result;
}

void play(const TsmHost* host, std::size_t cue)
{
    const auto* name = reinterpret_cast<const char*>(host->exeBase + cue);
    reinterpret_cast<Sound>(host->exeBase + soundRva)(host->exeBase + gameRva, name, true);
}

bool prepare(const TsmHost* host, void* editor, void* element, bool sign)
{
    if (!current(host, editor) || (sign && !read<Byte>(editor, captionEnabled)) ||
        (element && !isLightTemplate(host, element)) || !list(host, editor, highlights).valid ||
        !writable(editor, pickedTemplate, sizeof(void*)) || !writable(editor, highlights, 3 * sizeof(Address)) ||
        !writable(editor, captionArm, 1) || !writable(editor, toolMode, sizeof(int)) ||
        !writable(editor, placementOffset, sizeof(float))) return false;
    write(editor, captionArm, Byte(sign));
    write(editor, pickedTemplate, element);
    write(editor, highlights + sizeof(Address), read<Address>(editor, highlights));
    write(editor, toolMode, 0);
    write(editor, placementOffset, 0.f);
    return true;
}

struct LightSettings {
    std::array<void*, knobOffsets.size()> knobs{};
    std::array<double, knobOffsets.size()> values{};
    bool blinking = false;
    bool valid = false;
};

LightSettings readLights(const TsmHost* host, void* editor)
{
    LightSettings result;
    for (std::size_t i = 0; i < knobOffsets.size(); ++i) {
        auto* knob = read<void*>(editor, knobOffsets[i]);
        if (!host->readablePtr(knob, 0x28) || !writable(knob, knobValue, sizeof(double))) return {};
        const auto value = read<double>(knob, knobValue);
        if (!std::isfinite(value) || value < 0. || value > 1.) return {};
        result.knobs[i] = knob;
        result.values[i] = value;
    }
    result.blinking = read<Byte>(editor, blink) != 0;
    result.valid = writable(editor, blink, 1);
    return result;
}

void writeLights(const TsmHost* host, void* editor, const LightSettings& settings)
{
    const auto setKnob = reinterpret_cast<void (*)(void*, double)>(host->exeBase + setKnobRva);
    for (std::size_t i = 0; i < settings.values.size(); ++i) setKnob(settings.knobs[i], settings.values[i]);
    write(editor, blink, Byte(settings.blinking));
}

std::vector<void*> placedLights(const TsmHost* host, const void* editor)
{
    const auto scene = list(host, editor, sceneObjects);
    std::vector<void*> result;
    for (std::size_t i = 0; i < scene.count; ++i) {
        if (auto* object = scene.at(i); isLight(host, object)) result.push_back(object);
    }
    return result;
}

bool choosePlacedLight(const TsmHost* host, void* editor, void* light)
{
    if (!isLight(host, light)) return false;
    auto settings = readLights(host, editor);
    if (!settings.valid) return false;
    for (std::size_t i = 0; i < 3; ++i) settings.values[i] = read<float>(light, lightColor + sizeof(float) * i);
    settings.values[3] = (read<float>(light, lightSize) - 1.f) / 20.f;
    settings.blinking = read<float>(light, lightSteady) == 0.f;
    if (!std::all_of(settings.values.begin(), settings.values.end(), [](double value) { return std::isfinite(value); }) ||
        !prepare(host, editor, nullptr, false)) return false;
    writeLights(host, editor, settings);
    const auto append = reinterpret_cast<void (*)(void*, void* const*)>(host->exeBase + appendSelectionRva);
    append(static_cast<Byte*>(editor) + highlights, &light);
    return true;
}

void applyLights(const TsmHost* host, void* editor, const LightSettings& settings, const std::vector<void*>& placed)
{
    if (!current(host, editor)) return;
    const auto selected = list(host, editor, highlights);
    if (!selected.valid) return;
    std::vector<void*> targets;
    for (std::size_t i = 0; i < selected.count; ++i) {
        auto* light = selected.at(i);
        if (std::find(placed.begin(), placed.end(), light) == placed.end()) continue;
        if (!writable(light, lightColor, 5 * sizeof(float))) return;
        targets.push_back(light);
    }
    writeLights(host, editor, settings);
    const std::array<float, 5> properties{
        float(settings.values[0]), float(settings.values[1]), float(settings.values[2]),
        settings.blinking ? 0.f : 1.f, float(settings.values[3] * 20. + 1.),
    };
    for (auto* light : targets) write(light, lightColor, properties);
}

void drawSign(const TsmHost* host, void* editor)
{
    bool enabled = read<Byte>(editor, captionEnabled) != 0;
    const auto enable = caption(host, 0x111dd, "Can have transparent");
    if (live_ui::checkbox(enable.data(), &enabled) && writable(editor, captionEnabled, 1)) {
        write(editor, captionEnabled, Byte(enabled));
        play(host, clickSoundRva);
    }
    review::nameItem("Can have transparent");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Enable a building name sign in the project.");
    if (!enabled) return;
    const auto arm = caption(host, 0x111e0, "Building transparent");
    if (ImGui::Selectable(arm.data(), read<Byte>(editor, captionArm) != 0) && prepare(host, editor, nullptr, true))
        play(host, toolSoundRva);
    review::nameItem("Building transparent");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag in the scene to place the sign. Use the building rotation control to adjust its height.");
}

void drawPlacement(const TsmHost* host, void* editor)
{
    const auto lights = lightTemplates(host, editor);
    const auto* picked = read<const void*>(editor, pickedTemplate);
    constexpr const char* labels[]{"Add light", "Light medium", "Light large"};
    for (std::size_t i = 0; i < lights.count; ++i) {
        auto* light = lights.at(i);
        if (!isLightTemplate(host, light)) continue;
        const auto* label = i < std::size(labels) ? labels[i] : "Light template";
        const auto name = caption(host, i < std::size(labels) ? int(0x111ee + i) : 0, label);
        ImGui::PushID(int(i));
        if (ImGui::Selectable(name.data(), picked == light) && prepare(host, editor, light, false))
            play(host, toolSoundRva);
        review::nameItem(label);
        ImGui::PopID();
    }
}

void drawPlaced(const TsmHost* host, void* editor, const std::vector<void*>& placed)
{
    if (placed.empty()) return;
    const auto selected = list(host, editor, highlights);
    ImGui::SeparatorText("Placed lights");
    ImGuiListClipper clipper;
    const bool scroll = placed.size() > 5;
    const bool visible = !scroll || ImGui::BeginChild("##placed lights", {0.f, 6.f * ImGui::GetTextLineHeightWithSpacing()});
    if (visible) {
        clipper.Begin(int(placed.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                auto* light = placed[i];
                const auto point = read<std::array<float, 3>>(light, lightPosition);
                char label[32]{}, row[104]{};
                std::snprintf(label, sizeof label, "Placed light %d", i + 1);
                std::snprintf(row, sizeof row, "%s  (%.1f, %.1f, %.1f)", label,
                              double(point[0]), double(point[1]), double(point[2]));
                const auto address = reinterpret_cast<Address>(light);
                const bool active = selected.count && std::find(selected.first, selected.first + selected.count, address) !=
                                                     selected.first + selected.count;
                ImGui::PushID(light);
                if (ImGui::Selectable(row, active) && choosePlacedLight(host, editor, light)) play(host, clickSoundRva);
                review::nameItem(label);
                ImGui::PopID();
            }
        }
    }
    if (scroll) ImGui::EndChild();
}

bool slider(const char* label, float& value, float minimum, float maximum)
{
    ImGui::TextUnformatted(label);
    ImGui::SetNextItemWidth(-1.f);
    const bool changed = ImGui::SliderFloat("##light value", &value, minimum, maximum, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    review::nameItem(label);
    return changed && std::isfinite(value);
}

void drawLightSettings(const TsmHost* host, void* editor, const std::vector<void*>& placed)
{
    auto settings = readLights(host, editor);
    if (!settings.valid) return;
    auto size = float(settings.values[3] * 20. + 1.);
    ImGui::PushID("Light size");
    bool changed = slider("Light size", size, 1.f, 21.f);
    if (changed) settings.values[3] = (double(size) - 1.) / 20.;
    ImGui::PopID();

    const auto blinking = caption(host, 0x111f6, "Blinking light (only applies to lights with custom color)");
    const bool blinkChanged = live_ui::checkbox("Blinking light", &settings.blinking);
    review::nameItem("Blinking light");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", blinking.data());
    changed |= blinkChanged;

    const auto rgb = caption(host, 0x111f5, "Custom color RGB (set to 0 0 0 for default lights)");
    ImGui::TextWrapped("%s", rgb.data());
    constexpr const char* channels[]{"Red", "Green", "Blue"};
    for (std::size_t i = 0; i < std::size(channels); ++i) {
        ImGui::PushID(int(i));
        auto value = float(settings.values[i]);
        if (slider(channels[i], value, 0.f, 1.f)) {
            settings.values[i] = value;
            changed = true;
        }
        ImGui::PopID();
    }
    if (changed) applyLights(host, editor, settings, placed);
    if (blinkChanged) play(host, clickSoundRva);
}

} // namespace

bool available(const TsmHost* host)
{
    if (!host || !host->exeBase || !host->readablePtr || host->exeSize != 0xae9000) return false;
    constexpr Byte pane[]{0x48, 0x8d, 0x15, 0xa9, 0x6f, 0x7d, 0, 0x48, 0x8b, 0xcb};
    constexpr Byte arm[]{0x44, 0x88, 0xb6, 0xc1, 0x03, 0, 0};
    constexpr Byte pick[]{0x48, 0x89, 0x8e, 0xc8, 0x01, 0, 0};
    constexpr Byte propagation[]{0x83, 0x78, 0x20, 0x18, 0x0f, 0x85, 0xb1, 0, 0, 0};
    constexpr Byte slider[]{0x66, 0x0f, 0x2f, 0x0d, 0x58, 0x95, 0x8a, 0};
    constexpr Byte append[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec};
    constexpr Byte sound[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18};
    return bytesAt(host, 0x0f58f8, pane) && bytesAt(host, 0x0f5b42, arm) && bytesAt(host, 0x0f5cfe, pick) &&
           bytesAt(host, 0x0f6023, propagation) && bytesAt(host, setKnobRva, slider) &&
           bytesAt(host, appendSelectionRva, append) && bytesAt(host, soundRva, sound);
}

bool draw(const TsmHost* host, void* editor)
{
    if (current(host, editor)) {
        drawSign(host, editor);
        ImGui::SeparatorText("Lights");
        drawPlacement(host, editor);
        const auto placed = placedLights(host, editor);
        drawPlaced(host, editor, placed);
        drawLightSettings(host, editor, placed);
    }
    return ImGui::Button("Stock controls", {-1.f, 0.f});
}

} // namespace live_ui::building_editor_misc
