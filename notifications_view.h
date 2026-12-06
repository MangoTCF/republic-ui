#pragma once

struct TsmHost;

namespace live_ui {

void initializeNotificationPriorities(const char* configPath);

bool drawNotifications(const TsmHost* host, void* game);
void applyNotificationHistoryRequest(const TsmHost* host, void* game);
bool confirmNotificationHistoryClear(const TsmHost* host, void* game, const void* window);
void drawNotificationTray(const TsmHost* host, void* game);
void advanceNotificationTray(const TsmHost* host, void* game);
void applyNotificationTray(const TsmHost* host, void* game);
const void* notificationDetailTarget(const TsmHost* host, void* game, const void* window);
bool notificationDetailHasLocation(const void* target);
void drawNotificationDetail(const TsmHost* host, void* game, const void* target);
bool removeNotificationDetail(const TsmHost* host, void* game, const void* window);
bool locateNotificationDetail(const TsmHost* host, void* game, const void* window);

} // namespace live_ui
