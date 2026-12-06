#pragma once

#include <string>
#include <vector>

struct TsmHost;

namespace live_ui {

struct CustomMap {
    int index = -1;
    bool canContinue = false;
    bool canViewStore = false;
    std::string name;
    std::string description;
    std::string preview;
    std::string unavailableReason;
};

struct CustomMapPage {
    int page = -1;
    int count = 0;
    int selected = -1;
    std::string title;
    std::vector<CustomMap> maps;
    CustomMap selectedMap;

    explicit operator bool() const { return page >= 0; }
};

struct CustomMapCommand {
    enum class Action { None, Select, Continue, Previous, Next, Back };
    Action action = Action::None;
    int index = -1;
};

CustomMapPage readCustomMaps(const TsmHost* host, const void* game);
CustomMapCommand drawCustomMaps(const TsmHost* host, const CustomMapPage& page);
bool applyCustomMapAction(const TsmHost* host, void* game, const CustomMapPage& page, CustomMapCommand command);

struct NewGameSetup {
    int mapIndex = -1;
    bool random = false;
    std::string title;

    explicit operator bool() const { return mapIndex >= 0; }
};

enum class NewGameSetupAction { None, Back, Start, Temperate, Desert, Jungle, Siberia };

NewGameSetup readNewGameSetup(const TsmHost* host, const void* game);
NewGameSetupAction drawNewGameSetup(const TsmHost* host, void* game, const NewGameSetup& setup);
bool applyNewGameSetup(const TsmHost* host, void* game, const NewGameSetup& setup, NewGameSetupAction action);

} // namespace live_ui
