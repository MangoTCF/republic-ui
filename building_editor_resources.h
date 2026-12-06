#pragma once

struct TsmHost;

namespace live_ui::building_editor_resources {

bool available(const TsmHost* host);
void draw(const TsmHost* host, void* editor, int type);

} // namespace live_ui::building_editor_resources
