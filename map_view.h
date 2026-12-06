#pragma once

struct TsmHost;

namespace live_ui {

bool drawDistricts(const TsmHost* host, void* game);
bool drawMapMarkers(const TsmHost* host, void* game);
void renderMapWorldLayers(const TsmHost* host, void* game);

} // namespace live_ui
