#pragma once

#include <string>

struct TsmHost;
struct ImVec2;
namespace construction { struct GuideLink; }

namespace live_ui {

bool drawHelp(const TsmHost* host, void* game);
bool helpArticleWindowSupported(const TsmHost* host, const void* game, const void* window);
bool drawHelpArticles(const TsmHost* host, void* game, bool closeRequested);
std::string takeHelpSidebarLink();
bool openConstructionGuide(const TsmHost* host, void* game, int category, int group);
bool drawConstructionGuide(const TsmHost* host, void* game, bool closeRequested = false);
void takeConstructionGuideLink(int& category, int& group, int& tool);
bool drawObjectives(const TsmHost* host, void* game);
bool scenarioObjectivesOpen(const TsmHost* host, const void* game);
bool closeScenarioObjectives(const TsmHost* host, void* game);
float drawScenarioRequirementTally(const TsmHost* host, const void* game, float top, bool textured);
enum class TutorialConstructionCue { Category, Group, Tool };
construction::GuideLink tutorialConstructionHint(const TsmHost* host, void* game, const char* activeTool);
void drawTutorialConstructionCue(TutorialConstructionCue cue);
void drawTutorialControlCue(const char* region, const char* label);
bool readTutorialMapTarget(const TsmHost* host, const void* game, const ImVec2& display, ImVec2& screen);
void drawTutorialGuide(const TsmHost* host, const void* game, float hudHeight, float railWidth);
bool drawScripts(const TsmHost* host, void* game);
enum class ScriptOperation { Start, Stop, StopAll };
bool readScriptConfirmation(const TsmHost* host, void* game, ScriptOperation operation,
                            const void* descriptor, std::string& name);
bool confirmScriptOperation(const TsmHost* host, void* game, ScriptOperation operation, const void* descriptor);
bool drawTimeLapse(const TsmHost* host, void* game);
void pollScreenshotBinding(const TsmHost* host, void* game);
void requestObjectivesVisit();
void applyProgressionViews(const TsmHost* host, void* game);

} // namespace live_ui
