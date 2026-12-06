#include "construction_catalogue.h"
#include "building_services.h"
#include "compact_widgets.h"

#include "construction_actions.h"
#include "native_render.h"
#include "review_capture.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace live_ui {
namespace {

using construction::CatalogueEntry;
using construction::CatalogueKind;

struct CatalogueState {
    const void* registry{};
    int lastFrame{};
    std::array<char, 128> search{};
    std::string category;
    std::vector<std::string> categories;
    int buildingCategory = -1;
    std::vector<std::pair<int, std::string>> buildingCategories;
    std::vector<CatalogueEntry> entries;
    std::vector<const CatalogueEntry*> matching;
    bool unavailable{};
    bool favoritesOnly{};
    bool valid{};
};

std::array<CatalogueState, static_cast<std::size_t>(CatalogueKind::Count)> catalogues;

struct RequestedTool {
    const void* registry{};
    CatalogueKind kind = CatalogueKind::Buildings;
    int index = -1;
    std::array<char, sizeof CatalogueEntry::key> key{};
} requested;

struct RequestedFavorite {
    const void* registry{};
    CatalogueKind kind = CatalogueKind::Buildings;
    std::array<char, sizeof CatalogueEntry::key> key{};
} requestedFavorite;

bool contains(std::string_view text, std::string_view search)
{
    return search.empty() || std::search(text.begin(), text.end(), search.begin(), search.end(),
        [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); }) != text.end();
}

bool matchesSearch(const CatalogueEntry& entry, std::string_view search)
{
    return contains(entry.name, search) || contains(entry.key, search);
}

bool usesBuildingCategories(CatalogueKind kind)
{
    return kind == CatalogueKind::Workshop || kind == CatalogueKind::Editor;
}

void filter(void* game, CatalogueState& catalogue, CatalogueKind kind)
{
    catalogue.matching.clear();
    const std::string_view search(catalogue.search.data());
    for (const auto& entry : catalogue.entries) {
        if (!catalogue.unavailable && !entry.worldAvailable) continue;
        if (catalogue.favoritesOnly && (!game || !construction::isFavoriteTool(game, entry.key))) continue;
        const bool categoryMatches = usesBuildingCategories(kind)
            ? catalogue.buildingCategory < 0 || catalogue.buildingCategory == entry.buildingCategory
            : catalogue.category.empty() || _stricmp(catalogue.category.c_str(), entry.category) == 0;
        if (categoryMatches && matchesSearch(entry, search)) catalogue.matching.push_back(&entry);
    }
}

void refreshBuildingCategories(CatalogueState& catalogue, CatalogueKind kind)
{
    catalogue.buildingCategories.clear();
    const std::string_view search(catalogue.search.data());
    for (const auto& entry : catalogue.entries) {
        if (entry.buildingCategory < 0 || !matchesSearch(entry, search)) continue;
        // Stock omits type 0x1e from the editor picker but allows its rows under Show all.
        if (kind == CatalogueKind::Editor && entry.buildingCategory == 0x1e) continue;
        const auto existing = std::find_if(catalogue.buildingCategories.begin(), catalogue.buildingCategories.end(),
            [&](const auto& option) { return option.first == entry.buildingCategory; });
        if (existing == catalogue.buildingCategories.end())
            catalogue.buildingCategories.emplace_back(entry.buildingCategory, entry.category);
    }
}

void refresh(void* game, CatalogueState& catalogue, const void* registry, CatalogueKind kind)
{
    catalogue.registry = registry;
    catalogue.matching.clear();
    catalogue.categories.clear();
    catalogue.valid = registry && construction::readCatalogue(game, kind, catalogue.entries);
    if (!catalogue.valid) return;
    std::sort(catalogue.entries.begin(), catalogue.entries.end(), [](const CatalogueEntry& a, const CatalogueEntry& b) {
        const auto group = _stricmp(a.category, b.category);
        return group ? group < 0 : _stricmp(a.name, b.name) < 0;
    });
    if (usesBuildingCategories(kind)) {
        catalogue.buildingCategory = construction::buildingCatalogueCategory(game, kind);
        refreshBuildingCategories(catalogue, kind);
    } else {
        for (const auto& entry : catalogue.entries) {
            if (catalogue.categories.empty() || _stricmp(catalogue.categories.back().c_str(), entry.category) != 0)
                catalogue.categories.emplace_back(entry.category);
        }
        if (!std::binary_search(catalogue.categories.begin(), catalogue.categories.end(), catalogue.category,
            [](const std::string& a, const std::string& b) { return _stricmp(a.c_str(), b.c_str()) < 0; })) catalogue.category.clear();
    }
    filter(game, catalogue, kind);
}

bool buildingCategoryFilter(void* game, CatalogueState& catalogue, CatalogueKind kind)
{
    const int native = construction::buildingCatalogueCategory(game, kind);
    bool changed = native != catalogue.buildingCategory;
    catalogue.buildingCategory = native;
    char all[192]{}, active[192]{};
    construction::catalogueBuildingCategoryLabel(-1, all);
    if (native >= 0) construction::catalogueBuildingCategoryLabel(native, active);
    const char* showAll = all[0] ? all : "Show all";
    const char* preview = native < 0 ? showAll : active[0] ? active : "Other buildings";
    const bool editor = kind == CatalogueKind::Editor;
    const bool opened = live_ui::beginCombo(editor ? "##Editor category" : "##Workshop category", preview);
    review::nameItem(editor ? "Editor category" : "Workshop category");
    if (!opened) return changed;

    if (ImGui::Selectable(showAll, native < 0) && construction::setBuildingCatalogueCategory(game, kind, -1)) {
        catalogue.buildingCategory = -1;
        changed = true;
    }
    review::nameItem(editor ? "Show all editor categories" : "Show all Workshop categories");
    for (const auto& [id, name] : catalogue.buildingCategories) {
        ImGui::PushID(id);
        if (ImGui::Selectable(name.c_str(), native == id) && construction::setBuildingCatalogueCategory(game, kind, id)) {
            catalogue.buildingCategory = id;
            changed = true;
        }
        review::nameItem(name.c_str());
        ImGui::PopID();
    }
    ImGui::EndCombo();
    return changed;
}

void filters(void* game, CatalogueState& catalogue, CatalogueKind kind)
{
    bool change = ImGui::InputTextWithHint("##Construction search", "Search by name", catalogue.search.data(),
                                           catalogue.search.size());
    review::nameItem("Search by name");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .56f);
    if (usesBuildingCategories(kind)) {
        if (change) refreshBuildingCategories(catalogue, kind);
        change |= buildingCategoryFilter(game, catalogue, kind);
    } else if (live_ui::beginCombo("##Construction category", catalogue.category.empty() ? "All categories" : catalogue.category.c_str())) {
        if (ImGui::Selectable("All categories", catalogue.category.empty())) {
            catalogue.category.clear();
            change = true;
        }
        for (const auto& category : catalogue.categories) {
            if (ImGui::Selectable(category.c_str(), catalogue.category == category)) {
                catalogue.category = category;
                change = true;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    change |= live_ui::checkbox("Show unavailable", &catalogue.unavailable);
    ImGui::SameLine();
    change |= live_ui::checkbox("Favorites", &catalogue.favoritesOnly);
    if (change) filter(game, catalogue, kind);
}

void toolRow(const TsmHost* host, void* game, const CatalogueState& catalogue,
             CatalogueKind kind, const CatalogueEntry& entry)
{
    construction::Tool tool{};
    const bool available = construction::readCatalogueTool(game, kind, entry.index, entry.key, tool) && tool.available;
    const auto icon = managedSprite(host, tool.texture ? tool.texture : entry.texture);
    const auto image = icon.image ? icon : sprite(Art::building);
    ImGui::PushID(entry.index);
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    const auto minimum = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetTextLineHeight() * 1.65f;
    ImGui::BeginDisabled(!available);
    if (ImGui::Selectable("##Build", false, ImGuiSelectableFlags_SpanAllColumns, {0, height})) {
        requested.registry = catalogue.registry;
        requested.kind = kind;
        requested.index = entry.index;
        std::memcpy(requested.key.data(), entry.key, requested.key.size());
    }
    review::nameItem(entry.name);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) &&
        ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
        if (tool.unlock.project) {
            openResearchTree(host, game, tool.unlock.project);
        } else if (tool.canFavorite) {
            requestedFavorite.registry = catalogue.registry;
            requestedFavorite.kind = kind;
            std::memcpy(requestedFavorite.key.data(), entry.key, requestedFavorite.key.size());
        }
    }
    if ((!available || tool.canFavorite) && beginItemTooltip(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 22);
        const auto details = tool.record ? construction::toolTooltip(game, tool) : std::string(entry.name);
        ImGui::TextUnformatted(details.c_str());
        if (tool.unlock.project) ImGui::TextDisabled("Right-click to view research");
        else if (tool.canFavorite)
            ImGui::TextDisabled("%s", tool.favorite ? "Right-click to remove from favorites" : "Right-click to add to favorites");
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    auto* list = ImGui::GetWindowDrawList();
    if (image.image) {
        list->AddImage(image.image, minimum, {minimum.x + height, minimum.y + height},
                       image.min, image.max, available ? IM_COL32_WHITE : IM_COL32(255, 255, 255, 110));
        drawSpriteOverlay(buildingBadgeSprite(host, game, tool.badge), minimum, {minimum.x + height, minimum.y + height},
                          available ? IM_COL32_WHITE : IM_COL32(255, 255, 255, 110));
        if (tool.favorite) {
            const auto star = gameSprite(host, game, 0xb110);
            const float starSide = height * .46f;
            drawSpriteOverlay(star, {minimum.x, minimum.y + height - starSide}, {minimum.x + starSide, minimum.y + height});
        }
    }
    const auto color = ImGui::GetColorU32(available ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    list->AddText({minimum.x + height + 5, minimum.y + (height - ImGui::GetTextLineHeight()) * .5f}, color, entry.name);
    ImGui::TableSetColumnIndex(1);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(entry.category);
    ImGui::PopID();
}

bool drawCatalogue(const TsmHost* host, void* game, CatalogueKind kind)
{
    auto& catalogue = catalogues[static_cast<std::size_t>(kind)];
    const auto* registry = construction::catalogueRegistry(game);
    const int frame = ImGui::GetFrameCount();
    if (registry != catalogue.registry || catalogue.lastFrame + 1 != frame)
        refresh(game, catalogue, registry, kind);
    catalogue.lastFrame = frame;
    if (!catalogue.valid) return false;
    filters(game, catalogue, kind);
    if (catalogue.matching.empty()) {
        ImGui::TextDisabled(catalogue.entries.empty() ? "This construction catalogue is empty."
                                                     : "No matching construction tools.");
        return true;
    }
    constexpr auto tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH |
                                ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("Construction catalogue", 2, tableFlags)) {
        ImGui::TableSetupColumn("Build", ImGuiTableColumnFlags_WidthStretch, 2.4f);
        ImGui::TableSetupColumn("Category", ImGuiTableColumnFlags_WidthStretch, 1.f);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(catalogue.matching.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
                toolRow(host, game, catalogue, kind, *catalogue.matching[i]);
        }
        ImGui::EndTable();
    }
    return true;
}

} // namespace

bool drawConstructionBuildings(const TsmHost* host, void* game)
{
    return drawCatalogue(host, game, CatalogueKind::Buildings);
}

bool drawConstructionInfrastructure(const TsmHost* host, void* game)
{
    return drawCatalogue(host, game, CatalogueKind::Infrastructure);
}

void filterRoadSigns()
{
    auto& catalogue = catalogues[static_cast<std::size_t>(CatalogueKind::Infrastructure)];
    catalogue.search.fill('\0');
    catalogue.category = "Road signs";
    catalogue.favoritesOnly = false;
    filter(nullptr, catalogue, CatalogueKind::Infrastructure);
}

bool drawWorkshopConstruction(const TsmHost* host, void* game)
{
    return drawCatalogue(host, game, CatalogueKind::Workshop);
}

bool drawEditorConstruction(const TsmHost* host, void* game)
{
    return drawCatalogue(host, game, CatalogueKind::Editor);
}

bool applyConstructionCatalogue(void* game)
{
    if (const auto fav = requestedFavorite; fav.key[0]) {
        requestedFavorite = {};
        if (fav.registry && fav.registry == construction::catalogueRegistry(game) &&
            construction::toggleFavoriteTool(game, fav.key.data())) {
            auto& cat = catalogues[static_cast<std::size_t>(fav.kind)];
            if (cat.valid) filter(game, cat, fav.kind);
            return true;
        }
    }
    const auto tool = requested;
    requested = {};
    if (tool.index < 0 || !tool.registry || tool.registry != construction::catalogueRegistry(game)) return false;
    construction::Tool current;
    if (!construction::readCatalogueTool(game, tool.kind, tool.index, tool.key.data(), current) || !current.available) return false;
    if (construction::placementActive(game) && !construction::cancelPlacement(game)) return false;
    if (tool.kind == CatalogueKind::Editor) return construction::activateEditorCatalogueTool(game, tool.index, tool.key.data());
    return construction::activateCatalogueTool(game, tool.index, tool.key.data());
}

} // namespace live_ui
