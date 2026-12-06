#pragma once

#include <windows.h>
#include <d3d11.h>

#include <array>

#include <string_view>

#include "imgui.h"

struct TsmHost;
namespace construction { enum class BuildingBadge; }

namespace live_ui {

enum class Art {
    background, logo, titlePaper, savePaper, hudPaper, railPaper, shelfPaper,
    buildingPaper, buildingEnd, appPaper, appEnd, shelfGroup, shelfArea, hudWell, dayTicks,
    population, trade, storage, settings, notices, building,
    roads, rails, electricity, water, housing, temperature, workers, food, clothes, electronics,
    list, offices, lines, replacement, scripts, timeLapse, help,
    ruble, dollar, pause, play, fast, unemployed, health, happiness,
    tradeImports, tradeDomestic, tradeMarket, tradeLoans, tradeTourism, tradeCrime,
    youngCitizen, schoolCitizen, satiety, loyalty, alcohol, culture, sport, religion, citizenClothes,
    productivity, citizenAge, lifespan, educationBasic, educationHigher, radio, television, computer, cars,
    educationNone,
    count,
};

struct Sprite {
    ImTextureID image{};
    ImVec2 min{0, 0}, max{1, 1};
};

// Most framed button textures have a transparent margin in their 96-pixel canvas.
inline constexpr ImVec2 buttonFaceMin{7.f / 96, 8.f / 96};
inline constexpr ImVec2 buttonFaceMax{89.f / 96, 88.f / 96};
Sprite framedButtonFace(Sprite icon);

ID3D11DeviceContext* immediateContext(const TsmHost* host);
ImVec2 renderTargetSize(ID3D11DeviceContext* context);
bool beginFrame(const TsmHost* host, float scale);
void endFrame(bool exclusiveInput = false);
Sprite sprite(Art art);
Sprite artworkSprite(std::string_view relativePath, ImVec2& dimensions);
Sprite fileSprite(std::string_view path, ImVec2& dimensions);
void* d3d11Device();
Sprite stockArtworkSprite(const TsmHost* host, std::string_view relativePath, ImVec2* dimensions = nullptr);
Sprite managedSprite(const TsmHost* host, const void* texture);
Sprite gameSprite(const TsmHost* host, const void* game, std::size_t offset);
Sprite buildingBadgeSprite(const TsmHost* host, const void* game, construction::BuildingBadge badge);
bool stockCheckbox(const TsmHost* host, const void* game, const char* label, bool* value);
bool framedIconButton(const char* label, Sprite icon, float side, bool selected = false,
                      Sprite backing = {}, float inset = 0.f, ImVec4 ink = {1, 1, 1, 1});
void drawSpriteOverlay(Sprite sprite, ImVec2 min, ImVec2 max, ImU32 tint = IM_COL32_WHITE);
// Source coordinates are relative to the sprite. Its atlas bounds are applied internally.
void drawTextureRegion(Sprite sprite, ImVec2 pos, ImVec2 size, ImVec2 from = {0, 0}, ImVec2 to = {1, 1},
                       ImU32 tint = IM_COL32_WHITE);
bool drawMeterWheels(const TsmHost* host, void* game, ImVec2 pos, ImVec2 size,
                     const std::array<float, 8>& wheels, bool separators);
bool drawMeterDigits(const TsmHost* host, void* game, ImVec2 pos, ImVec2 size, double amount);
void drawTiledTexture(Sprite sprite, ImVec2 pos, ImVec2 size, ImVec2 from, ImVec2 to, ImVec2 period,
                      ImU32 tint = IM_COL32_WHITE);
struct PaperAxis {
    float leading, trailing;
    std::array<float, 4> uv;
    float period = 0.f;
};
void drawNineSlice(Sprite sprite, ImVec2 pos, ImVec2 size, PaperAxis horizontal, PaperAxis vertical);
Sprite stockSprite(Art art, const TsmHost* host, const void* game = nullptr);
ImFont* headingFont();
void tooltip(const char* format, ...) IM_FMTARGS(1);
void itemTooltip(const char* format, ...) IM_FMTARGS(1);
bool beginItemTooltip(ImGuiHoveredFlags flags = ImGuiHoveredFlags_ForTooltip);
bool foreground();
bool takeToggle(int virtualKey, bool& previous);
bool takeToggleChord(int virtualKey, bool ctrl, bool shift, bool alt, bool& previous);
void discardClick(const TsmHost* host);
void addWheel(int delta);
bool addCharacter(WPARAM character);
bool capturesMouse();
bool capturesTextInput();
void releaseInput();

} // namespace live_ui
