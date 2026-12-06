#pragma once

#include <array>
#include <string>
#include <vector>

struct TsmHost;

namespace live_ui {

struct ProgressionRow {
    int index = -1;
    std::string label;
    std::string tooltip;
    const void* icon = nullptr;
    bool disabled = false;
};

struct CreditLine {
    std::string text;
    bool heading = false;
};

struct ProgressionMenu {
    int selector = 0;
    std::string title;
    std::vector<ProgressionRow> rows;
    std::vector<CreditLine> credits;

    explicit operator bool() const { return selector != 0 && !rows.empty(); }
};

ProgressionMenu readProgressionMenu(const TsmHost* host, void* game);
bool activateProgressionRow(const TsmHost* host, void* game, const ProgressionMenu& menu, int index);
void drawProgressionCredits(const ProgressionMenu& menu);

struct WorkshopPage {
    std::string title;
    const void* owner = nullptr;
    bool subscribed = false;
    std::array<int, 3> settings{-1, -1, -1};

    explicit operator bool() const { return owner != nullptr; }
};

enum class WorkshopAction {
    None, Back, StockControls, ToggleSource, ToggleUsedOnly, ToggleDebugLog, EditMetadata, ApplyMetadata, CancelMetadata,
    CreateItem, EditWorkshopItem, OpenSteamPage, BrowseSteamWorkshop, RequestUnsubscribe, ConfirmUnsubscribe, CancelUnsubscribe,
};

WorkshopPage readWorkshopPage(const TsmHost* host, void* game);
WorkshopAction drawWorkshopPage(const TsmHost* host, const WorkshopPage& page);
bool applyWorkshopAction(const TsmHost* host, void* game, const WorkshopPage& page, WorkshopAction action);

struct WorkshopUploadPage {
    std::string title;
    const void* owner = nullptr;
    void* record = nullptr;
    bool creating = false;
    bool busy = false;
    int modalState = -1;
    std::string modalTitle;
    std::string modalBody;

    explicit operator bool() const { return owner != nullptr; }
};

enum class WorkshopUploadAction {
    None, Back, StockControls, BrowseImage, BrowseDescription, Submit,
    RequestDelete, ConfirmDelete, OpenAgreement, DismissModal, ImportTerrain, RunTerrainEditor,
};

WorkshopUploadPage readWorkshopUpload(const TsmHost* host, void* game);
WorkshopUploadAction drawWorkshopUpload(const TsmHost* host, void* game, const WorkshopUploadPage& page);
bool applyWorkshopUpload(const TsmHost* host, void* game, const WorkshopUploadPage& page, WorkshopUploadAction action);

} // namespace live_ui
