#pragma once

#include <vector>

struct TsmHost;

namespace native {

enum class TitleAction {
    Continue, Campaign, CustomGame, Load, Tutorials, Workshop, Settings, Credits, Quit,
};

enum class WorldPanel {
    System, Buildings, Construction, WorkshopBuildings, Storage, Trade, Population, Lines,
    List, Notifications, Offices, VehicleReplacement, Scripts, TimeLapse, Help,
};

struct WorldInfo {
    bool valid = false;
    bool speedLocked = false;
    bool unlimitedMoney = false;
    bool nativePanelOpen = false;
    bool nativeModalOpen = false;
    int speed = 0;
    int year = 0;
    int month = 0;
    int day = 0;
    int population = -1;
    double rubles = 0;
    double dollars = 0;
    float temperatureC = 0;
    float dayProgress = 0;
};

struct StorageItem {
    char label[128]{};
    float tonnes = 0;
};

struct SaveEntry {
    int index = -1;
    bool loadable = false;
    bool archive = false;
    bool cloud = false;
    char name[768]{};
    char folder[768]{};
    char date[64]{};
    char lastSaved[64]{};
};

inline constexpr int maxTerrainPresets = 5;

struct TerrainPreset {
    int index = -1;
    char label[256]{};
    const void* icon = nullptr;
};

struct BuildingInfo {
    bool valid = false;
    const void* window = nullptr;
    const void* object = nullptr;
    const void* definition = nullptr;
    bool minimized = false;
    bool pinned = false;
    bool reconstructionWindow = false;
    bool hasMoveInControl = false;
    bool moveInAllowed = false;
    int type = -1;
    int subtype = -1;
    char name[768]{};
    char caption[144]{};
    int residents = -1;
    int flatCapacity = -1;
    bool hasStorage = false;
    int storageCount = 0;
    StorageItem storage[8]{};
};

enum class InspectorPanelAction { None, Pin, Unpin, Minimize, Restore };

// Actions belong on the game's UI thread. The title menu needs its active game/front-end state.
bool initialize(const TsmHost* host);
bool titleRoot(void* game);
bool hasContinue(void* game);
bool openTitle(void* game, TitleAction action);
bool saveBrowser(void* game);
bool terrainBrowser(void* game);
int saveCount(void* game);
bool readSave(void* game, int index, SaveEntry& entry);
bool requestLoadSave(void* game, int index);
bool requestDeleteSave(void* game, int index);
bool leaveSaveBrowser(void* game);
int readTerrainPresets(void* game, TerrainPreset (&presets)[maxTerrainPresets]);
bool requestNewTerrain(void* game, int presetIndex);

WorldInfo worldInfo(void* game, bool retainConstructionTool = false);
bool setSpeed(void* game, int speed);
bool togglePause(void* game);
bool openWorldPanel(void* game, WorldPanel panel);

std::vector<const void*> inspectorWindows(void* game);
bool autoCloseInspectors(void* game, std::vector<const void*>& windows);
BuildingInfo buildingInfo(void* game, const void* window = nullptr);
bool activateInspector(void* game, const void* window);
bool setInspectorPanelState(void* game, const void* window, InspectorPanelAction action);
const void* frontWindow(void* game);
bool focusBuilding(void* game, const void* window);
bool openBuildingRename(void* game, const void* window);
bool closeInspector(void* game, const void* window);
bool releaseDetachedWindow(void* game, const void* window);
bool setBuildingMoveIn(void* game, const void* window, bool allow);

} // namespace native
