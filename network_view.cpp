#include "network_view.h"
#include "construction_actions.h"
#include "native_render.h"
#include "compact_widgets.h"

#include "imgui.h"
#include "native_actions.h"
#include "object_list_icons.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace live_ui {
namespace {

using Bytes = const unsigned char*;
using Window = void* (*)(Bytes, unsigned, Bytes, int, unsigned, int, int, const wchar_t*, void*);
using Lang = const wchar_t* (*)(Bytes, int);

constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t objectListCategoryOffset = 0xcd68;
constexpr std::size_t buildingsOffset = 0x11bb8;
constexpr std::size_t vehiclesOffset = 0x128c8;
constexpr std::size_t lineManagerOffset = 0x128b8;
constexpr std::size_t lineStopsOffset = 0x210;
constexpr std::size_t lineVehiclesOffset = 0x240;
constexpr std::size_t vehicleAttachmentOffset = 0x398;
constexpr std::size_t vehicleParkingOffset = 0x4f0;
constexpr std::size_t vehicleDepotOffset = 0x4f8;
constexpr std::size_t routeOriginOffset = 0x518;
constexpr std::size_t routeDestinationOffset = 0x520;
constexpr std::size_t vehicleStoredOffset = 0x5fd;
constexpr std::size_t vehicleDestinationOffset = 0x600;
constexpr std::size_t vehicleLineOffset = 0x650;
constexpr std::size_t vehicleStopsOffset = 0x680;
constexpr std::size_t vehicleNextStopOffset = 0x698;
constexpr std::size_t vehicleDefinitionOffset = 0x1748;
constexpr std::size_t relationRva = 0x7a8740;
constexpr std::size_t focusRva = 0x3f67a0;
constexpr std::size_t openWindowRva = 0x7242f0;
constexpr std::size_t createLineRva = 0x4bd260;

template<class T> T read(Bytes bytes, std::size_t offset)
{
    T result;
    std::memcpy(&result, bytes + offset, sizeof result);
    return result;
}

bool readable(Bytes first, std::size_t size)
{
    auto address = reinterpret_cast<std::uintptr_t>(first);
    if (!address || size > UINTPTR_MAX - address) return false;
    const auto end = address + size;
    while (address < end) {
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(reinterpret_cast<const void*>(address), &memory, sizeof memory) ||
            memory.State != MEM_COMMIT || memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
        const auto boundary = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
        if (boundary <= address) return false;
        address = boundary;
    }
    return true;
}

struct PointerList {
    Bytes first{};
    std::size_t count{};

    Bytes operator[](std::size_t index) const { return read<Bytes>(first, index * sizeof(void*)); }

    bool contains(Bytes object) const
    {
        if (!object) return false;
        for (std::size_t i = 0; i < count; ++i) {
            if ((*this)[i] == object) return true;
        }
        return false;
    }
};

PointerList pointers(Bytes owner, std::size_t offset, std::size_t limit = 1'000'000)
{
    const auto start = read<std::uintptr_t>(owner, offset);
    const auto end = read<std::uintptr_t>(owner, offset + sizeof(void*));
    if (!start || end < start || (end - start) % sizeof(void*) || (end - start) / sizeof(void*) > limit)
        return {};
    auto bytes = reinterpret_cast<Bytes>(start);
    if (!readable(bytes, end - start)) return {};
    return {bytes, (end - start) / sizeof(void*)};
}

std::string utf8(const wchar_t* text)
{
    constexpr auto maxLength = 255;
    if (!text || !readable(reinterpret_cast<Bytes>(text), maxLength * sizeof(wchar_t))) return {};
    int length = 0;
    while (length < maxLength && text[length]) ++length;
    char result[maxLength * 4 + 1]{};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, length, result, sizeof result - 1, nullptr, nullptr);
    return {result, static_cast<std::size_t>(std::max(0, size))};
}

struct Model {
    const TsmHost* host;
    Bytes game;

    std::string label(int number) const
    {
        const auto lookup = read<Lang>(host->exeBase, 0x8b1930);
        return lookup && number > 0 ? utf8(lookup(host->exeBase + 0x9e15a0, number)) : std::string{};
    }

    std::string buildingName(Bytes object) const
    {
        if (!object) return {};
        const auto name = reinterpret_cast<void (*)(Bytes, Bytes, int, bool, bool)>(host->exeBase + 0x351600);
        name(game, object, 256, true, false);
        return utf8(reinterpret_cast<const wchar_t*>(game + 0x1185c));
    }

    std::string vehicleName(Bytes object) const
    {
        if (!object) return {};
        const auto name = reinterpret_cast<const wchar_t* (*)(Bytes, Bytes, int)>(host->exeBase + 0x351ef0);
        return utf8(name(game, object, 256));
    }

    void openWindow(Bytes object, int category, unsigned source = 2) const
    {
        const auto window = reinterpret_cast<Window>(host->exeBase + openWindowRva);
        window(game, source, object, category, 0, 0, 0, nullptr, nullptr);
    }

    void center(Bytes object, int category) const
    {
        const auto focus = reinterpret_cast<void (*)(Bytes, Bytes, int)>(host->exeBase + focusRva);
        focus(game, object, category);
    }
};

bool matchingGame(const TsmHost* host, void* game)
{
    constexpr unsigned char openWindowSignature[]{0x48, 0x8b, 0xc4, 0x44, 0x89, 0x48, 0x20, 0x89, 0x50, 0x10};
    return host && host->exeBase && host->exeSize == 0xae9000 && game == host->exeBase + gameRva &&
           native::worldInfo(game).valid &&
           std::memcmp(host->exeBase + openWindowRva, openWindowSignature, sizeof openWindowSignature) == 0;
}

constexpr const char* modeLabels[]{"All transport", "Road", "Rail", "Ships", "Airplanes", "Helicopters"};
constexpr int transportModes[]{0, 1, 4, 6, 8, 10};
constexpr auto rowFlags = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                          ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Sortable;

int lineMode(int category)
{
    const auto found = std::find(std::begin(transportModes), std::end(transportModes), category);
    return found == std::end(transportModes) ? 0 : static_cast<int>(found - std::begin(transportModes));
}

int vehicleMode(int category)
{
    switch (category) {
    case 1:
    case 2: return 1;
    case 3:
    case 4:
    case 5: return 2;
    case 6: return 3;
    case 8: return 4;
    case 10: return 5;
    default: return 0;
    }
}

const char* vehicleType(int category)
{
    switch (category) {
    case 1: return "Road vehicle";
    case 2: return "Road service vehicle";
    case 3: return "Rail wagon";
    case 4: return "Locomotive";
    case 5: return "Rail service vehicle";
    case 6: return "Ship";
    case 7: return "Cableway cabin";
    case 8: return "Airplane";
    case 9: return "Container";
    case 10: return "Helicopter";
    default: return "Vehicle";
    }
}

struct LineRow {
    Bytes line{};
    bool custom{};
    int mode{};
    std::size_t stops{};
    std::size_t vehicles{};
    std::string name;
};

struct ListRow {
    Bytes object{};
    Bytes definition{};
    int mode{};
    int buildingCategory{};
    bool attached{};
    std::string name;
    std::string type;
    std::string model;
};

struct Snapshot {
    int frame = -2;
    double expires = 0;
    int mode = 0;
    int category = 0;
    Bytes selected{};
};

struct TableOrder {
    int column = 0;
    bool ascending = true;
};

TableOrder tableOrder()
{
    const auto* specs = ImGui::TableGetSortSpecs();
    if (!specs || !specs->SpecsCount) return {};
    return {specs->Specs[0].ColumnIndex, specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending};
}

void readLines(Bytes manager, std::vector<LineRow>& rows)
{
    rows.clear();
    for (const std::size_t listOffset : {0, 0x18}) {
        const auto lines = pointers(manager, listOffset);
        for (std::size_t i = 0; i < lines.count; ++i) {
            const auto* line = lines[i];
            if (!readable(line, 0x250)) continue;
            auto name = utf8(reinterpret_cast<const wchar_t*>(line + 0xc));
            const bool custom = listOffset == 0;
            if (name.empty()) name = custom ? "Custom line" : "Vehicle schedule";
            rows.push_back({line, custom, lineMode(read<int>(line, 4)), pointers(line, lineStopsOffset).count,
                            pointers(line, lineVehiclesOffset).count, std::move(name)});
        }
    }
}

bool lineIsLive(Bytes manager, Bytes line)
{
    return pointers(manager, 0).contains(line) || pointers(manager, 0x18).contains(line);
}

bool countedInDepot(Bytes vehicle)
{
    return read<Bytes>(vehicle, vehicleDepotOffset) || read<unsigned char>(vehicle, vehicleStoredOffset);
}

RelatedVehicleView::Vehicle relatedVehicle(const Model& model, Bytes vehicle, Bytes definition)
{
    auto name = model.vehicleName(vehicle);
    if (name.empty()) name = "Vehicle";
    return {vehicle, definition, std::move(name)};
}

void readRelatedVehicles(const Model& model, Bytes building, RelatedVehicleView& view)
{
    for (auto& group : view.groups) group.clear();
    view.lines.clear();

    const auto* manager = read<Bytes>(model.game, lineManagerOffset);
    const bool haveLines = readable(manager, 0x30);
    const auto customLines = haveLines ? pointers(manager, 0) : PointerList{};
    const auto schedules = haveLines ? pointers(manager, 0x18) : PointerList{};
    const auto addLine = [&](Bytes line) {
        if (!readable(line, 0x250) || std::any_of(view.lines.begin(), view.lines.end(),
                [line](const auto& candidate) { return candidate.object == line; })) return;

        auto& row = view.lines.emplace_back();
        row.object = line;
        row.name = utf8(reinterpret_cast<const wchar_t*>(line + 0xc));
        if (row.name.empty()) row.name = "Vehicle schedule";
        const auto vehicles = pointers(line, lineVehiclesOffset);
        for (std::size_t i = 0; i < vehicles.count; ++i) {
            const auto* vehicle = vehicles[i];
            if (!readable(vehicle, vehicleDefinitionOffset + sizeof(void*))) continue;
            const auto* definition = read<Bytes>(vehicle, vehicleDefinitionOffset);
            if (!definition) continue;

            if (countedInDepot(vehicle)) ++row.inDepot;
            else ++row.moving;
            const auto stops = pointers(vehicle, vehicleStopsOffset);
            const int next = read<int>(vehicle, vehicleNextStopOffset);
            // The stock numerator tests the next stop and the depot pointer. The stored flag
            // participates in the line totals independently, and arrivals take list precedence.
            const bool headingHere = next >= 0 && static_cast<std::size_t>(next) < stops.count &&
                                     stops[next] == building && !read<Bytes>(vehicle, vehicleDepotOffset);
            if (headingHere) ++row.headingCount;
            if (read<Bytes>(vehicle, 0x528) == building || read<Bytes>(vehicle, 0xc80) == building ||
                read<Bytes>(vehicle, 0x530) == building) {
                row.atBuilding.push_back(relatedVehicle(model, vehicle, definition));
            } else if (headingHere) row.headingHere.push_back(relatedVehicle(model, vehicle, definition));
        }
    };

    // Include scheduled lines even when none of their vehicles are at this stop.
    for (std::size_t i = 0; i < customLines.count; ++i) {
        const auto* line = customLines[i];
        if (readable(line, 0x250) && pointers(line, lineStopsOffset).contains(building)) addLine(line);
    }

    using Classify = unsigned (*)(Bytes, Bytes, Bytes);
    const auto classify = reinterpret_cast<Classify>(model.host->exeBase + relationRva);
    const auto vehicles = pointers(model.game, vehiclesOffset);
    for (std::size_t i = 0; i < vehicles.count; ++i) {
        const auto* vehicle = vehicles[i];
        if (!readable(vehicle, vehicleDefinitionOffset + sizeof(void*)) || read<Bytes>(vehicle, vehicleAttachmentOffset))
            continue;
        const auto* definition = read<Bytes>(vehicle, vehicleDefinitionOffset);
        if (!readable(definition, 0x2bc) || read<int>(definition, 0x2b8) == 7) continue;
        if (read<Bytes>(vehicle, vehicleDestinationOffset) != building &&
            !pointers(vehicle, vehicleStopsOffset).contains(building)) continue;

        if (const auto* line = read<Bytes>(vehicle, vehicleLineOffset)) {
            if (customLines.contains(line) || schedules.contains(line)) addLine(line);
        } else {
            const unsigned group = classify(model.game, vehicle, building);
            if (group < view.groups.size()) view.groups[group].push_back(relatedVehicle(model, vehicle, definition));
        }
    }
}

void relatedVehicleRows(const Model& model, bool active,
                        const std::vector<RelatedVehicleView::Vehicle>& vehicles)
{
    if (!ImGui::BeginTable("##related vehicle rows", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH))
        return;
    const float locateWidth = ImGui::CalcTextSize("Locate").x + 2 * ImGui::GetStyle().FramePadding.x;
    ImGui::TableSetupColumn("Vehicle", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Movement", ImGuiTableColumnFlags_WidthFixed,
                            2 * ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::TableSetupColumn("Locate", ImGuiTableColumnFlags_WidthFixed, locateWidth);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(vehicles.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const auto& row = vehicles[i];
            const auto* vehicle = static_cast<Bytes>(row.object);
            const bool valid = readable(vehicle, vehicleDefinitionOffset + sizeof(void*)) &&
                               read<Bytes>(vehicle, vehicleDefinitionOffset) == row.definition;
            ImGui::PushID(row.object);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const auto icon = vehicleListIcon(model.host, row.definition);
            const bool open = objectListName(icon, row.name.c_str());
            review::nameItem(row.name.c_str());
            live_ui::itemTooltip("%s\nOpen vehicle details", row.name.c_str());
            ImGui::TableNextColumn();
            if (valid) drawVehicleMovementIndicators(model.host, model.game, vehicle);
            ImGui::TableNextColumn();
            const bool locate = ImGui::SmallButton("Locate");
            live_ui::itemTooltip("Center the camera on this vehicle");
            if ((open || locate) && active && valid && pointers(model.game, vehiclesOffset).contains(vehicle)) {
                if (locate) model.center(vehicle, 1);
                else model.openWindow(vehicle, 1);
            }
            ImGui::PopID();
        }
    }
    ImGui::EndTable();
}

void relatedVehicleGroup(const Model& model, bool active, const char* heading,
                         const std::vector<RelatedVehicleView::Vehicle>& vehicles)
{
    if (vehicles.empty()) return;
    const bool expanded = ImGui::TreeNodeEx(heading, ImGuiTreeNodeFlags_DefaultOpen, "%s (%zu)",
                                           heading, vehicles.size());
    review::nameItem(heading);
    if (!expanded) return;
    relatedVehicleRows(model, active, vehicles);
    ImGui::TreePop();
}

void newLine(const Model& model, Bytes manager, Snapshot& state)
{
    if (ImGui::SmallButton("New line")) ImGui::OpenPopup("CreateLine");
    if (!ImGui::BeginPopup("CreateLine")) return;
    for (int i = 1; i < IM_ARRAYSIZE(modeLabels); ++i) {
        if (!ImGui::Selectable(modeLabels[i])) continue;
        const auto create = reinterpret_cast<Bytes (*)(Bytes, unsigned)>(model.host->exeBase + createLineRva);
        if (const auto* line = create(manager, transportModes[i])) {
            state.selected = line;
            state.expires = 0;
            if (state.mode) state.mode = i;
            if (state.category == 2) state.category = 0;
            model.openWindow(line, 8);
        }
    }
    ImGui::EndPopup();
}

void lineDetails(const Model& model, Bytes manager, Bytes line)
{
    if (!lineIsLive(manager, line)) return;
    if (ImGui::SmallButton("Open route editor")) model.openWindow(line, 8);
    const auto stops = pointers(line, lineStopsOffset);
    const auto vehicles = pointers(line, lineVehiclesOffset);
    if (!stops.count && !vehicles.count) return;
    ImGui::SameLine();
    ImGui::TextDisabled("%zu stations · %zu vehicles", stops.count, vehicles.count);
    if (!ImGui::BeginTabBar("Route detail")) return;
    if (ImGui::BeginTabItem("Stations")) {
        const auto buildings = pointers(model.game, buildingsOffset);
        ImGui::BeginChild("Station list", {0, ImGui::GetTextLineHeightWithSpacing() * 8});
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(stops.count));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto* station = stops[i];
                auto name = readable(station, 0x605) ? model.buildingName(station) : "Waypoint";
                if (name.empty()) name = "Station";
                ImGui::PushID(i);
                const auto caption = std::to_string(i + 1) + ". " + name;
                const auto* definition = readable(station, 0x320) ? read<Bytes>(station, 0x318) : nullptr;
                if (objectListName(buildingListIcon(model.host, model.game, definition), caption.c_str()) &&
                    buildings.contains(station)) model.center(station, 0);
                review::nameItem(caption.c_str());
                if (station) live_ui::itemTooltip("Center the camera here");
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Vehicles")) {
        const auto worldVehicles = pointers(model.game, vehiclesOffset);
        if (ImGui::BeginTable("Assigned vehicles", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                              {0, ImGui::GetTextLineHeightWithSpacing() * 8})) {
            ImGui::TableSetupColumn("Vehicle", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed,
                                    ImGui::CalcTextSize("Heading to depot").x);
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(vehicles.count));
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const auto* vehicle = vehicles[i];
                    const bool valid = readable(vehicle, 0x1750);
                    auto name = valid ? model.vehicleName(vehicle) : std::string{};
                    if (name.empty()) name = "Vehicle";
                    ImGui::PushID(i);
                    ImGui::TableNextColumn();
                    const auto icon = vehicleListIcon(model.host, valid ? read<Bytes>(vehicle, 0x1748) : nullptr);
                    if (objectListName(icon, name.c_str()) && worldVehicles.contains(vehicle)) model.center(vehicle, 1);
                    review::nameItem(name.c_str());
                    live_ui::itemTooltip("Center the camera here");
                    ImGui::TableNextColumn();
                    if (valid) drawLineVehicleStatus(vehicle);
                    ImGui::PopID();
                }
            }
            ImGui::EndTable();
        }
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
}

void showLines(const Model& model, Bytes manager, Snapshot& state, const ImGuiTextFilter& filter,
               const std::vector<LineRow>& rows)
{
    std::vector<const LineRow*> filtered;
    for (const auto& row : rows) {
        if (state.mode && row.mode != state.mode) continue;
        if (state.category == 1 && !row.custom) continue;
        if (state.category == 2 && row.custom) continue;
        if (!filter.PassFilter(row.name.c_str())) continue;
        filtered.push_back(&row);
    }

    if (filtered.empty()) {
        ImGui::TextDisabled("No matching lines.");
        return;
    }
    if (!ImGui::BeginTable("Vehicle lines", 4, rowFlags, {0, ImGui::GetTextLineHeightWithSpacing() * 11})) return;
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 3.0f);
    ImGui::TableSetupColumn("Transport", ImGuiTableColumnFlags_WidthStretch, 1.4f);
    ImGui::TableSetupColumn("Stations", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("Vehicles", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    const auto order = tableOrder();
    auto compare = [&](const LineRow* a, const LineRow* b) {
        switch (order.column) {
        case 1: if (a->mode != b->mode) return a->mode < b->mode; break;
        case 2: if (a->stops != b->stops) return a->stops < b->stops; break;
        case 3: if (a->vehicles != b->vehicles) return a->vehicles < b->vehicles; break;
        }
        return a->name < b->name;
    };
    std::stable_sort(filtered.begin(), filtered.end(), [&](const LineRow* a, const LineRow* b) {
        return order.ascending ? compare(a, b) : compare(b, a);
    });
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(filtered.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const auto& row = *filtered[i];
            ImGui::PushID(row.line);
            ImGui::TableNextColumn();
            if (ImGui::Selectable(row.name.c_str(), state.selected == row.line,
                                  ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                state.selected = row.line;
                if (ImGui::IsMouseDoubleClicked(0) && lineIsLive(manager, row.line)) model.openWindow(row.line, 8);
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.mode ? modeLabels[row.mode] : "Other");
            ImGui::TableNextColumn();
            ImGui::Text("%zu", row.stops);
            ImGui::TableNextColumn();
            ImGui::Text("%zu", row.vehicles);
            ImGui::PopID();
        }
    }
    ImGui::EndTable();
    if (state.selected) lineDetails(model, manager, state.selected);
}

std::size_t objectsOffset(bool vehicles)
{
    return vehicles ? vehiclesOffset : buildingsOffset;
}

std::size_t definitionOffset(bool vehicles)
{
    return vehicles ? 0x1748 : 0x318;
}

int objectListBuildingCategory(Bytes definition)
{
    if (!definition) return 0xd;
    const int type = read<int>(definition, 0x368);
    return type == 2 && read<int>(definition, 0x36c) == 1 ? 0x35 : type;
}

void readObjects(const Model& model, bool vehicles, std::vector<ListRow>& rows)
{
    rows.clear();
    const auto objects = pointers(model.game, objectsOffset(vehicles));
    rows.reserve(objects.count);
    for (std::size_t i = 0; i < objects.count; ++i) {
        const auto* object = objects[i];
        if (!readable(object, vehicles ? 0x1750 : 0x605)) continue;
        const auto* definition = read<Bytes>(object, definitionOffset(vehicles));
        if (!definition && (vehicles || !read<Bytes>(object, 0x5d0))) continue;
        if (definition && !readable(definition, vehicles ? 0x2bc : 0x370)) continue;
        if (!vehicles && read<Bytes>(object, 0x5b0)) continue;
        ListRow row;
        row.object = object;
        row.definition = definition;
        if (vehicles) {
            const int type = read<int>(definition, 0x2b8);
            row.type = vehicleType(type);
            row.mode = vehicleMode(type);
            row.attached = read<Bytes>(object, 0x398) != nullptr;
            row.model = model.label(read<int>(definition, 0x280));
            row.name = model.vehicleName(object);
        } else {
            row.buildingCategory = objectListBuildingCategory(definition);
            row.type = model.label(9000 + row.buildingCategory);
            if (definition) row.model = model.label(read<int>(definition, 0x200));
            row.name = model.buildingName(object);
        }
        if (row.type.empty()) row.type = vehicles ? "Vehicle" : "Building";
        if (row.name.empty()) row.name = row.model.empty() ? row.type : row.model;
        rows.push_back(std::move(row));
    }
}

bool liveObject(const Model& model, const ListRow& row, bool vehicles)
{
    return pointers(model.game, objectsOffset(vehicles)).contains(row.object) &&
           read<Bytes>(row.object, definitionOffset(vehicles)) == row.definition &&
           (vehicles || row.definition || read<Bytes>(row.object, 0x5d0));
}

void openObjectDetails(const Model& model, const ListRow& row, bool vehicles)
{
    auto* mutableGame = const_cast<void*>(static_cast<const void*>(model.game));
    if (construction::placementActive(mutableGame)) construction::cancelPlacement(mutableGame);
    const bool depot = !vehicles && row.definition && read<int>(row.definition, 0x368) == 0xf &&
                       read<float>(row.object, 0x604) >= 1;
    model.openWindow(row.object, vehicles ? 1 : 0, depot ? 4 : 2);
}

void objectDetails(const Model& model, const ListRow* selected, bool vehicles)
{
    if (!selected) return;
    if (ImGui::SmallButton("Locate") && liveObject(model, *selected, vehicles))
        model.center(selected->object, vehicles ? 1 : 0);
    ImGui::SameLine();
    if (ImGui::SmallButton("Open details") && liveObject(model, *selected, vehicles))
        openObjectDetails(model, *selected, vehicles);
}

void showObjects(const Model& model, Snapshot& state, const ImGuiTextFilter& filter, const std::vector<ListRow>& rows,
                 bool vehicles, bool includeAttached, int buildingCategory)
{
    std::vector<const ListRow*> filtered;
    for (const auto& row : rows) {
        if (vehicles && state.mode && state.mode != row.mode) continue;
        if (vehicles && !includeAttached && row.attached) continue;
        if (!vehicles && buildingCategory >= 0 && buildingCategory != row.buildingCategory) continue;
        if (filter.IsActive()) {
            const std::string searchText = row.name + " " + row.type + " " + row.model;
            if (!filter.PassFilter(searchText.c_str())) continue;
        }
        filtered.push_back(&row);
    }

    if (filtered.empty()) {
        ImGui::TextDisabled("No matching %s.", vehicles ? "vehicles" : "buildings");
        return;
    }

    const ListRow* selected = nullptr;
    const ListRow* activated = nullptr;
    for (const auto* row : filtered) {
        if (row->object == state.selected) {
            selected = row;
            break;
        }
    }
    ImGui::TextDisabled("%zu %s", filtered.size(), vehicles ? "vehicles" : "buildings");
    if (ImGui::BeginTable("Objects", 3, rowFlags, {0, ImGui::GetTextLineHeightWithSpacing() * 17})) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 2.7f);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn(vehicles ? "Model" : "Building", ImGuiTableColumnFlags_WidthStretch, 1.8f);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        const auto order = tableOrder();
        const auto sortKey = [&](const ListRow& row) -> const std::string& {
            if (order.column == 1) return row.type;
            if (order.column == 2) return row.model;
            return row.name;
        };
        std::stable_sort(filtered.begin(), filtered.end(), [&](const ListRow* a, const ListRow* b) {
            const auto& left = sortKey(*a);
            const auto& right = sortKey(*b);
            if (left == right) return a->name < b->name;
            return order.ascending ? left < right : right < left;
        });
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(filtered.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto& row = *filtered[i];
                ImGui::PushID(row.object);
                ImGui::TableNextColumn();
                auto icon = vehicles ? vehicleListIcon(model.host, row.definition) :
                                       buildingListIcon(model.host, model.game, row.definition);
                if (!icon.image) icon = sprite(vehicles ? Art::list : Art::building);
                if (objectListName(icon, row.name.c_str(), state.selected == row.object,
                                   ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                    state.selected = row.object;
                    selected = &row;
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) activated = &row;
                }
                review::nameItem(row.name.c_str());
                live_ui::itemTooltip("%s", row.name.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.type.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.model.c_str());
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }
    if (activated && liveObject(model, *activated, vehicles)) {
        model.center(activated->object, vehicles ? 1 : 0);
        openObjectDetails(model, *activated, vehicles);
    }
    objectDetails(model, selected, vehicles);
}

} // namespace

void drawVehicleMovementIndicators(const TsmHost* host, const void* game, const void* object)
{
    const auto* vehicle = static_cast<Bytes>(object);
    if (!readable(vehicle, vehicleDefinitionOffset + sizeof(void*))) return;
    const auto* definition = read<Bytes>(vehicle, vehicleDefinitionOffset);
    if (!readable(definition, 0x2bc)) return;
    const Model model{host, static_cast<Bytes>(game)};
    const auto kind = [](Bytes building) {
        if (!readable(building, 0x320)) return -1;
        const auto* descriptor = read<Bytes>(building, 0x318);
        return readable(descriptor, 0x36c) ? read<int>(descriptor, 0x368) : -1;
    };
    const auto* parking = read<Bytes>(vehicle, vehicleParkingOffset);
    const auto* depot = read<Bytes>(vehicle, vehicleDepotOffset);
    const int parkingKind = kind(parking);
    const int depotKind = parking == depot ? parkingKind : kind(depot);
    const int type = read<int>(definition, 0x2b8);
    const auto* origin = read<Bytes>(vehicle, routeOriginOffset);
    const auto* destination = read<Bytes>(vehicle, routeDestinationOffset);
    const bool waiting = read<unsigned char>(vehicle, 0xd7d) != 0;
    bool drawn = false;

    const auto badge = [&](std::size_t texture, int locale, const char* fallback, bool endpoints = false) {
        if (drawn) ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        const auto image = gameSprite(host, game, texture);
        const float side = ImGui::GetTextLineHeight();
        if (image.image) ImGui::Image(image.image, {side, side}, image.min, image.max);
        else ImGui::TextColored({.66f, .20f, .06f, 1}, "!");
        const auto localized = model.label(locale);
        const auto* title = localized.empty() ? fallback : localized.c_str();
        review::nameHoverRegion(title);
        if (beginItemTooltip()) {
            ImGui::TextUnformatted(title);
            if (endpoints) {
                const auto buildings = pointers(model.game, buildingsOffset);
                if (buildings.contains(origin)) {
                    const auto from = model.label(0xfe4);
                    const auto caption = std::string(from.empty() ? "From building" : from.c_str()) + ": " +
                                         model.buildingName(origin);
                    ImGui::TextUnformatted(caption.c_str());
                    review::nameHoverRegion(caption.c_str());
                }
                if (buildings.contains(destination)) {
                    const auto to = model.label(0xfe5);
                    const auto caption = std::string(to.empty() ? "To building" : to.c_str()) + ": " +
                                         model.buildingName(destination);
                    ImGui::TextUnformatted(caption.c_str());
                    review::nameHoverRegion(caption.c_str());
                }
            }
            ImGui::EndTooltip();
        }
        drawn = true;
    };

    if (type >= 4 && type <= 5 && read<unsigned char>(vehicle, 0x5df)) {
        badge(0xb190, 0, "Train stopped manually");
        return;
    }
    const bool attachable = !read<Bytes>(vehicle, vehicleAttachmentOffset);
    const bool outsideOrRepair = !parking || parkingKind == 0x14;
    if (outsideOrRepair && attachable && (type == 3 || type == 4) && read<unsigned char>(vehicle, 0x5dd))
        badge(0xb160, 0x661, "Train is waiting for a free way");

    const auto* carrier = read<Bytes>(vehicle, 0x4a0);
    if (depot && parking == depot) {
        const bool reserved = pointers(vehicle, 0x488).count &&
            !(read<unsigned char>(model.game, 0x1450d) && pointers(vehicle, vehicleStopsOffset).count);
        std::size_t fixedCars = 0;
        if (readable(definition, 0x7c68)) {
            const auto first = read<std::uintptr_t>(definition, 0x7c58);
            const auto end = read<std::uintptr_t>(definition, 0x7c60);
            if (first && end >= first) fixedCars = (end - first) / 0x110;
        }
        if (!(reserved || destination || pointers(vehicle, 0x3a0).count > fixedCars)) return;
        if (depotKind != 0x34 && depotKind != 0x2b) badge(0xb568, 0x660, "Unload the vehicles from the flatbed");
        else if (depotKind == 0x34 && waiting) badge(0xb578, 0x661, "Train is waiting for a free way");
        else if (waiting) badge(0xb568, 0x661, "Train is waiting for a free way");
        else if (destination) badge(0xb568, 0xfe3, "Vehicle cannot find route", true);
        else badge(0xb568, 0x678, "The train has attached wagons");
    } else if (read<unsigned char>(vehicle, 0xd59) && ((depot && parking != depot) || (outsideOrRepair && !carrier))) {
        badge(0xb158, 0xfe3, "Vehicle cannot find route", origin || destination);
    }
}

void drawLineVehicleStatus(const void* vehicle)
{
    const auto* bytes = static_cast<Bytes>(vehicle);
    if (!readable(bytes, vehicleStoredOffset + 1)) return;
    const char* status = "On line";
    if (read<unsigned char>(bytes, vehicleStoredOffset)) status = "Heading to depot";
    else if (read<Bytes>(bytes, vehicleDepotOffset)) status = "In depot";
    ImGui::TextDisabled("%s", status);
    review::nameHoverRegion(status);
}

void drawRelatedVehicles(const TsmHost* host, void* game, const native::BuildingInfo& building,
                         RelatedVehicleView& view)
{
    constexpr unsigned char classifyCode[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20,
                                           0x0f, 0xb6, 0x79, 0x09};
    const auto* target = static_cast<Bytes>(building.object);
    if (!building.valid || !matchingGame(host, game) || !readable(target, 0xc80) ||
        std::memcmp(host->exeBase + relationRva, classifyCode, sizeof classifyCode)) {
        ImGui::TextDisabled("Related vehicles are unavailable.");
        return;
    }

    const Model model{host, static_cast<Bytes>(game)};
    const double now = ImGui::GetTime();
    if (now >= view.refreshAt) {
        readRelatedVehicles(model, target, view);
        view.refreshAt = now + 1.;
    }
    if (view.lines.empty() && std::all_of(view.groups.begin(), view.groups.end(),
                                         [](const auto& group) { return group.empty(); })) {
        ImGui::TextDisabled("No related vehicles.");
        return;
    }

    const bool active = native::frontWindow(game) == building.window;
    if (!view.lines.empty()) {
        ImGui::SeparatorText("Related lines");
        auto heading = model.label(0xbf5);
        auto moving = model.label(0xbf6);
        auto depot = model.label(0xbf7);
        if (heading.empty()) heading = "Vehicles on the way to this building";
        if (moving.empty()) moving = "Vehicles moving on line";
        if (depot.empty()) depot = "Vehicles in depot";
        for (const auto& line : view.lines) {
            ImGui::PushID(line.object);
            auto counts = std::to_string(line.headingCount) + " / " + std::to_string(line.moving);
            if (line.inDepot) counts += " (" + std::to_string(line.inDepot) + ")";
            const auto start = ImGui::GetCursorScreenPos();
            const float width = ImGui::GetContentRegionAvail().x;
            const bool expanded = ImGui::TreeNodeEx("##line", ImGuiTreeNodeFlags_SpanAvailWidth);
            const auto min = ImGui::GetItemRectMin();
            const auto max = ImGui::GetItemRectMax();
            const float textY = min.y + (max.y - min.y - ImGui::GetTextLineHeight()) * .5f;
            const float titleX = start.x + ImGui::GetTreeNodeToLabelSpacing();
            const float countX = start.x + width - ImGui::CalcTextSize(counts.c_str()).x;
            auto* draw = ImGui::GetWindowDrawList();
            draw->PushClipRect({titleX, min.y},
                               {std::max(titleX, countX - ImGui::GetStyle().ItemSpacing.x), max.y}, true);
            draw->AddText({titleX, textY}, ImGui::GetColorU32(ImGuiCol_Text), line.name.c_str());
            draw->PopClipRect();
            draw->AddText({countX, textY}, ImGui::GetColorU32(ImGuiCol_TextDisabled), counts.c_str());
            review::nameItem(line.name.c_str());
            review::nameHoverRegion((line.name + " " + counts).c_str());
            live_ui::itemTooltip("%s\n%s: %zu\n%s: %zu\n%s: %zu", line.name.c_str(), heading.c_str(),
                                 line.headingCount, moving.c_str(), line.moving, depot.c_str(), line.inDepot);
            if (expanded) {
                if (ImGui::SmallButton("Open route editor") && active) {
                    const auto* manager = read<Bytes>(model.game, lineManagerOffset);
                    const auto* selected = static_cast<Bytes>(line.object);
                    if (readable(manager, 0x30) && lineIsLive(manager, selected)) model.openWindow(selected, 8);
                }
                relatedVehicleGroup(model, active, "At this building", line.atBuilding);
                relatedVehicleGroup(model, active, "Heading here", line.headingHere);
                if (line.atBuilding.empty() && line.headingHere.empty()) {
                    const auto empty = model.label(0xbf8);
                    const auto* notice = empty.empty() ? "No vehicles heading to building." : empty.c_str();
                    ImGui::TextDisabled("%s", notice);
                    review::nameHoverRegion(notice);
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
    }

    constexpr struct { unsigned code; int locale; const char* fallback; } statuses[]{
        {0, 0xbf2, "Vehicles inside building"},
        {4, 0x7b5, "Vehicles moving inside this building"},
        {5, 0x7b6, "Vehicles waiting at stations"},
        {1, 0x7b7, "Vehicles currently heading to this building"},
        {2, 0x7b8, "Vehicles with this building in route plan"},
        {3, 0x7b9, "Vehicles heading for refuel"},
    };
    for (const auto& status : statuses) {
        const auto& group = view.groups[status.code];
        if (group.empty()) continue;
        const auto heading = model.label(status.locale);
        relatedVehicleGroup(model, active, heading.empty() ? status.fallback : heading.c_str(), group);
    }
}

bool drawVehicleLines(const TsmHost* host, void* game)
{
    if (!matchingGame(host, game)) return false;
    const Model model{host, static_cast<Bytes>(game)};
    const auto* manager = read<Bytes>(model.game, lineManagerOffset);
    constexpr unsigned char createLineSignature[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x20};
    if (!readable(manager, 0x38) ||
        std::memcmp(host->exeBase + createLineRva, createLineSignature, sizeof createLineSignature) != 0) return false;

    static Snapshot state;
    static ImGuiTextFilter filter;
    static std::vector<LineRow> rows;
    const int frame = ImGui::GetFrameCount();
    if (state.frame < frame - 1) {
        state = {};
        filter.Clear();
    }
    state.frame = frame;
    const double now = ImGui::GetTime();
    if (now >= state.expires) {
        readLines(manager, rows);
        state.expires = now + 1;
    }

    ImGui::PushID("Vehicle lines");
    newLine(model, manager, state);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
    live_ui::combo("##Transport", &state.mode, modeLabels, IM_ARRAYSIZE(modeLabels));
    ImGui::SameLine();
    constexpr const char* groups[]{"All lines", "Custom lines", "Vehicle schedules"};
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10);
    live_ui::combo("##Line kind", &state.category, groups, IM_ARRAYSIZE(groups));
    filter.Draw("Search lines", ImGui::GetFontSize() * 11);
    showLines(model, manager, state, filter, rows);
    ImGui::PopID();
    return true;
}

bool drawObjectList(const TsmHost* host, void* game)
{
    if (!matchingGame(host, game)) return false;
    const Model model{host, static_cast<Bytes>(game)};
    static Snapshot state;
    static ImGuiTextFilter filter;
    static bool includeAttached = false;
    static std::vector<std::pair<int, std::string>> buildingTypes;
    static std::vector<ListRow> rows;

    const int frame = ImGui::GetFrameCount();
    if (state.frame < frame - 1) {
        state = {};
        includeAttached = false;
        filter.Clear();
    }
    state.frame = frame;
    auto* const nativeCategory = static_cast<unsigned char*>(game) + objectListCategoryOffset;
    const int previousCategory = read<int>(nativeCategory, 0);
    int buildingCategory = previousCategory;

    ImGui::PushID("Vehicle and building lists");
    const int previousTab = state.category;
    live_ui::radioButton("Vehicles", &state.category, 0);
    ImGui::SameLine();
    live_ui::radioButton("Buildings", &state.category, 1);
    if (state.category != previousTab) {
        state.selected = nullptr;
        state.expires = 0;
        buildingCategory = -1;
    }
    const bool vehicles = state.category == 0;
    const double now = ImGui::GetTime();
    if (now >= state.expires) {
        readObjects(model, vehicles, rows);
        if (!vehicles) {
            std::vector<int> categories;
            categories.reserve(rows.size());
            for (const auto& row : rows) categories.push_back(row.buildingCategory);
            std::sort(categories.begin(), categories.end());
            categories.erase(std::unique(categories.begin(), categories.end()), categories.end());
            buildingTypes.clear();
            buildingTypes.reserve(categories.size());
            for (const int category : categories) {
                auto name = model.label(9000 + category);
                if (name.empty()) name = "Building category " + std::to_string(category);
                buildingTypes.emplace_back(category, std::move(name));
            }
            std::stable_sort(buildingTypes.begin(), buildingTypes.end(), [](const auto& a, const auto& b) {
                return a.second < b.second;
            });
        }
        state.expires = now + 1.5;
    }
    if (vehicles) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
        live_ui::combo("##Transport", &state.mode, modeLabels, IM_ARRAYSIZE(modeLabels));
        ImGui::SameLine();
        live_ui::checkbox("Include attached", &includeAttached);
    } else {
        auto allTypes = model.label(0x787);
        if (allTypes.empty()) allTypes = "Show all";
        const auto selected = std::find_if(buildingTypes.begin(), buildingTypes.end(), [&](const auto& type) {
            return type.first == buildingCategory;
        });
        auto preview = selected != buildingTypes.end() ? selected->second : allTypes;
        if (selected == buildingTypes.end() && buildingCategory >= 0) {
            preview = model.label(9000 + buildingCategory);
            if (preview.empty()) preview = "Building category " + std::to_string(buildingCategory);
        }
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12);
        const bool opened = live_ui::beginCombo("##Building category", preview.c_str());
        review::nameItem("Building category");
        if (opened) {
            if (ImGui::Selectable(allTypes.c_str(), buildingCategory < 0)) buildingCategory = -1;
            review::nameItem("Show all building categories");
            for (const auto& [category, name] : buildingTypes) {
                ImGui::PushID(category);
                if (ImGui::Selectable(name.c_str(), category == buildingCategory)) buildingCategory = category;
                review::nameItem(name.c_str());
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }
    if (buildingCategory != previousCategory) std::memcpy(nativeCategory, &buildingCategory, sizeof buildingCategory);
    filter.Draw("Search names and types", ImGui::GetFontSize() * 12);
    showObjects(model, state, filter, rows, vehicles, includeAttached, buildingCategory);
    ImGui::PopID();
    return true;
}

} // namespace live_ui
