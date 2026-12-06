#pragma once

struct TsmHost;

namespace live_ui {

bool drawConstructionOffices(const TsmHost* host, void* game);
void drawAssignCoFloating(const TsmHost* host, void* game);
void renderAssignCoHighlights(const TsmHost* host, void* game);
bool constructionOfficeManagementOpen(const TsmHost* host, void* game);

} // namespace live_ui
