#pragma once

#include <string>

struct TsmHost;

namespace live_ui {

bool buildingHasLogistics(const TsmHost* host, void* game, const void* window);
bool drawBuildingLogistics(const TsmHost* host, void* game, const void* window);
bool buildingHasInternalWaste(const TsmHost* host, void* game, const void* window);
void drawBuildingInternalWaste(const TsmHost* host, void* game, const void* window, float scale);
std::string buildingWasteStandWarnings(const TsmHost* host, void* game, const void* window);
void beginWasteTutorialFrame(const TsmHost* host, void* game);
void drawWasteCopyFeedback(const TsmHost* host, void* game);
void drawPassengerStationFuel(const TsmHost* host, void* game, const void* window);
void drawCablewayTransferPolicies(const TsmHost* host, void* game, const void* window, bool editable);
struct BuildingPurchases {
    bool resources = false;
    bool vehicles = false;
    int rubleVehicleNotice = 0;
    int dollarVehicleNotice = 0;
};
BuildingPurchases buildingPurchases(const TsmHost* host, void* game, const void* window);
void openBuildingPurchase(const TsmHost* host, void* game, const void* window, bool vehicles, bool dollars);
bool resourcePurchaseWindow(const TsmHost* host, const void* game, const void* window);
bool drawResourcePurchase(const TsmHost* host, void* game, void* window);
bool applyResourcePurchase(const TsmHost* host, void* game, void* window);

} // namespace live_ui
