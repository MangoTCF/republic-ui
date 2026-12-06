#pragma once

struct TsmHost;

namespace live_ui {

bool drawConstructionBuildings(const TsmHost* host, void* game);
bool drawConstructionInfrastructure(const TsmHost* host, void* game);
void filterRoadSigns();
bool drawWorkshopConstruction(const TsmHost* host, void* game);
bool drawEditorConstruction(const TsmHost* host, void* game);
bool applyConstructionCatalogue(void* game);

} // namespace live_ui
