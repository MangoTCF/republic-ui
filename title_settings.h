#pragma once

#include <string>

struct TsmHost;

namespace live_ui {

enum class TitleSettingsPage { None, Menu, General, Graphics, Warnings, Controls, WorldRules };
enum class TitleSettingsAction { None, General, Graphics, Warnings, Controls, Back, Save, Discard, RefreshGraphics, ResetControls };

TitleSettingsPage readTitleSettings(const TsmHost* host, const void* game);
std::string titleSettingsHeading(const TsmHost* host, TitleSettingsPage page);
TitleSettingsAction drawTitleSettings(const TsmHost* host, void* game, TitleSettingsPage page);
bool applyTitleSettings(const TsmHost* host, void* game, TitleSettingsPage page, TitleSettingsAction action);
TitleSettingsPage readWorldSettings(const TsmHost* host, const void* game);
bool applyWorldSettings(const TsmHost* host, void* game, TitleSettingsPage page, TitleSettingsAction action);

} // namespace live_ui
