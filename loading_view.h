#pragma once

struct TsmHost;

namespace live_ui {

bool installLoadingView(const TsmHost* host);
void enableLoadingView(bool enabled);

} // namespace live_ui
