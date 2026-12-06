#include "map_view.h"
#include "native_render.h"
#include "compact_widgets.h"

#include "imgui.h"
#include "native_actions.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace live_ui {
namespace {

using Bytes = const unsigned char*;
using Window = void* (*)(Bytes, unsigned, Bytes, int, unsigned, int, int, const wchar_t*, void*);
using Lang = const wchar_t* (*)(Bytes, int);

constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t districtsOffset = 0x103e8;
constexpr std::size_t buildingsOffset = 0x11bb8;
constexpr std::size_t vehiclesOffset = 0x128c8;
constexpr std::size_t mapOverlayOffset = 0xd4b0;
constexpr std::size_t alwaysShowOffset = 0xc74c;
constexpr std::size_t overlayActive = 0x14;
constexpr std::size_t overlayGroup = 0x78;
constexpr std::size_t overlayRadius = 0x7c;
constexpr std::size_t overlayDistance = 0x80;
constexpr std::size_t overlayFilter = 0x84;
constexpr std::size_t overlayVehicleType = 0x88;
constexpr std::size_t overlayResourceIcon = 0x90;
constexpr std::size_t overlayScanRva = 0x4c7760;
constexpr std::size_t overlayDrawRva = 0x4c57f0;

template<class T> T read(Bytes bytes, std::size_t offset)
{
    T result;
    std::memcpy(&result, bytes + offset, sizeof result);
    return result;
}

template<class T> void write(void* owner, std::size_t offset, const T& value)
{
    std::memcpy(static_cast<unsigned char*>(owner) + offset, &value, sizeof value);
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

struct Span {
    Bytes first{};
    std::size_t count{};
    Bytes pointer(std::size_t index) const { return read<Bytes>(first, index * sizeof(void*)); }

    bool contains(Bytes item) const
    {
        if (!item) return false;
        for (std::size_t i = 0; i < count; ++i) {
            if (pointer(i) == item) return true;
        }
        return false;
    }
};

Span span(Bytes owner, std::size_t offset, std::size_t stride = sizeof(void*), std::size_t limit = 1'000'000)
{
    const auto start = read<std::uintptr_t>(owner, offset);
    const auto end = read<std::uintptr_t>(owner, offset + sizeof(void*));
    if (!start || end < start || (end - start) % stride || (end - start) / stride > limit) return {};
    const auto* bytes = reinterpret_cast<Bytes>(start);
    if (!readable(bytes, end - start)) return {};
    return {bytes, (end - start) / stride};
}

std::string utf8(const wchar_t* text, int limit = 255)
{
    if (!text || !readable(reinterpret_cast<Bytes>(text), limit * sizeof(wchar_t))) return {};
    int length = 0;
    while (length < limit && text[length]) ++length;
    char result[1021]{};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, length, result, sizeof result - 1, nullptr, nullptr);
    return {result, static_cast<std::size_t>(std::max(0, size))};
}

bool matchingGame(const TsmHost* host, void* game)
{
    return host && host->exeBase && host->exeSize == 0xae9000 &&
           game == host->exeBase + gameRva && native::worldInfo(game).valid;
}

std::string translation(const TsmHost* host, int key)
{
    const auto lookup = read<Lang>(host->exeBase, 0x8b1930);
    return lookup && key > 0 ? utf8(lookup(host->exeBase + 0x9e15a0, key)) : std::string{};
}

struct District {
    Bytes district{};
    std::string name;
    std::size_t population{};
    std::size_t buildings{};
};

void readDistricts(Bytes game, std::vector<District>& result)
{
    const auto districts = span(game, districtsOffset);
    result.clear();
    result.reserve(districts.count);
    std::unordered_map<Bytes, std::size_t> index;
    index.reserve(districts.count);
    for (std::size_t i = 0; i < districts.count; ++i) {
        const auto* district = districts.pointer(i);
        if (!readable(district, 0x118)) continue;
        auto name = utf8(reinterpret_cast<const wchar_t*>(district + 0x10), 128);
        if (name.empty()) name = "Unnamed district";
        index.emplace(district, result.size());
        result.push_back({district, std::move(name)});
    }
    const auto buildings = span(game, buildingsOffset);
    for (std::size_t i = 0; i < buildings.count; ++i) {
        const auto* building = buildings.pointer(i);
        if (!building) continue;
        const auto area = index.find(read<Bytes>(building, 0x108));
        if (area == index.end()) continue;
        auto& district = result[area->second];
        ++district.buildings;
        const auto* definition = read<Bytes>(building, 0x318);
        if (definition && read<int>(definition, 0x368) == 2) {
            district.population += span(building, 0xbc0).count;
        }
    }
}

using Focus = void (*)(Bytes, Bytes, int);

void focusDistrict(const TsmHost* host, Bytes game, Bytes district)
{
    if (span(game, districtsOffset).contains(district)) {
        const auto focus = reinterpret_cast<Focus>(host->exeBase + 0x3f67a0);
        focus(game, district, 3);
    }
}

void inspectDistrict(const TsmHost* host, Bytes game, Bytes district)
{
    if (span(game, districtsOffset).contains(district)) {
        const auto open = reinterpret_cast<Window>(host->exeBase + 0x7242f0);
        open(game, 2, district, 3, 0, 0, 0, nullptr, nullptr);
    }
}

struct FilterOption {
    int index;
    int type;
    Bytes icon;
    std::string name;
};

constexpr int overlayGroups = 11;

bool alphabetical(const std::string& left, const std::string& right)
{
    const auto toWide = [](const std::string& text) {
        const int chars = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
        std::wstring result(chars, L'\0');
        if (chars) MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, result.data(), chars);
        return result;
    };
    const auto wideLeft = toWide(left);
    const auto wideRight = toWide(right);
    const int order = CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE, wideLeft.c_str(), -1,
                                      wideRight.c_str(), -1, nullptr, nullptr, 0);
    return order ? order == CSTR_LESS_THAN : left < right;
}
constexpr const char* radiusLabels[]{"1 km", "2 km", "3 km"};
constexpr std::size_t mapScaleRvas[]{0xa0e7ac, 0xa34d80, 0xa9f304};

struct OverlayUi {
    void* previous{};
    int frame = -2;
    bool preview = true;
    bool needsClear = true;
};

OverlayUi overlayUi;

void* overlayObject(Bytes game)
{
    const auto* overlay = read<Bytes>(game, mapOverlayOffset);
    return readable(overlay, 0xdc) ? const_cast<unsigned char*>(overlay) : nullptr;
}

void clearOverlayCache(void* overlay)
{
    const auto* bytes = static_cast<Bytes>(overlay);
    for (const std::size_t offset : {0x18, 0x30, 0x48, 0x60}) {
        // The native renderer resets the four vector ends after it consumes the results.
        write(overlay, offset + sizeof(void*), read<Bytes>(bytes, offset));
    }
}

void selectOverlay(const TsmHost* host, void* overlay, const FilterOption& option)
{
    write(overlay, overlayFilter, option.index);
    write(overlay, overlayVehicleType, option.type);
    write(overlay, overlayResourceIcon, option.icon);
    if (read<int>(static_cast<Bytes>(overlay), overlayGroup) == 10) {
        write(host->exeBase, 0xa2c3d8, 0.0f);
        write(host->exeBase, 0xa2c3dc, .1f);
    }
    overlayUi.needsClear = true;
}

void addFilter(std::vector<FilterOption>& result, const TsmHost* host, int index, int label)
{
    auto caption = translation(host, label);
    if (!caption.empty()) result.push_back({index, -1, nullptr, std::move(caption)});
}

bool planFilterAvailable(Bytes game, int filter)
{
    if (filter == 9 || filter == 10) return read<int>(game, 0x604) != 0;
    if (filter == 12) return read<int>(game, 0x5d8) != 0;
    if (filter == 13) return read<int>(game, 0x5d8) != 0 && read<int>(game, 0x5e8) != 0;
    if (filter == 14 || filter == 15) return read<int>(game, 0x5dc) != 0;
    if (filter == 16) return read<int>(game, 0x5e0) != 0;
    return true;
}

bool propertyAvailable(Bytes game, int filter)
{
    switch (filter) {
    case 0:
    case 1: return read<int>(game, 0x5d8) != 0;
    case 2:
    case 3: return read<int>(game, 0x5d8) != 0 && read<int>(game, 0x5e8) != 0;
    case 4:
    case 5:
    case 6: return read<int>(game, 0x5dc) != 0;
    case 10: return read<int>(game, 0x5e0) != 0;
    case 11:
    case 13: return read<int>(game, 0x5e4) != 0;
    default: return true;
    }
}

bool vehicleMatches(int group, int category)
{
    switch (group) {
    case 4: return 1 <= category && category <= 2;
    case 5: return 3 <= category && category <= 5;
    case 6: return category == 6;
    case 7: return category == 8;
    case 8: return category == 10;
    default: return false;
    }
}

std::vector<FilterOption> filters(const TsmHost* host, Bytes game, Bytes overlay, int group)
{
    std::vector<FilterOption> result;
    if (group == 0) {
        for (int i = 0; i < 17; ++i) {
            if (planFilterAvailable(game, i)) addFilter(result, host, i, read<int>(overlay, 0x98 + i * 4));
        }
    } else if (group == 1) {
        constexpr std::size_t resourceStride = 0x380;
        const auto resources = span(game, 0xc350, resourceStride, 4096);
        for (std::size_t i = 0; i <= resources.count; ++i) {
            const auto* resource = i < resources.count ? resources.first + i * resourceStride : read<Bytes>(game, 0xc458);
            if (!resource || read<int>(resource, 0x44) < 0 ||
                resource == read<Bytes>(game, 0xc498) || resource == read<Bytes>(game, 0xc4a8) ||
                resource == read<Bytes>(game, 0xc4b0)) continue;
            const auto* icon = read<Bytes>(resource, 0x48);
            if (!icon) continue;
            auto caption = translation(host, read<int>(resource, 0x40));
            if (!caption.empty()) result.push_back({static_cast<int>(i), -1, icon, std::move(caption)});
        }
    } else if (group == 2 || group == 3) {
        for (int i = 0; i < 6; ++i) addFilter(result, host, i, 59020 + i);
        addFilter(result, host, 7, 0x927c);
        if (group == 3) {
            addFilter(result, host, 6, 0x9d7);
            if (!read<int>(game, 0x604)) addFilter(result, host, 8, 0x9d8);
            for (int i = 0; i < 9; ++i) addFilter(result, host, 10 + i, 0x992 + i);
            for (int i = 0; i < 3; ++i) addFilter(result, host, 19 + i, 0x906 + i);
            addFilter(result, host, 22, 0x95d);
        }
    } else if (group >= 4 && group <= 8) {
        const auto vehicles = span(game, vehiclesOffset);
        const auto vehicleTypes = span(game, 0x128a0, 0x44, 4096);
        std::unordered_set<int> unique;
        for (std::size_t i = 0; i < vehicles.count; ++i) {
            const auto* object = vehicles.pointer(i);
            const auto* definition = object ? read<Bytes>(object, 0x1748) : nullptr;
            if (!definition || !vehicleMatches(group, read<int>(definition, 0x2b8))) continue;
            const auto types = span(definition, 0x9708, sizeof(int), 4096);
            for (std::size_t j = 0; j < types.count; ++j) {
                const int type = read<int>(types.first, j * sizeof(int));
                if (type >= 0 && static_cast<std::size_t>(type) < vehicleTypes.count && unique.insert(type).second) {
                    auto caption = translation(host, read<int>(vehicleTypes.first + type * 0x44, 0x40));
                    if (!caption.empty()) result.push_back({type, type, nullptr, std::move(caption)});
                }
            }
        }
        std::sort(result.begin(), result.end(), [](const FilterOption& a, const FilterOption& b) {
            return a.name < b.name;
        });
        for (std::size_t i = 0; i < result.size(); ++i) result[i].index = static_cast<int>(i);
    } else if (group == 9) {
        const auto buildings = span(game, buildingsOffset);
        std::unordered_set<int> unique;
        for (std::size_t i = 0; i < buildings.count; ++i) {
            const auto* object = buildings.pointer(i);
            const auto* definition = object ? read<Bytes>(object, 0x318) : nullptr;
            if (!definition) continue;
            const int type = read<int>(definition, 0x368);
            if (type == 2 && read<int>(definition, 0x36c) == 1) {
                if (unique.insert(46).second) addFilter(result, host, 46, 9046);
            } else if (unique.insert(type).second) {
                addFilter(result, host, type, 9000 + type);
            }
        }
    } else if (group == 10) {
        constexpr int properties[]{0x24c, 0x24d, 0x35fc, 0x35fd, 0x55f8, 0x55f9, 0x55fb, 0x578,
                                   0x1f99, 0x1f9a, 0x100d, 0x1030, 0x101a, 0x1043};
        for (int i = 0; i < IM_ARRAYSIZE(properties); ++i) {
            if (propertyAvailable(game, i)) addFilter(result, host, i, properties[i]);
        }
    }
    return result;
}

} // namespace

bool drawDistricts(const TsmHost* host, void* game)
{
    if (!matchingGame(host, game)) return false;
    const auto* bytes = static_cast<Bytes>(game);
    static std::vector<District> districts;
    static ImGuiTextFilter filter;
    static int frame = -2;
    static double refreshAt = 0;
    static Bytes selection{};
    const auto currentFrame = ImGui::GetFrameCount();
    if (frame < currentFrame - 1) {
        selection = nullptr;
        refreshAt = 0;
        filter.Clear();
    }
    frame = currentFrame;
    const double now = ImGui::GetTime();
    if (now >= refreshAt) {
        readDistricts(bytes, districts);
        refreshAt = now + 1;
    }

    ImGui::PushID("Districts");
    filter.Draw("Find a district", ImGui::GetFontSize() * 15);
    std::vector<const District*> filtered;
    for (const auto& district : districts) {
        if (filter.PassFilter(district.name.c_str())) filtered.push_back(&district);
    }
    if (filtered.empty()) {
        ImGui::TextDisabled("No matching districts.");
        ImGui::PopID();
        return true;
    }

    ImGui::TextDisabled("%zu districts", filtered.size());
    constexpr auto tableFlags = ImGuiTableFlags_Sortable | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("District statistics", 3, tableFlags, {0, ImGui::GetTextLineHeightWithSpacing() * 16})) {
        ImGui::TableSetupColumn("District", ImGuiTableColumnFlags_WidthStretch, 2.5f);
        ImGui::TableSetupColumn("Population");
        ImGui::TableSetupColumn("Buildings");
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();

        const auto* specs = ImGui::TableGetSortSpecs();
        const int column = specs && specs->SpecsCount ? specs->Specs[0].ColumnIndex : 0;
        const bool ascending = !specs || !specs->SpecsCount || specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
        const auto less = [column](const District* a, const District* b) {
            if (column == 1 && a->population != b->population) return a->population < b->population;
            if (column == 2 && a->buildings != b->buildings) return a->buildings < b->buildings;
            return a->name < b->name;
        };
        std::stable_sort(filtered.begin(), filtered.end(), [&](const District* a, const District* b) {
            return ascending ? less(a, b) : less(b, a);
        });

        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(filtered.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto& row = *filtered[i];
                ImGui::PushID(row.district);
                ImGui::TableNextColumn();
                if (ImGui::Selectable(row.name.c_str(), selection == row.district,
                                      ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                    selection = row.district;
                    if (ImGui::IsMouseDoubleClicked(0)) focusDistrict(host, bytes, selection);
                }
                live_ui::itemTooltip("%s", row.name.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%zu", row.population);
                ImGui::TableNextColumn();
                ImGui::Text("%zu", row.buildings);
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }

    if (selection) {
        if (ImGui::SmallButton("Locate")) focusDistrict(host, bytes, selection);
        ImGui::SameLine();
        if (ImGui::SmallButton("District details")) inspectDistrict(host, bytes, selection);
    }
    ImGui::PopID();
    return true;
}

bool drawMapMarkers(const TsmHost* host, void* game)
{
    if (!matchingGame(host, game)) return false;
    const auto* bytes = static_cast<Bytes>(game);
    auto* overlay = overlayObject(bytes);
    if (!overlay) return false;
    const auto* settings = static_cast<Bytes>(overlay);
    const int frame = ImGui::GetFrameCount();
    if (overlayUi.frame < frame - 1) overlayUi.preview = true;
    overlayUi.frame = frame;
    auto group = std::clamp(read<int>(settings, overlayGroup), 0, overlayGroups - 1);
    auto radius = std::clamp(read<int>(settings, overlayRadius), 0, 2);

    ImGui::PushID("Map overlays");
    bool persistent = read<unsigned char>(bytes, alwaysShowOffset) != 0;
    if (live_ui::checkbox("Always show overlay", &persistent)) {
        write(game, alwaysShowOffset, static_cast<unsigned char>(persistent));
        if (persistent) overlayUi.preview = true;
    }
    if (live_ui::combo("Distance from camera", &radius, radiusLabels, IM_ARRAYSIZE(radiusLabels))) {
        write(overlay, overlayRadius, radius);
        write(overlay, overlayDistance, 1000.0f * (radius + 1));
        overlayUi.needsClear = true;
    }

    const auto groupName = translation(host, 58999 + group);
    const bool categoriesOpen = live_ui::beginCombo("Category", groupName.c_str());
    review::nameItem("Category");
    if (categoriesOpen) {
        std::array<std::pair<std::string, int>, overlayGroups> categories;
        for (int i = 0; i < overlayGroups; ++i) {
            categories[i] = {translation(host, 58999 + i), i};
        }
        std::stable_sort(categories.begin(), categories.end(), [](const auto& a, const auto& b) {
            return alphabetical(a.first, b.first);
        });
        for (const auto& [label, i] : categories) {
            if (ImGui::Selectable(label.c_str(), i == group) && i != group) {
                group = i;
                write(overlay, overlayGroup, group);
                selectOverlay(host, overlay, {-1, -1, nullptr, {}});
            }
        }
        ImGui::EndCombo();
    }

    static int optionsGroup = -1;
    static void* optionsOverlay{};
    static double updateAt = 0.0;
    static std::vector<FilterOption> options;
    const double now = ImGui::GetTime();
    if (optionsOverlay != overlay || optionsGroup != group || now >= updateAt) {
        optionsOverlay = overlay;
        optionsGroup = group;
        updateAt = now + 1;
        options = filters(host, bytes, settings, group);
        std::stable_sort(options.begin(), options.end(), [](const auto& a, const auto& b) {
            return alphabetical(a.name, b.name);
        });
    }

    const int selected = read<int>(settings, overlayFilter);
    const int type = read<int>(settings, overlayVehicleType);
    const auto option = std::find_if(options.begin(), options.end(), [=](const auto& row) {
        return group >= 4 && group <= 8 ? type == row.type : selected == row.index;
    });
    const auto* title = option == options.end() ? "Select an overlay" : option->name.c_str();
    const bool overlaysOpen = live_ui::beginCombo("Overlay", title);
    review::nameItem("Overlay");
    if (overlaysOpen) {
        for (const auto& row : options) {
            ImGui::PushID(row.index);
            if (ImGui::Selectable(row.name.c_str(), &row == (option == options.end() ? nullptr : &*option))) {
                selectOverlay(host, overlay, row);
                overlayUi.preview = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (options.empty()) ImGui::TextDisabled("No overlays are available in this category.");
    if (selected >= 0 && ImGui::SmallButton("Clear overlay")) {
        selectOverlay(host, overlay, {-1, -1, nullptr, {}});
        overlayUi.preview = false;
    }
    ImGui::PopID();
    return true;
}

void renderMapWorldLayers(const TsmHost* host, void* game)
{
    if (!host || !host->exeBase || host->exeSize != 0xae9000 || game != host->exeBase + gameRva) return;
    const auto* bytes = static_cast<Bytes>(game);
    const bool always = read<unsigned char>(bytes, alwaysShowOffset) != 0;
    const bool recent = overlayUi.preview && overlayUi.frame == ImGui::GetFrameCount() - 1;
    if (!always && !recent && !overlayUi.previous) return;

    constexpr unsigned char scanStart[]{0x48, 0x8b, 0xc4, 0x55, 0x41, 0x54};
    constexpr unsigned char drawStart[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x10};
    if (std::memcmp(host->exeBase + overlayScanRva, scanStart, sizeof scanStart) != 0 ||
        std::memcmp(host->exeBase + overlayDrawRva, drawStart, sizeof drawStart) != 0) return;
    auto* overlay = overlayObject(bytes);
    if (!overlay) return;
    const auto* settings = static_cast<Bytes>(overlay);
    const auto group = read<int>(settings, overlayGroup);
    const auto filter = read<int>(settings, overlayFilter);
    const bool active = (always || recent) && group >= 0 && group < overlayGroups && filter >= 0;
    if (overlayUi.previous != overlay || overlayUi.needsClear || !active) clearOverlayCache(overlay);
    overlayUi.needsClear = false;
    overlayUi.previous = active ? overlay : nullptr;
    write(overlay, overlayActive, static_cast<unsigned char>(active));
    if (!active) return;

    using Begin = void (*)(void*, const char*, bool);
    using End = void (*)(void*);
    using Print = void (*)(void*, char*);
    const auto begin = read<Begin>(host->exeBase, 0x8b19b8);
    const auto end = read<End>(host->exeBase, 0x8b1998);
    const auto print = read<Print>(host->exeBase, 0x8b1910);
    if (!begin || !end || !print) return;

    auto* panel = host->exeBase + 0xa08070;
    auto* font = host->exeBase + 0x9e0fc0;
    const auto draw = reinterpret_cast<void (*)(void*)>(host->exeBase + overlayDrawRva);
    const auto scan = reinterpret_cast<void (*)(void*, bool)>(host->exeBase + overlayScanRva);
    std::array<float, std::size(mapScaleRvas)> scale{};
    for (std::size_t i = 0; i < scale.size(); ++i) {
        scale[i] = read<float>(host->exeBase, mapScaleRvas[i]);
        write(host->exeBase, mapScaleRvas[i], 1.0f);
    }

    begin(panel, nullptr, false);
    draw(overlay);
    scan(overlay, true);
    end(panel);
    char fontPass[] = "Basic";
    print(font, fontPass);

    for (std::size_t i = 0; i < scale.size(); ++i) write(host->exeBase, mapScaleRvas[i], scale[i]);
}

} // namespace live_ui
