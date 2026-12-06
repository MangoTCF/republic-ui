#pragma once

#include <windows.h>

struct TsmHost;

namespace ui_profile {

void initialize(const TsmHost* host, const char* preferencesFile);

class Frame {
public:
    Frame(const char* surface, bool replacementEnabled, const void* game = nullptr);
    ~Frame();
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;
    void replacement() { renderer = "imgui"; }

private:
    const char* surface;
    const char* renderer;
    int windows = 0;
    int slot = -1;
    LONGLONG start = 0;
};

} // namespace ui_profile
