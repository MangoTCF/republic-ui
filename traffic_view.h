#pragma once

#include <string>

struct TsmHost;

namespace live_ui::traffic {

bool validWindow(const TsmHost* host, const void* window);
bool mapToolActive(const TsmHost* host, void* game);
bool signalControlsVisible(const TsmHost* host, const void* window);
bool keepDraft(const TsmHost* host, void* game, const void* window);
bool prepareClose(const TsmHost* host, void* game, const void* window, bool confirm);
std::string title(const void* crossing);
void draw(const TsmHost* host, void* game, const void* window, bool front, bool diagnostics);

} // namespace live_ui::traffic
