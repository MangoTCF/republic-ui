#pragma once

struct TsmHost;

namespace live_ui {

bool installBuildingEditor(const TsmHost* host, float (*frameScale)(), void (*applyStyle)());

} // namespace live_ui
