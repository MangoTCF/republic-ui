#pragma once

#include <string>
#include <vector>

struct TsmHost;

namespace live_ui {

enum class DialogKind {
    None, TitleWorkshop, TitleDownloading, TitleSubscribed, TitleDlc, TitleStore, TitleDelete,
    WorldNotice, WorldWorkshop, WorldLoad, WorldQuitMenu, WorldQuitDesktop,
    WorldOverwrite, WorldOverwriteSelection, WorldSaveVersion, WorldSaveProgress, WorldSaveAs, WorldDelete,
    WorldTerrainBorders, WorldSaveBrowser, WorldBuildingCaption, WorldClearNotifications, WorldLowFundsAdvice,
    WorldRulesReload, WorldScriptStart, WorldScriptStop, WorldScriptsStopAll, WorldAutosaveProgress,
    WorldDemolish, WorldDeleteTrees, WorldFillTrees, WorldCutPrices,
    WorldResearch, WorldResourcePurchase, WorldTutorialComplete, WorldTutorialNext, WorldRulesApply,
    WorldRailCoupling, WorldSellAllVehicles, WorldSellAllNotice, WorldDiscardVehicleCargo, WorldDiscardCargoNotice,
    WorldResearchUnlock, WorldResourceBrowser, WorldScenarioBriefing, WorldScenarioMapPointer, WorldScenarioCampaign,
    WorldCampaignComplete, WorldSellVehicle, WorldRenameObject, WorldDiscardChanges,
    BuildingEditorProjectConfirmation, WorldSaveResult, WorldNotificationDetail,
};

enum class DialogAction { None, Accept, Continue, Cancel, Delete, NewSave, NewArchive, NewCloudArchive, Previous };

struct ScenarioMission {
    const void* native = nullptr;
    const void* illustration = nullptr;
    std::string title;
    std::string description;
    std::string status;
    std::vector<std::string> rewards;
    std::vector<std::string> missingResearch;
    std::vector<std::string> unlocks;
    bool available = false;
    bool completed = false;
};

struct Dialog {
    DialogKind kind = DialogKind::None;
    void* window = nullptr;
    const void* paper = nullptr;
    int selection = -1;
    int saveMode = -1;
    int browserRow = -1;
    std::string title;
    std::string body;
    std::string accept;
    std::string proceed;
    std::string cancel;
    std::string initialName;
    const void* illustration = nullptr;
    float illustrationAspect = 1.f;
    int scenarioPageCount = 0;
    float scenarioAnchorX = 0.f;
    float scenarioAnchorY = 0.f;
    std::vector<ScenarioMission> scenarioMissions;
    void* researchParent = nullptr;
    const void* researchProject = nullptr;
    const void* notification = nullptr;

    explicit operator bool() const { return kind != DialogKind::None; }
};

Dialog readTitleDialog(const TsmHost* host, void* game);
Dialog readWorldDialog(const TsmHost* host, void* game);
void advanceScenarioUi(const TsmHost* host, void* game);
std::string saveLoadWarning(const TsmHost* host, const void* game, int index);
DialogAction drawDialog(const TsmHost* host, const Dialog& dialog, bool textured = true);
bool applyDialog(const TsmHost* host, void* game, const Dialog& dialog, DialogAction action);
bool buildingEditorQuitAvailable(const TsmHost* host);
bool finishBuildingEditorQuit(const TsmHost* host, void* game, bool accept);
bool requestTreeConfirmation(const TsmHost* host, void* game, bool fill);
bool buildingCanRequestSellAll(const TsmHost* host, const void* game, const void* window, const void* building);
bool requestSellAllVehicles(const TsmHost* host, void* game, const void* window);
bool vehicleCanDiscardCargo(const TsmHost* host, const void* game, const void* vehicle);
bool requestDiscardVehicleCargo(const TsmHost* host, void* game, const void* window);
bool requestObjectRename(const TsmHost* host, void* game, const void* window);

} // namespace live_ui
