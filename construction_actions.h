#pragma once

#include <string>
#include <string_view>
#include <vector>

struct TsmHost;

namespace construction {

enum class CategorySection { Transportation, Cargo, Networks, Citizens, Industry, Tools, Count };
enum class BuildingBadge { None, DLC1, DLC2, DLC3, DLC4, DLC5, Workshop, Subscribed };

struct Category {
    int groupCount = 0;
    const void* texture = nullptr;
    CategorySection section = CategorySection::Tools;
    char key[64]{};
    char name[384]{};
};

struct GroupSection {
    int first = 0;
    int count = 0;
    char name[384]{};
};

struct UnlockHint {
    bool required = false;
    const void* research = nullptr;
    const void* project = nullptr;
    const void* mission = nullptr;
};

struct Tool {
    const void* record = nullptr;
    const void* texture = nullptr;
    BuildingBadge badge = BuildingBadge::None;
    UnlockHint unlock;
    bool available = false;
    bool editorModelUnavailable = false;
    bool building = false;
    bool simplePlacement = false;
    bool canFavorite = false;
    bool favorite = false;
    char key[64]{};
    char name[384]{};
};

struct Group {
    Tool primary;
    UnlockHint unlock;
    int toolCount = 0;
    bool hasCatalogue = false;
    bool available = false;
    char section[384]{};
};

struct GuideLink {
    int category = -1;
    int group = -1;
    int tool = -1;
};

enum class FundingMode { Planning, Rubles, Dollars };
enum class CatalogueKind { Buildings, Infrastructure, Workshop, Editor, Count };

struct CatalogueEntry {
    int index = -1;
    int buildingCategory = -1;
    const void* texture = nullptr;
    bool worldAvailable = false;
    char key[64]{};
    char name[384]{};
    char category[192]{};
};

struct FundingState {
    bool valid = false;
    bool fixed = false;
    bool realistic = false;
    FundingMode mode = FundingMode::Planning;
};

enum class PlacementSource { None, Citizens, Goods, Resources };
struct PlacementOptions {
    const void* tool = nullptr;
    PlacementSource source = PlacementSource::None;
    bool enabled = false;
    bool locked = false;
    bool autoSearchAvailable = false;
    bool autoSearch = false;
    int minimum = 0;
    int sourceIndex = 0;
    unsigned sourceMask = 0;
};
PlacementOptions placementOptions(void* game);
bool setPlacementOptions(void* game, const PlacementOptions& options);

enum class ViewOption { Wireframe, Contours, Underground, Snap };
bool viewOption(void* game, ViewOption option);
bool toggleViewOption(void* game, ViewOption option);
bool borderShortcutAvailable(void* game, int slot);
bool openBorderShortcut(void* game, int slot);

bool initialize(const TsmHost* host);
BuildingBadge buildingBadge(const void* definition);
const void* buildingTexture(const void* definition);
bool buildingTextureNeedsFrame(void* game, const void* definition);
std::string toolTooltip(void* game, const Tool& tool);
std::string groupTooltip(void* game, int category, int group);
int categoryCount(void* game);
bool readCategory(void* game, int category, Category& result);
bool categoryHasAvailableTool(void* game, int category);
void categorySectionLabel(CategorySection section, char (&result)[128]);
bool readGroupSections(void* game, int category, std::vector<GroupSection>& result);
bool readGroup(void* game, int category, int group, Group& result);
bool readTool(void* game, int category, int group, int tool, Tool& result);
bool readDemolish(void* game, Tool& result);
const void* catalogueRegistry(void* game);
bool readCatalogue(void* game, CatalogueKind kind, std::vector<CatalogueEntry>& result);
int buildingCatalogueCategory(void* game, CatalogueKind kind);
bool setBuildingCatalogueCategory(void* game, CatalogueKind kind, int category);
void catalogueBuildingCategoryLabel(int category, char (&result)[192]);
bool readCatalogueTool(void* game, CatalogueKind kind, int index, std::string_view key, Tool& result);
bool activateCatalogueTool(void* game, int index, std::string_view key);
bool activateEditorCatalogueTool(void* game, int index, std::string_view key);

// A negative tool index selects the group's current primary item.
bool activateTool(void* game, int category, int group, int tool);
bool activateDemolish(void* game);
const void* constructionGuide(void* game, int category, int group);
bool readGuideTool(void* game, std::string_view key, Tool& result, GuideLink& link);
bool placementActive(void* game);
bool readActiveTool(void* game, Tool& result);
bool cancelPlacement(void* game);
bool isFavoriteTool(void* game, const char* key);
bool toggleFavoriteTool(void* game, const char* key);
// Set after a hidden stock HUD frame so the next native map update sees ImGui hover.
void setUiPointerCaptured(void* game, bool captured);
FundingState fundingState(void* game);
bool setFunding(void* game, FundingMode mode);
bool startPlannedInfrastructure(void* game, int category);

} // namespace construction
