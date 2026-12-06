#pragma once

struct TsmHost;

namespace live_ui {

float drawWorldHudExtras(const TsmHost* host, void* game);
void drawControlHints(const TsmHost* host, const void* game, float bottomY);
void applyWorldHudExtras(const TsmHost* host, void* game);

} // namespace live_ui
