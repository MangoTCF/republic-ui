#include "building_editor_connections.h"

#include "native_render.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace live_ui::building_editor_connections {
namespace {

using Byte = unsigned char;
using Address = std::uintptr_t;
using Lookup = const wchar_t* (*)(const void*, int);
using Sound = void (*)(void*, const char*, bool);

constexpr std::size_t gameRva = 0xa1ef20, ownerRva = 0x9e0360, panelRva = 0xa2b610;
constexpr std::size_t languageRva = 0x9e15a0, lookupRva = 0x8b1930;
constexpr std::size_t soundRva = 0x422e60, placementCueRva = 0x8cc588, checkboxCueRva = 0x90ac58;
constexpr std::size_t deadRoadVtableRva = 0x950b08, updateDeadRoadRva = 0x0ab810;
constexpr std::size_t catalogSections = 0x18, sectionItems = 0x20;
constexpr std::size_t anchor = 0x1c8, pointMode = 0x1d0, selectedObjects = 0x1d8;
constexpr std::size_t selectedObjectsEnd = 0x1e0, stationObjects = 0x220, toolMode = 0x238;
constexpr std::size_t nonblocking = 0x61c, anchorVariant = 0x80c;
constexpr std::size_t stationKind = 0x18c, entryPoints = 0x1b0, exitPoints = 0x198;
constexpr std::size_t roadKind = 0x178, exitCurve = 0x16c, entryCurve = 0x160;
constexpr std::size_t objectTemplate = 0xe0, templateKind = 0x20, walkingPoints = 0x100;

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
    if (!host->readablePtr(editor, anchorVariant + sizeof(int)) ||
        read<void*>(host->exeBase, ownerRva) != editor) return false;
    const auto* panel = read<const char*>(host->exeBase, panelRva);
    return host->readablePtr(panel, 1 + sizeof "buildingconnections") &&
        std::memcmp(panel + 1, "buildingconnections", sizeof "buildingconnections") == 0;
}

struct PointerList {
    Address first = 0, end = 0;
    bool valid = false;

    std::size_t size() const { return (end - first) / sizeof(void*); }
    void* at(std::size_t index) const { return read<void*>(reinterpret_cast<void*>(first), index * sizeof(void*)); }
};

PointerList list(const TsmHost* host, const void* object, std::size_t offset)
{
    if (!host->readablePtr(object, offset + 2 * sizeof(void*))) return {};
    const auto first = read<Address>(object, offset);
    const auto end = read<Address>(object, offset + sizeof(void*));
    if (end < first || (end - first) % sizeof(void*) || (end - first) / sizeof(void*) > 65536 ||
        (end != first && !host->readablePtr(reinterpret_cast<const void*>(first), end - first))) return {};
    return {first, end, true};
}

PointerList catalog(const TsmHost* host, const void* editor)
{
    const auto sections = list(host, editor, catalogSections);
    for (auto index = sections.size(); index > 0; --index) {
        const auto* section = sections.at(index - 1);
        if (!host->readablePtr(section, sizeof(void*))) continue;
        const auto* name = read<const char*>(section, 0);
        if (host->readablePtr(name, sizeof "connections") && std::memcmp(name, "connections", sizeof "connections") == 0)
            return list(host, section, sectionItems);
    }
    return {};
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

std::array<char, 256> anchorCaption(const TsmHost* host, std::size_t index)
{
    const auto label = static_cast<int>(index) + (index < 17 ? 0x111cb : index < 21 ? 0x111e7 :
                                                index < 25 ? 0x111e8 : 0x1121f);
    char fallback[48];
    std::snprintf(fallback, sizeof fallback, "Connection %zu", index + 1);
    return caption(host, label, fallback);
}

struct Tool {
    int mode, label;
    const char* fallback;
    std::size_t icon;
};

constexpr Tool innerRoads[]{
    {1, 0x111e2, "Asphalt square", 0x48}, {2, 0x111e3, "Road", 0x49},
    {12, 0x11201, "Airplane square", 0x53}, {13, 0x11202, "Airplane road", 0x54},
    {20, 0x11234, "Gravel square", 0x5b}, {19, 0x11233, "Pedestrian road", 0x5a},
    {21, 0x4e9f, "Water square", 0x5c}, {22, 0, "Water road", 0x5d},
    {23, 0x3f1, "Build mud road", 0x5e}, {24, 0x777, "Tram", 0x5f}, {25, 0x46b, "Trolley roads", 0x60},
};
constexpr Tool parking[]{
    {6, 0x111e7, "Vehicle station", 0x4d}, {7, 0x111e8, "Vehicle parking", 0x4e},
    {8, 0x111e9, "Vehicle personal parking", 0x4f},
};
constexpr Tool aircraftParking[]{
    {14, 0x11203, "Airplane parking 30", 0x55}, {15, 0x11204, "Airplane parking 40", 0x56},
    {16, 0x11205, "Airplane parking 50", 0x57}, {17, 0x11206, "Airplane parking 75", 0x58},
    {18, 0x11207, "Helicopter parking", 0x59},
};

bool choice(const TsmHost* host, const char* name, bool selected, const void* texture)
{
    const auto icon = texture ? managedSprite(host, texture) : Sprite{};
    if (icon.image) {
        const float side = ImGui::GetTextLineHeight();
        ImGui::Image(icon.image, {side, side}, icon.min, icon.max);
        ImGui::SameLine();
    }
    const bool clicked = ImGui::Selectable(name, selected);
    review::nameItem(name);
    if (selected) ImGui::SetItemDefaultFocus();
    return clicked;
}

template<std::size_t N> int drawTools(const TsmHost* host, const void* editor, const char* label, const Tool (&tools)[N])
{
    const auto active = read<int>(editor, toolMode);
    std::array<char, 256> preview{};
    for (const auto& tool : tools)
        if (tool.mode == active) preview = caption(host, tool.label, tool.fallback);
    ImGui::TextUnformatted(label);
    ImGui::SetNextItemWidth(-1.f);
    char comboId[128];
    std::snprintf(comboId, sizeof comboId, "##%s", label);
    const bool open = ImGui::BeginCombo(comboId, preview.front() ? preview.data() : "Choose a tool");
    review::nameItem(label);
    if (!open) return 0;

    int result = 0;
    for (const auto& tool : tools) {
        const auto name = caption(host, tool.label, tool.fallback);
        ImGui::PushID(tool.mode);
        if (choice(host, name.data(), tool.mode == active, read<void*>(editor, tool.icon * sizeof(void*))))
            result = tool.mode;
        ImGui::PopID();
    }
    ImGui::EndCombo();
    return result;
}

void* drawCatalog(const TsmHost* host, const void* editor)
{
    const auto entries = catalog(host, editor);
    if (!entries.size()) {
        ImGui::TextDisabled("No connection templates available");
        return nullptr;
    }

    const auto* active = read<void*>(editor, anchor);
    std::array<char, 256> preview{};
    for (std::size_t index = 0; index < entries.size(); ++index)
        if (entries.at(index) == active) preview = anchorCaption(host, index);
    ImGui::TextUnformatted("Connection type");
    ImGui::SetNextItemWidth(-1.f);
    const bool open = ImGui::BeginCombo("##Connection type", preview.front() ? preview.data() : "Choose a connection");
    review::nameItem("Connection type");
    if (!open) return nullptr;

    void* selected = nullptr;
    for (std::size_t index = 0; index < entries.size(); ++index) {
        auto* entry = entries.at(index);
        if (!host->readablePtr(entry, 0x24)) continue;
        const auto name = anchorCaption(host, index);
        ImGui::PushID(static_cast<int>(index));
        if (choice(host, name.data(), entry == active, read<void*>(entry, 0x10))) selected = entry;
        ImGui::PopID();
    }
    ImGui::EndCombo();
    return selected;
}

void click(const TsmHost* host, std::size_t cue)
{
    reinterpret_cast<Sound>(host->exeBase + soundRva)(host->exeBase + gameRva,
        reinterpret_cast<const char*>(host->exeBase + cue), true);
}

void beginPlacement(const TsmHost* host, void* editor, void* selected, int tool)
{
    if ((!selected && !tool) || !current(host, editor)) return;
    // The main editor owns all placement. Its palette arms a template or tool and drops scene selection.
    click(host, placementCueRva);
    write(editor, anchor, selected);
    if (selected) write(editor, anchorVariant, 0);
    write(editor, selectedObjectsEnd, read<Address>(editor, selectedObjects));
    write(editor, toolMode, tool);
}

bool pointButton(const TsmHost* host, int label, const char* fallback)
{
    const auto name = caption(host, label, fallback);
    const bool clicked = ImGui::Button(name.data());
    review::nameItem(fallback);
    return clicked;
}

void drawTramCurve(const TsmHost* host, void* editor, void* selected)
{
    if (!host->readablePtr(selected, roadKind + sizeof(unsigned)) ||
        read<void*>(selected, 0) != host->exeBase + deadRoadVtableRva ||
        read<unsigned>(selected, roadKind) - 7 >= 2 ||
        !pointButton(host, 0x111e1, "Reset tram curve") || !current(host, editor)) return;
    const std::array<float, 3> zero{};
    write(selected, exitCurve, zero);
    write(selected, entryCurve, zero);
    reinterpret_cast<void (*)(void*)>(host->exeBase + updateDeadRoadRva)(selected);
}

void drawSelectedPoints(const TsmHost* host, void* editor, bool nonblockingEnabled)
{
    const auto selection = list(host, editor, selectedObjects);
    if (!selection.size()) return;
    auto* selected = selection.at(0);
    if (!host->readablePtr(selected, objectTemplate + sizeof(void*))) return;

    const auto stations = list(host, editor, stationObjects);
    bool stationSelected = false;
    for (std::size_t index = 0; index < stations.size(); ++index)
        if (stations.at(index) == selected) { stationSelected = true; break; }
    int mode = 0;
    if (stationSelected) drawTramCurve(host, editor, selected);
    if (stationSelected && host->readablePtr(selected, entryPoints + 2 * sizeof(void*))) {
        const auto kind = read<int>(selected, stationKind);
        if (kind > 4) {
            const auto entry = list(host, selected, entryPoints);
            const auto exit = list(host, selected, exitPoints);
            if ((nonblockingEnabled || (kind != 5 && entry.valid && !entry.size())) &&
                pointButton(host, 0x111c6, "Pick entry points")) mode = 1;
            if ((nonblockingEnabled || (kind == 5 && exit.valid && !exit.size())) &&
                pointButton(host, 0x111c8, "Pick exit points")) mode = -1;
            if (entry.valid && exit.valid && (entry.size() || exit.size()) &&
                pointButton(host, 0x111c7, "Clear points") && current(host, editor)) {
                write(selected, entryPoints + sizeof(void*), entry.first);
                write(selected, exitPoints + sizeof(void*), exit.first);
            }
        }
    }

    const auto* element = read<void*>(selected, objectTemplate);
    if (selection.size() == 1 && host->readablePtr(element, templateKind + sizeof(unsigned))) {
        const auto kind = read<unsigned>(element, templateKind);
        if (kind < 2 || kind - 15 < 2) {
            if (pointButton(host, 0x1120a, "Pick walking points")) mode = 2;
            const auto walking = list(host, selected, walkingPoints);
            if (walking.size() && pointButton(host, 0x11208, "Clear walking points") && current(host, editor))
                write(selected, walkingPoints + sizeof(void*), walking.first);
        }
    }
    if (mode && current(host, editor)) {
        // The stock world picker retains the selected object while placing points.
        write(editor, pointMode, mode);
        write(editor, anchor, Address{0});
        write(editor, toolMode, 0);
    }
}

} // namespace

bool available(const TsmHost* host)
{
    constexpr Byte panel[]{0x48,0x8d,0x15,0xde,0xa8,0x7d,0x00};
    constexpr Byte catalogShape[]{0x48,0x8b,0x5e,0x20,0x48,0x2b,0x5e,0x18,0x48,0xc1,0xfb,0x03};
    constexpr Byte anchorWrite[]{0x48,0x89,0x8e,0xc8,0x01,0x00,0x00,0xc7,0x86,0x0c,0x08,0x00,0x00};
    constexpr Byte toolWrite[]{0x44,0x89,0xb6,0x38,0x02,0x00,0x00};
    constexpr Byte sound[]{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18};
    constexpr Byte worldPlacement[]{0xe8,0x79,0xfd,0xfe,0xff};
    constexpr Byte lookup[]{0xff,0x15,0x7c,0xfc,0x7b,0x00};
    constexpr Byte nonblockingFlag[]{0x4c,0x8d,0x8e,0x1c,0x06,0x00,0x00};
    constexpr Byte pickEntry[]{0x89,0x86,0xd0,0x01,0x00,0x00};
    constexpr Byte pickExit[]{0x89,0x9e,0xd0,0x01,0x00,0x00};
    constexpr Byte clearEntry[]{0x48,0x89,0x81,0xa0,0x01,0x00,0x00};
    constexpr Byte clearExit[]{0x48,0x89,0x81,0xb8,0x01,0x00,0x00};
    constexpr Byte pickWalking[]{0xc7,0x86,0xd0,0x01,0x00,0x00,0x02,0x00,0x00,0x00};
    constexpr Byte clearWalking[]{0x48,0x89,0x81,0x08,0x01,0x00,0x00};
    constexpr Byte tramReset[]{0xff,0x50,0x10};
    constexpr Byte updateDeadRoad[]{0x48,0x8b,0xc4,0x48,0x89,0x58,0x10,0x48,0x89,0x70,0x18};
    return host && host->exeBase && host->readablePtr && host->exeSize >= panelRva + sizeof(void*) &&
        bytesAt(host, 0xf1c23, panel) && bytesAt(host, 0xf1d0d, catalogShape) &&
        bytesAt(host, 0xf1f58, anchorWrite) && bytesAt(host, 0xf3153, toolWrite) &&
        bytesAt(host, soundRva, sound) && bytesAt(host, 0xc3ae2, worldPlacement) &&
        bytesAt(host, 0xf1cae, lookup) && bytesAt(host, 0xf2fa6, nonblockingFlag) &&
        bytesAt(host, 0xf33c8, pickEntry) && bytesAt(host, 0xf346b, pickExit) &&
        bytesAt(host, 0xf3539, clearEntry) && bytesAt(host, 0xf3551, clearExit) &&
        bytesAt(host, 0xf3628, pickWalking) && bytesAt(host, 0xf36e1, clearWalking) &&
        bytesAt(host, 0xf2cfd, tramReset) && bytesAt(host, updateDeadRoadRva, updateDeadRoad) &&
        read<void*>(host->exeBase, deadRoadVtableRva + 2 * sizeof(void*)) == host->exeBase + updateDeadRoadRva;
}

bool draw(const TsmHost* host, void* editor)
{
    if (!host || !current(host, editor)) return true;
    const auto title = caption(host, 0x11187, "Connections");
    ImGui::TextUnformatted(title.data());
    ImGui::SameLine();
    if (ImGui::SmallButton("Stock controls")) return true;
    review::nameItem("Stock controls");

    auto* selected = drawCatalog(host, editor);
    int tool = drawTools(host, editor, "Inner road tool", innerRoads);
    if (const int chosen = drawTools(host, editor, "Parking / Stations", parking)) tool = chosen;
    if (const int chosen = drawTools(host, editor, "Aircraft parking", aircraftParking)) tool = chosen;

    const auto label = caption(host, 0x111c5, "Non-blocking station");
    bool enabled = read<Byte>(editor, nonblocking) != 0;
    if (stockCheckbox(host, host->exeBase + gameRva, label.data(), &enabled) && current(host, editor)) {
        write<Byte>(editor, nonblocking, enabled ? 1 : 0);
        click(host, checkboxCueRva);
    }
    review::nameItem("Non-blocking station");

    beginPlacement(host, editor, selected, tool);
    drawSelectedPoints(host, editor, enabled);
    return false;
}

} // namespace live_ui::building_editor_connections
