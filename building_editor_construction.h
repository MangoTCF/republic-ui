#pragma once

struct TsmHost;

namespace live_ui::building_editor_construction {

bool available(const TsmHost* host);
bool draw(const TsmHost* host, void* editor); // Return true to open the stock construction pane.

} // namespace live_ui::building_editor_construction
