#pragma once

#include "building_placement.h"

namespace construction {

struct InfrastructurePlacement {
    std::string name;
    std::string reason;
    std::string notice;
    std::string lengthLabel;
    std::string heightControls;
    const void* errorTexture = nullptr;
    PlacementStatus status = PlacementStatus::Unknown;
    FundingMode funding = FundingMode::Planning;
    bool dragging = false;
    bool summaryAvailable = false;
    bool costAvailable = false;
    bool heightAdjustable = false;
    float lengthMeters = 0;
    float estimatedCost = 0;
    float workdays = 0;
    float heightOffsetMeters = 0;
    float elevationChangeMeters = 0;
    float gradePercent = 0;
    std::vector<PlacementMaterial> materials;
};

bool infrastructurePlacementActive(const TsmHost* host, void* game);
bool readInfrastructurePlacement(const TsmHost* host, void* game, InfrastructurePlacement& result);

} // namespace construction
