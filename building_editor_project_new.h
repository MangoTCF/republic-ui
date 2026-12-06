#pragma once

struct TsmHost;

namespace live_ui::building_editor_project_new {

bool available(const TsmHost* host);
bool reset(const TsmHost* host, void* editor);

} // namespace live_ui::building_editor_project_new
