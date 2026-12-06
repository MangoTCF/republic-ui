#pragma once

#include "building_controls.h"

namespace native { struct BuildingInfo; }

namespace live_ui {

void drawBuildingInstruments(const TsmHost* host, void* game, const native::BuildingUtilities& utilities, float scale);
native::BuildingControl drawBuildingWater(const TsmHost* host, void* game, const native::BuildingInfo& building,
                                         const native::BuildingWater& water, float scale, int& value);

} // namespace live_ui
