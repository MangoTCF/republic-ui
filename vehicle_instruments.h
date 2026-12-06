#pragma once

#include <array>

struct TsmHost;

namespace live_ui {

struct OdometerAnimation {
    std::array<float, 7> offsets{};
    unsigned previous = 0;
    int frame = -2;
    bool imperial = false;

    std::array<float, 8> advance(double hundredths, bool miles, int currentFrame, float seconds);
};

void drawVehicleInstruments(const TsmHost* host, void* game, const void* vehicle, const void* definition,
                            OdometerAnimation& odometer);

} // namespace live_ui
