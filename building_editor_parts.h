#pragma once

struct TsmHost;

namespace live_ui::building_editor_parts {

bool available(const TsmHost* host);
// Render inside the editor pane. Returning true hands off to the stock pane.
bool draw(const TsmHost* host, void* editor);

} // namespace live_ui::building_editor_parts
