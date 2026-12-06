#pragma once

#include "construction_actions.h"

#include <string>
#include <vector>

namespace construction {

enum class PlacementStatus { Unknown, Valid, NeedsFlattening, Blocked };

struct PlacementMaterial {
    std::string name;
    float quantity = 0;
    bool measuredInTonnes = true;
};

struct BuildingPlacement {
    std::string name;
    std::string reason;
    std::string connectionNotice;
    const void* errorTexture = nullptr;
    const void* connectionTexture = nullptr;
    PlacementStatus status = PlacementStatus::Unknown;
    FundingMode funding = FundingMode::Planning;
    bool summaryAvailable = false;
    bool costAvailable = false;
    float estimatedCost = 0;
    float workdays = 0;
    std::vector<PlacementMaterial> materials;
};

// Read after the game's map update, before the stock HUD resets its hover flags.
bool readBuildingPlacement(const TsmHost* host, void* game, BuildingPlacement& result);
float buildingWorkdays(const TsmHost* host, void* game, const void* definition);

} // namespace construction
