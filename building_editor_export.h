#pragma once

struct TsmHost;

namespace live_ui::building_editor_export {

bool available(const TsmHost* host);
bool included(const void* editor);
bool setIncluded(const TsmHost* host, void* editor, bool include);

}
