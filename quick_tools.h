#pragma once

#include <cstddef>

struct ImRect;
struct TsmHost;

namespace live_ui {

void drawQuickTools(const TsmHost* host, void* game, float topBarBottom, bool textured,
                    const ImRect* inspectorBounds = nullptr, std::size_t inspectorCount = 0, float leftInset = 0);
void applyQuickTools(const TsmHost* host, void* game);

} // namespace live_ui
