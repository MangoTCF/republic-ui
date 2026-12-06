#pragma once

#include <array>

struct TsmHost;

namespace live_ui {

struct LossReason {
    int localeId = 0;
    float percent = 0;
    int count = 0;
};

struct HudStats {
    int population = 0;
    float unemployment = 0;
    float health = 0;
    float happiness = 0;

    // Detailed population breakdown (stock 0x0a2c50).
    int activeCitizens = 0;
    int inactiveCitizens = 0;
    int totalBreakdown = 0;
    int workers = 0;
    int workersNoEdu = 0;
    int workersLowerEdu = 0;
    int workersHigherEdu = 0;
    int children = 0;
    int children0to6 = 0;
    int children7to15 = 0;
    int children16to21 = 0;
    int children21PlusAtHome = 0;
    int other = 0;
    int university21Plus = 0;
    int prisoners = 0;
    int tourists = 0;

    // Unemployment and failure-to-study breakdown (stock 0x0a36d0).
    int unemployed = 0;
    int unemployedLowEdu = 0;
    int unemployedSmallChild = 0;
    int unemployedNoWorkplace = 0;
    int unemployedSickness = 0;
    int adultsCantStudySchool = 0;
    int adultsCantStudyUni = 0;
    int childrenCantStudySchool = 0;
    int childrenEligibleSchool = 0;
    int childrenCantStudyUni = 0;
    int childrenEligibleUni = 0;
    int prisonersNotWorking = 0;
    bool educationModeOff = false; // game+0x604 == 0

    // Health and happiness welfare factors (stock 0x0a4160, 0x0a5230).
    float satiety = 0;
    float loyalty = 0;
    float alcohol = 0;
    float culture = 0;
    float sport = 0;
    float religion = 0;
    float clothing = 0;
    float radio = 0;
    float television = 0;
    float avgLifespan = 0;
    int cantVisitDoctor = 0;
    bool pollutionEnabled = false;
    float avgPollution = 0;
    bool radiationEnabled = false;
    float avgRadiation = 0;
    float lifespanDelta = 0;
    float healthDelta = 0;
    float happinessDelta = 0;
    std::array<LossReason, 12> healthLosses{};
    int healthLossCount = 0;
    std::array<LossReason, 23> happinessLosses{};
    int happinessLossCount = 0;
};

// Percentage fields use the same scale as the stock HUD (e.g. 84 for 84%).
bool readHudStats(const TsmHost* host, const void* game, HudStats& result);

} // namespace live_ui
