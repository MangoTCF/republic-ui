#pragma once

#include <optional>
#include <string>
#include <vector>

struct TsmHost;

namespace native {

enum class BuildingControl {
    None,
    WorkerLimit,
    ConstructionWorkerLimit,
    ConstructionRunning,
    ConstructionFunding,
    NotifyWhenFinished,
    NotifyWhenProductionStops,
    StopAfterProductionQueue,
    RandomVehicleColor,
    WaterValve,
    ResetWaterMeter,
    DrainWater,
};

struct BuildingSwitch {
    bool available = false;
    bool checked = false;
};

struct BuildingWorkforce {
    int workers = -1;
    int workerLimit = -1;
    int workerCapacity = 0;
    int engineers = -1;
    int engineerLimit = -1;
    int engineerCapacity = 0;
    std::string workerLabel, engineerLabel, maxLabel; // stock strings 0x7d3 / 0x7e6 / 0x7d4
    bool editable = false;
};

enum class BuildingFunding { AssignedOffices, Rubles, Dollars };

struct ConstructionAmounts {
    float used = 0.f;
    float required = 0.f;
    float needed = 0.f;
};

struct ConstructionStageAmounts {
    float onSite = 0.f;
    float used = 0.f;
    float required = 0.f;
};

struct ConstructionMaterial {
    std::string name;
    const void* icon = nullptr;
    const char* unit = "";
    bool workdays = false;
    ConstructionStageAmounts stage;
    ConstructionAmounts total;
};

struct BuildingConstruction {
    bool available = false;
    bool reconstruction = false;
    bool replacingMachines = false;
    float progress = -1.f;
    int workers = -1;
    int workerLimit = -1;
    bool canSetWorkerLimit = false;
    bool running = false;
    bool canSetRunning = false;
    std::string runningAction;
    bool canFund = false;
    bool canCancelFunding = false;
    BuildingFunding funding = BuildingFunding::AssignedOffices;
    BuildingSwitch notifyWhenFinished;
    int stage = 0;
    int stageCount = 0;
    float stageProgress = 0.f;
    std::string stageName;
    std::vector<ConstructionMaterial> materials;

    bool isNewConstruction() const { return available && !reconstruction; }
};

struct BuildingResourceRate {
    std::string name;
    float amount = 0;
    bool volume = false;
    std::string units;
    const void* icon = nullptr; // resource+0x48 managed texture
};

struct BuildingProduction {
    float efficiency = -1.f;
    std::vector<BuildingResourceRate> outputs;
    std::vector<BuildingResourceRate> inputs;
    BuildingSwitch notifyWhenStops;
    BuildingSwitch stopAfterQueue;
    BuildingSwitch randomColor;
};

struct BuildingUtilities {
    float voltage = -1.f;
    float nominalVoltage = 230.f;
    float wattage = -1.f;
    float maximumWattage = -1.f;
    std::optional<float> roomTemperature;
    std::optional<float> heatWaterTemperature;
    bool fahrenheit = false;
};

struct WaterConnection {
    float pressure;
    int number;
    int index;
    bool outlet;
    bool connected;
};

struct BuildingWater {
    bool available = false;
    bool imperial = false;
    bool pump = false;
    bool canDrain = false;
    bool drainFull = false;
    BuildingSwitch valve;
    float daily = -1.f;
    float total = -1.f;
    float quality = -1.f;
    float stored = -1.f;
    float capacity = -1.f;
    float sewage = -1.f;
    float sewageCapacity = -1.f;
    float sewageFill = -1.f;
    float sewagePollution = -1.f;
    float sewageDischarge = -1.f;
    std::vector<WaterConnection> connections;
};

struct BuildingControls {
    BuildingWorkforce workforce;
    BuildingConstruction construction;
    BuildingProduction production;
    BuildingUtilities utilities;
    BuildingWater water;
};

BuildingControls buildingControls(const TsmHost* host, void* game, const void* window);
bool setBuildingControl(const TsmHost* host, void* game, const void* window, BuildingControl control, int value);

} // namespace native
