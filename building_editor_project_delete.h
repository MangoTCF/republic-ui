#pragma once

struct TsmHost;

namespace live_ui::building_editor_project_delete {

// Deletes a named project after its confirmation. The caller owns the browser state.
bool remove(const TsmHost* host, const wchar_t* name);

} // namespace live_ui::building_editor_project_delete
