#pragma once

#include <stddef.h>

#define WRSR_REPUBLIC_UI_SERVICE "wrsr.republic.ui"
#define WRSR_REPUBLIC_UI_VERSION 1u

#define WRSR_REPUBLIC_UI_HAS(ptr, field) \
    ((ptr) && (ptr)->size >= offsetof(__typeof__(*(ptr)), field) + sizeof((ptr)->field) && (ptr)->field)

#ifdef __cplusplus
extern "C" {
#endif

enum WrsrRepublicUiButtonState {
    WRSR_REPUBLIC_UI_HIDDEN = 0,
    WRSR_REPUBLIC_UI_DISABLED = 1,
    WRSR_REPUBLIC_UI_ENABLED = 2,
};

typedef struct WrsrRepublicUiBuilding {
    size_t size;
    const char* name;
    int type;
    int subtype;
    // Extended fields (check size >= offsetof(..., completed) + sizeof(int)):
    const void* object;
    const void* window;
    int completed;
} WrsrRepublicUiBuilding;

typedef struct WrsrRepublicUiFrame {
    size_t size;
    void (*text)(const char*);
    void (*progress)(float fraction, const char* overlay);
    int (*button)(const char*);
    // Extended immediate-mode widgets (no ImGui linkage needed by mods):
    void (*textDisabled)(const char*);
    void (*textColored)(float r, float g, float b, float a, const char*);
    void (*separator)(void);
    void (*separatorText)(const char*);
    void (*sameLine)(void);
    int (*smallButton)(const char*);
    int (*checkbox)(const char* label, int* value);
    int (*sliderInt)(const char* label, int* value, int minValue, int maxValue);
    int (*inputText)(const char* label, char* buffer, size_t bufferSize, int* enterPressed);
    int (*selectable)(const char* label, int selected);
    void (*itemTooltip)(const char* text);
    void (*beginDisabled)(int disabled);
    void (*endDisabled)(void);
    void (*pushId)(int id);
    void (*popId)(void);
    int (*beginChild)(const char* id, float width, float height, int border);
    void (*endChild)(void);
    void (*icon)(const char* path, float side);
    void (*setKeyboardFocusHere)(void);
    int (*isEscapePressed)(void);
} WrsrRepublicUiFrame;

typedef struct WrsrRepublicUiSection {
    size_t size;
    const char* id;
    const char* label;
    void* user;
    int (*available)(void*, const WrsrRepublicUiBuilding*);
    void (*draw)(void*, const WrsrRepublicUiBuilding*, const WrsrRepublicUiFrame*);
} WrsrRepublicUiSection;

typedef struct WrsrRepublicUiBuildingButton {
    size_t size;
    const char* id;
    const char* label;
    const char* iconPath; // Relative to media_soviet/ or absolute path to PNG/DDS; optional.
    void* user;
    int (*state)(void* user, const WrsrRepublicUiBuilding*); // Returns WrsrRepublicUiButtonState.
    const char* (*tooltip)(void* user, const WrsrRepublicUiBuilding*); // Optional dynamic UTF-8 tooltip.
    void (*onClick)(void* user, const WrsrRepublicUiBuilding*);
} WrsrRepublicUiBuildingButton;

typedef struct WrsrRepublicUiOverlay {
    size_t size;
    const char* id;
    const char* title;
    float defaultWidth;
    float defaultHeight;
    void* user;
    // Called every world frame; return non-zero when the overlay should be shown.
    // May also poll hotkeys (e.g. Ctrl+F) to toggle internal open state.
    int (*isOpen)(void* user);
    // Called inside the overlay's ImGui window. Set *open = 0 to close.
    void (*draw)(void* user, const WrsrRepublicUiFrame* frame, int* open);
} WrsrRepublicUiOverlay;

typedef struct WrsrRepublicUiSidebarApp {
    size_t size;
    const char* id;
    const char* title;
    const char* iconPath; // Optional PNG/DDS path.
    void* user;
    void (*draw)(void* user, const WrsrRepublicUiFrame* frame);
} WrsrRepublicUiSidebarApp;

typedef struct WrsrRepublicUiMainMenuEntry {
    size_t size;
    const char* id;
    const char* label; // Default UTF-8 button label.
    const char* (*dynamicLabel)(void* user); // Optional dynamic UTF-8 label (e.g. localized).
    void* user;
    // If drawPage is non-null, clicking opens a Republic UI main-menu sheet and calls drawPage.
    void (*drawPage)(void* user, const WrsrRepublicUiFrame* frame, int* open);
    // Otherwise onClick is called directly.
    void (*onClick)(void* user);
} WrsrRepublicUiMainMenuEntry;

typedef struct WrsrRepublicUiApi {
    size_t size;
    // Register during TsmPluginStart. Strings and callback state live for the process.
    // Labels and names are UTF-8. Frame and building data are borrowed for the callback.
    int (*addBuildingSection)(const WrsrRepublicUiSection*);
    // Extended v1.1 API:
    int (*addBuildingButton)(const WrsrRepublicUiBuildingButton*);
    int (*addOverlay)(const WrsrRepublicUiOverlay*);
    int (*addSidebarApp)(const WrsrRepublicUiSidebarApp*);
    int (*addMainMenuEntry)(const WrsrRepublicUiMainMenuEntry*);
    int (*focusBuilding)(const void* building);
    int (*openBuilding)(const void* building);
    int (*isRussianLocale)(void);
    int (*isActive)(void);
    // Direct Dear ImGui / D3D11 interop (optional, for advanced mods that link matching Dear ImGui):
    void* (*imguiContext)(void);
    void (*imguiAllocators)(void* (**allocFn)(size_t, void*), void (**freeFn)(void*, void*), void** userData);
    const char* (*imguiVersion)(void);
    void* (*d3d11Device)(void);
} WrsrRepublicUiApi;

#ifdef __cplusplus
}
#endif
