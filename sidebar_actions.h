#pragma once

#include <cstddef>
#include <string_view>

struct TsmHost;

namespace native {

struct SidebarButton {
    char key[64]{};
    char label[256]{};
    void* texture = nullptr; // Borrowed C3D managed texture for the current frame.
    bool selected = false;
    bool actionable = false;
};

// Appends visible buttons in stock order and returns the number written.
std::size_t sidebarButtons(const TsmHost* host, void* game, SidebarButton* output, std::size_t capacity);
bool activateSidebarButton(const TsmHost* host, void* game, std::string_view key);
bool sidebarAutoHide(const TsmHost* host, void* game);
bool toggleSidebarAutoHide(const TsmHost* host, void* game);
bool shelfAutoHide(const TsmHost* host, void* game);
bool toggleShelfAutoHide(const TsmHost* host, void* game);
bool shelfOnTop(const TsmHost* host, void* game);
float shelfSizeMultiplier(const TsmHost* host, void* game);
float shelfGroupSizeMultiplier(const TsmHost* host, void* game);

} // namespace native
