#pragma once

struct TsmHost;

namespace live_ui {

bool drawTrade(const TsmHost* host, void* game);
bool drawStorage(const TsmHost* host, void* game);
bool drawResourceBrowser(const TsmHost* host, void* game, const void* window);

} // namespace live_ui
