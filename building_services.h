#pragma once

#include <string>

struct TsmHost;
struct ImVec2;
namespace native { struct BuildingInfo; struct BuildingControls; }

namespace live_ui {

bool buildingHasServices(const TsmHost* host, void* game, const native::BuildingInfo& building);
bool drawBuildingServices(const TsmHost* host, void* game, const native::BuildingInfo& building);
bool keepJusticeCaseInspector(const TsmHost* host, void* game, const void* window);
bool buildingHasMaintenance(const TsmHost* host, void* game, const native::BuildingInfo& building);
void drawBuildingMaintenance(const TsmHost* host, void* game, const native::BuildingInfo& building);
void drawBuildingDebug(const TsmHost* host, void* game, const native::BuildingInfo& building,
                       const native::BuildingControls& controls);
void drawBuildingPeople(const TsmHost* host, void* game, const native::BuildingInfo& building);
void previewWaterConnection(const TsmHost* host, void* game, const native::BuildingInfo& building, int port);
void drawBuildingRibbon(const TsmHost* host, void* game, const native::BuildingInfo& building,
                        const native::BuildingControls& controls);
struct BuildingThumbnailStatus {
    std::string text;
    bool warning = false;
};
BuildingThumbnailStatus drawBuildingThumbnailStatus(const TsmHost* host, void* game,
                                                     const native::BuildingInfo& building,
                                                     ImVec2 min, ImVec2 max, bool hasCornerBadge);
void applyBuildingRibbon(const TsmHost* host, void* game);
void renderBuildingPreview(const TsmHost* host, void* game);
bool drawBuildingSiteAssignments(const TsmHost* host, void* game, const native::BuildingInfo& building);
bool openResearchTree(const TsmHost* host, void* game, const void* project = nullptr);
void drawResearchTree(const TsmHost* host, void* game, const void* window);
const void* activeResearchUnlockProject(const TsmHost* host, void* game, const void* popup, const void* parent);
const void* drawResearchUnlockCard(const TsmHost* host, void* game, const void* project);
bool finishResearchUnlockCard(const TsmHost* host, void* game, const void* popup, const void* parent,
                              const void* project, bool accept, const void* item);
void takeResearchUnlockLink(void* game, int& category, int& group, int& tool);

} // namespace live_ui
