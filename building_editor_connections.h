#pragma once

struct TsmHost;

namespace live_ui::building_editor_connections {

bool available(const TsmHost* host);
bool draw(const TsmHost* host, void* editor);

} // namespace live_ui::building_editor_connections
