#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <vector>

struct TsmHost;
namespace native { struct BuildingInfo; }

namespace live_ui {

struct RelatedVehicleView {
    struct Vehicle {
        const void* object = nullptr;
        const void* definition = nullptr;
        std::string name;
    };
    struct Line {
        const void* object = nullptr;
        std::string name;
        std::size_t headingCount = 0;
        std::size_t moving = 0;
        std::size_t inDepot = 0;
        std::vector<Vehicle> atBuilding;
        std::vector<Vehicle> headingHere;
    };

    // Order matches the relationship codes returned by the stock classifier.
    std::array<std::vector<Vehicle>, 6> groups;
    std::vector<Line> lines;
    double refreshAt = 0;
};

bool drawVehicleLines(const TsmHost* host, void* game);
bool drawObjectList(const TsmHost* host, void* game);
void drawLineVehicleStatus(const void* vehicle);
void drawVehicleMovementIndicators(const TsmHost* host, const void* game, const void* vehicle);
void drawRelatedVehicles(const TsmHost* host, void* game, const native::BuildingInfo& building,
                         RelatedVehicleView& view);

} // namespace live_ui
