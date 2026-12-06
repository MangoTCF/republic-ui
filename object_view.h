#pragma once

#include <string>
#include <vector>

struct TsmHost;

namespace live_ui {

struct OdometerAnimation;

enum class ObjectKind {
    None, Vehicle, Citizen, City, Line, Intersection, RoadZone,
    VehicleCompatibility, VehicleReplacement, VehiclePurchase, VehicleLoadFilter, VehicleProduction, SiteOffices,
};

struct RoadZoneState {
    struct Boundary {
        const void* road{};
        int orientation = 0;
    };

    const void* inside = nullptr;
    const void* computedZone = nullptr;
    int sign = -1;
    int speed = -1;
    int nextBoundary = 0;
    int lastFrame = -1;
    double refreshAt = 0;
    bool ready = false;
    bool valid = false;
    std::vector<const void*> nodes;
    std::vector<Boundary> boundaries;
};

struct ObjectWindow {
    ObjectKind kind = ObjectKind::None;
    const void* window = nullptr;
    const void* object = nullptr;
    bool minimized = false;
    bool pinned = false;
    std::string title;
};

bool objectWindowSupported(const TsmHost* host, void* game, const void* window);
ObjectWindow objectWindow(const TsmHost* host, void* game, const void* window);
bool drawObjectWindow(const TsmHost* host, void* game, const ObjectWindow& window, OdometerAnimation& odometer,
                      RoadZoneState& roadZone, bool front, bool diagnostics);
bool drawVehicleLink(const TsmHost* host, void* game, const void* parent, const void* vehicle, bool actionable);
bool drawParkedRoadVehicleLaunch(const TsmHost* host, void* game, const void* window, const void* vehicle, bool front);
void launchParkedRoadVehicle(const TsmHost* host, void* game, const void* window, const void* vehicle);
std::string liveVehicleName(const TsmHost* host, void* game, const void* vehicle);
void drawVehicleRepairOfficeJobs(const TsmHost* host, void* game, const void* window, const void* office, bool front);
bool lineMapToolActive(const TsmHost* host, void* game);
bool vehicleMapToolActive(const TsmHost* host, void* game);
void drawVehicleMapFeedback(const TsmHost* host, void* game);
bool cancelVehicleMapTool(const TsmHost* host, void* game, const void* owner = nullptr);
bool keepLineDraft(const TsmHost* host, void* game, const void* window);
bool prepareLineWindowClose(const TsmHost* host, void* game, const void* window, bool confirm);

} // namespace live_ui
