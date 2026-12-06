#pragma once

struct TsmHost;

namespace live_ui {

bool terrainEditorActive(const TsmHost* host, void* game);
bool drawEditorTerrain(const TsmHost* host, void* game);
bool drawEditorGenerator(const TsmHost* host, void* game);
bool drawEditorErosion(const TsmHost* host, void* game);
bool drawEditorCities(const TsmHost* host, void* game);
bool drawEditorBorders(const TsmHost* host, void* game);
bool drawEditorRocks(const TsmHost* host, void* game);
bool drawEditorTrees(const TsmHost* host, void* game);
bool drawEditorResources(const TsmHost* host, void* game);
bool measurementWindowSupported(const TsmHost* host, void* game, const void* window);
const void* activeMeasurementWindow(const TsmHost* host, void* game);
void drawMeasurementView(const TsmHost* host, void* game, const void* window);
void renderMeasurementMarkers(const TsmHost* host, void* game, const void* window);
void leaveMeasurement(const TsmHost* host, void* game, const void* window, bool stopPicking);

} // namespace live_ui
