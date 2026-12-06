#pragma once

struct TsmHost;

namespace live_ui {

struct HudStats;

bool drawPopulation(const TsmHost* host, void* game);
void drawHudPopulationTooltip(const TsmHost* host, const HudStats& stats, int index);

} // namespace live_ui
