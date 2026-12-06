#include "building_controls.h"
#include "building_editor_view.h"
#include "building_instruments.h"
#include "building_logistics.h"
#include "building_placement.h"
#include "building_services.h"
#include "construction_actions.h"
#include "construction_catalogue.h"
#include "dialog_view.h"
#include "economy_view.h"
#include "hud_extras.h"
#include "hud_stats.h"
#include "imgui_internal.h"
#include "infrastructure_placement.h"
#include "loading_view.h"
#include "map_view.h"
#include "native_actions.h"
#include "network_view.h"
#include "new_game_view.h"
#include "notifications_view.h"
#include "object_view.h"
#include "traffic_view.h"
#include "offices_view.h"
#include "native_render.h"
#include "population_view.h"
#include "progression_view.h"
#include "progression_views.h"
#include "quick_tools.h"
#include "republic_ui_api.h"
#include "replacement_view.h"
#include "review_capture.h"
#include "sidebar_actions.h"
#include "system_actions.h"
#include "tesmio_api.h"
#include "terrain_editor_view.h"
#include "title_settings.h"
#include "ui_profile.h"
#include "compact_widgets.h"
#include "vehicle_instruments.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <cstdint>
#include <utility>
#include <string>
#include <vector>

namespace {

using live_ui::Art;
using Frame = void (*)(void* game);
using Dispatch = LRESULT (WINAPI *)(const MSG*);
using MouseButton = bool (*)(void*);
using KeyButton = bool (*)(void*, int);
using NamedButton = bool (*)(void*, char*);
using ControlSetting = int* (*)(void*, char*);
using ControlAxis = float (*)(void*, char*, int*, float, float);

const TsmHost* host;
Frame stockTitle, stockWorld;
Dispatch originalDispatch;
MouseButton originalLeftDown, originalLeftPress, originalLeftConsume;
KeyButton originalKeyDown, originalKeyPress;
NamedButton originalNamedDown, originalNamedPress;
ControlSetting originalControlSetting;
ControlAxis originalControlAxis;
bool enabled = true, wasToggleDown = false, picking = false;
bool stockBuilding = false;
bool cleanBuilding = false;
const void* activeInspectorWindow = nullptr;
const void* pickOrigin = nullptr;

struct Inspector {
    native::BuildingInfo building;
    live_ui::ObjectWindow object;

    const void* window() const { return building.valid ? building.window : object.window; }
    const void* target() const { return building.valid ? building.object : object.object; }
};

struct InspectorLayout {
    const void* window;
    const void* target;
    int slot;
    int serial;
    std::optional<ImVec2> position;
    ImRect bounds{};
    float width = 0;
    bool fresh = true;
    bool overviewOpen = false;
    bool openWear = false;
    live_ui::RelatedVehicleView relatedVehicles{};
    live_ui::OdometerAnimation odometer{};
    live_ui::RoadZoneState roadZone{};
};
std::vector<InspectorLayout> inspectorLayouts;
int inspectorSerial = 0;
struct SidebarApp {
    const char* key;
    const char* title;
    bool (*draw)(const TsmHost*, void*);
};
const SidebarApp* leftApp = nullptr;
bool adoptedScenarioObjectives = false;
bool stockScenarioObjectives = false;
struct Shelf {
    int category = -1;
    int group = -1;
    int guideGroup = -1;
    int guideTool = -1;
    double guideHighlightUntil = 0;
    bool scrollToGuide = false;
} shelf;
int selectedSave = -1;
bool renderedTitle = false, renderedSaveBrowser = false, renderedHud = false, renderedBuilding = false;

std::array<WrsrRepublicUiSection, 16> buildingSections{};
size_t sectionCount = 0;
std::array<WrsrRepublicUiBuildingButton, 32> buildingButtons{};
size_t buildingButtonCount = 0;
std::array<WrsrRepublicUiOverlay, 16> worldOverlays{};
size_t worldOverlayCount = 0;
std::array<WrsrRepublicUiSidebarApp, 16> modSidebarApps{};
size_t modSidebarAppCount = 0;
std::array<WrsrRepublicUiMainMenuEntry, 16> mainMenuEntries{};
size_t mainMenuEntryCount = 0;
const WrsrRepublicUiMainMenuEntry* activeMainMenuEntry = nullptr;
const WrsrRepublicUiSidebarApp* activeModSidebarApp = nullptr;
void* activeGamePtr = nullptr;

int addBuildingSection(const WrsrRepublicUiSection* section)
{
    if (!section || section->size < sizeof(*section) || !section->id || !*section->id ||
        !section->label || !*section->label || !section->draw || sectionCount == buildingSections.size()) return 0;
    for (size_t i = 0; i < sectionCount; ++i) if (!std::strcmp(buildingSections[i].id, section->id)) return 0;
    buildingSections[sectionCount++] = *section;
    return 1;
}

int addBuildingButton(const WrsrRepublicUiBuildingButton* button)
{
    if (!button || button->size < sizeof(*button) || !button->id || !*button->id ||
        !button->label || !*button->label || !button->onClick ||
        buildingButtonCount == buildingButtons.size()) return 0;
    for (size_t i = 0; i < buildingButtonCount; ++i) if (!std::strcmp(buildingButtons[i].id, button->id)) return 0;
    buildingButtons[buildingButtonCount++] = *button;
    return 1;
}

int addOverlay(const WrsrRepublicUiOverlay* overlay)
{
    if (!overlay || overlay->size < sizeof(*overlay) || !overlay->id || !*overlay->id ||
        !overlay->title || !*overlay->title || !overlay->isOpen || !overlay->draw ||
        worldOverlayCount == worldOverlays.size()) return 0;
    for (size_t i = 0; i < worldOverlayCount; ++i) if (!std::strcmp(worldOverlays[i].id, overlay->id)) return 0;
    worldOverlays[worldOverlayCount++] = *overlay;
    return 1;
}

int addSidebarApp(const WrsrRepublicUiSidebarApp* app)
{
    if (!app || app->size < sizeof(*app) || !app->id || !*app->id ||
        !app->title || !*app->title || !app->draw ||
        modSidebarAppCount == modSidebarApps.size()) return 0;
    for (size_t i = 0; i < modSidebarAppCount; ++i) if (!std::strcmp(modSidebarApps[i].id, app->id)) return 0;
    modSidebarApps[modSidebarAppCount++] = *app;
    return 1;
}

int addMainMenuEntry(const WrsrRepublicUiMainMenuEntry* entry)
{
    if (!entry || entry->size < sizeof(*entry) || !entry->id || !*entry->id ||
        (!entry->label && !entry->dynamicLabel) || (!entry->drawPage && !entry->onClick) ||
        mainMenuEntryCount == mainMenuEntries.size()) return 0;
    for (size_t i = 0; i < mainMenuEntryCount; ++i) if (!std::strcmp(mainMenuEntries[i].id, entry->id)) return 0;
    mainMenuEntries[mainMenuEntryCount++] = *entry;
    return 1;
}

int apiFocusBuilding(const void* building)
{
    if (!host || !activeGamePtr || !building) return 0;
    using Focus = void (*)(void*, const void*, int);
    reinterpret_cast<Focus>(host->exeBase + 0x3f67a0)(activeGamePtr, building, 0);
    return 1;
}

int apiOpenBuilding(const void* building)
{
    if (!host || !activeGamePtr || !building) return 0;
    using Open = void* (*)(void*, unsigned, const void*, int, unsigned, int, int, const wchar_t*, const void*);
    reinterpret_cast<Open>(host->exeBase + 0x7242f0)(activeGamePtr, 0, building, 0, 0, 0, 0, nullptr, nullptr);
    return 1;
}

int apiIsRussianLocale()
{
    if (!host || !host->exeBase) return 0;
    using ReadStr = const char* (*)(const void*, const char*);
    const auto readStr = *reinterpret_cast<const ReadStr*>(host->exeBase + 0x8b10b8);
    if (!readStr) return 0;
    const auto* lang = readStr(host->exeBase + 0xa07fd0, "LANGUAGE");
    return lang && (std::strncmp(lang, "russian", 7) == 0 || std::strncmp(lang, "Russian", 7) == 0) ? 1 : 0;
}

int apiIsActive()
{
    return enabled ? 1 : 0;
}

void* apiImGuiContext()
{
    return ImGui::GetCurrentContext();
}

void apiImGuiAllocators(void* (**allocFn)(size_t, void*), void (**freeFn)(void*, void*), void** userData)
{
    ImGui::GetAllocatorFunctions(allocFn, freeFn, userData);
}

const char* apiImGuiVersion()
{
    return IMGUI_VERSION;
}

void* apiD3D11Device()
{
    return live_ui::d3d11Device();
}

const WrsrRepublicUiFrame modFrame{
    sizeof(WrsrRepublicUiFrame),
    [](const char* value) { if (value) ImGui::TextWrapped("%s", value); },
    [](float fraction, const char* overlay) { ImGui::ProgressBar(std::clamp(fraction, 0.f, 1.f), {-1, 0}, overlay); },
    [](const char* label) { return int(label && ImGui::Button(label)); },
    [](const char* value) { if (value) ImGui::TextDisabled("%s", value); },
    [](float r, float g, float b, float a, const char* value) { if (value) ImGui::TextColored({r, g, b, a}, "%s", value); },
    []() { ImGui::Separator(); },
    [](const char* label) { if (label) ImGui::SeparatorText(label); },
    []() { ImGui::SameLine(); },
    [](const char* label) { return int(label && ImGui::SmallButton(label)); },
    [](const char* label, int* value) {
        if (!label || !value) return 0;
        bool b = *value != 0;
        const bool changed = live_ui::checkbox(label, &b);
        if (changed) *value = b ? 1 : 0;
        return int(changed);
    },
    [](const char* label, int* value, int minValue, int maxValue) {
        if (!label || !value) return 0;
        return int(ImGui::SliderInt(label, value, minValue, maxValue, "%d", ImGuiSliderFlags_AlwaysClamp));
    },
    [](const char* label, char* buffer, size_t bufferSize, int* enterPressed) {
        if (!label || !buffer || !bufferSize) return 0;
        const bool changed = ImGui::InputText(label, buffer, bufferSize, ImGuiInputTextFlags_EnterReturnsTrue);
        if (enterPressed) *enterPressed = int(changed);
        return int(changed || ImGui::IsItemEdited());
    },
    [](const char* label, int selected) { return int(label && ImGui::Selectable(label, selected != 0)); },
    [](const char* text) { if (text && *text) live_ui::itemTooltip("%s", text); },
    [](int disabled) { ImGui::BeginDisabled(disabled != 0); },
    []() { ImGui::EndDisabled(); },
    [](int id) { ImGui::PushID(id); },
    []() { ImGui::PopID(); },
    [](const char* id, float width, float height, int border) {
        return int(id && ImGui::BeginChild(id, {width, height}, border != 0));
    },
    []() { ImGui::EndChild(); },
    [](const char* path, float side) {
        if (!path || !*path) return;
        ImVec2 dims{};
        const auto s = live_ui::fileSprite(path, dims);
        if (s.image) ImGui::Image(s.image, {side, side}, s.min, s.max);
    },
    []() { ImGui::SetKeyboardFocusHere(); },
    []() { return int(ImGui::IsKeyPressed(ImGuiKey_Escape)); },
};

const WrsrRepublicUiApi uiApi{
    sizeof(WrsrRepublicUiApi),
    addBuildingSection,
    addBuildingButton,
    addOverlay,
    addSidebarApp,
    addMainMenuEntry,
    apiFocusBuilding,
    apiOpenBuilding,
    apiIsRussianLocale,
    apiIsActive,
    apiImGuiContext,
    apiImGuiAllocators,
    apiImGuiVersion,
    apiD3D11Device,
};

struct Preferences {
    int theme = 0;
    float scale = 1.f;
    bool compact = false;
    bool dockLeft = false;
    bool toolbar = true;
    bool paper = true;
    bool compactCategoryOrder = false;
    bool buildingDebug = false;
} prefs;

struct Layout {
    float railPaperWidth = 48.f;
    float railIconScale = 1.10f;
    float railIconGap = 2.f;
    float railPosition = .5f;
    float shelfIconSize = 0.f;
    float constructionGridIconSize = 42.f;
    float framePaddingX = 8.f;
    float framePaddingY = 7.f;
    float itemSpacingX = 7.f;
    float itemSpacingY = 8.f;
} layout;

char preferencesFile[MAX_PATH]{};

struct InspectorCommand {
    const void* window = nullptr;
    bool inspectStock = false, locate = false, rename = false, close = false;
    int moveIn = -1;
    native::BuildingControl buildingControl = native::BuildingControl::None;
    int buildingControlValue = 0;
    native::InspectorPanelAction panel = native::InspectorPanelAction::None;

    bool pending() const
    {
        return inspectStock || locate || rename || close || moveIn >= 0 ||
               buildingControl != native::BuildingControl::None || panel != native::InspectorPanelAction::None;
    }
};

struct Command {
    bool leave = false, pick = false;
    int title = -1, speed = -1;
    bool pause = false;
    InspectorCommand inspector;
    int loadSave = -1, deleteSave = -1, newTerrain = -1;
    bool leaveSaves = false;
    char sidebar[64]{};
    bool toggleRail = false, toggleShelf = false, closeSystem = false, closeObjectives = false;
    float constructionTopInset = 0;
    int systemItem = -1;
    enum class ShelfAction { None, Tool, Demolish, Catalogue, Cancel };
    ShelfAction construction = ShelfAction::None;
    int constructionGroup = -1, tool = -1, funding = -1;
    char favoriteTool[64]{};
    int borderShortcut = -1;
    bool startPlannedInfrastructure = false;
    std::optional<construction::PlacementOptions> placementOptions;
    std::optional<construction::ViewOption> viewOption;
};

constexpr ImGuiWindowFlags fixed = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
constexpr ImVec4 ink{.263f, .141f, .095f, 1};
constexpr ImVec4 muted{.43f, .32f, .24f, 1};
constexpr ImVec4 parchment{.93f, .87f, .73f, .99f};
constexpr ImVec4 border{.58f, .43f, .31f, .75f};
constexpr ImVec4 buttonColor{.86f, .76f, .59f, 1};
constexpr ImVec4 hoverColor{.92f, .82f, .66f, 1};

ImVec4 accent()
{
    constexpr ImVec4 palettes[]{{.54f, .184f, .144f, 1}, {.28f, .37f, .25f, 1}, {.43f, .29f, .14f, 1}};
    return palettes[prefs.theme];
}

float layoutScale()
{
    const auto width = ImGui::GetIO().DisplaySize.x;
    return std::clamp(width / 1240.f, .75f, 1.65f);
}

float px(float value) { return value * layoutScale(); }

constexpr float actionIconWidth = 36.f;
constexpr float actionIconHeight = 35.f;
float railTileWidth() { return std::floor(px(actionIconWidth * layout.railIconScale * (live_ui::buttonFaceMax.x - live_ui::buttonFaceMin.x))); }
float railTileHeight() { return std::floor(px(actionIconHeight * layout.railIconScale * (live_ui::buttonFaceMax.y - live_ui::buttonFaceMin.y))); }
float railWidth() { return std::max(railTileWidth(), std::floor(px(layout.railPaperWidth))); }
float railHeaderHeight() { return std::floor(px(26)); }

float hudScale(float width) { return std::min(layoutScale() * 1.12f, width / 1120.f); }
float topBarHeight(float width) { return 38 * hudScale(width); }

void skin()
{
    auto& style = ImGui::GetStyle();
    style.WindowPadding = {px(12), px(9)};
    style.FramePadding = {px(layout.framePaddingX), px(prefs.compact ? std::min(4.f, layout.framePaddingY) : layout.framePaddingY)};
    style.ItemSpacing = {px(layout.itemSpacingX), px(prefs.compact ? std::min(5.f, layout.itemSpacingY) : layout.itemSpacingY)};
    style.WindowRounding = px(4);
    style.FrameRounding = px(2);
    style.ScrollbarRounding = px(2);
    style.ScrollbarSize = px(11);
    style.WindowBorderSize = 1;
    style.Colors[ImGuiCol_Text] = ink;
    style.Colors[ImGuiCol_TextDisabled] = muted;
    style.Colors[ImGuiCol_WindowBg] = parchment;
    style.Colors[ImGuiCol_PopupBg] = parchment;
    style.Colors[ImGuiCol_Border] = border;
    style.Colors[ImGuiCol_Separator] = border;
    style.Colors[ImGuiCol_FrameBg] = buttonColor;
    style.Colors[ImGuiCol_FrameBgHovered] = hoverColor;
    style.Colors[ImGuiCol_FrameBgActive] = hoverColor;
    style.Colors[ImGuiCol_Button] = buttonColor;
    style.Colors[ImGuiCol_ButtonHovered] = hoverColor;
    style.Colors[ImGuiCol_ButtonActive] = {.77f, .61f, .43f, 1};
    style.Colors[ImGuiCol_Header] = buttonColor;
    style.Colors[ImGuiCol_HeaderHovered] = hoverColor;
    style.Colors[ImGuiCol_HeaderActive] = hoverColor;
    style.Colors[ImGuiCol_CheckMark] = accent();
    style.Colors[ImGuiCol_CheckboxSelectedBg] = buttonColor;
    style.Colors[ImGuiCol_Tab] = buttonColor;
    style.Colors[ImGuiCol_TabHovered] = hoverColor;
    style.Colors[ImGuiCol_TabSelected] = {.89f, .72f, .53f, 1};
    style.Colors[ImGuiCol_TabSelectedOverline] = accent();
    style.Colors[ImGuiCol_TabDimmed] = buttonColor;
    style.Colors[ImGuiCol_TabDimmedSelected] = style.Colors[ImGuiCol_TabSelected];
    style.Colors[ImGuiCol_TabDimmedSelectedOverline] = accent();
    style.Colors[ImGuiCol_TableHeaderBg] = buttonColor;
    style.Colors[ImGuiCol_TableBorderStrong] = border;
    style.Colors[ImGuiCol_TableBorderLight] = border;
    style.Colors[ImGuiCol_TableRowBgAlt] = {.80f, .68f, .50f, .22f};
    style.Colors[ImGuiCol_TextSelectedBg] = {.67f, .40f, .25f, .35f};
    style.Colors[ImGuiCol_NavCursor] = accent();
    style.Colors[ImGuiCol_SliderGrab] = accent();
    style.Colors[ImGuiCol_SliderGrabActive] = accent();
    style.Colors[ImGuiCol_ScrollbarBg] = buttonColor;
    style.Colors[ImGuiCol_ScrollbarGrab] = {.59f, .45f, .32f, 1};
    style.Colors[ImGuiCol_PlotHistogram] = accent();
}

void loadPreferences()
{
    const auto get = [](const char* key, int fallback) {
        return int(GetPrivateProfileIntA("Interface", key, fallback, preferencesFile));
    };
    prefs.theme = std::clamp(get("Palette", 0), 0, 2);
    prefs.scale = std::clamp(get("TextScale", 100), 85, 125) / 100.f;
    prefs.compact = get("Compact", 0) != 0;
    prefs.dockLeft = get("DockLeft", 0) != 0;
    prefs.toolbar = get("ConstructionShelf", 1) != 0;
    prefs.paper = get("Paper", 1) != 0;
    prefs.compactCategoryOrder = get("CompactCategoryOrder", 0) != 0;
    prefs.buildingDebug = get("BuildingDebug", 0) != 0;

    const auto number = [](const char* key, float fallback, float low, float high) {
        char buffer[32]{};
        const auto count = GetPrivateProfileStringA("Layout", key, "", buffer, sizeof buffer, preferencesFile);
        char* end = nullptr;
        const float value = std::strtof(buffer, &end);
        return count && count < sizeof buffer - 1 && end == buffer + count && std::isfinite(value)
            ? std::clamp(value, low, high) : fallback;
    };
    constexpr Layout defaults;
    constexpr live_ui::ComboPadding comboDefaults;
    layout.railPaperWidth = number("RailPaperWidth", defaults.railPaperWidth, 24.f, 72.f);
    layout.railIconScale = number("RailIconScale", defaults.railIconScale, .7f, 1.5f);
    layout.railIconGap = number("RailIconGap", defaults.railIconGap, 0.f, 8.f);
    layout.railPosition = number("RailPosition", defaults.railPosition, 0.f, 1.f);
    layout.shelfIconSize = number("ShelfIconSize", defaults.shelfIconSize, 0.f, 58.f);
    layout.constructionGridIconSize = number("ConstructionGridIconSize", defaults.constructionGridIconSize, 25.f, 58.f);
    layout.framePaddingX = number("FramePaddingX", defaults.framePaddingX, 0.f, 20.f);
    layout.framePaddingY = number("FramePaddingY", defaults.framePaddingY, 0.f, 14.f);
    layout.itemSpacingX = number("ItemSpacingX", defaults.itemSpacingX, 0.f, 18.f);
    layout.itemSpacingY = number("ItemSpacingY", defaults.itemSpacingY, 0.f, 18.f);
    live_ui::comboPadding.horizontal = number("ComboPaddingX", comboDefaults.horizontal, 0.f, .75f);
    live_ui::comboPadding.vertical = number("ComboPaddingY", comboDefaults.vertical, 0.f, .50f);
    live_ui::comboPadding.popup = number("ComboPopupPadding", comboDefaults.popup, 0.f, .75f);
}

void pollPreferences()
{
    static ULONGLONG nextCheck = 0;
    static WIN32_FILE_ATTRIBUTE_DATA previous{};
    static bool first = true;
    const auto now = GetTickCount64();
    if (!preferencesFile[0] || now < nextCheck) return;
    nextCheck = now + 500;
    WIN32_FILE_ATTRIBUTE_DATA current{};
    if (!GetFileAttributesExA(preferencesFile, GetFileExInfoStandard, &current)) {
        const auto error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return;
    }
    if (!first && current.dwFileAttributes == previous.dwFileAttributes &&
        current.nFileSizeHigh == previous.nFileSizeHigh && current.nFileSizeLow == previous.nFileSizeLow &&
        CompareFileTime(&current.ftLastWriteTime, &previous.ftLastWriteTime) == 0) return;
    previous = current;
    first = false;
    loadPreferences();
    host->log("Republic UI  reloaded interface layout");
}

void savePreferences()
{
    if (!preferencesFile[0]) return;
    const auto save = [](const char* key, int value) {
        char number[16];
        std::snprintf(number, sizeof(number), "%d", value);
        WritePrivateProfileStringA("Interface", key, number, preferencesFile);
    };
    save("Palette", prefs.theme);
    save("TextScale", int(prefs.scale * 100.f + .5f));
    save("Compact", prefs.compact);
    save("DockLeft", prefs.dockLeft);
    save("ConstructionShelf", prefs.toolbar);
    save("Paper", prefs.paper);
    save("CompactCategoryOrder", prefs.compactCategoryOrder);
    save("BuildingDebug", prefs.buildingDebug);
}

void image(Art art, ImVec2 size)
{
    const auto asset = live_ui::sprite(art);
    if (asset.image) ImGui::Image(asset.image, size, asset.min, asset.max);
    else ImGui::Dummy(size);
}

using live_ui::drawTextureRegion;
using live_ui::drawTiledTexture;

void menuPaper(live_ui::Sprite asset, ImVec2 pos, ImVec2 size, bool wide)
{
    const std::array<float, 4> u = wide ? std::array<float, 4>{14.f/1200, 46.f/1200, 1145.f/1200, 1176.f/1200}
                                       : std::array<float, 4>{39.f/650, 71.f/650, 585.f/650, 617.f/650};
    const std::array<float, 4> v{0, 64.f/700, 674.f/700, 1};
    const float textureWidth = wide ? 1200.f : 650.f;
    live_ui::drawNineSlice(asset, pos, size,
        {px(18), px(18), u, px((u[2] - u[1]) * textureWidth * .55f)},
        {px(35), px(14), v, px((v[2] - v[1]) * 700 * .55f)});
}

void railPaper(live_ui::Sprite asset, ImVec2 pos, ImVec2 size)
{
    const float cap = std::min(size.x, size.y / 2);
    if (cap <= 0) return;
    const float header = railHeaderHeight();
    const auto red = ImGui::GetColorU32(ImVec4{.62f, .27f, .24f, 1});
    constexpr float left = 12.f / 128;
    const auto strip = [&](float offset, float length, float from, float to) {
        const float headerPart = std::clamp(header - offset, 0.f, length);
        const float seam = from + (to - from) * headerPart / length;
        // Tint the same paper above the seam so the grain and outside edge line up.
        drawTextureRegion(asset, {pos.x, pos.y + offset}, {size.x, headerPart}, {left, from}, {1, seam}, red);
        drawTextureRegion(asset, {pos.x, pos.y + offset + headerPart}, {size.x, length - headerPart}, {left, seam}, {1, to});
    };
    strip(0, cap, 0, .25f);
    bool flip = false;
    for (float offset = cap; offset < size.y - cap; offset += cap) {
        const float length = std::min(cap, size.y - cap - offset);
        const float from = flip ? .75f : .25f, to = flip ? .25f : .75f;
        strip(offset, length, from, from + (to - from) * length / cap);
        flip = !flip;
    }
    strip(size.y - cap, cap, .75f, 1);
}

void shelfPaper(live_ui::Sprite asset, ImVec2 pos, ImVec2 size, bool onTop)
{
    const float cap = std::min(size.y, size.x / 2);
    if (cap <= 0) return;
    // Keep the shelf's straight edge toward the adjoining screen edge.
    const float shelfTop = (onTop ? 5.5f : 122.f) / 128;
    const float shelfBottom = (onTop ? 122.f : 5.5f) / 128;
    drawTextureRegion(asset, pos, {cap, size.y}, {0, shelfTop}, {.30f, shelfBottom});
    drawTiledTexture(asset, {pos.x + cap, pos.y}, {size.x - cap * 2, size.y},
              {.30f, shelfTop}, {.70f, shelfBottom}, {cap, 0});
    drawTextureRegion(asset, {pos.x + size.x - cap, pos.y}, {cap, size.y}, {.70f, shelfTop}, {1, shelfBottom});
}

void paperBand(live_ui::Sprite asset, ImVec2 pos, ImVec2 size, float edge, float textureWidth,
               float v0, float v1, float verticalPeriod = 0)
{
    const float cap = std::min(px(14), size.x / 2);
    const float inset = edge + 25.f / textureWidth;
    const float band = px((1 - inset * 2) * textureWidth * .55f);
    drawTiledTexture(asset, pos, {cap, size.y}, {edge, v0}, {inset, v1}, {0, verticalPeriod});
    drawTiledTexture(asset, {pos.x + cap, pos.y}, {size.x - cap * 2, size.y},
              {inset, v0}, {1 - inset, v1}, {band, verticalPeriod});
    drawTiledTexture(asset, {pos.x + size.x - cap, pos.y}, {cap, size.y},
              {1 - inset, v0}, {1 - edge, v1}, {0, verticalPeriod});
}

void shelfInset(live_ui::Sprite asset, ImVec2 pos, ImVec2 size)
{
    const float top = std::min(px(15), size.y / 2);
    const float bottom = std::min(px(14), size.y / 2);
    paperBand(asset, pos, {size.x, top}, 2.f/512, 512, 2.f/512, 29.f/512);
    paperBand(asset, {pos.x, pos.y + top}, {size.x, size.y - top - bottom},
              2.f/512, 512, 29.f/512, 484.f/512, px(455 * .55f));
    paperBand(asset, {pos.x, pos.y + size.y - bottom}, {size.x, bottom}, 2.f/512, 512, 484.f/512, 510.f/512);
}

void hudBacking(live_ui::Sprite asset, ImVec2 pos, ImVec2 size)
{
    const float scale = hudScale(size.x);
    const float center = 444 * scale;
    const float wing = (size.x - center) / 2;
    constexpr float leftSeam = 563.f/2048, rightSeam = 1458.f/2048;
    // End the HUD backing inside the opaque paper where the quick tools dock.
    constexpr float top = .195f, bottom = 92.f / 128.f;
    drawTiledTexture(asset, pos, {wing, size.y}, {.035f, top}, {leftSeam, bottom}, {244 * scale, 0});
    drawTextureRegion(asset, {pos.x + wing, pos.y}, {center, size.y}, {leftSeam, top}, {rightSeam, bottom});
    drawTiledTexture(asset, {pos.x + size.x - wing, pos.y}, {wing, size.y}, {rightSeam, top}, {.965f, bottom}, {244 * scale, 0});
}

void joinedPaper(live_ui::Sprite top, live_ui::Sprite end, ImVec2 pos, ImVec2 size, bool app)
{
    const float width = app ? 1024 : 650;
    const float edge = (app ? 10 : 13) / width;
    const float headerBottom = app ? 76.f/256 : 64.f/700;
    paperBand(end, {pos.x, pos.y + px(66)}, {size.x, size.y - px(79)}, edge, width, .23f, .90f,
              px((app ? 256 : 300) * (.90f - .23f) * .55f));
    paperBand(end, {pos.x, pos.y + size.y - px(13)}, {size.x, px(13)}, edge, width, .90f,
              app ? 1.f : 286.f/300);
    paperBand(top, pos, {size.x, px(35)}, edge, width, app ? 13.f/256 : 0, headerBottom);
    paperBand(top, {pos.x, pos.y + px(35)}, {size.x, px(68)}, edge, width, headerBottom,
              app ? 171.f/256 : 236.f/700);
}

bool sheet(const char* id, const char* heading, ImVec2 pos, ImVec2 size, Art material,
           const void* game = nullptr, ImGuiWindowFlags flags = 0, bool raiseOnFocus = false, bool topShelf = false)
{
    const auto asset = prefs.paper ? live_ui::stockSprite(material, host, game) : live_ui::Sprite{};
    const auto tail = !asset.image || (material != Art::buildingPaper && material != Art::appPaper)
        ? live_ui::Sprite{} : live_ui::stockSprite(material == Art::appPaper ? Art::appEnd : Art::buildingEnd, host, game);
    const bool textured = asset.image && ((material != Art::buildingPaper && material != Art::appPaper) || tail.image);
    ImGui::SetNextWindowPos(pos);
    const bool dynamicHeight = size.y < 0.f;
    if (dynamicHeight) {
        const float maxH = -size.y;
        const float minH = std::min(maxH, px(120));
        ImGui::SetNextWindowSizeConstraints({size.x, minH}, {size.x, maxH});
    } else {
        ImGui::SetNextWindowSize(size);
    }
    const auto windowFlags = (raiseOnFocus ? fixed & ~ImGuiWindowFlags_NoBringToFrontOnFocus : fixed) |
                             (dynamicHeight ? ImGuiWindowFlags_AlwaysAutoResize : 0);
    ImGui::Begin(id, nullptr, windowFlags | flags | (textured ? ImGuiWindowFlags_NoBackground : 0));
    const ImVec2 actual = dynamicHeight ? ImGui::GetWindowSize() : size;
    if (textured) {
        auto* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(pos, {pos.x + actual.x, pos.y + actual.y});
        switch (material) {
        case Art::titlePaper:
        case Art::savePaper: menuPaper(asset, pos, actual, material == Art::savePaper); break;
        case Art::railPaper: railPaper(asset, pos, actual); break;
        case Art::shelfPaper: shelfPaper(asset, pos, actual, topShelf); break;
        case Art::shelfArea: shelfInset(asset, pos, actual); break;
        case Art::hudPaper: hudBacking(asset, pos, actual); break;
        case Art::buildingPaper:
        case Art::appPaper: joinedPaper(asset, tail, pos, actual, material == Art::appPaper); break;
        default: drawTextureRegion(asset, pos, actual); break;
        }
        draw->PopClipRect();
    } else if (material == Art::railPaper) {
        ImGui::GetWindowDrawList()->AddRectFilled(pos, {pos.x + actual.x, pos.y + railHeaderHeight()}, ImGui::GetColorU32(accent()));
    }
    if (!heading) return textured;
    const float top = textured ? px(12) : 1;
    const float bottom = textured ? px(34) : px(32);
    if (!textured || prefs.theme) {
        ImGui::GetWindowDrawList()->AddRectFilled({pos.x + px(1), pos.y + top},
            {pos.x + size.x - px(1), pos.y + bottom}, ImGui::ColorConvertFloat4ToU32(accent()));
    }
    ImGui::SetCursorScreenPos({pos.x + px(12), pos.y + (top + bottom - ImGui::GetFontSize()) / 2});
    ImGui::PushFont(live_ui::headingFont(), 18);
    ImGui::TextColored({.985f, .921f, .79f, 1}, "%s", heading);
    ImGui::PopFont();
    ImGui::SetCursorScreenPos({pos.x + px(12), pos.y + px(42)});
    return textured;
}

bool labelButton(const char* label, ImVec2 size, bool selected = false)
{
    if (selected) {
        ImGui::PushStyleColor(ImGuiCol_Button, accent());
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{.60f, .34f, .25f, 1});
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{.98f, .92f, .80f, 1});
    }
    const bool clicked = ImGui::Button(label, size);
    if (selected) ImGui::PopStyleColor(3);
    return clicked;
}

live_ui::Sprite gameSprite(void* game, std::size_t offset)
{
    return live_ui::gameSprite(host, game, offset);
}

bool spriteButton(const char* label, live_ui::Sprite icon, ImVec2 size, bool selected = false, bool trimRail = false,
                  float artWidth = 0, const char* detail = nullptr, bool dimmed = false, bool showTooltip = true)
{
    const bool clicked = icon.image ? ImGui::InvisibleButton(label, size, ImGuiButtonFlags_EnableNav)
                                    : ImGui::Button(label, size);
    review::nameItem(label);
    if (icon.image && ImGui::IsItemVisible()) {
        const ImVec4 tint = dimmed ? ImVec4{.68f, .68f, .68f, .56f}
            : selected || ImGui::IsItemActive() ? ImVec4{.88f, .67f, .48f, 1}
            : ImGui::IsItemHovered() ? ImVec4{1, .9f, .73f, 1} : ImVec4{1, 1, 1, 1};
        const auto min = ImGui::GetItemRectMin();
        auto max = ImGui::GetItemRectMax();
        if (artWidth > 0) max.x = min.x + artWidth;
        live_ui::drawSpriteOverlay(trimRail ? live_ui::framedButtonFace(icon) : icon, min, max, ImGui::GetColorU32(tint));
    }
    if (showTooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (detail && *detail) live_ui::tooltip("%s\n%s", label, detail);
        else live_ui::tooltip("%s", label);
    }
    return clicked;
}

bool rowButton(const char* label, live_ui::Sprite asset, float width, float height, bool selected = false,
               live_ui::Sprite background = {}, float padding = 6)
{
    const bool pressed = labelButton("##action", {width, height}, selected);
    review::nameItem(label);
    const auto min = ImGui::GetItemRectMin();
    const auto max = ImGui::GetItemRectMax();
    const float inset = px(padding);
    float x = min.x + inset;
    auto* draw = ImGui::GetWindowDrawList();
    if (background.image) {
        const auto color = selected ? accent() : ImGui::IsItemHovered() ? hoverColor : buttonColor;
        draw->AddImage(background.image, min, max, {.025f, .10f}, {.975f, .90f}, ImGui::GetColorU32(color));
    }
    const bool iconOnly = asset.image && max.x - min.x < px(75);
    if (asset.image) {
        const float side = std::max(0.f, std::min(height, max.x - min.x) - inset);
        const float y = min.y + (height - side) / 2;
        if (iconOnly) x = min.x + (max.x - min.x - side) / 2;
        draw->AddImage(asset.image, {x, y}, {x + side, y + side}, asset.min, asset.max,
                       ImGui::GetColorU32(IM_COL32_WHITE));
        x += side + inset;
    }
    if (!iconOnly && x < max.x - inset) {
        draw->PushClipRect({x, min.y}, {max.x - inset, max.y}, true);
        const auto color = selected ? ImGui::GetColorU32(IM_COL32(250, 234, 204, 255)) : ImGui::GetColorU32(ImGuiCol_Text);
        draw->AddText({x, min.y + (height - ImGui::GetFontSize()) / 2}, color, label);
        draw->PopClipRect();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
        live_ui::tooltip("%s", label);
    return pressed;
}

void preferences(Command* command = nullptr)
{
    if (!ImGui::BeginPopup("Customize")) return;
    ImGui::PushFont(live_ui::headingFont(), 19);
    ImGui::TextUnformatted("Interface preferences");
    ImGui::PopFont();
    ImGui::Separator();
    bool changed = live_ui::combo("Palette", &prefs.theme, "Soviet red\0Pine\0Ochre\0");
    changed |= ImGui::SliderFloat("Text scale", &prefs.scale, .85f, 1.25f, "%.2f");
    changed |= live_ui::checkbox("Compact spacing", &prefs.compact);
    changed |= live_ui::checkbox("Dock building panel on left", &prefs.dockLeft);
    changed |= live_ui::checkbox("Show construction shelf", &prefs.toolbar);
    changed |= live_ui::checkbox("Reorder construction tools", &prefs.compactCategoryOrder);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        live_ui::tooltip("Group related transport and industry together and put infrastructure first within each section.");
    changed |= live_ui::checkbox("Use stock paper texture", &prefs.paper);
    changed |= live_ui::checkbox("Show inspector diagnostics", &prefs.buildingDebug);
    if (changed) savePreferences();
    if (command && ImGui::Button("Switch to stock HUD [Ctrl+Shift+U]")) {
        command->leave = true;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void drawTitleArtwork(ImVec2 area, float logoX, float logoY, float logoWidth)
{
    auto* background = ImGui::GetBackgroundDrawList();
    const auto artwork = live_ui::stockSprite(Art::background, host);
    background->AddRectFilled({0, 0}, area, IM_COL32(20, 17, 15, 255));
    const float width = area.y * 1920 / 1080;
    if (artwork.image) background->AddImage(artwork.image, {(area.x - width) / 2, 0}, {(area.x + width) / 2, area.y});
    const auto logo = live_ui::stockSprite(Art::logo, host);
    if (logo.image && logoWidth > 100) {
        background->AddImage(logo.image, {logoX, logoY}, {logoX + logoWidth, logoY + logoWidth / 3});
    }
}

Command titleUi(void* game)
{
    activeGamePtr = game;
    Command command;
    const auto area = ImGui::GetIO().DisplaySize;
    if (activeMainMenuEntry && activeMainMenuEntry->drawPage) {
        const float width = std::min(area.x - px(24), px(850));
        const float height = std::min(area.y - px(120), px(560));
        const float top = (area.y - height) / 2 + px(40);
        const float logoWidth = std::min(top * 2.4f, px(320));
        drawTitleArtwork(area, (area.x - logoWidth) / 2, std::max(0.f, (top - logoWidth / 3) / 2), logoWidth);
        const char* title = activeMainMenuEntry->dynamicLabel ? activeMainMenuEntry->dynamicLabel(activeMainMenuEntry->user)
                                                              : activeMainMenuEntry->label;
        sheet("Mod main menu page", title ? title : "Mods", {(area.x - width) / 2, top}, {width, height},
              Art::savePaper, nullptr, ImGuiWindowFlags_NoScrollbar);
        int open = 1;
        if (ImGui::Button("Back") || ImGui::IsKeyPressed(ImGuiKey_Escape)) open = 0;
        ImGui::Separator();
        if (open) activeMainMenuEntry->drawPage(activeMainMenuEntry->user, &modFrame, &open);
        ImGui::End();
        if (!open) activeMainMenuEntry = nullptr;
        return command;
    }
    const float width = px(424);
    const float left = area.x - width - px(36);
    const float logoWidth = std::min(left - px(60), px(580));
    drawTitleArtwork(area, px(35), px(88), logoWidth);
    const bool continuing = native::hasContinue(game);
    const float extraRows = mainMenuEntryCount ? static_cast<float>((mainMenuEntryCount + 1) / 2) * 42.f : 0.f;
    const float height = px((continuing ? 358 : 316) + extraRows);
    sheet("Republic menu", "Republic administration", {left, px(76)}, {width, height}, Art::titlePaper, nullptr,
          ImGuiWindowFlags_NoScrollbar);
    if (continuing && labelButton("Continue republic", {-1, px(45)}, true)) command.title = int(native::TitleAction::Continue);
    if (!continuing && labelButton("Load republic", {-1, px(45)}, true)) command.title = int(native::TitleAction::Load);

    constexpr struct { const char* label; native::TitleAction action; } options[]{
        {"Campaign", native::TitleAction::Campaign}, {"New republic", native::TitleAction::CustomGame},
        {"Tutorials", native::TitleAction::Tutorials}, {"Workshop", native::TitleAction::Workshop},
        {"Game settings", native::TitleAction::Settings}, {"Credits", native::TitleAction::Credits},
    };
    const auto half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * .5f;
    for (size_t i = 0; i < std::size(options); ++i) {
        if (i % 2) ImGui::SameLine();
        if (labelButton(options[i].label, {half, px(36)})) command.title = int(options[i].action);
    }
    for (size_t i = 0; i < mainMenuEntryCount; ++i) {
        const auto& entry = mainMenuEntries[i];
        if (i % 2) ImGui::SameLine();
        const char* label = entry.dynamicLabel ? entry.dynamicLabel(entry.user) : entry.label;
        ImGui::PushID(entry.id);
        if (labelButton(label ? label : entry.id, {mainMenuEntryCount == 1 ? -1.f : half, px(34)})) {
            if (entry.drawPage) activeMainMenuEntry = &entry;
            else if (entry.onClick) entry.onClick(entry.user);
        }
        ImGui::PopID();
    }
    if (continuing && labelButton("Load republic", {-1, px(34)})) command.title = int(native::TitleAction::Load);
    ImGui::Separator();
    if (ImGui::Button("Customize", {half, px(31)})) ImGui::OpenPopup("Customize");
    ImGui::SameLine();
    if (ImGui::Button("Quit game", {half, px(31)})) command.title = int(native::TitleAction::Quit);
    if (ImGui::Button("Stock menu  [Ctrl+Shift+U]", {-1, px(28)})) command.leave = true;
    preferences();
    ImGui::End();
    return command;
}

Command saveUi(void* game, bool terrain)
{
    Command command;
    const auto area = ImGui::GetIO().DisplaySize;
    const float width = std::min(area.x - px(24), px(850));
    const float height = std::min(area.y - px(120), px(560));
    const float top = (area.y - height) / 2 + px(40);
    const float logoWidth = std::min(top * 2.4f, px(320));
    drawTitleArtwork(area, (area.x - logoWidth) / 2, std::max(0.f, (top - logoWidth / 3) / 2), logoWidth);
    sheet(terrain ? "Terrain browser" : "Save browser", terrain ? "Terrain editor" : "Load a republic",
          {(area.x - width) / 2, top}, {width, height}, Art::savePaper, nullptr,
          ImGuiWindowFlags_NoScrollbar);

    float presetsHeight = 0;
    if (terrain) {
        native::TerrainPreset presets[native::maxTerrainPresets];
        const int n = native::readTerrainPresets(game, presets);
        const float cell = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * .5f;
        const float begin = ImGui::GetCursorPosY();
        for (int i = 0; i < n; ++i) {
            if (i % 2) ImGui::SameLine();
            const auto& preset = presets[i];
            ImGui::PushID(preset.index);
            if (rowButton(preset.label, live_ui::managedSprite(host, preset.icon), cell, px(34)))
                command.newTerrain = preset.index;
            ImGui::PopID();
        }
        presetsHeight = ImGui::GetCursorPosY() - begin;
    }

    const int count = native::saveCount(game);
    if (selectedSave >= count) selectedSave = -1;
    if (count && ImGui::BeginTable("Saves", terrain ? 3 : 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                                 ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp,
                                 {0, std::max(px(40), height - presetsHeight - px(98))})) {
        ImGui::TableSetupColumn(terrain ? "Terrain" : "Republic", ImGuiTableColumnFlags_WidthStretch, 2);
        ImGui::TableSetupColumn("Folder", ImGuiTableColumnFlags_WidthStretch, 1.35f);
        if (!terrain) ImGui::TableSetupColumn("Game date", ImGuiTableColumnFlags_WidthFixed, px(92));
        ImGui::TableSetupColumn("Last saved", ImGuiTableColumnFlags_WidthFixed, px(155));
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(count);
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                native::SaveEntry entry;
                native::readSave(game, i, entry);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(i);
                if (ImGui::Selectable("##choose", selectedSave == i,
                                      ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick,
                                      {0, ImGui::GetTextLineHeight()})) selectedSave = i;
                review::nameItem(entry.folder);
                if (!entry.loadable && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
                    const auto warning = live_ui::saveLoadWarning(host, game, i);
                    if (!warning.empty()) live_ui::tooltip("%s", warning.c_str());
                }
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0) && entry.loadable) command.loadSave = i;
                ImGui::SameLine(0, 0);
                ImGui::TextUnformatted(entry.name[0] ? entry.name : entry.folder[0] ? entry.folder : "Unavailable");
                ImGui::PopID();
                ImGui::TableNextColumn();
                ImGui::Text("%s%s%s", entry.folder, entry.cloud ? " (cloud)" : "", entry.archive ? " (archive)" : "");
                if (!terrain) {
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(entry.date);
                }
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(entry.lastSaved);
            }
        }
        ImGui::EndTable();
    } else if (!count) {
        ImGui::TextUnformatted(terrain ? "No saved terrains" : "No saved republics");
    }

    ImGui::SetCursorPosY(height - px(44));
    if (labelButton("Back", {px(92), px(29)}) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) command.leaveSaves = true;
    ImGui::SameLine();
    native::SaveEntry entry;
    const bool hasSelection = selectedSave >= 0 && native::readSave(game, selectedSave, entry);
    ImGui::BeginDisabled(!hasSelection || !entry.loadable);
    if (labelButton("Load", {px(105), px(29)}, true)) command.loadSave = selectedSave;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!hasSelection);
    if (labelButton("Delete...", {px(97), px(29)})) command.deleteSave = selectedSave;
    ImGui::EndDisabled();
    ImGui::End();
    return command;
}

std::string hudNumber(double value)
{
    if (!std::isfinite(value)) return "—";
    char raw[64];
    if (std::abs(value) >= 1e13) {
        std::snprintf(raw, sizeof raw, "%.4g", value);
        return raw;
    }
    const int size = std::snprintf(raw, sizeof raw, "%.0f", value);
    std::string result;
    for (int i = 0; i < size; ++i) {
        if (i > (raw[0] == '-') && (size - i) % 3 == 0) result += ',';
        result += raw[i];
    }
    return result;
}

void hudWell(live_ui::Sprite asset, ImVec2 pos, ImVec2 size, float scale)
{
    if (!asset.image) {
        auto* draw = ImGui::GetWindowDrawList();
        const ImVec2 end{pos.x + size.x, pos.y + size.y};
        draw->AddRectFilled(pos, end, ImGui::GetColorU32(buttonColor), scale * 2);
        draw->AddRect(pos, end, ImGui::GetColorU32(border), scale * 2);
        return;
    }
    const float cap = scale * 6;
    const float x[]{pos.x, pos.x + cap, pos.x + size.x - cap, pos.x + size.x};
    const float y[]{pos.y, pos.y + cap, pos.y + size.y - cap, pos.y + size.y};
    constexpr float uv[]{0, .25f, .75f, 1};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            drawTextureRegion(asset, {x[j], y[i]}, {x[j + 1] - x[j], y[i + 1] - y[i]},
                        {uv[j], uv[i]}, {uv[j + 1], uv[i + 1]});
        }
    }
}

bool hudReadout(live_ui::Sprite paper, Art art, const char* label, const char* value,
                float x, float width, float scale, bool defaultTooltip = true)
{
    const ImVec2 pos{x, 6 * scale};
    const ImVec2 size{width, 25 * scale};
    ImGui::SetCursorScreenPos(pos);
    ImGui::PushID(label);
    ImGui::InvisibleButton("##readout", size);
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    if (defaultTooltip) live_ui::itemTooltip("%s\n%s", label, value);
    hudWell(paper, pos, size, scale);

    const auto icon = art == Art::count ? live_ui::Sprite{} : live_ui::sprite(art);
    const float iconSpace = icon.image ? 24 * scale : 0;
    const float side = 23 * scale;
    const ImVec2 iconPos{x + 2 * scale, pos.y + (size.y - side) / 2};
    live_ui::drawSpriteOverlay(icon, iconPos, {iconPos.x + side, iconPos.y + side});
    const auto text = ImGui::CalcTextSize(value);
    const float room = width - iconSpace - 8 * scale;
    const float fit = std::min(1.f, room / std::max(1.f, text.x));
    const float left = art == Art::count ? x + (width - text.x * fit) / 2 : x + width - text.x * fit - 5 * scale;
    ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize() * fit,
        {left, pos.y + (size.y - text.y * fit) / 2}, ImGui::GetColorU32(ImGuiCol_Text), value);
    return hovered;
}

bool hudButton(Art art, const char* label, const char* fallback, float x, float scale, bool selected = false)
{
    ImGui::SetCursorScreenPos({x, 5 * scale});
    ImGui::PushID(label);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {0, 0});
    ImGui::PushStyleColor(ImGuiCol_Button, selected ? ImVec4{.78f, .61f, .40f, .55f} : ImVec4{0, 0, 0, 0});
    const auto icon = live_ui::sprite(art);
    const ImVec2 size{27 * scale, 27 * scale};
    const auto tint = selected || art == Art::settings ? ImVec4{1, 1, 1, 1} : ImVec4{.65f, .57f, .53f, .78f};
    const bool clicked = icon.image
        ? ImGui::ImageButton("##control", icon.image, size, icon.min, icon.max, {}, tint)
        : ImGui::Button(fallback, size);
    review::nameItem(label);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::PopID();
    live_ui::itemTooltip("%s", label);
    return clicked;
}

void hudDate(void* game, live_ui::Sprite paper, const native::WorldInfo& info, float x, float scale)
{
    constexpr const char* months[]{"January", "February", "March", "April", "May", "June", "July", "August",
                                   "September", "October", "November", "December"};
    char date[48];
    if (info.month >= 1 && info.month <= 12)
        std::snprintf(date, sizeof date, "%d %s %d", info.day, months[info.month - 1], info.year);
    else std::snprintf(date, sizeof date, "%d", info.year);
    hudReadout(paper, Art::count, "Republic date", date, x, 139 * scale, scale);
    const auto ticks = live_ui::stockSprite(Art::dayTicks, host, game);
    if (!ticks.image) return;
    auto* draw = ImGui::GetWindowDrawList();
    const float progress = std::isfinite(info.dayProgress) ? std::clamp(info.dayProgress, 0.f, 1.f) : 0;
    const ImVec2 start{x + 4 * scale, 30 * scale}, end{x + 135 * scale, 34.5f * scale};
    draw->AddImage(ticks.image, start, end, ticks.min, ticks.max, IM_COL32(255, 255, 255, 115));
    if (progress > 0) {
        draw->AddImage(ticks.image, start, {start.x + (end.x - start.x) * progress, end.y},
                       ticks.min, {ticks.min.x + (ticks.max.x - ticks.min.x) * progress, ticks.max.y});
    }
}

void hudTop(void* game, const native::WorldInfo& info, Command& command, ImVec2 area)
{
    const float scale = hudScale(area.x), center = area.x / 2;
    sheet("Status bar", nullptr, {0, 0}, {area.x, topBarHeight(area.x)}, Art::hudPaper, game,
          ImGuiWindowFlags_NoScrollbar);
    const auto paper = prefs.paper ? live_ui::stockSprite(Art::hudWell, host, game) : live_ui::Sprite{};
    const auto at = [&](float offset) { return center + offset * scale; };

    ImGui::PushFont(nullptr, 18);
    if (info.unlimitedMoney) {
        hudReadout(paper, Art::ruble, "Funds", "Unlimited funds", at(-489), 256 * scale, scale);
    } else {
        hudReadout(paper, Art::ruble, "Rubles", hudNumber(info.rubles).c_str(), at(-489), 124 * scale, scale);
        hudReadout(paper, Art::dollar, "Dollars", hudNumber(info.dollars).c_str(), at(-357), 124 * scale, scale);
    }
    hudDate(game, paper, info, at(-205), scale);

    ImGui::BeginDisabled(info.speedLocked);
    if (hudButton(Art::pause, info.speed ? "Pause" : "Resume", "II", at(71), scale, info.speed == 0))
        command.pause = true;
    if (hudButton(Art::play, "Normal speed", "1x", at(100), scale, info.speed == 1)) command.speed = 1;
    if (hudButton(Art::fast, "Faster speed", "2x", at(129), scale, info.speed == 2)) command.speed = 2;
    ImGui::EndDisabled();

    char text[24];
    if (std::isfinite(info.temperatureC)) std::snprintf(text, sizeof text, "%.0f°C", double(info.temperatureC));
    else std::snprintf(text, sizeof text, "—");
    hudReadout(paper, Art::temperature, "Outdoor temperature (°C)", text, at(159), 60 * scale, scale);

    live_ui::HudStats stats;
    const bool read = live_ui::readHudStats(host, game, stats);
    const int population = read ? stats.population : info.population;
    if (hudReadout(paper, Art::workers, "Population", population >= 0 ? hudNumber(population).c_str() : "—",
                   at(234), 85 * scale, scale, !read) && read) {
        live_ui::drawHudPopulationTooltip(host, stats, 0);
    }
    constexpr struct { Art icon; const char* label; float live_ui::HudStats::*field; float x; int breakdown; } indicators[]{
        {Art::unemployed, "Unemployed workers", &live_ui::HudStats::unemployment, 326, 1},
        {Art::health, "Average health", &live_ui::HudStats::health, 388, 2},
        {Art::happiness, "Average happiness", &live_ui::HudStats::happiness, 450, 3},
    };
    for (const auto& metric : indicators) {
        if (read && population > 0) std::snprintf(text, sizeof text, "%.0f%%", double(stats.*metric.field));
        else std::snprintf(text, sizeof text, "—");
        if (hudReadout(paper, metric.icon, metric.label, text, at(metric.x), 56 * scale, scale, !read) && read) {
            live_ui::drawHudPopulationTooltip(host, stats, metric.breakdown);
        }
    }
    ImGui::PopFont();

    if (hudButton(Art::settings, "Interface preferences", "UI", area.x - 39 * scale, scale))
        ImGui::OpenPopup("Customize");
    preferences(&command);
    ImGui::End();
}

void buildingGeneral(void* game, const native::BuildingInfo& building, InspectorCommand& command)
{
    if (building.residents >= 0) {
        image(Art::workers, {px(22), px(22)});
        ImGui::SameLine();
        ImGui::Text("Residents: %d", building.residents);
    }
    if (building.hasMoveInControl) {
        bool allowed = building.moveInAllowed;
        if (live_ui::stockCheckbox(host, game, "Allow citizens to move in", &allowed)) command.moveIn = int(allowed);
    }
}

void buildingStorage(const native::BuildingInfo& building)
{
    if (!building.storageCount) ImGui::TextUnformatted("Storage is empty");
    if (!ImGui::BeginTable("Stock", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) return;
    ImGui::TableSetupColumn("Resource");
    ImGui::TableSetupColumn("On hand", ImGuiTableColumnFlags_WidthFixed, px(90));
    ImGui::TableHeadersRow();
    for (int i = 0; i < building.storageCount; ++i) {
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(building.storage[i].label);
        ImGui::TableNextColumn();
        ImGui::Text("%.2f t", double(building.storage[i].tonnes));
    }
    ImGui::EndTable();
}

void queueBuildingControl(InspectorCommand& command, native::BuildingControl control, int value)
{
    command.buildingControl = control;
    command.buildingControlValue = value;
}

void buildingSwitch(void* game, const char* label, native::BuildingSwitch current, native::BuildingControl control,
                    InspectorCommand& command)
{
    if (current.available && live_ui::stockCheckbox(host, game, label, &current.checked))
        queueBuildingControl(command, control, int(current.checked));
}

void buildingWorkforce(const native::BuildingWorkforce& workforce, InspectorCommand& command)
{
    if (!workforce.editable) return;
    const bool basic = workforce.workerCapacity > 0;
    const int capacity = basic ? workforce.workerCapacity : workforce.engineerCapacity;
    int limit = std::clamp(basic ? workforce.workerLimit : workforce.engineerLimit, 0, capacity);
    const int step = capacity > 200 ? 30 : capacity > 120 ? 20 : capacity > 20 ? 5 : 1;
    if (ImGui::SmallButton("-##WorkerLimit"))
        queueBuildingControl(command, native::BuildingControl::WorkerLimit, std::max(0, limit - step));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(px(140));
    if (ImGui::SliderInt("##WorkerLimit", &limit, 0, capacity, "%d", ImGuiSliderFlags_AlwaysClamp))
        queueBuildingControl(command, native::BuildingControl::WorkerLimit, limit);
    ImGui::SameLine();
    if (ImGui::SmallButton("+##WorkerLimit"))
        queueBuildingControl(command, native::BuildingControl::WorkerLimit, std::min(capacity, limit + step));
    ImGui::SameLine();
    ImGui::TextUnformatted("Workplace limit");
}

void buildingConstruction(void* game, const native::BuildingConstruction& site, InspectorCommand& command)
{
    using native::BuildingControl;
    using native::BuildingFunding;
    const char* state = site.replacingMachines ? "Machine replacement in progress"
        : site.reconstruction ? "Reconstruction in progress"
        : site.running ? "Construction in progress" : "Construction suspended";
    ImGui::TextUnformatted(state);
    ImGui::ProgressBar(site.progress, {-1, px(18)});
    if (site.workers >= 0) ImGui::Text("Workers on site   %d", site.workers);
    if (site.canSetWorkerLimit) {
        int limit = site.workerLimit;
        ImGui::SetNextItemWidth(px(160));
        if (ImGui::InputInt("Site worker limit", &limit, 1, 10))
            queueBuildingControl(command, BuildingControl::ConstructionWorkerLimit, std::clamp(limit, 0, 32767));
    }
    buildingSwitch(game, site.reconstruction ? "Notify when reconstruction finishes" : "Notify when construction finishes",
                   site.notifyWhenFinished, BuildingControl::NotifyWhenFinished, command);

    const char* runningAction = site.runningAction.empty() ? (site.running ? "Suspend construction" : "Resume construction")
                                                          : site.runningAction.c_str();
    if (site.canSetRunning && ImGui::Button(runningAction))
        queueBuildingControl(command, BuildingControl::ConstructionRunning, int(!site.running));
    if (site.funding == BuildingFunding::Rubles) ImGui::TextUnformatted("Funded with rubles");
    else if (site.funding == BuildingFunding::Dollars) ImGui::TextUnformatted("Funded with dollars");
    if (site.canFund) {
        if (ImGui::Button("Fund with rubles"))
            queueBuildingControl(command, BuildingControl::ConstructionFunding, int(BuildingFunding::Rubles));
        ImGui::SameLine();
        if (ImGui::Button("Fund with dollars"))
            queueBuildingControl(command, BuildingControl::ConstructionFunding, int(BuildingFunding::Dollars));
    }
    if (site.canCancelFunding && ImGui::Button(site.reconstruction ? "Cancel paid reconstruction" : "Cancel paid construction"))
        queueBuildingControl(command, BuildingControl::ConstructionFunding, int(BuildingFunding::AssignedOffices));
    if (!site.materials.empty()) {
        ImGui::SeparatorText("Resources");
        if (site.stage && site.stageCount > 1) {
            const auto stagePercent = double(site.stageProgress) * 100;
            if (site.stageName.empty())
                ImGui::Text("Stage %d of %d · %.0f%%", site.stage, site.stageCount, stagePercent);
            else ImGui::TextWrapped("Stage %d of %d · %s · %.0f%%", site.stage, site.stageCount,
                                    site.stageName.c_str(), stagePercent);
        }
        const auto secondaryAmount = [](float value, const char* unit, const char* state) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%.2f %s %s", double(value), unit, state);
            ImGui::PopStyleColor();
        };
        const auto amounts = [&](const native::ConstructionAmounts& values, const char* unit) {
            if (values.required <= 0.f) {
                ImGui::TextDisabled("—");
                return;
            }
            ImGui::TextWrapped("%.2f / %.2f %s", double(values.used), double(values.required), unit);
            if (values.needed > .005f) secondaryAmount(values.needed, unit, "needed");
        };
        if (!ImGui::BeginTable("Site resources", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                                ImGuiTableFlags_SizingStretchProp)) return;
        ImGui::TableSetupColumn("Resource", ImGuiTableColumnFlags_WidthStretch, 1.15f);
        const auto heading = [](const char* title, const char* help = nullptr) {
            ImGui::TableNextColumn();
            ImGui::TableHeader(title);
            review::nameHoverRegion(title);
            if (help) live_ui::itemTooltip("%s", help);
        };
        ImGui::TableSetupColumn("On site / needed", ImGuiTableColumnFlags_WidthStretch, 1.f);
        ImGui::TableSetupColumn("Whole project", ImGuiTableColumnFlags_WidthStretch, 1.f);
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
        heading("Resource");
        heading("On site / needed", "Stock on site / amount the current stage still needs to use.\n"
                                    "Workdays show completed / required.");
        heading("Whole project", "Used / required. Needed is the amount still to supply.");
        for (const auto& material : site.materials) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(material.name.c_str());
            const auto icon = live_ui::managedSprite(host, material.icon);
            if (icon.image) {
                const float size = ImGui::GetTextLineHeight();
                ImGui::Image(icon.image, {size, size}, icon.min, icon.max);
                live_ui::itemTooltip("%s", material.name.c_str());
                ImGui::SameLine(0, px(3));
            }
            ImGui::TextWrapped("%s", material.name.c_str());
            review::nameHoverRegion(material.name.c_str());
            ImGui::TableNextColumn();
            const auto& stage = material.stage;
            if (stage.required <= 0.f) ImGui::TextDisabled("—");
            else if (material.workdays)
                ImGui::TextWrapped("%.2f / %.2f days", double(stage.used), double(stage.required));
            else {
                ImGui::TextWrapped("%.2f / %.2f %s", double(stage.onSite),
                                   double(std::max(0.f, stage.required - stage.used)), material.unit);
                secondaryAmount(stage.used, material.unit, "used");
            }
            ImGui::TableNextColumn();
            amounts(material.total, material.unit);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

void productionRate(const TsmHost* host, const native::BuildingResourceRate& rate)
{
    const float side = ImGui::GetTextLineHeight() * 1.5f;
    const auto icon = live_ui::managedSprite(host, rate.icon);
    ImGui::BeginGroup();
    if (icon.image) {
        const auto pos = ImGui::GetCursorScreenPos();
        ImGui::Dummy({side, side});
        live_ui::drawSpriteOverlay(icon, pos, {pos.x + side, pos.y + side});
        ImGui::SameLine();
    }
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s   %.2f %s", rate.name.c_str(), double(rate.amount), rate.units.c_str());
    ImGui::EndGroup();
}

void buildingProduction(void* game, const native::BuildingProduction& production, InspectorCommand& command)
{
    using native::BuildingControl;
    if (production.efficiency >= 0) {
        char efficiency[48];
        std::snprintf(efficiency, sizeof efficiency, "Productivity %.0f%%", double(production.efficiency) * 100);
        ImGui::ProgressBar(production.efficiency, {-1, px(18)}, efficiency);
    }
    buildingSwitch(game, "Notify when production stops", production.notifyWhenStops, BuildingControl::NotifyWhenProductionStops, command);
    buildingSwitch(game, "Stop when the vehicle queue is empty", production.stopAfterQueue, BuildingControl::StopAfterProductionQueue, command);
    buildingSwitch(game, "Choose a random vehicle color", production.randomColor, BuildingControl::RandomVehicleColor, command);
    if (!production.outputs.empty()) {
        ImGui::SeparatorText("Maximum production per day");
        for (const auto& rate : production.outputs) productionRate(host, rate);
    }
    if (!production.inputs.empty()) {
        ImGui::SeparatorText("Maximum consumption per day");
        for (const auto& rate : production.inputs) productionRate(host, rate);
    }
}

void beginInspector(void* game, InspectorLayout& layout, InspectorCommand& command, ImVec2 area,
                    const char* panel, const char* caption, ImVec2 size, bool pinned, bool minimized,
                    bool locate, bool rename, bool focus)
{
    const float top = topBarHeight(area.x);
    const auto clampPosition = [&](ImVec2 pos) {
        return ImVec2{std::clamp(pos.x, 0.f, std::max(0.f, area.x - size.x)),
                      std::clamp(pos.y, top, std::max(top, area.y - size.y))};
    };
    const float lane = px(450);
    const int columns = std::max(1, int((area.x - railWidth() - px(16)) / lane));
    const bool dockLeft = prefs.dockLeft && !leftApp && !native::systemMenuRoot(host, game);
    const float offset = (layout.slot % columns) * lane;
    const float x = dockLeft ? railWidth() + px(4) + offset : area.x - size.x - px(12) - offset;
    const auto pos = clampPosition(layout.position.value_or(ImVec2{x, px(155 + 45 * (layout.slot / columns))}));
    char id[64];
    if (layout.slot) std::snprintf(id, sizeof id, "%s [%d]", panel, layout.slot + 1);
    else std::snprintf(id, sizeof id, "%s", panel);
    if (focus) ImGui::SetNextWindowFocus();
    if (layout.fresh) ImGui::SetNextWindowScroll({0, 0});
    const bool textured = sheet(id, nullptr, pos, size, Art::buildingPaper, game,
                                ImGuiWindowFlags_NoFocusOnAppearing, true);
    const auto windowPos = ImGui::GetWindowPos();
    const auto windowSize = ImGui::GetWindowSize();
    layout.bounds = {windowPos, {windowPos.x + windowSize.x, windowPos.y + windowSize.y}};
    review::nameDisplayRegion("HUD bounds", id, layout.bounds.Min, layout.bounds.Max);
    ImGui::PushID(layout.serial);

    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        native::activateInspector(game, layout.window)) activeInspectorWindow = layout.window;

    const float side = px(21), gap = px(2);
    const float titleY = pos.y + px(12), titleX = pos.x + px(12);
    const int buttonCount = 4 + int(locate) + int(rename);
    float buttonX = pos.x + size.x - px(9) - buttonCount * (side + gap) + gap;
    const float titleWidth = std::max(1.f, buttonX - titleX - px(3));
    auto* draw = ImGui::GetWindowDrawList();
    if (!textured || prefs.theme)
        draw->AddRectFilled({pos.x + px(1), titleY}, {pos.x + size.x - px(1), titleY + side},
                            ImGui::GetColorU32(accent()));
    ImGui::SetCursorScreenPos({titleX, titleY});
    ImGui::InvisibleButton("##move inspector", {titleWidth, side});
    review::nameItem(locate ? "Move building panel" : "Move object panel");
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
        const auto motion = ImGui::GetIO().MouseDelta;
        layout.position = clampPosition({pos.x + motion.x, pos.y + motion.y});
    }
    ImGui::PushFont(live_ui::headingFont(), 18);
    const auto titleSize = ImGui::CalcTextSize(caption);
    draw->PushClipRect({titleX, titleY}, {titleX + titleWidth, titleY + side}, true);
    draw->AddText({titleX, titleY + (side - titleSize.y) / 2}, IM_COL32(251, 235, 201, 255), caption);
    draw->PopClipRect();
    ImGui::PopFont();
    if (titleSize.x > titleWidth) live_ui::itemTooltip("%s", caption);

    const auto headerAction = [&](const char* label, std::size_t texture, bool framed = false, float inset = 0.f) {
        ImGui::SetCursorScreenPos({buttonX, titleY});
        buttonX += side + gap;
        const auto icon = gameSprite(game, texture);
        return live_ui::framedIconButton(label, framed ? live_ui::framedButtonFace(icon) : icon,
                                         side, false, {}, inset);
    };
    using PanelAction = native::InspectorPanelAction;
    if (headerAction("Stock controls", 0xb410, true)) command.inspectStock = true;
    if (rename && headerAction("Rename", 0xb3d0, true)) command.rename = true;
    if (locate && headerAction("Locate", 0xb420)) command.locate = true;
    const char* pinLabel = locate ? (pinned ? "Unpin building panel" : "Pin building panel")
                                  : (pinned ? "Unpin object panel" : "Pin object panel");
    if (headerAction(pinLabel, pinned ? 0xb038 : 0xb030, false, pinned ? px(2) : 0.f))
        command.panel = pinned ? PanelAction::Unpin : PanelAction::Pin;
    const char* sizeLabel = locate ? (minimized ? "Restore building panel" : "Minimize building panel")
                                   : (minimized ? "Restore object panel" : "Minimize object panel");
    if (headerAction(sizeLabel, minimized ? 0xb048 : 0xb040))
        command.panel = minimized ? PanelAction::Restore : PanelAction::Minimize;
    if (headerAction("Close", 0xb050)) command.close = true;
    if (!minimized) ImGui::SetCursorScreenPos({titleX, pos.y + px(42)});
}

void endInspector()
{
    ImGui::PopID();
    ImGui::End();
}

bool beginInspectorTab(const char* label, ImGuiTabItemFlags flags = 0)
{
    if (!ImGui::BeginTabItem(label, nullptr, flags)) return false;
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, px(7));
    if (ImGui::BeginChild("##inspector body", {}, ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground)) return true;
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::EndTabItem();
    return false;
}

void endInspectorTab()
{
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::EndTabItem();
}

void buildingUi(void* game, const native::BuildingInfo& building, InspectorLayout& layout,
                InspectorCommand& command, ImVec2 area, bool focus)
{
    const auto controls = building.minimized ? native::BuildingControls{} : native::buildingControls(host, game, building.window);
    const auto& workforce = controls.workforce;
    const auto& production = controls.production;
    const auto& utilities = controls.utilities;
    const auto& water = controls.water;
    const bool activeRepair = controls.construction.reconstruction;
    const bool reconstructionOnly = building.reconstructionWindow;
    const bool newConstruction = controls.construction.isNewConstruction();
    const bool wear = !building.minimized && live_ui::buildingHasMaintenance(host, game, building);
    const bool staff = !reconstructionOnly && (workforce.workerCapacity || workforce.engineerCapacity);
    const bool factory = !reconstructionOnly && (production.efficiency >= 0 || production.notifyWhenStops.available ||
                         production.stopAfterQueue.available || production.randomColor.available ||
                         !production.outputs.empty() || !production.inputs.empty());
    const bool services = !reconstructionOnly && (utilities.voltage >= 0 || utilities.wattage >= 0 ||
                          utilities.roomTemperature || utilities.heatWaterTemperature);
    const bool specialist = !building.minimized && !reconstructionOnly && live_ui::buildingHasServices(host, game, building);
    const bool logistics = !building.minimized && !newConstruction && !reconstructionOnly &&
                           live_ui::buildingHasLogistics(host, game, building.window);
    const bool detailed = staff || factory || logistics || specialist || newConstruction || reconstructionOnly;
    const bool newWindow = layout.fresh;
    const bool startOnOverview = building.type == 2 || !detailed;
    const auto selectTab = [newWindow](bool defaultTab) {
        return newWindow && defaultTab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    };
    if (!building.minimized || !layout.width) layout.width = detailed ? 426.f : 367.f;
    const float width = std::min(px(layout.width), std::max(px(150), area.x - px(84)));
    const float panelHeight = newConstruction ? 565.f : water.available && layout.overviewOpen ? 548.f
        : building.type == 2 ? 510.f : logistics || specialist || activeRepair ? 465.f
        : detailed ? 383.f : services || wear ? 342.f : 305.f;
    const float height = building.minimized ? px(37) : std::min(px(panelHeight), area.y - px(215));
    const auto* name = building.name[0] ? building.name : "Selected building";
    const auto* caption = building.caption[0] ? building.caption : name;
    beginInspector(game, layout, command, area, "Building inspector", caption, {width, height},
                   building.pinned, building.minimized, true, building.type >= 0, focus);
    if (building.minimized) {
        endInspector();
        return;
    }
    const auto* definition = building.definition;
    auto preview = live_ui::managedSprite(host, construction::buildingTexture(definition));
    const auto backing = live_ui::stockSprite(Art::hudWell, host, game);
    const bool needsFrame = !preview.image || construction::buildingTextureNeedsFrame(game, definition);
    if (!preview.image) preview = live_ui::sprite(Art::building);
    const float previewSide = px(65);
    ImGui::Dummy({previewSide, previewSide});
    const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    const float pad = needsFrame ? previewSide * (1.f - 70.f / 110.f) / 2.f : 0.f;
    if (needsFrame) live_ui::drawSpriteOverlay(backing, min, max);
    live_ui::drawSpriteOverlay(preview, {min.x + pad, min.y + pad}, {max.x - pad, max.y - pad});
    const auto corner = construction::buildingBadge(definition);
    live_ui::drawSpriteOverlay(live_ui::buildingBadgeSprite(host, game, corner), min, max);
    const auto status = live_ui::drawBuildingThumbnailStatus(host, game, building, min, max,
                                                           corner != construction::BuildingBadge::None);
    ImGui::SameLine(0, px(7));
    ImGui::BeginGroup();
    const WrsrRepublicUiBuilding selected{
        sizeof(WrsrRepublicUiBuilding), building.name, building.type, building.subtype,
        building.object, building.window, int(!newConstruction)
    };
    live_ui::drawBuildingRibbon(host, game, building, controls);
    if (buildingButtonCount) {
        const float btnSide = std::floor(ImGui::GetTextLineHeight() * 1.65f);
        bool firstModBtn = true;
        for (size_t i = 0; i < buildingButtonCount; ++i) {
            const auto& btn = buildingButtons[i];
            const int st = btn.state ? btn.state(btn.user, &selected) : WRSR_REPUBLIC_UI_ENABLED;
            if (st == WRSR_REPUBLIC_UI_HIDDEN) continue;
            if (!firstModBtn) ImGui::SameLine(0.f, 2.f);
            firstModBtn = false;
            ImGui::PushID(btn.id);
            ImGui::BeginDisabled(st == WRSR_REPUBLIC_UI_DISABLED);
            ImVec2 dims{};
            const auto icon = btn.iconPath ? live_ui::fileSprite(btn.iconPath, dims) : live_ui::Sprite{};
            const char* tip = btn.tooltip ? btn.tooltip(btn.user, &selected) : btn.label;
            const bool pressed = icon.image
                ? live_ui::framedIconButton(tip ? tip : btn.label, icon, btnSide)
                : ImGui::SmallButton(btn.label);
            if (!icon.image && tip && *tip) live_ui::itemTooltip("%s", tip);
            if (pressed && btn.onClick) btn.onClick(btn.user, &selected);
            ImGui::EndDisabled();
            ImGui::PopID();
        }
    }
    if (!status.text.empty()) {
        const bool stationWarnings = building.type == 1 || (building.type == 0 && building.subtype == 0x20);
        const auto end = stationWarnings ? status.text.size() : status.text.find_first_of("\r\n");
        const auto visible = status.text.substr(0, end);
        ImGui::PushTextWrapPos(0.f);
        ImGui::PushStyleColor(ImGuiCol_Text, status.warning ? ImVec4{.53f, .14f, .09f, 1} : ImVec4{.24f, .42f, .18f, 1});
        ImGui::TextUnformatted(visible.c_str());
        review::nameHoverRegion(visible.c_str());
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
        if (status.warning) live_ui::itemTooltip("%s", status.text.c_str());
    }
    if (building.caption[0] && std::strcmp(caption, name) != 0) {
        ImGui::TextWrapped("%s", name);
    }
    ImGui::EndGroup();
    ImGui::Separator();
    const auto& frame = modFrame;
    ImGui::PushStyleVar(ImGuiStyleVar_TabRounding, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_TabBorderSize, 1.f);
    ImGui::PushStyleColor(ImGuiCol_Tab, {.91f, .84f, .71f, 1});
    ImGui::PushStyleColor(ImGuiCol_TabDimmed, {.91f, .84f, .71f, 1});
    ImGui::PushStyleColor(ImGuiCol_TabHovered, {.96f, .87f, .70f, 1});
    ImGui::PushStyleColor(ImGuiCol_TabSelected, {.95f, .88f, .74f, 1});
    ImGui::PushStyleColor(ImGuiCol_TabDimmedSelected, {.95f, .88f, .74f, 1});
    ImGui::PushStyleColor(ImGuiCol_TabSelectedOverline, accent());
    ImGui::PushStyleColor(ImGuiCol_TabDimmedSelectedOverline, accent());
    layout.overviewOpen = false;
    if (ImGui::BeginTabBar("Building sections", ImGuiTabBarFlags_FittingPolicyScroll |
                                               ImGuiTabBarFlags_DrawSelectedOverline)) {
        if (!newConstruction && !reconstructionOnly && beginInspectorTab("Overview", selectTab(startOnOverview))) {
            layout.overviewOpen = true;
            buildingGeneral(game, building, command);
            if (activeRepair) {
                const auto& site = controls.construction;
                ImGui::SeparatorText(site.replacingMachines ? "Machine replacement" : "Reconstruction");
                const float buttonWidth = ImGui::CalcTextSize("View reconstruction").x +
                                          ImGui::GetStyle().FramePadding.x * 2;
                const float width = std::max(px(36), ImGui::GetContentRegionAvail().x -
                                                    buttonWidth - ImGui::GetStyle().ItemSpacing.x);
                ImGui::ProgressBar(site.progress, {width, ImGui::GetFrameHeight()});
                ImGui::SameLine();
                if (ImGui::Button("View reconstruction")) layout.openWear = true;
            }
            if (building.type == 2) live_ui::drawBuildingPeople(host, game, building);
            if (services || water.available) ImGui::SeparatorText("Utilities");
            if (services) live_ui::drawBuildingInstruments(host, game, utilities, layoutScale());
            if (water.available) {
                int value = 0;
                const auto action = live_ui::drawBuildingWater(host, game, building, water, layoutScale(), value);
                if (action != native::BuildingControl::None) queueBuildingControl(command, action, value);
            }
            if (live_ui::buildingHasInternalWaste(host, game, building.window)) {
                ImGui::SeparatorText("Waste");
                live_ui::drawBuildingInternalWaste(host, game, building.window, layoutScale());
            }
            if (building.hasStorage && !logistics) {
                ImGui::SeparatorText("Stock");
                buildingStorage(building);
            }
            endInspectorTab();
        }
        if ((newConstruction || reconstructionOnly) &&
            beginInspectorTab(reconstructionOnly ? "Reconstruction" : "Construction", selectTab(true))) {
            buildingConstruction(game, controls.construction, command);
            live_ui::drawBuildingSiteAssignments(host, game, building);
            if (reconstructionOnly && wear) {
                ImGui::Separator();
                live_ui::drawBuildingMaintenance(host, game, building);
            }
            endInspectorTab();
        }
        if (!reconstructionOnly && (wear || activeRepair) && beginInspectorTab("Wear", std::exchange(layout.openWear, false)
                ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None)) {
            live_ui::drawBuildingMaintenance(host, game, building);
            if (activeRepair) {
                ImGui::Separator();
                buildingConstruction(game, controls.construction, command);
                live_ui::drawBuildingSiteAssignments(host, game, building);
            }
            endInspectorTab();
        }
        if ((staff || factory) && beginInspectorTab(factory ? "Production" : "Workforce", selectTab(!startOnOverview))) {
            if (staff) {
                buildingWorkforce(workforce, command);
                live_ui::drawBuildingPeople(host, game, building);
            }
            if (staff && factory) ImGui::Separator();
            if (factory) buildingProduction(game, production, command);
            endInspectorTab();
        }
        if (logistics && beginInspectorTab("Logistics", selectTab(!startOnOverview && !staff && !factory))) {
            live_ui::drawBuildingLogistics(host, game, building.window);
            endInspectorTab();
        }
        if (specialist && beginInspectorTab(building.type == 2 ? "Housing" : "Services",
                selectTab(!startOnOverview && !newConstruction && !staff && !factory && !logistics))) {
            live_ui::drawBuildingServices(host, game, building);
            endInspectorTab();
        }
        if (beginInspectorTab("Related vehicles")) {
            live_ui::drawRelatedVehicles(host, game, building, layout.relatedVehicles);
            endInspectorTab();
        }
        if (prefs.buildingDebug && beginInspectorTab("Debug")) {
            live_ui::drawBuildingDebug(host, game, building, controls);
            for (size_t i = 0; i < sectionCount; ++i) {
                const auto& section = buildingSections[i];
                if (std::strcmp(section.id, "example.classification") != 0) continue;
                if (!section.available || section.available(section.user, &selected))
                    section.draw(section.user, &selected, &frame);
            }
            endInspectorTab();
        }
        for (size_t i = 0; i < sectionCount; ++i) {
            const auto& section = buildingSections[i];
            if (std::strcmp(section.id, "example.classification") == 0) continue;
            if (section.available && !section.available(section.user, &selected)) continue;
            ImGui::PushID(section.id);
            if (beginInspectorTab(section.label)) {
                section.draw(section.user, &selected, &frame);
                endInspectorTab();
            }
            ImGui::PopID();
        }
        ImGui::EndTabBar();
    }
    ImGui::PopStyleColor(7);
    ImGui::PopStyleVar(2);
    endInspector();
}

constexpr SidebarApp sidebarApps[]{
    {"population", "Population statistics", live_ui::drawPopulation},
    {"trade", "Economy and trade", live_ui::drawTrade},
    {"storage", "Resource stock", live_ui::drawStorage},
    {"list", "Vehicles and buildings", live_ui::drawObjectList},
    {"lines", "Vehicle lines", live_ui::drawVehicleLines},
    {"notifi_tab", "Notifications", live_ui::drawNotifications},
    {"const_offi", "Construction offices", live_ui::drawConstructionOffices},
    {"veh_replace", "Vehicle replacement", live_ui::drawVehicleReplacement},
    {"makecity", "Districts", live_ui::drawDistricts},
    {"mtlist", "Map overlays", live_ui::drawMapMarkers},
    {"workshopbuildings", "Workshop buildings", live_ui::drawWorkshopConstruction},
    {"editorbuildings", "Editor buildings", live_ui::drawEditorConstruction},
    {"objectives", "Objectives", live_ui::drawObjectives},
    {"scripts", "Scripts", live_ui::drawScripts},
    {"timelapse", "Time-lapse", live_ui::drawTimeLapse},
    {"qa", "Questions and answers", live_ui::drawHelp},
};

constexpr SidebarApp buildingsApp{"building", "Buildings catalogue", live_ui::drawConstructionBuildings};
constexpr SidebarApp infrastructureApp{"infrastructure", "Infrastructure catalogue", live_ui::drawConstructionInfrastructure};
constexpr SidebarApp editorApps[]{
    {"terrain", "Terrain tools", live_ui::drawEditorTerrain},
    {"randomterrain", "Terrain generation", live_ui::drawEditorGenerator},
    {"watererosion", "Terrain erosion", live_ui::drawEditorErosion},
    {"makecity", "City generation", live_ui::drawEditorCities},
    {"borders", "Borders and customs", live_ui::drawEditorBorders},
    {"rocks", "Rock tools", live_ui::drawEditorRocks},
    {"trees", "Tree tools", live_ui::drawEditorTrees},
    {"resources", "Natural resources", live_ui::drawEditorResources},
};

const SidebarApp* sidebarApp(const char* key, bool editor)
{
    const auto match = [key](const auto& entry) { return std::strcmp(entry.key, key) == 0; };
    if (editor) {
        const auto* result = std::find_if(std::begin(editorApps), std::end(editorApps), match);
        if (result != std::end(editorApps)) return result;
    }
    const auto* result = std::find_if(std::begin(sidebarApps), std::end(sidebarApps), match);
    return result != std::end(sidebarApps) ? result : nullptr;
}

bool syncScenarioObjectives(void* game)
{
    const auto* app = sidebarApp("objectives", false);
    const bool nativeOpen = live_ui::scenarioObjectivesOpen(host, game);
    if (!nativeOpen) stockScenarioObjectives = false;
    const bool adopt = nativeOpen && !stockScenarioObjectives;
    if (adopt) leftApp = app;
    else if (adoptedScenarioObjectives && leftApp == app) leftApp = nullptr;
    adoptedScenarioObjectives = adopt;
    return adopt;
}

void leftRail(void* game, Command& command, ImVec2 area, bool systemOpen)
{
    std::array<native::SidebarButton, 32> buttons;
    const size_t count = native::sidebarButtons(host, game, buttons.data(), buttons.size());
    const bool autoHide = native::sidebarAutoHide(host, game);
    const bool editor = live_ui::terrainEditorActive(host, game);
    const auto mouse = ImGui::GetIO().MousePos;
    const float width = railWidth(), header = railHeaderHeight();
    const float topLimit = topBarHeight(area.x) + px(4);
    const float bottomLimit = std::max(topLimit + header, area.y - px(65));
    const float available = bottomLimit - topLimit;
    const float gap = std::round(px(layout.railIconGap));
    const float rows = static_cast<float>(std::max<size_t>(1, count));
    const float fit = std::clamp(((available - header - px(4)) / rows - gap) / railTileHeight(), .15f, 1.f);
    const ImVec2 tile{std::floor(railTileWidth() * fit), std::floor(railTileHeight() * fit)};
    const float inset = std::floor((width - tile.x) / 2);
    const float height = std::min(available, header + rows * (tile.y + gap) + px(4));
    const float travel = available - height;
    const float top = std::round(topLimit + layout.railPosition * travel);
    const bool over = mouse.x >= 0 && mouse.x < width && mouse.y >= top && mouse.y < top + height;
    const bool expanded = !autoHide || over || leftApp || systemOpen;

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, gap});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {inset, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    sheet("Republic actions", nullptr, {0, top}, {width, expanded ? height : header}, Art::railPaper, game,
          ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar(2);
    const float hideX = width - header;
    ImGui::SetCursorPos({0, 0});
    if (hideX > 2.f) {
        static bool moved = false;
        ImGui::InvisibleButton("##move left rail", {hideX, header});
        review::nameItem("Move left rail");
        const auto min = ImGui::GetItemRectMin();
        const bool active = ImGui::IsItemActive();
        const bool hovered = ImGui::IsItemHovered();
        auto* draw = ImGui::GetWindowDrawList();
        const float spacing = px(2.5f);
        const ImU32 color = hovered || active ? IM_COL32(255, 247, 226, 255) : IM_COL32(242, 219, 183, 180);
        for (int row = -1; row <= 1; ++row) {
            draw->AddCircleFilled({min.x + hideX / 2 - spacing / 2, min.y + header / 2 + spacing * row}, px(.65f), color);
            draw->AddCircleFilled({min.x + hideX / 2 + spacing / 2, min.y + header / 2 + spacing * row}, px(.65f), color);
        }
        if (hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if (ImGui::IsItemActivated()) moved = false;
        if (active && travel > 0 && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            layout.railPosition = std::clamp(layout.railPosition + ImGui::GetIO().MouseDelta.y / travel, 0.f, 1.f);
            moved = true;
        }
        if (moved && ImGui::IsItemDeactivated()) {
            char persisted[24];
            std::snprintf(persisted, sizeof persisted, "%.5f", double(layout.railPosition));
            WritePrivateProfileStringA("Layout", "RailPosition", persisted, preferencesFile);
        }
        live_ui::itemTooltip("Drag to move the left panel");
    }
    ImGui::SetCursorPos({hideX, 0});
    const auto railToggle = gameSprite(game, autoHide ? 0xb030 : 0xb050);
    if (autoHide ? spriteButton("Pin", railToggle, {header, header})
                 : live_ui::framedIconButton("Hide", railToggle, header, false, {}, px(2)))
        command.toggleRail = true;

    if (expanded) {
        ImGui::SetCursorPos({inset, header + gap});
        for (size_t i = 0; i < count; ++i) {
            const auto& button = buttons[i];
            const auto* app = sidebarApp(button.key, editor);
            const bool local = app != nullptr;
            const bool selected = button.selected || (local && leftApp == app);
            ImGui::PushID(button.key);
            ImGui::BeginDisabled(!local && !button.actionable);
            if (spriteButton(button.label, live_ui::managedSprite(host, button.texture),
                             tile, selected, true)) {
                if (systemOpen) command.closeSystem = true;
                if (local) {
                    leftApp = selected ? nullptr : app;
                    if (leftApp && leftApp->draw == live_ui::drawObjectives) live_ui::requestObjectivesVisit();
                    if (leftApp && leftApp->draw == live_ui::drawEditorConstruction) {
                        construction::setBuildingCatalogueCategory(game, construction::CatalogueKind::Editor, -1);
                        if (construction::placementActive(game)) construction::cancelPlacement(game);
                    }
                }
                else {
                    leftApp = nullptr;
                    if (!(systemOpen && std::strcmp(button.key, "system") == 0))
                        std::memcpy(command.sidebar, button.key, sizeof command.sidebar);
                }
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void sidebarWindow(void* game, Command& command, ImVec2 area, bool systemOpen)
{
    if (!systemOpen && !leftApp && !activeModSidebarApp) return;
    const auto* selected = leftApp;
    const auto title = systemOpen ? "Republic menu" : activeModSidebarApp ? activeModSidebarApp->title : selected->title;
    const float available = area.x - railWidth() - px(12);
    const bool population = selected && selected->draw == live_ui::drawPopulation;
    const float width = std::min(px(systemOpen ? 320 : population ? 450 : 570), available);
    const float height = std::min(px(systemOpen ? 590 : 640), area.y - px(152));
    sheet(title, title, {railWidth(), px(58)}, {width, -height}, Art::appPaper, game);
    if (ImGui::Button("Close")) {
        if (systemOpen) command.closeSystem = true;
        else {
            command.closeObjectives = adoptedScenarioObjectives;
            leftApp = nullptr;
            activeModSidebarApp = nullptr;
        }
    }
    if (selected && selected->draw == live_ui::drawObjectives) review::nameItem("Close objectives");
    if (systemOpen) {
        std::array<native::SystemMenuItem, 24> items;
        const auto count = native::systemMenuItems(host, game, items.data(), items.size());
        for (int section = 0; section < 3; ++section) {
            bool heading = false;
            for (size_t i = 0; i < count; ++i) {
                const auto& item = items[i];
                if ((item.other ? 2 : item.settings ? 1 : 0) != section) continue;
                if (!heading && section) ImGui::SeparatorText(section == 1 ? "Settings" : "Other");
                heading = true;
                ImGui::PushID(item.id);
                ImGui::BeginDisabled(!item.enabled);
                if (rowButton(item.label, live_ui::managedSprite(host, item.texture), -1, px(29))) {
                    if (item.localAppKey) {
                        leftApp = sidebarApp(item.localAppKey, live_ui::terrainEditorActive(host, game));
                    }
                    if (item.localAppKey && leftApp) command.closeSystem = true;
                    else command.systemItem = item.id;
                }
                ImGui::EndDisabled();
                ImGui::PopID();
            }
        }
        char achievement[256]{};
        if (modSidebarAppCount) {
            ImGui::SeparatorText("Mods");
            for (size_t i = 0; i < modSidebarAppCount; ++i) {
                const auto& app = modSidebarApps[i];
                ImGui::PushID(app.id);
                ImVec2 dims{};
                const auto icon = app.iconPath ? live_ui::fileSprite(app.iconPath, dims) : live_ui::Sprite{};
                if (rowButton(app.title, icon, -1, px(29))) {
                    activeModSidebarApp = &app;
                    leftApp = nullptr;
                    command.closeSystem = true;
                }
                ImGui::PopID();
            }
        }
        using Eligibility = native::AchievementEligibility;
        const auto status = native::systemMenuAchievementStatus(host, game, achievement, sizeof achievement);
        if (status != Eligibility::Unavailable) {
            const auto color = status == Eligibility::Eligible ? ImVec4{.24f, .37f, .14f, 1}
                : status == Eligibility::Limited ? ImVec4{.49f, .29f, .08f, 1} : ImVec4{.61f, .18f, .14f, 1};
            ImGui::Spacing();
            ImGui::Indent(px(4));
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - px(8));
            ImGui::TextColored(color, "%s", achievement);
            ImGui::PopTextWrapPos();
            ImGui::Unindent(px(4));
        }
    } else if (activeModSidebarApp) {
        ImGui::Separator();
        activeModSidebarApp->draw(activeModSidebarApp->user, &modFrame);
    } else {
        ImGui::SameLine();
        const bool isOffices = selected->draw == live_ui::drawConstructionOffices;
        if (ImGui::Button(isOffices ? "Assignment tool" : "Stock panel")) {
            std::snprintf(command.sidebar, sizeof command.sidebar, "%s", selected->key);
            leftApp = nullptr;
        }
        if (!selected->draw(host, game)) ImGui::TextDisabled("Panel data unavailable");
    }
    ImGui::End();
}

using ShelfAction = Command::ShelfAction;

bool constructionTile(const char* label, live_ui::Sprite icon, float size, bool selected, bool opensGroup = false,
                      bool dimmed = false, live_ui::Sprite badge = {}, bool customTooltip = false,
                      construction::UnlockHint unlock = {}, live_ui::Sprite favoriteIcon = {})
{
    if (!icon.image) icon = live_ui::sprite(Art::building);
    const bool clicked = spriteButton(label, icon, {size, size}, selected, false, 0, nullptr, dimmed, !customTooltip);
    if (ImGui::IsItemVisible()) {
        const auto min = ImGui::GetItemRectMin();
        const auto max = ImGui::GetItemRectMax();
        const float side = size * .44f;
        live_ui::drawSpriteOverlay(badge, min, max, ImGui::GetColorU32(dimmed ? ImVec4{1, 1, 1, .56f} : ImVec4{1, 1, 1, 1}));
        if (favoriteIcon.image) {
            const float star = size * .36f;
            live_ui::drawSpriteOverlay(favoriteIcon, {min.x + px(2), max.y - star - px(2)},
                                       {min.x + px(2) + star, max.y - px(2)});
        }
        if (unlock.required) {
            const auto research = live_ui::managedSprite(host, unlock.research);
            const auto mission = live_ui::managedSprite(host, unlock.mission);
            constexpr std::size_t stockLockTexture = 0xa2a4a8;
            const auto corner = research.image ? research : mission.image ? mission
                : live_ui::gameSprite(host, host->exeBase, stockLockTexture);
            live_ui::drawSpriteOverlay(corner, {max.x - side, min.y}, {max.x, min.y + side});
            if (research.image) live_ui::drawSpriteOverlay(mission, min, {min.x + side, min.y + side});
        }
    }
    if (opensGroup) {
        const auto min = ImGui::GetItemRectMin();
        const auto max = ImGui::GetItemRectMax();
        const float side = px(10), inset = px(2);
        const float x = badge.image ? min.x + inset : max.x - inset;
        ImGui::GetWindowDrawList()->AddTriangleFilled(
            {x + (badge.image ? side - inset : inset - side), max.y - inset}, {x, max.y - side},
            {x, max.y - inset}, ImGui::GetColorU32(ImGuiCol_Text, dimmed ? .4f : .66f));
    }
    return clicked;
}

template<class Details>
void constructionTooltip(void* game, Details details, const void* project,
                         bool canFavorite = false, bool favorite = false, bool hasMenu = false)
{
    if (project && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) &&
        ImGui::IsMouseReleased(ImGuiMouseButton_Right)) live_ui::openResearchTree(host, game, project);
    constexpr auto hover = ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled;
    if (!live_ui::beginItemTooltip(hover)) return;
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + px(265));
    ImGui::TextUnformatted(details().c_str());
    if (project) ImGui::TextDisabled("Right-click to view research");
    else if (canFavorite && !hasMenu)
        ImGui::TextDisabled("%s", favorite ? "Right-click to remove from favorites" : "Right-click to add to favorites");
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

struct ConstructionGrid {
    int columns;
    float width, height;
};

ConstructionGrid constructionGrid(int count, float maxWidth, float cell, float gap)
{
    const int columns = std::clamp(int((maxWidth - px(36) + gap) / (cell + gap)), 1, std::max(1, count));
    const int rows = std::max(1, (count + columns - 1) / columns);
    const float width = std::clamp(px(36) + columns * (cell + gap) - gap, std::min(px(214), maxWidth), maxWidth);
    return {columns, width, px(43) + std::min(rows, 3) * (cell + gap) - gap};
}

template<class DrawItem>
void gridRows(int count, int columns, float cell, float gap, DrawItem draw, int reveal = -1)
{
    if (reveal >= 0 && reveal < count) {
        const float top = ImGui::GetCursorPosY() + (reveal / columns) * (cell + gap);
        ImGui::SetScrollFromPosY(top + cell / 2);
    }
    const int rows = (count + columns - 1) / columns;
    ImGuiListClipper clipper;
    clipper.Begin(rows, cell + gap);
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            for (int col = 0; col < columns && row * columns + col < count; ++col) {
                const int index = row * columns + col;
                if (col) ImGui::SameLine();
                ImGui::PushID(index);
                draw(index);
                ImGui::PopID();
            }
        }
    }
}

template<class DrawItem>
void gridItems(const char* id, int count, int columns, float cell, float gap, DrawItem draw, int reveal = -1)
{
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, gap});
    if (ImGui::BeginChild(id))
        gridRows(count, columns, cell, gap, draw, reveal);
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

float constructionPopupLeft(ImVec2 area, float width, float left, float right, float clearLeft)
{
    const float inset = px(10);
    const bool leftHalf = (left + right) * .5f <= area.x * .5f;
    const float anchor = leftHalf ? left - inset : right + inset - width;
    return std::clamp(anchor, clearLeft, std::max(clearLeft, area.x - width - inset));
}

struct ConstructionGroupItem {
    int index;
    construction::Group group;
};

std::vector<ConstructionGroupItem> orderedConstructionGroups(void* game, const construction::GroupSection& section)
{
    std::vector<ConstructionGroupItem> result;
    if (!prefs.compactCategoryOrder) return result;
    result.reserve(static_cast<std::size_t>(section.count));
    for (int i = section.first; i < section.first + section.count; ++i) {
        construction::Group group;
        if (construction::readGroup(game, shelf.category, i, group)) result.push_back({i, group});
    }
    std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        if (a.group.primary.building != b.group.primary.building) return !a.group.primary.building;
        return _stricmp(a.group.primary.name, b.group.primary.name) < 0;
    });
    return result;
}

void constructionPickers(void* game, Command& command, const construction::Category& category,
                         const construction::Tool& active, const construction::GuideLink& tutorial, ImVec2 area, float maxWidth,
                         float anchorLeft, float anchorRight, float adjacent, bool onTop)
{
    const float baseCell = px(layout.constructionGridIconSize);
    const float groupCell = std::max(1.f, std::floor(baseCell * native::shelfGroupSizeMultiplier(host, game)));
    const float clearLeft = std::min(railWidth() + px(4), area.x * .25f);
    maxWidth = std::min(maxWidth, std::max(1.f, area.x - clearLeft - px(10)));
    const float gap = 0;
    const bool guideHighlight = shelf.guideHighlightUntil > ImGui::GetTime();
    const bool scrollToGuide = std::exchange(shelf.scrollToGuide, false);
    std::vector<construction::GroupSection> sections;
    if (!construction::readGroupSections(game, shelf.category, sections)) return;
    int widest = 0;
    for (const auto& section : sections) widest = std::max(widest, section.count);
    const auto groups = constructionGrid(widest, maxWidth, groupCell, gap);
    const auto& style = ImGui::GetStyle();
    const float inset = px(12);
    const float sectionHeading = ImGui::GetTextLineHeight() + 2 * style.SeparatorTextPadding.y;
    float totalHeight = inset + ImGui::GetTextLineHeightWithSpacing() + style.WindowPadding.y;
    for (const auto& section : sections) {
        totalHeight += ((section.count + groups.columns - 1) / groups.columns) * (groupCell + gap);
        if (section.name[0]) totalHeight += sectionHeading;
    }
    const float available = onTop ? area.y - adjacent : adjacent - topBarHeight(area.x);
    const float groupHeight = std::min(totalHeight, std::min(px(375), std::max(px(64), available - px(70))));
    const float groupTop = onTop ? adjacent : adjacent - groupHeight;
    const float groupBottom = groupTop + groupHeight;
    if (onTop) command.constructionTopInset = groupBottom;
    const float groupLeft = constructionPopupLeft(area, groups.width, anchorLeft, anchorRight, clearLeft);
    sheet("Construction groups", nullptr, {groupLeft, groupTop}, {groups.width, groupHeight},
          Art::shelfArea, game, ImGuiWindowFlags_NoScrollbar);
    ImGui::SetCursorPos({inset, inset});
    ImGui::TextUnformatted(category.name[0] ? category.name : category.key);
    if (std::strcmp(category.key, "roads") == 0) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Road signs")) {
            live_ui::filterRoadSigns();
            leftApp = &infrastructureApp;
            shelf = {};
            ImGui::End();
            return;
        }
    }
    ImGui::PushID(shelf.category);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, gap});
    if (ImGui::BeginChild("Groups")) {
        for (const auto& section : sections) {
            ImGui::PushID(section.first);
            if (section.name[0]) ImGui::SeparatorText(section.name);
            const auto ordered = orderedConstructionGroups(game, section);
            const int count = prefs.compactCategoryOrder ? static_cast<int>(ordered.size()) : section.count;
            int reveal = -1;
            if (scrollToGuide && shelf.guideGroup >= section.first && shelf.guideGroup < section.first + section.count) {
                if (!prefs.compactCategoryOrder) reveal = shelf.guideGroup - section.first;
                else {
                    const auto found = std::find_if(ordered.begin(), ordered.end(), [](const auto& item) {
                        return item.index == shelf.guideGroup;
                    });
                    if (found != ordered.end()) reveal = int(found - ordered.begin());
                }
            }
            gridRows(count, groups.columns, groupCell, gap, [&](int slot) {
                const int index = ordered.empty() ? section.first + slot : ordered[slot].index;
                construction::Group entry;
                if (!ordered.empty()) entry = ordered[slot].group;
                else if (!construction::readGroup(game, shelf.category, index, entry)) {
                    ImGui::Dummy({groupCell, groupCell});
                    return;
                }
                const bool branches = entry.toolCount > 1;
                const bool selected = shelf.group == index || (guideHighlight && shelf.guideGroup == index);
                const bool favable = !branches && entry.primary.canFavorite;
                const auto star = (!branches && entry.primary.favorite) ? live_ui::gameSprite(host, game, 0xb110) : live_ui::Sprite{};
                ImGui::BeginDisabled(!entry.available && !branches);
                const bool clicked = constructionTile(entry.primary.name, live_ui::managedSprite(host, entry.primary.texture),
                    groupCell, selected, branches, branches && !entry.available,
                    live_ui::buildingBadgeSprite(host, game, entry.primary.badge), true,
                    entry.unlock, star);
                ImGui::EndDisabled();
                if (!clicked && tutorial.category == shelf.category && tutorial.group == index && shelf.group != index &&
                    (entry.available || branches)) {
                    live_ui::drawTutorialConstructionCue(branches ? live_ui::TutorialConstructionCue::Group
                                                                  : live_ui::TutorialConstructionCue::Tool);
                }
                const bool hasRightMenu = entry.hasCatalogue && !branches;
                constructionTooltip(game, [&] { return branches ? construction::groupTooltip(game, shelf.category, index)
                                                                : construction::toolTooltip(game, entry.primary); },
                                    branches ? nullptr : entry.primary.unlock.project, favable, entry.primary.favorite, hasRightMenu);
                if (clicked && branches) shelf.group = shelf.group == index ? -1 : index;
                else if (clicked) {
                    command.constructionGroup = index;
                    command.tool = entry.toolCount == 1 ? 0 : -1;
                    command.construction = ShelfAction::Tool;
                }
                if (hasRightMenu) {
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) &&
                        ImGui::IsMouseReleased(ImGuiMouseButton_Right)) ImGui::OpenPopup("Construction guide");
                    if (ImGui::BeginPopup("Construction guide")) {
                        if (ImGui::MenuItem("Construction guide")) {
                            command.constructionGroup = index;
                            command.construction = ShelfAction::Catalogue;
                        }
                        if (favable && ImGui::MenuItem(entry.primary.favorite ? "Remove from favorites" : "Add to favorites")) {
                            std::snprintf(command.favoriteTool, sizeof command.favoriteTool, "%s", entry.primary.key);
                        }
                        ImGui::EndPopup();
                    }
                } else if (favable && !entry.primary.unlock.project &&
                           ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) &&
                           ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
                    std::snprintf(command.favoriteTool, sizeof command.favoriteTool, "%s", entry.primary.key);
                }
            }, reveal);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopID();
    ImGui::End();

    construction::Group group;
    if (command.construction != ShelfAction::None || shelf.group < 0 ||
        !construction::readGroup(game, shelf.category, shelf.group, group) || group.toolCount <= 1) return;

    const int tools = group.toolCount;
    const int count = tools + group.hasCatalogue;
    const float variantCell = std::floor(baseCell);
    const auto variants = constructionGrid(count, maxWidth, variantCell, gap);
    const float variantsAvailable = onTop ? area.y - groupBottom : groupTop - topBarHeight(area.x);
    const float variantsHeight = std::min(variants.height, std::max(px(65), variantsAvailable - px(4)));
    const float variantsTop = onTop ? groupBottom + px(2) : groupTop - variantsHeight - px(2);
    if (onTop) command.constructionTopInset = variantsTop + variantsHeight;
    const float variantsLeft = std::clamp(groupLeft + (groups.width - variants.width) / 2, clearLeft,
                                         std::max(clearLeft, area.x - variants.width - px(10)));
    sheet("Construction variants", nullptr, {variantsLeft, variantsTop},
          {variants.width, variantsHeight}, Art::shelfArea, game, ImGuiWindowFlags_NoScrollbar);
    const auto* label = group.section[0] ? group.section : group.primary.name;
    ImGui::SetCursorPos({px(12), px(12)});
    ImGui::TextUnformatted(label);
    ImGui::PushID(shelf.category);
    ImGui::PushID(shelf.group);
    gridItems("Variants", count, variants.columns, variantCell, gap, [&](int index) {
        if (index >= tools) {
            if (constructionTile("Construction guide", live_ui::sprite(Art::help), variantCell, false, true))
                command.construction = ShelfAction::Catalogue;
            return;
        }
        construction::Tool tool;
        if (!construction::readTool(game, shelf.category, shelf.group, index, tool)) {
            ImGui::Dummy({variantCell, variantCell});
            return;
        }
        const bool selected = (active.key[0] && std::strcmp(active.key, tool.key) == 0) ||
                              (guideHighlight && shelf.guideGroup == shelf.group && index == shelf.guideTool);
        const auto star = tool.favorite ? live_ui::gameSprite(host, game, 0xb110) : live_ui::Sprite{};
        ImGui::BeginDisabled(!tool.available);
        if (constructionTile(tool.name, live_ui::managedSprite(host, tool.texture), variantCell, selected, false,
                             false, live_ui::buildingBadgeSprite(host, game, tool.badge), true,
                             tool.unlock, star)) {
            command.construction = ShelfAction::Tool;
            command.tool = index;
        }
        ImGui::EndDisabled();
        if (tutorial.category == shelf.category && tutorial.group == shelf.group && tutorial.tool == index && tool.available)
            live_ui::drawTutorialConstructionCue(live_ui::TutorialConstructionCue::Tool);
        constructionTooltip(game, [&] { return construction::toolTooltip(game, tool); }, tool.unlock.project,
                            tool.canFavorite, tool.favorite);
        if (tool.canFavorite && !tool.unlock.project &&
            ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) &&
            ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
            std::snprintf(command.favoriteTool, sizeof command.favoriteTool, "%s", tool.key);
        }
    }, scrollToGuide ? shelf.guideTool : -1);
    ImGui::PopID();
    ImGui::PopID();
    ImGui::End();
}

struct ConstructionCategoryItem {
    int index;
    construction::Category category;
};

int constructionCategoryRank(const char* key)
{
    constexpr const char* order[]{
        "roads", "pedestrianway", "railways", "cableways", "ships", "airplanes", "space",
        "factorycons", "coverbulk", "conveyors", "pipelines", "electric", "water", "heatpipes", "waste",
        "residential", "forcitizens", "culture", "attractions",
        "constindustry", "foodindustry", "fosilfuels", "metalurgy", "advindustry", "miscell",
    };
    for (int i = 0; i < int(std::size(order)); ++i)
        if (std::strcmp(order[i], key) == 0) return i;
    return int(std::size(order));
}

void constructionBand(construction::CategorySection section, ImVec2 origin, float width, float height, live_ui::Sprite art)
{
    constexpr ImVec4 colors[]{
        {.34f, .34f, .34f, .90f}, {.49f, .26f, .11f, .90f}, {.53f, .23f, .23f, 1},
        {.23f, .43f, .15f, .90f}, {.50f, .39f, .13f, .90f},
    };
    const auto index = static_cast<std::size_t>(section);
    if (index >= std::size(colors) || width <= 0) return;
    const auto color = ImGui::GetColorU32(colors[index]);
    const ImVec2 end{origin.x + width, origin.y + height};
    auto* draw = ImGui::GetWindowDrawList();
    if (art.image) {
        const float cap = std::min(height, width / 2);
        drawTextureRegion(art, origin, {cap, height}, {0, 0}, {.30f, 1}, color);
        drawTiledTexture(art, {origin.x + cap, origin.y}, {width - cap * 2, height},
                  {.30f, 0}, {.70f, 1}, {cap, 0}, color);
        drawTextureRegion(art, {end.x - cap, origin.y}, {cap, height}, {.70f, 0}, {1, 1}, color);
    } else draw->AddRectFilled(origin, end, color, px(3));
    char name[128]{};
    construction::categorySectionLabel(section, name);
    const float room = width - height * .32f;
    if (room <= 0 || !name[0]) return;
    auto* font = live_ui::headingFont();
    const float preferred = std::min(ImGui::GetFontSize(), height * .215f);
    const float measured = font->CalcTextSizeA(preferred, FLT_MAX, 0, name).x;
    const float fit = std::min(1.f, room / std::max(1.f, measured));
    const float textHeight = preferred * fit;
    const ImVec2 textPos{std::floor(origin.x + (width - measured * fit) / 2),
                         std::floor(origin.y + height * .91f - textHeight)};
    draw->AddText(font, textHeight, {textPos.x + 1, textPos.y + 1}, ImGui::GetColorU32(IM_COL32(31, 23, 16, 230)), name);
    draw->AddText(font, textHeight, textPos, ImGui::GetColorU32(IM_COL32(255, 250, 232, 255)), name);
}

struct ConstructionShelfSize {
    float width, height, icon, edge;
};

float stockGuiScale()
{
    float scale = 0;
    if (host->exeSize > 0x9dc08c + sizeof scale)
        std::memcpy(&scale, host->exeBase + 0x9dc08c, sizeof scale);
    return std::isfinite(scale) && scale >= .3f && scale <= 3.f ? scale : layoutScale() * .65f;
}

ConstructionShelfSize constructionShelfSize(void* game, ImVec2 area, int tiles)
{
    const float scale = stockGuiScale();
    const float edge = 15 * scale;
    const float wanted = layout.shelfIconSize > 0 ? px(layout.shelfIconSize)
                                                  : 50 * scale * native::shelfSizeMultiplier(host, game);
    const float icon = std::max(1.f, std::min(wanted, (area.x - edge * 2) / std::max(1, tiles)));
    return {std::ceil(icon * tiles + edge * 2), std::ceil(icon * 1.64f), icon, edge};
}

bool shelfExpanded = false;

void constructionShelf(void* game, Command& command, ImVec2 area, const construction::Tool& active, bool onTop)
{
    const auto tutorial = live_ui::tutorialConstructionHint(host, game, active.key);
    using Section = construction::CategorySection;
    std::array<std::vector<ConstructionCategoryItem>, static_cast<std::size_t>(Section::Count)> sections;
    const int nativeCount = construction::categoryCount(game);
    if (shelf.category >= nativeCount) shelf = {};
    int count = 0;
    for (int i = 0; i < nativeCount; ++i) {
        construction::Category category;
        if (!construction::readCategory(game, i, category)) continue;
        sections[static_cast<std::size_t>(category.section)].push_back({i, category});
        ++count;
    }
    construction::Tool demolish;
    const bool hasDemolish = construction::readDemolish(game, demolish);
    const int total = count + 2;
    const auto size = constructionShelfSize(game, area, total);
    const float left = std::floor((area.x - size.width) / 2);
    const auto mouse = ImGui::GetIO().MousePos;
    const float collapsed = std::floor(size.icon * .3f);
    const bool autoHide = native::shelfAutoHide(host, game);
    const auto shelfTop = [&](float height, bool expanded) {
        return onTop ? std::max(topBarHeight(area.x), std::floor(stockGuiScale() * (expanded ? 52.f : 57.f)))
                     : area.y - height;
    };
    const float hoverHeight = shelfExpanded ? size.height : collapsed;
    const float hoverTop = shelfTop(hoverHeight, shelfExpanded);
    const float hoverBottom = onTop ? hoverTop + hoverHeight : area.y;
    const bool hovered = mouse.x >= left && mouse.x < left + size.width && mouse.y >= hoverTop && mouse.y < hoverBottom;
    shelfExpanded = !autoHide || hovered || shelf.category >= 0;
    const float height = shelfExpanded ? size.height : collapsed;
    const float top = shelfTop(height, shelfExpanded);
    const float bottom = onTop ? top + height : area.y;
    if (onTop) command.constructionTopInset = bottom;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {size.edge, std::floor(size.icon * .12f)});
    sheet("Construction shelf", nullptr, {left, top}, {size.width, height}, Art::shelfPaper, game,
          ImGuiWindowFlags_NoScrollbar, false, onTop);
    ImGui::PopStyleVar();
    if (!shelfExpanded) {
        ImGui::End();
        return;
    }
    if (!count) {
        if (ImGui::Button("Stock construction")) std::snprintf(command.sidebar, sizeof command.sidebar, "infrastructure");
        ImGui::End();
        return;
    }
    const float unit = size.icon / 50;
    const float bandBottom = std::floor(bottom - 3 * unit);
    const float bandTop = std::floor(bandBottom - 74 * unit);
    const float iconTop = std::floor(bandTop + 6 * unit);
    construction::Category category;
    float anchorLeft = 0, anchorRight = 0;
    const auto groupArt = prefs.paper ? live_ui::stockSprite(Art::shelfGroup, host, game) : live_ui::Sprite{};
    // Eligibility can call into native research checks. Refresh the shelf on a short cadence and
    // let the group picker and activation checks read current availability when opened or clicked.
    static std::vector<bool> categoryAvailable;
    static const void* previousRegistry = nullptr;
    static double nextEligibilityCheck = 0;
    const auto* registry = construction::catalogueRegistry(game);
    const auto now = ImGui::GetTime();
    if (registry != previousRegistry || categoryAvailable.size() != static_cast<std::size_t>(nativeCount) ||
        now >= nextEligibilityCheck || nextEligibilityCheck - now > .25) {
        categoryAvailable.resize(nativeCount);
        for (int i = 0; i < nativeCount; ++i) categoryAvailable[i] = construction::categoryHasAvailableTool(game, i);
        previousRegistry = registry;
        nextEligibilityCheck = now + .25;
    }
    // Redistribute spacing within the stock row width, independently of sprite size.
    constexpr std::array wideGapsAfter{7, 11, 15, 19, 25};
    constexpr float firstInset = 6.f, wideGap = 10.f;
    const float firstX = left + size.edge - stockGuiScale();
    const int wideGaps = std::lower_bound(wideGapsAfter.begin(), wideGapsAfter.end(), total) - wideGapsAfter.begin();
    const int regularGaps = total - 1 - wideGaps;
    const float spaceToRecover = firstInset + wideGap * wideGaps;
    const float spacingScale = std::min(1.f, (size.icon - 1) * regularGaps / spaceToRecover);
    const float reduction = regularGaps > 0 ? spacingScale * spaceToRecover / regularGaps : 0;
    const auto positionAt = [&](int slot) {
        const int breaks = std::upper_bound(wideGapsAfter.begin(), wideGapsAfter.end(), slot) - wideGapsAfter.begin();
        return firstX + slot * size.icon + (firstInset + wideGap * breaks) * spacingScale - reduction * (slot - breaks);
    };
    const auto leftAt = [&](int slot) { return std::floor(positionAt(slot)); };
    const auto rightAt = [&](int slot) { return std::floor(positionAt(slot) + size.icon); };
    int column = 0;
    const auto drawTile = [&](const char* label, live_ui::Sprite icon, bool selected = false, bool dimmed = false) {
        const float x = leftAt(column);
        const float right = rightAt(column++);
        const float hitRight = column < total ? std::min(right, leftAt(column)) : right;
        ImGui::SetCursorScreenPos({x, iconTop});
        return spriteButton(label, icon, {std::max(1.f, hitRight - x), size.icon}, selected, false, right - x,
                            dimmed ? "No construction tools available" : nullptr, dimmed);
    };
    for (std::size_t sectionIndex = 0; sectionIndex < sections.size(); ++sectionIndex) {
        auto& entries = sections[sectionIndex];
        if (entries.empty()) continue;
        if (prefs.compactCategoryOrder) {
            std::stable_sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
                return constructionCategoryRank(a.category.key) < constructionCategoryRank(b.category.key);
            });
        }
        const float bandLeft = leftAt(column) + unit;
        const float bandRight = rightAt(column + static_cast<int>(entries.size()) - 1) - unit;
        constructionBand(static_cast<Section>(sectionIndex), {bandLeft, bandTop},
                         bandRight - bandLeft, bandBottom - bandTop, groupArt);
        for (const auto& entry : entries) {
            ImGui::PushID(entry.index);
            const auto& current = entry.category;
            const auto clicked = drawTile(current.name, live_ui::managedSprite(host, current.texture),
                                          shelf.category == entry.index, !categoryAvailable[entry.index]);
            if (!clicked && tutorial.category == entry.index && shelf.category != entry.index && categoryAvailable[entry.index])
                live_ui::drawTutorialConstructionCue(live_ui::TutorialConstructionCue::Category);
            if (clicked) {
                const bool close = shelf.category == entry.index;
                shelf = {};
                if (!close) shelf.category = entry.index;
            }
            if (shelf.category == entry.index) {
                category = current;
                anchorLeft = ImGui::GetItemRectMin().x;
                anchorRight = ImGui::GetItemRectMax().x;
            }
            ImGui::PopID();
        }
    }
    ImGui::BeginDisabled(!hasDemolish || !demolish.available);
    if (drawTile("Demolish", live_ui::managedSprite(host, demolish.texture)))
        command.construction = ShelfAction::Demolish;
    ImGui::EndDisabled();
    if (drawTile(autoHide ? "Pin construction shelf" : "Hide construction shelf",
                 gameSprite(game, autoHide ? 0xbd60 : 0xbd68)))
        command.toggleShelf = true;
    if (ImGui::BeginPopupContextWindow("Construction catalogues")) {
        if (ImGui::Selectable("Buildings catalogue")) leftApp = &buildingsApp;
        if (ImGui::Selectable("Infrastructure catalogue")) leftApp = &infrastructureApp;
        if (active.key[0] && ImGui::Selectable("Cancel tool")) command.construction = ShelfAction::Cancel;
        ImGui::EndPopup();
    }
    ImGui::End();
    if (shelf.category < 0 || anchorRight <= anchorLeft) return;
    constructionPickers(game, command, category, active, tutorial, area, std::min(size.width, px(690)),
                        anchorLeft, anchorRight, onTop ? bottom + px(2) : top - px(2), onTop);
}

bool constructionOption(void* game, const char* label, std::size_t texture, bool checked, float scale,
                        bool disabled = false, const char* detail = nullptr)
{
    ImGui::BeginDisabled(disabled);
    const bool clicked = ImGui::InvisibleButton(label, {69 * scale, 44 * scale}, ImGuiButtonFlags_EnableNav);
    review::nameItem(label);
    const auto origin = ImGui::GetItemRectMin();
    const auto icon = gameSprite(game, texture);
    const auto mark = gameSprite(game, checked ? 0xb4c0 : 0xb4c8);
    const ImVec4 tint = ImGui::IsItemHovered() ? ImVec4{1, .80f, .61f, 1.f} : ImVec4{1, 1, 1, 1};
    auto* draw = ImGui::GetWindowDrawList();
    if (icon.image) draw->AddImage(icon.image, {origin.x, origin.y + 2 * scale},
        {origin.x + 39 * scale, origin.y + 41 * scale}, icon.min, icon.max, ImGui::GetColorU32(tint));
    if (mark.image) draw->AddImage(mark.image, {origin.x + 42 * scale, origin.y + 10 * scale},
        {origin.x + 65 * scale, origin.y + 33 * scale}, mark.min, mark.max, ImGui::GetColorU32(tint));
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (detail) live_ui::tooltip("%s\n%s", label, detail);
        else live_ui::tooltip("%s", label);
    }
    return clicked;
}

float constructionSideScale(ImVec2 area)
{
    return std::min(stockGuiScale(), std::min(area.x / 550, area.y / 560));
}

void constructionSideControls(void* game, Command& command, ImVec2 area, const construction::Tool& active,
                              float minimapTop)
{
    const float scale = constructionSideScale(area);
    const float right = area.x - 12 * scale;
    const float viewWidth = 334 * scale;
    const float viewBottom = std::min(area.y - 115 * scale, minimapTop - 15 * scale);
    const float viewTop = viewBottom - 50 * scale;
    const float fundingWidth = 344 * scale;
    const float fundingTop = viewTop - 70 * scale;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    sheet("Construction view options", nullptr, {right - viewWidth, viewTop}, {viewWidth, 50 * scale},
          Art::shelfArea, game);
    constexpr struct { construction::ViewOption id; const char* name; std::size_t art; } views[]{
        {construction::ViewOption::Wireframe, "Terrain wireframe", 0xaf20},
        {construction::ViewOption::Contours, "Topographic contours", 0xaf10},
        {construction::ViewOption::Underground, "Underground view", 0xaf28},
        {construction::ViewOption::Snap, "Snap to nearby connections", 0xaf18},
    };
    for (std::size_t i = 0; i < std::size(views); ++i) {
        ImGui::SetCursorPos({(8 + i * 80) * scale, 3 * scale});
        const auto& option = views[i];
        if (constructionOption(game, option.name, option.art, construction::viewOption(game, option.id), scale))
            command.viewOption = option.id;
    }
    ImGui::End();

    const auto funding = construction::fundingState(game);
    if (funding.valid) {
        sheet("Construction funding", nullptr, {right - fundingWidth, fundingTop}, {fundingWidth, 55 * scale},
              Art::shelfArea, game);
        constexpr struct { construction::FundingMode mode; const char* label; std::size_t art; } modes[]{
            {construction::FundingMode::Rubles, "Auto-build in rubles", 0xaef0},
            {construction::FundingMode::Dollars, "Auto-build in dollars", 0xaee8},
            {construction::FundingMode::Planning, "Planning", 0xbd50},
        };
        for (std::size_t i = 0; i < std::size(modes); ++i) {
            const auto& mode = modes[i];
            const auto* detail = funding.realistic && mode.mode != construction::FundingMode::Planning
                ? "Auto-build is unavailable in Realistic mode.\nUse construction offices to build planned projects." : nullptr;
            ImGui::SetCursorPos({(5 + i * 80) * scale, 3 * scale});
            if (constructionOption(game, mode.label, mode.art, funding.mode == mode.mode, scale, funding.fixed, detail)) {
                command.funding = static_cast<int>(funding.mode == mode.mode ? construction::FundingMode::Planning : mode.mode);
            }
        }
        ImGui::SetCursorPos({(344 - 34) * scale, 23 * scale});
        if (spriteButton("Construction options", gameSprite(game, 0xb500), {28 * scale, 28 * scale}))
            ImGui::OpenPopup("Construction options");
        if (ImGui::BeginPopup("Construction options")) {
            if (ImGui::Selectable("Buildings catalogue")) leftApp = &buildingsApp;
            if (ImGui::Selectable("Infrastructure catalogue")) leftApp = &infrastructureApp;
            if (ImGui::Selectable("Start planned infrastructure")) command.startPlannedInfrastructure = true;
            if (active.key[0] && ImGui::Selectable("Cancel tool")) command.construction = ShelfAction::Cancel;
            ImGui::EndPopup();
        }
        ImGui::End();

        constexpr const char* terminals[]{"Western air customs", "Soviet air customs", "Space customs"};
        constexpr std::size_t terminalArt[]{0xb1b0, 0xb1b8, 0xb1c0};
        const float side = 76 * scale;
        const float width = 3 * side + 12 * scale;
        bool any = false;
        for (int i = 0; i < 3; ++i) any |= construction::borderShortcutAvailable(game, i);
        if (any) {
            ImGui::SetNextWindowPos({right - width, fundingTop - side - 16 * scale});
            ImGui::SetNextWindowSize({width, side});
            ImGui::Begin("Construction customs shortcuts", nullptr, fixed | ImGuiWindowFlags_NoBackground);
            float x = width - side;
            for (int i = 0; i < 3; ++i) {
                if (!construction::borderShortcutAvailable(game, i)) continue;
                ImGui::SetCursorPos({x, 0});
                if (spriteButton(terminals[i], gameSprite(game, terminalArt[i]), {side, side}))
                    command.borderShortcut = i;
                x -= side + 14 * scale;
            }
            ImGui::End();
        }
    }
    ImGui::PopStyleVar();
}

void placementMessage(const char* text, const void* texture, ImVec4 color)
{
    const auto icon = live_ui::managedSprite(host, texture);
    if (icon.image) {
        ImGui::Image(icon.image, {px(24), px(24)}, icon.min, icon.max);
        ImGui::SameLine();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

void placementStatus(construction::PlacementStatus status, const std::string& reason, const void* icon,
                     const char* idle, const char* ready)
{
    using Status = construction::PlacementStatus;
    switch (status) {
    case Status::Unknown:
        ImGui::TextDisabled("%s", idle);
        break;
    case Status::Valid:
        placementMessage(ready, nullptr, {.23f, .36f, .16f, 1});
        break;
    case Status::NeedsFlattening:
        placementMessage(reason.empty() ? "Terrain needs leveling" : reason.c_str(), icon, {.52f, .32f, .09f, 1});
        break;
    case Status::Blocked:
        placementMessage(reason.empty() ? "Can't build here" : reason.c_str(), icon, {.61f, .13f, .10f, 1});
        break;
    }
}

void placementMaterials(const std::vector<construction::PlacementMaterial>& materials, float workdays)
{
    if (workdays > 0) ImGui::Text("Workdays  %.1f", double(workdays));
    if (materials.empty()) return;
    ImGui::SeparatorText("Needed resources");
    if (!ImGui::BeginTable("Placement materials", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) return;
    ImGui::TableSetupColumn("Resource", ImGuiTableColumnFlags_WidthStretch, 2);
    ImGui::TableSetupColumn("Quantity", ImGuiTableColumnFlags_WidthStretch, 1);
    for (const auto& item : materials) {
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(item.name.c_str());
        ImGui::TableNextColumn();
        ImGui::Text("%.2f%s", double(item.quantity), item.measuredInTonnes ? " t" : "");
    }
    ImGui::EndTable();
}

void placementSourcing(void* game, Command& command, construction::PlacementOptions options)
{
    using Source = construction::PlacementSource;
    bool changed = false;
    if (options.autoSearchAvailable)
        changed = live_ui::stockCheckbox(host, game, "Auto-search", &options.autoSearch);
    if (options.source != Source::None) {
        const auto* title = options.source == Source::Citizens ? "Get citizens" :
                            options.source == Source::Goods ? "Auto-purchase goods" : "Auto-purchase resources";
        ImGui::BeginDisabled(options.locked);
        changed |= live_ui::stockCheckbox(host, game, title, &options.enabled);
        ImGui::EndDisabled();
        if (options.locked && options.source != Source::Citizens && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            live_ui::tooltip("Automatic purchases are unavailable in Realistic mode.");
        if (options.enabled && !options.locked) {
            constexpr const char* sources[]{"Rubles", "Dollars", "Existing residents"};
            const auto selected = options.sourceIndex;
            if (live_ui::beginCombo("Source", sources[selected])) {
                for (int i = 0; i < 3; ++i) {
                    if (!(options.sourceMask & (1u << i))) continue;
                    if (ImGui::Selectable(sources[i], i == selected)) {
                        options.sourceIndex = i;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            changed |= ImGui::SliderInt(options.source == Source::Citizens ? "Initial occupancy" : "Stock level",
                                        &options.minimum, 10, 99, "%d%%", ImGuiSliderFlags_AlwaysClamp);
        }
    }
    if (changed) command.placementOptions = options;
}

void placementPanel(void* game, Command& command, ImVec2 area, const construction::Tool& active,
                    const construction::BuildingPlacement* building, const construction::InfrastructurePlacement* network,
                    bool topShelf)
{
    const auto& materials = building ? building->materials : network->materials;
    const auto funding = building ? building->funding : network->funding;
    const bool ready = building ? building->summaryAvailable : network->summaryAvailable;
    const bool costAvailable = building ? building->costAvailable : network->costAvailable;
    const float cost = building ? building->estimatedCost : network->estimatedCost;
    const auto workdays = building ? building->workdays : network->workdays;
    const auto& name = building ? building->name : network->name;
    const auto& reason = building ? building->reason : network->reason;
    const auto status = building ? building->status : network->status;
    const auto* icon = building ? building->errorTexture : network->errorTexture;
    const auto sourcing = building ? construction::placementOptions(game) : construction::PlacementOptions{};
    const float sourcingHeight = (sourcing.autoSearchAvailable ? px(32) : 0) +
        (sourcing.source == construction::PlacementSource::None ? 0 : sourcing.enabled && !sourcing.locked ? px(90) : px(32));
    const auto& notice = building ? building->connectionNotice : network->notice;
    const float width = std::min(px(375), area.x - px(84));
    const int shelfTiles = construction::categoryCount(game) + 2;
    const float shelfHeight = prefs.toolbar && shelfExpanded && !topShelf ? constructionShelfSize(game, area, shelfTiles).height : 0;
    const float bottom = area.y - px(12) - shelfHeight;
    const float rows = std::min<size_t>(materials.size(), 12) * ImGui::GetTextLineHeightWithSpacing();
    float height = std::min(bottom - px(62), rows + sourcingHeight + px(158 + (materials.empty() ? 0 : 32) +
        (network && ready ? 47 : 0) + (network && network->heightAdjustable ? 52 : 0) +
        (!notice.empty() ? 32 : 0) + (workdays > 0 ? 20 : 0) + (prefs.toolbar ? 0 : 30)));
    const float top = bottom - height;
    const float sideControls = prefs.toolbar ? 370 * constructionSideScale(area) : 0;
    const float left = railWidth() + px(12);
    const float right = std::max(left, area.x - sideControls - width - px(12));
    const auto mouse = ImGui::GetIO().MousePos;
    const bool dragging = network && network->dragging;
    const bool overPreview = dragging && mouse.x >= right && mouse.y >= top && mouse.y <= bottom;
    ImVec2 pos{overPreview ? left : right, top};
    ImVec2 tutorialTarget;
    if (live_ui::readTutorialMapTarget(host, game, area, tutorialTarget)) {
        const float gap = ImGui::GetFontSize();
        const auto coversTarget = [&](float x) {
            return tutorialTarget.x >= x - gap && tutorialTarget.x <= x + width + gap &&
                   tutorialTarget.y >= pos.y - gap && tutorialTarget.y <= pos.y + height + gap;
        };
        if (coversTarget(pos.x)) {
            const float alternate = overPreview ? right : left;
            if (!coversTarget(alternate)) {
                pos.x = alternate;
            } else {
                // Narrow views have room above or below the target even when the horizontal lanes overlap.
                const float headerBottom = std::max(topBarHeight(area.x) + px(56), command.constructionTopInset);
                const float above = tutorialTarget.y - gap - headerBottom;
                const float below = bottom - tutorialTarget.y - gap;
                height = std::min(height, std::max(above, below));
                if (height < px(46)) return;
                pos.y = above >= below ? tutorialTarget.y - gap - height : tutorialTarget.y + gap;
            }
        }
    }
    auto flags = ImGuiWindowFlags_NoFocusOnAppearing | (dragging ? ImGuiWindowFlags_NoInputs : 0);
    sheet("Placement preview", "Construction preview", pos, {width, height}, Art::appPaper, game,
          flags);
    const auto panelCorner = ImGui::GetWindowPos();
    const auto panelSize = ImGui::GetWindowSize();
    review::nameDisplayRegion("Placement preview", "Preview area", panelCorner,
                              {panelCorner.x + panelSize.x, panelCorner.y + panelSize.y});
    const auto artwork = live_ui::managedSprite(host, active.texture);
    if (artwork.image) {
        ImGui::Image(artwork.image, {px(29), px(29)}, artwork.min, artwork.max);
        live_ui::drawSpriteOverlay(live_ui::buildingBadgeSprite(host, game, active.badge),
                                   ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        ImGui::SameLine();
    }
    ImGui::PushFont(live_ui::headingFont(), 18);
    ImGui::TextWrapped("%s", active.name[0] ? active.name : name.c_str());
    ImGui::PopFont();
    placementStatus(status, reason, icon, building ? "Move the preview over the map" : "Drag on the map to set the route",
                    building ? "Ready to place" : "Route is clear");
    if (!notice.empty())
        placementMessage(notice.c_str(), building ? building->connectionTexture : nullptr, {.52f, .32f, .09f, 1});
    if (network && network->heightAdjustable) {
        ImGui::Text("Height offset  %+.1f m", double(network->heightOffsetMeters));
        ImGui::TextWrapped("%s", network->heightControls.c_str());
    }
    if (network && ready) {
        ImGui::Text("Length  %.1f m", double(network->lengthMeters));
        if (network->elevationChangeMeters != 0)
            ImGui::Text("Elevation  %+.1f m   Grade  %+.1f%%", double(network->elevationChangeMeters),
                        double(network->gradePercent));
    }
    if (costAvailable) ImGui::Text("Estimated cost  %.2f %s", double(cost),
                                   funding == construction::FundingMode::Rubles ? "RUB" : "USD");
    else if (funding == construction::FundingMode::Planning) ImGui::TextDisabled("Planning mode");
    placementSourcing(game, command, sourcing);
    if (ready) placementMaterials(materials, workdays);
    if (!prefs.toolbar && ImGui::Button("Cancel tool")) command.construction = ShelfAction::Cancel;
    ImGui::End();
}

void inspectObject(void* game, const live_ui::ObjectWindow& object, InspectorLayout& layout,
                   InspectorCommand& command, ImVec2 area, bool focus)
{
    const bool line = object.kind == live_ui::ObjectKind::Line;
    const bool intersection = object.kind == live_ui::ObjectKind::Intersection;
    const bool zone = object.kind == live_ui::ObjectKind::RoadZone;
    const bool rename = object.kind == live_ui::ObjectKind::Vehicle ||
                        object.kind == live_ui::ObjectKind::City || line;
    const bool catalogue = object.kind == live_ui::ObjectKind::VehiclePurchase ||
                           object.kind == live_ui::ObjectKind::VehicleLoadFilter ||
                           object.kind == live_ui::ObjectKind::VehicleProduction ||
                           object.kind == live_ui::ObjectKind::SiteOffices;
    const bool signals = intersection && live_ui::traffic::signalControlsVisible(host, object.window);
    const float width = std::min(px(line || catalogue ? 560 : intersection ? 500 : zone ? 360 : 440),
                                 std::max(px(150), area.x - px(84)));
    const float preferredHeight = px(line || signals || catalogue ? 580 : intersection ? 410 : zone ? 275 : 440);
    const float height = object.minimized ? px(37) : std::min(preferredHeight, area.y - px(215));
    const char* panel = line ? "Line editor" : intersection ? "Intersection editor" : zone ? "Road sign zone" : "Object inspector";
    beginInspector(game, layout, command, area, panel,
                   object.title.c_str(), {width, height},
                   object.pinned, object.minimized, false, rename, focus);
    if (!object.minimized) {
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 0.f);
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, px(7));
        if (ImGui::BeginChild("##object inspector body", {}, ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground)) {
            live_ui::drawObjectWindow(host, game, object, layout.odometer, layout.roadZone,
                                      layout.window == activeInspectorWindow, prefs.buildingDebug);
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
    }
    endInspector();
}

std::vector<Inspector> readInspectors(void* game, const std::vector<const void*>& windows)
{
    std::vector<Inspector> panels;
    panels.reserve(windows.size());
    for (const auto* window : windows) {
        auto building = native::buildingInfo(game, window);
        if (building.valid) panels.push_back({std::move(building), {}});
        else if (auto object = live_ui::objectWindow(host, game, window); object.window)
            panels.push_back({{}, std::move(object)});
    }
    return panels;
}

void drawInspectors(void* game, const std::vector<Inspector>& panels, Command& command, ImVec2 area)
{
    inspectorLayouts.erase(std::remove_if(inspectorLayouts.begin(), inspectorLayouts.end(), [&](const auto& layout) {
        return std::none_of(panels.begin(), panels.end(), [&](const auto& panel) {
            return layout.window == panel.window() && layout.target == panel.target();
        });
    }), inspectorLayouts.end());

    const auto* front = panels.empty() ? nullptr : panels.front().window();
    const auto* focus = front != activeInspectorWindow ? front : nullptr;
    activeInspectorWindow = front;
    for (auto it = panels.rbegin(); it != panels.rend(); ++it) {
        const auto* window = it->window();
        auto found = std::find_if(inspectorLayouts.begin(), inspectorLayouts.end(), [window](const auto& layout) {
            return layout.window == window;
        });
        if (found == inspectorLayouts.end()) {
            int slot = 0;
            while (std::any_of(inspectorLayouts.begin(), inspectorLayouts.end(), [slot](const auto& layout) {
                return layout.slot == slot;
            })) ++slot;
            inspectorLayouts.push_back({window, it->target(), slot, ++inspectorSerial, {}});
            found = std::prev(inspectorLayouts.end());
        }
        InspectorCommand action;
        action.window = window;
        if (it->building.valid) {
            buildingUi(game, it->building, *found, action, area, focus == window);
        } else {
            inspectObject(game, it->object, *found, action, area, focus == window);
        }
        found->fresh = false;
        if (action.pending()) command.inspector = action;
    }
}

Command worldUi(void* game, const native::WorldInfo& info, const std::vector<Inspector>& inspectors,
                bool systemOpen, const construction::Tool& active, const construction::BuildingPlacement* build,
                const construction::InfrastructurePlacement* network, bool escapedPlacement, bool escapeTapped)
{
    Command command;
    const auto area = ImGui::GetIO().DisplaySize;
    hudTop(game, info, command, area);
    leftRail(game, command, area, systemOpen);
    sidebarWindow(game, command, area, systemOpen);
    if (!inspectors.empty()) drawInspectors(game, inspectors, command, area);
    const bool topShelf = prefs.toolbar && native::shelfOnTop(host, game);
    if (prefs.toolbar) constructionShelf(game, command, area, active, topShelf);
    if (build || network) placementPanel(game, command, area, active, build, network, topShelf);
    const bool editingCapture = leftApp && leftApp->draw == live_ui::drawTimeLapse && live_ui::capturesTextInput();
    const bool escape = !escapedPlacement && escapeTapped && !editingCapture &&
                        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    const bool hasTool = active.key[0] != '\0';
    const bool helpClosed = live_ui::drawHelpArticles(host, game, escape);
    const bool guideOpen = live_ui::drawConstructionGuide(host, game, escape && !helpClosed && !hasTool);
    if (const auto link = live_ui::takeHelpSidebarLink(); !link.empty()) {
        if (link == "building") leftApp = &buildingsApp;
        else if (link == "infrastructure") leftApp = &infrastructureApp;
        else if (const auto* app = sidebarApp(link.c_str(), live_ui::terrainEditorActive(host, game))) leftApp = app;
        else std::snprintf(command.sidebar, sizeof command.sidebar, "%s", link.c_str());
    }
    int category, group, tool;
    live_ui::takeConstructionGuideLink(category, group, tool);
    live_ui::takeResearchUnlockLink(game, category, group, tool);
    if (prefs.toolbar && category >= 0) {
        shelf = {};
        shelf.category = category;
        shelf.guideGroup = group;
        shelf.guideTool = tool;
        shelf.guideHighlightUntil = ImGui::GetTime() + 4.;
        shelf.scrollToGuide = group >= 0;
        construction::Group entry;
        if (tool >= 0 && construction::readGroup(game, category, group, entry) && entry.toolCount > 1)
            shelf.group = group;
    }
    if (escape && !helpClosed && (!guideOpen || hasTool)) {
        if (active.key[0]) command.construction = ShelfAction::Cancel;
        else if (shelf.group >= 0) shelf.group = -1;
        else if (shelf.category >= 0) shelf = {};
        else if (systemOpen) command.closeSystem = true;
        else if (leftApp) leftApp = nullptr;
        else if (!inspectors.empty()) {
            command.inspector.window = native::frontWindow(game);
            command.inspector.close = true;
        }
        else std::snprintf(command.sidebar, sizeof command.sidebar, "system");
    }
    return command;
}

void handleToggle()
{
    if (!live_ui::takeToggleChord('U', true, true, false, wasToggleDown)) return;
    enabled = picking || stockBuilding || stockScenarioObjectives || !enabled;
    live_ui::enableLoadingView(enabled);
    picking = false;
    stockBuilding = false;
    stockScenarioObjectives = false;
    host->log("Republic UI  %s", enabled ? "ImGui" : "stock");
}

void finishDialog(void* game, const live_ui::Dialog& dialog)
{
    const auto action = live_ui::drawDialog(host, dialog, prefs.paper);
    const bool mapPointer = dialog.kind == live_ui::DialogKind::WorldScenarioMapPointer;
    live_ui::endFrame(!mapPointer);
    if (mapPointer) construction::setUiPointerCaptured(game, live_ui::capturesMouse());
    if (action != live_ui::DialogAction::None) live_ui::discardClick(host);
    if (live_ui::applyDialog(host, game, dialog, action) && action != live_ui::DialogAction::None)
        host->log("Republic UI  dialog %d action %d accepted", int(dialog.kind), int(action));
}

int progressionUi(const live_ui::ProgressionMenu& menu)
{
    const auto area = ImGui::GetIO().DisplaySize;
    const float height = std::min(area.y - px(150), px(menu.credits.empty() ? 81 + menu.rows.size() * 43 : 560));
    const float width = std::min(area.x - px(24), px(600));
    const float logoWidth = std::min(px(320), area.x - px(32));
    const float top = (area.y - height) / 2 + px(42);
    drawTitleArtwork(area, (area.x - logoWidth) / 2, px(16), logoWidth);
    sheet("Progression menu", menu.title.c_str(), {(area.x - width) / 2, top}, {width, height}, Art::savePaper);
    if (!menu.credits.empty()) live_ui::drawProgressionCredits(menu);
    int action = -1;
    for (const auto& row : menu.rows) {
        ImGui::PushID(row.index);
        ImGui::BeginDisabled(row.disabled);
        if (rowButton(row.label.c_str(), live_ui::managedSprite(host, row.icon), -1, px(34))) action = row.index;
        if (!row.tooltip.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
            live_ui::tooltip("%s", row.tooltip.c_str());
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) action = menu.rows.back().index;
    ImGui::End();
    return action;
}

void titleSheet(const char* window, const char* title, float width, float height)
{
    const auto area = ImGui::GetIO().DisplaySize;
    width = std::min(area.x - px(24), px(width));
    height = std::min(area.y - px(122), px(height));
    const float top = (area.y - height) / 2 + px(42);
    const float logoWidth = std::min(px(300), std::max(px(100), (top - px(12)) * 3));
    drawTitleArtwork(area, (area.x - logoWidth) / 2, px(10), logoWidth);
    sheet(window, title, {(area.x - width) / 2, top}, {width, height}, Art::savePaper);
}

void titleFrame(void* game)
{
    pollPreferences();
    handleToggle();
    ui_profile::Frame timing("title", enabled);
    leftApp = nullptr;
    adoptedScenarioObjectives = false;
    stockScenarioObjectives = false;
    activeInspectorWindow = nullptr;
    inspectorLayouts.clear();
    shelf = {};
    const auto dialog = enabled ? live_ui::readTitleDialog(host, game) : live_ui::Dialog{};
    const bool terrain = enabled && native::terrainBrowser(game);
    const bool browser = terrain || (enabled && native::saveBrowser(game));
    const auto workshop = enabled && !dialog && !browser ? live_ui::readWorkshopPage(host, game) : live_ui::WorkshopPage{};
    const auto workshopUpload = enabled && !dialog && !browser && !workshop ? live_ui::readWorkshopUpload(host, game)
                                                                            : live_ui::WorkshopUploadPage{};
    const auto progression = enabled && !dialog && !browser && !workshop && !workshopUpload
        ? live_ui::readProgressionMenu(host, game) : live_ui::ProgressionMenu{};
    const auto settings = enabled && !dialog && !browser && !workshop && !workshopUpload && !progression
        ? live_ui::readTitleSettings(host, game) : live_ui::TitleSettingsPage::None;
    const auto maps = enabled && !dialog && !browser && !workshop && !workshopUpload && !progression &&
                      settings == live_ui::TitleSettingsPage::None ? live_ui::readCustomMaps(host, game)
                                                                   : live_ui::CustomMapPage{};
    const auto setup = enabled && !dialog && !browser && !workshop && !workshopUpload && !progression && !maps &&
                       settings == live_ui::TitleSettingsPage::None ? live_ui::readNewGameSetup(host, game)
                                                                    : live_ui::NewGameSetup{};
    if (!browser && !dialog) selectedSave = -1;
    if (!enabled || (!dialog && !browser && !workshop && !workshopUpload && !progression && !maps && !setup &&
                     settings == live_ui::TitleSettingsPage::None && !native::titleRoot(game)) ||
        !live_ui::beginFrame(host, prefs.scale)) {
        live_ui::releaseInput();
        stockTitle(game);
        return;
    }
    timing.replacement();
    skin();
    if (dialog) {
        const auto area = ImGui::GetIO().DisplaySize;
        const float width = std::min(area.x - px(36), px(975));
        drawTitleArtwork(area, (area.x - width) / 2, px(16), width);
        finishDialog(game, dialog);
        return;
    }
    if (workshop) {
        titleSheet("Workshop browser", workshop.title.c_str(), 940, 530);
        const auto action = live_ui::drawWorkshopPage(host, workshop);
        ImGui::End();
        live_ui::endFrame();
        if (action != live_ui::WorkshopAction::None) {
            live_ui::discardClick(host);
            live_ui::applyWorkshopAction(host, game, workshop, action);
        }
        return;
    }
    if (workshopUpload) {
        titleSheet("Workshop item editor", workshopUpload.title.c_str(), 940, 560);
        const auto action = live_ui::drawWorkshopUpload(host, game, workshopUpload);
        ImGui::End();
        live_ui::endFrame();
        if (action != live_ui::WorkshopUploadAction::None) {
            live_ui::discardClick(host);
            live_ui::applyWorkshopUpload(host, game, workshopUpload, action);
        }
        return;
    }
    if (progression) {
        const int action = progressionUi(progression);
        live_ui::endFrame();
        if (action >= 0) {
            live_ui::discardClick(host);
            const bool activated = live_ui::activateProgressionRow(host, game, progression, action);
            host->log("Republic UI  progression row %d %s", action, activated ? "accepted" : "unavailable");
        }
        return;
    }
    if (settings != live_ui::TitleSettingsPage::None) {
        const auto title = live_ui::titleSettingsHeading(host, settings);
        titleSheet("Game settings", title.c_str(), 620, settings == live_ui::TitleSettingsPage::Menu ? 300 : 560);
        const auto action = live_ui::drawTitleSettings(host, game, settings);
        ImGui::End();
        live_ui::endFrame();
        if (action != live_ui::TitleSettingsAction::None) {
            live_ui::discardClick(host);
            live_ui::applyTitleSettings(host, game, settings, action);
        }
        return;
    }
    if (maps) {
        titleSheet("Custom maps", maps.title.c_str(), 980, 540);
        const auto action = live_ui::drawCustomMaps(host, maps);
        ImGui::End();
        live_ui::endFrame();
        if (action.action != live_ui::CustomMapCommand::Action::None) {
            live_ui::discardClick(host);
            live_ui::applyCustomMapAction(host, game, maps, action);
        }
        return;
    }
    if (setup) {
        titleSheet("New republic setup", setup.title.c_str(), 720, setup.random ? 570 : 680);
        const auto action = live_ui::drawNewGameSetup(host, game, setup);
        ImGui::End();
        live_ui::endFrame();
        if (action != live_ui::NewGameSetupAction::None) {
            live_ui::discardClick(host);
            live_ui::applyNewGameSetup(host, game, setup, action);
        }
        return;
    }
    const auto command = browser ? saveUi(game, terrain) : titleUi(game);
    live_ui::endFrame();
    auto& rendered = browser ? renderedSaveBrowser : renderedTitle;
    if (!rendered) {
        rendered = true;
        host->log(browser ? "Republic UI  rendered ImGui save browser" : "Republic UI  rendered ImGui title frame");
    }
    if (command.leave) {
        enabled = false;
        live_ui::enableLoadingView(false);
    }
    if (command.title >= 0) {
        live_ui::discardClick(host);
        const auto action = static_cast<native::TitleAction>(command.title);
        host->log("Republic UI  title action %d %s", command.title, native::openTitle(game, action) ? "accepted" : "unavailable");
    }
    if (command.leaveSaves || command.loadSave >= 0 || command.deleteSave >= 0 || command.newTerrain >= 0) {
        live_ui::discardClick(host);
        if (command.leaveSaves) native::leaveSaveBrowser(game);
        else if (command.newTerrain >= 0) {
            host->log("Republic UI  terrain preset %d %s", command.newTerrain,
                      native::requestNewTerrain(game, command.newTerrain) ? "accepted" : "unavailable");
        }
        else if (command.loadSave >= 0) {
            host->log("Republic UI  load save %d %s", command.loadSave,
                      native::requestLoadSave(game, command.loadSave) ? "accepted" : "unavailable");
        } else {
            native::requestDeleteSave(game, command.deleteSave);
        }
    }
}

void stockWithVisibility(void* game, unsigned char show, bool retainConstructionTool = false)
{
    auto* bytes = static_cast<unsigned char*>(game);
    auto& visible = bytes[0xffc];
    const auto previous = visible;
    auto*& tool = *reinterpret_cast<void**>(bytes + 0xd4c8);
    auto* previousTool = retainConstructionTool ? tool : nullptr;
    visible = show;
    stockWorld(game);
    // This stock branch discards the placement pointer. Map input is processed separately.
    if (previousTool && !visible && !tool) tool = previousTool;
    if (!show && !visible) {
        live_ui::advanceScenarioUi(host, game);
        live_ui::advanceNotificationTray(host, game);
        if (previous) live_ui::pollScreenshotBinding(host, game);
    }
    visible = previous;
}

void worldFrame(void* game)
{
    pollPreferences();
    handleToggle();
    ui_profile::Frame timing("world", enabled, game);
    static bool escapeWasDown = false;
    const bool escapeTapped = live_ui::takeToggle(VK_ESCAPE, escapeWasDown);
    static bool toolWasActive = false;
    static bool escapedPlacement = false;
    const bool placement = construction::placementActive(game);
    if (!(GetAsyncKeyState(VK_ESCAPE) & 0x8000)) escapedPlacement = false;
    else if (toolWasActive && !placement) escapedPlacement = true;
    toolWasActive = placement;
    if (!enabled || cleanBuilding) {
        const bool cleanup = cleanBuilding;
        cleanBuilding = false;
        live_ui::renderBuildingPreview(host, game);
        live_ui::releaseInput();
        if (cleanup) stockWithVisibility(game, 1);
        else stockWorld(game);
        return;
    }
    construction::Tool active{};
    if (placement) construction::readActiveTool(game, active);
    construction::BuildingPlacement build;
    const bool buildingTool = active.building && construction::readBuildingPlacement(host, game, build);
    const bool networkTool = !buildingTool && active.key[0] && construction::infrastructurePlacementActive(host, game);
    const bool linePicking = live_ui::lineMapToolActive(host, game);
    const bool vehiclePicking = live_ui::vehicleMapToolActive(host, game);
    const bool copyingWaste = std::strcmp(active.key, "building_copy_transfer") == 0 ||
                              std::strcmp(active.key, "building_copy_waste") == 0;
    const bool relocating = std::strcmp(active.key, "worker_relocate") == 0 ||
                            std::strcmp(active.key, "worker_relocate_educated") == 0 ||
                            std::strcmp(active.key, "worker_relocate_inmate") == 0;
    const bool buildingTargetPick = std::strcmp(active.key, "building_distribution") == 0 ||
                                    std::strcmp(active.key, "firestation_addfire") == 0 ||
                                    std::strcmp(active.key, "building_addsource") == 0 ||
                                    std::strcmp(active.key, "building_copysource") == 0 ||
                                    std::strcmp(active.key, "building_copyweights") == 0 ||
                                    std::strcmp(active.key, "building_addconstruction") == 0 ||
                                    std::strcmp(active.key, "building_adddemolition") == 0 ||
                                    std::strcmp(active.key, "building_copyconstruction") == 0 ||
                                    std::strcmp(active.key, "building_addfield") == 0 ||
                                    std::strcmp(active.key, "building_addstation") == 0 ||
                                    std::strcmp(active.key, "building_addstation_dist") == 0 ||
                                    std::strcmp(active.key, "building_copy_dist") == 0;
    const bool destinationPicking = copyingWaste || relocating || buildingTargetPick;
    const bool editingIntersection = live_ui::traffic::mapToolActive(host, game);
    const bool measuring = std::strcmp(active.key, "measurement") == 0;
    const bool assignCo = std::strcmp(active.key, "assign_co") == 0;
    const bool retainTool = buildingTool || networkTool || active.simplePlacement || linePicking || vehiclePicking ||
                            destinationPicking || editingIntersection || measuring || assignCo;
    const auto world = native::worldInfo(game, retainTool);
    const bool hadScenarioObjectives = adoptedScenarioObjectives;
    const bool scenarioObjectives = syncScenarioObjectives(game);
    const auto dialog = world.valid && !stockBuilding ? live_ui::readWorldDialog(host, game) : live_ui::Dialog{};
    if (dialog && live_ui::beginFrame(host, prefs.scale)) {
        timing.replacement();
        const bool blockWorldInput = dialog.kind != live_ui::DialogKind::WorldScenarioMapPointer || live_ui::capturesMouse();
        if (blockWorldInput) live_ui::discardClick(host);
        construction::setUiPointerCaptured(game, blockWorldInput);
        stockWithVisibility(game, 0, true);
        syncScenarioObjectives(game);
        skin();
        const bool keepInspectors = dialog.kind == live_ui::DialogKind::WorldAutosaveProgress ||
                                    dialog.kind == live_ui::DialogKind::WorldSaveProgress ||
                                    dialog.kind == live_ui::DialogKind::WorldSaveResult ||
                                    dialog.kind == live_ui::DialogKind::WorldNotificationDetail ||
                                    dialog.kind == live_ui::DialogKind::WorldRailCoupling ||
                                    dialog.kind == live_ui::DialogKind::WorldSellVehicle ||
                                    dialog.kind == live_ui::DialogKind::WorldRenameObject ||
                                    dialog.kind == live_ui::DialogKind::WorldDiscardChanges;
        const auto inspectors = keepInspectors && !retainTool
            ? readInspectors(game, native::inspectorWindows(game)) : std::vector<Inspector>{};
        ImGui::BeginDisabled();
        const auto backdrop = worldUi(game, world, inspectors, false, {}, nullptr, nullptr, true, false);
        ImGui::EndDisabled();
        const auto area = ImGui::GetIO().DisplaySize;
        live_ui::drawScenarioRequirementTally(host, game, std::max(topBarHeight(area.x), backdrop.constructionTopInset), prefs.paper);
        finishDialog(game, dialog);
        return;
    }
    const auto settings = world.valid && !world.nativeModalOpen && !retainTool && !stockBuilding && !picking
        ? live_ui::readWorldSettings(host, game) : live_ui::TitleSettingsPage::None;
    if (settings != live_ui::TitleSettingsPage::None && live_ui::beginFrame(host, prefs.scale)) {
        timing.replacement();
        live_ui::discardClick(host);
        construction::setUiPointerCaptured(game, true);
        stockWithVisibility(game, 0);
        skin();
        const auto area = ImGui::GetIO().DisplaySize;
        Command disabledHud;
        ImGui::BeginDisabled();
        hudTop(game, world, disabledHud, area);
        ImGui::EndDisabled();
        const auto title = live_ui::titleSettingsHeading(host, settings);
        sheet("Republic settings", title.c_str(), {railWidth(), px(58)},
              {std::min(px(620), area.x - px(84)), std::min(px(590), area.y - px(140))}, Art::appPaper, game);
        const auto action = live_ui::drawTitleSettings(host, game, settings);
        ImGui::End();
        live_ui::endFrame(true);
        if (action != live_ui::TitleSettingsAction::None) {
            const bool applied = live_ui::applyWorldSettings(host, game, settings, action);
            host->log("Republic UI  republic settings action %d %s", int(action), applied ? "accepted" : "unavailable");
        }
        return;
    }
    const bool systemOpen = world.nativePanelOpen && native::systemMenuRoot(host, game);
    const bool officeManagement = world.valid && live_ui::constructionOfficeManagementOpen(host, game);
    const bool otherPanel = (world.nativePanelOpen && !systemOpen && !scenarioObjectives && !assignCo) || officeManagement;
    auto windows = world.valid && !otherPanel && !world.nativeModalOpen
        ? native::inspectorWindows(game) : std::vector<const void*>{};
    if (windows.empty() && !world.nativeModalOpen) stockBuilding = false;
    const bool canceledPick = picking && escapeTapped;
    if (picking && (canceledPick || (!windows.empty() && windows.front() != pickOrigin))) picking = false;
    if (!world.valid || otherPanel || world.nativeModalOpen || stockBuilding || picking ||
        !live_ui::beginFrame(host, prefs.scale)) {
        live_ui::renderBuildingPreview(host, game);
        live_ui::releaseInput();
        if (world.valid && (world.nativePanelOpen || world.nativeModalOpen || retainTool || officeManagement || stockBuilding || picking)) stockWithVisibility(game, 1);
        else stockWorld(game);
        return;
    }
    timing.replacement();
    if (live_ui::capturesMouse()) live_ui::discardClick(host);
    if (!retainTool) cleanBuilding |= native::autoCloseInspectors(game, windows);
    stockWithVisibility(game, 0, retainTool);
    const bool ownsScenarioObjectives = syncScenarioObjectives(game);
    construction::InfrastructurePlacement network;
    const bool networkPreview = networkTool && construction::readInfrastructurePlacement(host, game, network);
    live_ui::renderMapWorldLayers(host, game);
    if (assignCo) live_ui::renderAssignCoHighlights(host, game);
    skin();
    static bool previousPopup = false;
    const auto inspectors = retainTool && !linePicking && !vehiclePicking && !destinationPicking && !editingIntersection && !measuring
        ? std::vector<Inspector>{} : readInspectors(game, windows);
    if (windows.empty() && !retainTool) {
        inspectorLayouts.clear();
        activeInspectorWindow = nullptr;
    }
    live_ui::beginWasteTutorialFrame(host, game);
    const auto* measurement = live_ui::activeMeasurementWindow(host, game);
    const bool closeMeasurement = measurement && escapeTapped && !previousPopup && !canceledPick;
    const bool escapedObjectives = hadScenarioObjectives && !scenarioObjectives && !world.nativePanelOpen;
    auto command = worldUi(game, world, inspectors, systemOpen, active, buildingTool ? &build : nullptr,
                           networkPreview ? &network : nullptr, escapedPlacement || previousPopup,
                           escapeTapped && !canceledPick && !closeMeasurement && !escapedObjectives);
    if (copyingWaste) live_ui::drawWasteCopyFeedback(host, game);
    const auto area = ImGui::GetIO().DisplaySize;
    const auto minimapTop = !retainTool ? live_ui::drawWorldHudExtras(host, game) : area.y;
    live_ui::drawControlHints(host, game, area.y - (prefs.toolbar ? px(86) : px(12)));
    if (prefs.toolbar) constructionSideControls(game, command, area, active, minimapTop);
    const float headerBottom = std::max(topBarHeight(area.x), command.constructionTopInset);
    const float upperHudBottom = live_ui::drawScenarioRequirementTally(host, game, headerBottom, prefs.paper);
    std::vector<ImRect> quickToolObstacles;
    if ((command.constructionTopInset > 0 || upperHudBottom > headerBottom) && !inspectors.empty()) {
        quickToolObstacles.reserve(inspectorLayouts.size());
        for (const auto& inspector : inspectorLayouts) quickToolObstacles.push_back(inspector.bounds);
    }
    live_ui::drawQuickTools(host, game, upperHudBottom, prefs.paper,
                           quickToolObstacles.data(), quickToolObstacles.size(), railWidth());
    live_ui::drawTutorialGuide(host, game, upperHudBottom, railWidth());
    if (vehiclePicking) live_ui::drawVehicleMapFeedback(host, game);
    if (assignCo) live_ui::drawAssignCoFloating(host, game);
    activeGamePtr = game;
    for (size_t i = 0; i < worldOverlayCount; ++i) {
        const auto& overlay = worldOverlays[i];
        if (!overlay.isOpen(overlay.user)) continue;
        if (overlay.defaultWidth > 0.f || overlay.defaultHeight > 0.f) {
            ImGui::SetNextWindowSize({overlay.defaultWidth > 0.f ? px(overlay.defaultWidth) : 0.f,
                                      overlay.defaultHeight > 0.f ? px(overlay.defaultHeight) : 0.f},
                                     ImGuiCond_FirstUseEver);
        }
        bool winOpen = true;
        ImGui::PushID(overlay.id);
        if (ImGui::Begin(overlay.title, &winOpen, ImGuiWindowFlags_NoSavedSettings)) {
            int openInt = winOpen ? 1 : 0;
            overlay.draw(overlay.user, &modFrame, &openInt);
            if (!openInt) winOpen = false;
        }
        ImGui::End();
        ImGui::PopID();
    }
    if (std::strcmp(active.key, "terrain_demolish") == 0 || std::strcmp(active.key, "terrain_demolish_trees") == 0) {
        const bool trees = std::strcmp(active.key, "terrain_demolish_trees") == 0;
        ImGui::SetNextWindowPos({railWidth() + px(12), std::max(topBarHeight(area.x), upperHudBottom) + px(8)},
                                ImGuiCond_FirstUseEver);
        if (ImGui::Begin(trees ? "Demolish trees" : "Demolish tool", nullptr,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
            ImGui::TextDisabled("%s", trees ? "Drag or click to clear trees" : "Click a building or infrastructure to demolish");
            int demoSetting = 0;
            unsigned char realistic = 0;
            std::memcpy(&demoSetting, static_cast<const unsigned char*>(game) + 0x5e0, sizeof demoSetting);
            std::memcpy(&realistic, static_cast<const unsigned char*>(game) + 0x1450a, sizeof realistic);
            if (!trees && demoSetting > 1 && !realistic) {
                int rub = 0, usd = 0;
                std::memcpy(&rub, static_cast<const unsigned char*>(game) + 0xb20, sizeof rub);
                std::memcpy(&usd, static_cast<const unsigned char*>(game) + 0xb24, sizeof usd);
                int mode = rub ? 1 : usd ? 2 : 0;
                if (live_ui::radioButton("Demolition offices", &mode, 0)) {
                    int zero = 0;
                    std::memcpy(static_cast<unsigned char*>(game) + 0xb20, &zero, sizeof zero);
                    std::memcpy(static_cast<unsigned char*>(game) + 0xb24, &zero, sizeof zero);
                }
                if (live_ui::radioButton("Auto-demolish (RUB)", &mode, 1)) {
                    int one = 1, zero = 0;
                    std::memcpy(static_cast<unsigned char*>(game) + 0xb20, &one, sizeof one);
                    std::memcpy(static_cast<unsigned char*>(game) + 0xb24, &zero, sizeof zero);
                }
                if (live_ui::radioButton("Auto-demolish (USD)", &mode, 2)) {
                    int one = 1, zero = 0;
                    std::memcpy(static_cast<unsigned char*>(game) + 0xb20, &zero, sizeof zero);
                    std::memcpy(static_cast<unsigned char*>(game) + 0xb24, &one, sizeof one);
                }
            }
            if (ImGui::Button("Cancel (Esc)")) command.construction = ShelfAction::Cancel;
        }
        ImGui::End();
    }
    if (closeMeasurement) live_ui::leaveMeasurement(host, game, measurement, measuring);
    else if (measurement) {
        sheet("Terrain measurement", "Terrain measurement", {railWidth() + px(10), px(126)},
              {std::min(px(465), area.x - railWidth() - px(22)), std::min(px(490), area.y - px(219))},
              Art::appPaper, game);
        live_ui::drawMeasurementView(host, game, measurement);
        ImGui::End();
        live_ui::renderMeasurementMarkers(host, game, live_ui::activeMeasurementWindow(host, game));
    }
    previousPopup = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    live_ui::renderBuildingPreview(host, game);
    live_ui::endFrame();
    live_ui::applyBuildingRibbon(host, game);
    live_ui::applyNotificationHistoryRequest(host, game);
    live_ui::applyVehicleReplacementRequest(host, game);
    if (!retainTool) live_ui::applyWorldHudExtras(host, game);
    else live_ui::applyQuickTools(host, game);
    if (live_ui::applyConstructionCatalogue(game)) {
        leftApp = nullptr;
        shelf = {};
    }
    if (ownsScenarioObjectives && leftApp != sidebarApp("objectives", false)) {
        if (std::strcmp(command.sidebar, "objectives") == 0) {
            stockScenarioObjectives = true;
            command.sidebar[0] = '\0';
        } else if (live_ui::closeScenarioObjectives(host, game) && command.closeObjectives && retainTool) {
            command.construction = ShelfAction::Cancel;
        }
        adoptedScenarioObjectives = false;
    }
    live_ui::applyProgressionViews(host, game);
    construction::setUiPointerCaptured(game, live_ui::capturesMouse());
    if (ImGui::GetIO().WantTextInput) static_cast<unsigned char*>(game)[0xffd] = 1;
    if (!renderedHud) {
        renderedHud = true;
        host->log("Republic UI  rendered ImGui republic HUD");
    }
    if (!renderedBuilding) {
        const auto firstBuilding = std::find_if(inspectors.begin(), inspectors.end(), [](const auto& panel) {
            return panel.building.valid;
        });
        if (firstBuilding != inspectors.end()) {
            renderedBuilding = true;
            host->log("Republic UI  rendered ImGui building inspector for %s", firstBuilding->building.name);
        }
    }
    if (command.leave) {
        enabled = false;
        live_ui::enableLoadingView(false);
        construction::setUiPointerCaptured(game, false);
    }
    if (command.toggleRail) native::toggleSidebarAutoHide(host, game);
    if (command.toggleShelf && native::toggleShelfAutoHide(host, game)) shelf = {};
    if (command.viewOption) construction::toggleViewOption(game, *command.viewOption);
    if (command.borderShortcut >= 0) construction::openBorderShortcut(game, command.borderShortcut);
    if (command.closeSystem || (systemOpen && command.pick)) native::closeSystemMenuRoot(host, game);
    if (command.systemItem >= 0) native::activateSystemMenuItem(host, game, command.systemItem);
    const auto cancelMapTool = [&] {
        if (assignCo) {
            constexpr std::size_t activeSidebarOffset = 0xc6f0;
            const auto* activePanel = *reinterpret_cast<const char* const*>(static_cast<const unsigned char*>(game) + activeSidebarOffset);
            if (activePanel && host->readablePtr(activePanel, 12) && std::strcmp(activePanel + 1, "const_offi") == 0) {
                void* nullPanel = nullptr;
                std::memcpy(static_cast<unsigned char*>(game) + activeSidebarOffset, &nullPanel, sizeof nullPanel);
            }
        }
        if (!live_ui::cancelVehicleMapTool(host, game)) construction::cancelPlacement(game);
    };
    if (command.pick) {
        if (retainTool) cancelMapTool();
        pickOrigin = native::frontWindow(game);
        picking = true;
    }
    if (command.inspector.inspectStock && native::activateInspector(game, command.inspector.window))
        stockBuilding = true;
    if (command.speed >= 0 && native::setSpeed(game, command.speed)) host->log("Republic UI  speed %d", command.speed);
    if (command.pause && native::togglePause(game)) host->log("Republic UI  speed %d", native::worldInfo(game).speed);
    if (command.sidebar[0]) {
        if (retainTool) cancelMapTool();
        const bool opened = std::strcmp(command.sidebar, "building") == 0
            ? native::openWorldPanel(game, native::WorldPanel::Buildings)
            : std::strcmp(command.sidebar, "infrastructure") == 0
                ? native::openWorldPanel(game, native::WorldPanel::Construction)
                : native::activateSidebarButton(host, game, command.sidebar);
        if (opened && std::strcmp(command.sidebar, "objectives") == 0)
            stockScenarioObjectives = live_ui::scenarioObjectivesOpen(host, game);
        host->log("Republic UI  sidebar %s %s", command.sidebar, opened ? "opened" : "unavailable");
    }
    if (command.funding >= 0) {
        const auto mode = static_cast<construction::FundingMode>(command.funding);
        if (construction::setFunding(game, mode)) host->log("Republic UI  construction funding %d", command.funding);
    }
    if (command.startPlannedInfrastructure)
        construction::startPlannedInfrastructure(game, shelf.category);
    if (command.placementOptions) construction::setPlacementOptions(game, *command.placementOptions);
    if (command.favoriteTool[0]) {
        if (construction::toggleFavoriteTool(game, command.favoriteTool))
            host->log("Republic UI  toggled favorite tool %s", command.favoriteTool);
    }
    if (command.construction != ShelfAction::None) {
        if (systemOpen && !command.closeSystem) native::closeSystemMenuRoot(host, game);
        if (retainTool) cancelMapTool();
        const int group = command.constructionGroup >= 0 ? command.constructionGroup : shelf.group;
        bool accepted = false;
        switch (command.construction) {
        case ShelfAction::None: break;
        case ShelfAction::Tool: accepted = construction::activateTool(game, shelf.category, group, command.tool); break;
        case ShelfAction::Demolish: accepted = construction::activateDemolish(game); break;
        case ShelfAction::Catalogue: accepted = live_ui::openConstructionGuide(host, game, shelf.category, group); break;
        case ShelfAction::Cancel: accepted = retainTool && !construction::placementActive(game); break;
        }
        if (accepted && command.construction == ShelfAction::Tool) shelf = {};
        host->log("Republic UI  construction %d %s", int(command.construction), accepted ? "accepted" : "unavailable");
    }
    const auto& inspector = command.inspector;
    if (inspector.locate && native::focusBuilding(game, inspector.window)) host->log("Republic UI  located building");
    if (inspector.rename && (native::openBuildingRename(game, inspector.window) ||
                             live_ui::requestObjectRename(host, game, inspector.window)))
        host->log("Republic UI  opened object rename");
    if (native::setInspectorPanelState(game, inspector.window, inspector.panel))
        host->log("Republic UI  inspector panel state %d", int(inspector.panel));
    if (inspector.close && live_ui::prepareLineWindowClose(host, game, inspector.window, true) &&
        live_ui::traffic::prepareClose(host, game, inspector.window, true)) {
        if (vehiclePicking) live_ui::cancelVehicleMapTool(host, game, inspector.window);
        if (native::closeInspector(game, inspector.window)) {
            cleanBuilding |= native::worldInfo(game, retainTool).nativeModalOpen;
            host->log("Republic UI  closed inspector");
        }
    }
    if (inspector.moveIn >= 0 && native::setBuildingMoveIn(game, inspector.window, inspector.moveIn != 0)) {
        host->log("Republic UI  residence move-in %s", inspector.moveIn ? "allowed" : "blocked");
    }
    if (inspector.buildingControl != native::BuildingControl::None) {
        const bool changed = native::setBuildingControl(host, game, inspector.window,
                                                        inspector.buildingControl, inspector.buildingControlValue);
        if (inspector.buildingControl != native::BuildingControl::DrainWater)
            host->log("Republic UI  building control %d=%d %s", int(inspector.buildingControl),
                      inspector.buildingControlValue, changed ? "applied" : "unavailable");
    }
}

LRESULT WINAPI dispatchMessage(const MSG* message)
{
    if (message && message->message == WM_CHAR && live_ui::addCharacter(message->wParam)) return 0;
    if (message && message->message == WM_MOUSEWHEEL && live_ui::capturesMouse()) {
        live_ui::addWheel(GET_WHEEL_DELTA_WPARAM(message->wParam));
        return 0;
    }
    return originalDispatch(message);
}

bool stockLeftDown(void* input)
{
    return !live_ui::capturesMouse() && originalLeftDown(input);
}

bool stockLeftPress(void* input)
{
    return !live_ui::capturesMouse() && originalLeftPress(input);
}

bool stockLeftConsume(void* input)
{
    return !live_ui::capturesMouse() && originalLeftConsume(input);
}

bool stockKeyDown(void* input, int key)
{
    return !live_ui::capturesTextInput() && originalKeyDown(input, key);
}

bool stockKeyPress(void* input, int key)
{
    return !live_ui::capturesTextInput() && originalKeyPress(input, key);
}

bool stockNamedDown(void* input, char* button)
{
    return !live_ui::capturesTextInput() && originalNamedDown(input, button);
}

bool stockNamedPress(void* input, char* button)
{
    return !live_ui::capturesTextInput() && originalNamedPress(input, button);
}

int* stockControlSetting(void* input, char* setting)
{
    static int edgeScrollOff = 0;
    // The camera reads this inverted setting on every update. Keep the saved setting intact.
    if (live_ui::capturesMouse() && __builtin_return_address(0) == host->exeBase + 0x3f9b24)
        return &edgeScrollOff;
    return originalControlSetting(input, setting);
}

float stockControlAxis(void* input, char* axis, int* source, float pressScale, float releaseScale)
{
    const float value = originalControlAxis(input, axis, source, pressScale, releaseScale);
    // C3D also reads its bound axis directly, independently of WM_MOUSEWHEEL.
    return axis && !std::strcmp(axis, "ZOOM") && live_ui::capturesMouse() ? 0.f : value;
}

template<typename InputFn> bool hookInput(const char* function, InputFn filter, InputFn& original)
{
    void* previous = nullptr;
    const bool patched = host->patchIat(host->exeModule, "C3DDLL64.dll", function,
                                        reinterpret_cast<void*>(filter), &previous, "Republic UI input capture");
    original = reinterpret_cast<InputFn>(previous);
    return patched;
}

template<size_t N> bool attach(unsigned rva, Frame detour, Frame& original, const unsigned char (&bytes)[N],
                              const char* label)
{
    void* trampoline = nullptr;
    if (host->installInlineHook(host->exeBase + rva, reinterpret_cast<void*>(detour),
                                &trampoline, bytes, N, label)) {
        original = reinterpret_cast<Frame>(trampoline);
        return true;
    }
    // If another TesmioLoader plugin (such as Panel Foundry on 0x3367f0) already installed a
    // 14-byte absolute jump at this verified SOVIET64.exe address, chain onto its detour cleanly.
    auto* site = host->exeBase + rva;
    constexpr unsigned char jmpAbs[]{0xff, 0x25, 0x00, 0x00, 0x00, 0x00};
    if (N >= 14 && std::memcmp(site, jmpAbs, sizeof jmpAbs) == 0) {
        std::uintptr_t existing = 0;
        std::memcpy(&existing, site + 6, sizeof existing);
        if (existing) {
            DWORD oldProtect = 0;
            if (VirtualProtect(site + 6, sizeof existing, PAGE_EXECUTE_READWRITE, &oldProtect)) {
                const auto next = reinterpret_cast<std::uintptr_t>(detour);
                std::memcpy(site + 6, &next, sizeof next);
                FlushInstructionCache(GetCurrentProcess(), site, 14);
                DWORD ignored = 0;
                VirtualProtect(site + 6, sizeof existing, oldProtect, &ignored);
                original = reinterpret_cast<Frame>(existing);
                host->log("Republic UI  chained %s onto existing hook %p", label, reinterpret_cast<void*>(existing));
                return true;
            }
        }
    }
    return false;
}

} // namespace

extern "C" __declspec(dllexport) const char TsmPluginTargetVersion[] = "0.4.6";
extern "C" __declspec(dllexport) unsigned TsmPluginApiVersion() { return TSM_API_VERSION; }
extern "C" __declspec(dllexport) int TsmPluginInit(const TsmHost* loader, TsmPluginInfo* info)
{
    host = loader;
    info->name = "Republic UI";
    info->version = "0.1.0";
    if (!construction::initialize(host)) host->log("Republic UI  stock build differs from construction bridge");
    return native::initialize(host) && host->provide(WRSR_REPUBLIC_UI_SERVICE, WRSR_REPUBLIC_UI_VERSION, &uiApi) ? 0 : 1;
}

extern "C" __declspec(dllexport) int TsmPluginStart()
{
    const auto length = GetFullPathNameA("tesmioloader/republic-ui.ini", MAX_PATH, preferencesFile, nullptr);
    if (!length || length >= MAX_PATH) preferencesFile[0] = 0;
    pollPreferences();
    ui_profile::initialize(host, preferencesFile);
    review::initialize(preferencesFile);
    live_ui::initializeNotificationPriorities(preferencesFile);
    constexpr unsigned char titleCode[]{0x4c,0x8b,0xdc,0x55,0x57,0x41,0x55,0x41,0x56,0x49,0x8d,0x6b,0xa1,0x48,0x81,0xec,0xd8,0,0,0};
    constexpr unsigned char worldCode[]{0x40,0x55,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8d,0xac,0x24,0xc0,0xd4,0xff,0xff};
    const bool title = attach(0x27c490, titleFrame, stockTitle, titleCode, "Republic UI title renderer");
    const bool world = attach(0x3367f0, worldFrame, stockWorld, worldCode, "Republic UI world renderer");
    const bool buildingEditor = live_ui::installBuildingEditor(host, [] {
        pollPreferences();
        handleToggle();
        return enabled ? prefs.scale : 0.f;
    }, skin);
    host->log("Republic UI  building editor project hook=%d", buildingEditor);
    void* previous = nullptr;
    if (host->patchIat(host->exeModule, "USER32.dll", "DispatchMessageW", reinterpret_cast<void*>(dispatchMessage),
                      &previous, "Republic UI window input")) originalDispatch = reinterpret_cast<Dispatch>(previous);
    const bool down = hookInput("?GetMouseLeftDown@C3D_INPUT@@QEAA_NXZ", stockLeftDown, originalLeftDown);
    const bool press = hookInput("?GetMouseLeftPress@C3D_INPUT@@QEAA_NXZ", stockLeftPress, originalLeftPress);
    const bool consume = hookInput("?GetMouseLeftPressAOff@C3D_INPUT@@QEAA_NXZ", stockLeftConsume, originalLeftConsume);
    const bool keyDown = hookInput("?GetKeyDown@C3D_INPUT@@QEAA_NH@Z", stockKeyDown, originalKeyDown);
    const bool keyPress = hookInput("?GetKeyPress@C3D_INPUT@@QEAA_NH@Z", stockKeyPress, originalKeyPress);
    // Rebindable actions such as SCROLL_LEFT read the engine's keyboard state independently.
    const bool namedDown = hookInput("?CommonInterfaceGetButtonDown@C3D_INPUT@@QEAA_NPEAD@Z", stockNamedDown, originalNamedDown);
    const bool namedPress = hookInput("?CommonInterfaceGetButtonPress@C3D_INPUT@@QEAA_NPEAD@Z", stockNamedPress, originalNamedPress);
    const bool zoom = hookInput("?CommonInterfaceGetAxisValue@C3D_INPUT@@QEAAMPEADPEAHMM@Z", stockControlAxis, originalControlAxis);
    constexpr unsigned char cameraSetting[]{0xff, 0x15, 0x6c, 0x88, 0x4b, 0x00, 0x44, 0x39, 0x38};
    const bool edgeScroll = std::memcmp(host->exeBase + 0x3f9b1e, cameraSetting, sizeof cameraSetting) == 0 &&
        hookInput("?CommonInterfaceGetSettingValue@C3D_INPUT@@QEAAPEAHPEAD@Z", stockControlSetting, originalControlSetting);
    host->log("Republic UI  hooks title=%d world=%d", title, world);
    const bool useLoadingView = GetPrivateProfileIntA("Interface", "LoadingScreen", 1, preferencesFile) != 0;
    host->log("Republic UI  loading worker hook=%d", useLoadingView && live_ui::installLoadingView(host));
    host->log("Republic UI  mouse capture down=%d press=%d consume=%d", down, press, consume);
    host->log("Republic UI  text input capture key=%d/%d action=%d/%d", keyDown, keyPress, namedDown, namedPress);
    host->log("Republic UI  HUD edge-scroll filter=%d zoom filter=%d", edgeScroll, zoom);
    return 0;
}
