# Republic UI modding API

Republic UI exposes a C-ABI TesmioLoader service named `"wrsr.republic.ui"`, version `1`. Plugins can add UI elements through this service without patching game memory, installing Direct3D 11 hooks, detouring stock UI functions, or linking Dear ImGui.

## Quick start

1. Copy [`republic_ui_api.h`](republic_ui_api.h) into your plugin repository and include it.
2. Consume the service inside `TsmPluginStart()`:

```c
const WrsrRepublicUiApi* ui = (const WrsrRepublicUiApi*)
    host->consume(WRSR_REPUBLIC_UI_SERVICE, WRSR_REPUBLIC_UI_VERSION);
```

3. Guard newer struct fields with `WRSR_REPUBLIC_UI_HAS(ui, methodName)` so the plugin still loads when Republic UI is absent or older.

## Extension points

| Method | Placement | Example |
| --- | --- | --- |
| `addBuildingButton` | Building inspector top ribbon, with hover highlight and disabled tint | Per-building actions such as Housing Exchange |
| `addBuildingSection` | Building inspector tab bar | Per-building configuration tabs such as Stockroom |
| `addOverlay` | Floating world window that can poll hotkeys such as Ctrl+F | World tools and search overlays such as Republic Search |
| `addSidebarApp` | Republic menu under Mods and a left sidebar sheet | Mod dashboards |
| `addMainMenuEntry` | Main menu button and full Republic UI menu sheet | Mod browsers and pre-game setup such as The Republic Ledger |

## Built-in widgets

Draw callbacks receive a `const WrsrRepublicUiFrame*` table, so plugins do not need to compile or link Dear ImGui.

- Text and layout: `text`, `textDisabled`, `textColored`, `separator`, `separatorText`, `sameLine`, `beginChild`, `endChild`, `pushId`, `popId`
- Controls: `button`, `smallButton`, `checkbox`, `sliderInt`, `inputText` (with an `enterPressed` flag), `selectable`, `beginDisabled`, `endDisabled`
- Media and input: `progress`, `itemTooltip`, `icon(path, side)` (loads PNG or DDS relative to `media_soviet/` or from an absolute path through WIC), `setKeyboardFocusHere`, `isEscapePressed`

## Game helpers

- `focusBuilding(const void* building)` moves the camera to a building.
- `openBuilding(const void* building)` opens a building inspector.
- `isRussianLocale()` returns `1` when the game language is Russian.
- `isActive()` returns `1` while Republic UI is drawing the frame. Dual-mode Panel Foundry plugins can check this flag to skip duplicate stock canvas draws.

## Example building ribbon button

```c
static int myState(void* user, const WrsrRepublicUiBuilding* b) {
    (void)user;
    return (b->type == 2 && b->completed) ? WRSR_REPUBLIC_UI_ENABLED : WRSR_REPUBLIC_UI_HIDDEN;
}

static void myClick(void* user, const WrsrRepublicUiBuilding* b) {
    (void)user;
    /* b->object is the live building pointer; b->window is its native window. */
}

static const WrsrRepublicUiBuildingButton kBtn = {
    sizeof(WrsrRepublicUiBuildingButton),
    "my_mod.action",
    "Do something",
    "editor/maintab_storage.png",
    NULL, myState, NULL, myClick,
};

/* Inside TsmPluginStart(): */
if (WRSR_REPUBLIC_UI_HAS(ui, addBuildingButton)) {
    ui->addBuildingButton(&kBtn);
}
```

## Direct Dear ImGui and Direct3D 11 access

Plugins that need tables, plots, custom `ImDrawList` calls, or custom Direct3D 11 shader resource views can share Republic UI's live Dear ImGui context and device without installing their own `Present` or `WndProc` hooks. Check that `ui->imguiVersion()` matches your compiled `IMGUI_VERSION` before sharing the context.

```cpp
if (WRSR_REPUBLIC_UI_HAS(ui, imguiContext) && WRSR_REPUBLIC_UI_HAS(ui, imguiAllocators)) {
    ImGuiMemAllocFunc allocFn = nullptr;
    ImGuiMemFreeFunc freeFn = nullptr;
    void* allocUser = nullptr;
    ui->imguiAllocators(&allocFn, &freeFn, &allocUser);
    ImGui::SetAllocatorFunctions(allocFn, freeFn, allocUser);
    ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ui->imguiContext()));
}
```

Call `ui->d3d11Device()` to get the live `ID3D11Device*` for creating textures.

## Coexistence with other plugins

Both `republic_ui.dll` and Panel Foundry (`wrsr_gui.dll`) chain onto existing `ff 25` jumps at `0x3367f0`, so load order does not matter.

Plugins can register with both Republic UI and Panel Foundry at startup. While Republic UI is active, `ui->isActive()` returns `1` so stock canvas overlays can skip drawing. If the player switches back to the stock interface with Ctrl+Shift+U, Panel Foundry handles the frame.
