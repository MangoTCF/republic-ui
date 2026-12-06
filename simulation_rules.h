#pragma once

#include <cstddef>

namespace live_ui::simulation {

struct Choice {
    int id;
    const char* fallback;
};

struct Rule {
    std::size_t value;
    std::size_t lower;
    std::size_t current;
    std::size_t pending;
    Choice label;
    Choice choices[4];
    int count;
    bool reverse = false;
    bool byte = false;
};

inline constexpr Choice disabled{0x2a6, "Disable"};
inline constexpr Choice enabled{0x2a7, "Enable"};
inline constexpr Choice simple{0x2c7, "Simple"};
inline constexpr Choice complex{0x2c8, "Complex"};

// Setup uses value. The in-game form stages changes in pending before applying them to current.
inline constexpr Rule rules[]{
    {0xd58, 0xdb4, 0, 0, {0x283, "Money amount"},
     {{0x285, "Unlimited"}, {0x286, "Easy"}, {0x287, "Medium"}, {0x288, "Hard"}}, 4},
    {0xd7c, 0xe3c, 0x1450a, 0xc8f2, {0xe6af, "Realistic mode"}, {disabled, enabled}, 2, false, true},
    {0xd5c, 0xdbc, 0x5f0, 0xc8c8, {0x294, "Unsatisfied citizens reaction"},
     {{0x295, "Small (Easy)"}, {0x296, "Reasonable (Medium)"}, {0x297, "Great (Hard)"}}, 3},
    {0xd60, 0xdc4, 0x5d8, 0xc8bc, {0x282, "Energy management"},
     {{0x2a3, "Disable"}, {0x2a4, "Buildings only"}, {0x2a5, "Buildings + vehicles"}}, 3},
    {0xd64, 0xdcc, 0x5dc, 0xc8e4, {0xe6a5, "Water management"}, {disabled, enabled}, 2},
    {0xd68, 0xdd4, 0x5e0, 0xc8e8, {0xe6a7, "Waste management"},
     {disabled, {0x100d, "Waste only"}, {0x1025, "Waste + demolition"}}, 3},
    {0xd6c, 0xddc, 0x5e4, 0xc8ec, {0xe6a8, "Maintenance"}, {disabled, enabled}, 2},
    {0xd74, 0xdec, 0x5e8, 0xc8c0, {0x2a1, "Seasons"}, {disabled, enabled}, 2},
    {0xd88, 0xe04, 0x5f8, 0xc8d0, {0x2b3, "Building fires"},
     {{0x2cb, "None"}, {0x2cc, "Normal"}, {0x2cd, "Frequent"}}, 3},
    {0xd80, 0xdf4, 0x5f4, 0xc8cc, {0x2b2, "Global events"},
     {{0xd354, "Disabled"}, {0xd355, "Normal"}, {0xd356, "Serious"}}, 3},
    {0xd8c, 0xe0c, 0x5fc, 0xc8d4, {0x2b4, "Pollution"}, {disabled, enabled}, 2},
    {0xd94, 0xe1c, 0x604, 0xc8dc, {0x2c6, "Education simulation"}, {simple, complex}, 2, true},
    {0xd84, 0xdfc, 0x608, 0xc8e0, {0x105fa, "Crime & justice"}, {disabled, enabled}, 2},
    {0xd9c, 0xe2c, 0x14509, 0xc8f0, {0xea95, "Traffic simulation"}, {simple, complex}, 2, false, true},
    {0xd78, 0xe34, 0x1450b, 0xc8f1, {0xe6b1, "Research"}, {disabled, enabled}, 2, false, true},
    {0xd70, 0xde4, 0x5ec, 0xc8c4, {0x2a0, "Day/night cycle"},
     {{0xe69d, "Always day"}, {0xe69e, "Static sun"}, {0xe69f, "Moving sun"}}, 3},
    {0xd90, 0xe14, 0x600, 0xc8d8, {0x2b5, "Vehicle availability"},
     {{0x19c4, "All"}, {0x19c5, "Lock start according to year"}, {0x19c6, "Lock according to year"}}, 3},
};

} // namespace live_ui::simulation
