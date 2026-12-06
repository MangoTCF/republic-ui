#pragma once

#include <cstddef>

struct TsmHost;

namespace native {

struct SystemMenuItem {
    int id = -1;
    char label[256]{};
    void* texture = nullptr; // Borrowed C3D managed texture for the current frame.
    const char* localAppKey = nullptr;
    bool enabled = false;
    bool settings = false;
    bool other = false;
};

bool systemMenuRoot(const TsmHost* host, void* game);
std::size_t systemMenuItems(const TsmHost* host, void* game, SystemMenuItem* output, std::size_t capacity);
bool activateSystemMenuItem(const TsmHost* host, void* game, int id);
bool closeSystemMenuRoot(const TsmHost* host, void* game);
void snapshotWorldRules(void* game);
enum class AchievementEligibility { Unavailable, Eligible, Limited, Ineligible };
AchievementEligibility systemMenuAchievementStatus(const TsmHost* host, void* game, char* output, std::size_t capacity);

} // namespace native
