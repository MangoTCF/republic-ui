# Republic UI

Republic UI replaces the in-game interface of Workers & Resources: Soviet Republic with a Dear ImGui Direct3D 11 renderer. It runs as a TesmioLoader plugin on the 64-bit Steam build 1.2.0.9.

[Русская версия](README.ru.md) · [Modding API](MODDING-API.md) · [Steam Workshop](https://steamcommunity.com/sharedfiles/filedetails/?id=3851990205) · [GitHub](https://github.com/MangoTCF/republic-ui)

## What it replaces

- Main menu, save and terrain browsers, new republic setup, settings, campaigns, tutorials, credits, and workshop category selectors
- World HUD, top resource and date bar, auto-hiding left rail, categorized construction shelf, quick-tool bar, notifications, overlays, and map tools
- Building and vehicle inspectors, logistics and distribution controls, construction office assignment tool, water and sewage instruments, heating gauges, waste views, and research dialogs
- Economy, population, trade, line, and vehicle lists, plus terrain and building editor panels

Press Ctrl+Shift+U at any time to switch between Republic UI and the stock interface.

## Mod compatibility

Republic UI exposes a C-ABI service (`"wrsr.republic.ui"`, version `1`) so other TesmioLoader plugins can add building buttons, building inspector tabs, world overlays, sidebar apps, and main menu pages without hooking Direct3D 11 or patching game memory. See [MODDING-API.md](MODDING-API.md) for the full reference.

Panel Foundry, Housing Exchange, The Republic Ledger, Republic Search, Stockroom, Efficient Logistics, Roadworks Traffic, and MoveNode work alongside Republic UI.

## Install

Requires the 64-bit Steam version 1.2.0.9 and [TesmioLoader 0.4.6](https://steamcommunity.com/sharedfiles/filedetails/?id=3773169177).

1. Subscribe to TesmioLoader and Republic UI on Steam Workshop, or place `republic_ui.dll` in `tesmioloader/plugins/`.
2. Open TesmioLauncher and enable `republic_ui`.
3. Launch the game through TesmioLauncher.

## Build from source

Requires MinGW-w64 (`x86_64-w64-mingw32-g++`) and GNU Make. Dear ImGui v1.93.1 and `tesmio_api.h` are vendored in this repository.

```bash
./build.sh
```

The build writes `build/republic_ui.dll`. Run `./package.sh` to assemble a Steam Workshop upload folder under `build/workshop/republic-ui/`.

## License

GNU General Public License v3.0. See [LICENSE](LICENSE). Bundled Dear ImGui sources are under the MIT license in [imgui/LICENSE.txt](imgui/LICENSE.txt).
