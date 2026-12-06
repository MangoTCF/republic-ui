#include "republic_ui_api.h"
#include "tesmio_api.h"

#include <cstdio>

namespace {

const TsmHost* host;

void draw(void*, const WrsrRepublicUiBuilding* building, const WrsrRepublicUiFrame* frame)
{
    char classification[64];
    std::snprintf(classification, sizeof(classification), "Building type %d / %d", building->type, building->subtype);
    frame->text(classification);
}

const WrsrRepublicUiSection section{sizeof(WrsrRepublicUiSection), "example.classification", "Debug",
                                   nullptr, nullptr, draw};

} // namespace

extern "C" __declspec(dllexport) const char TsmPluginTargetVersion[] = "0.4.6";
extern "C" __declspec(dllexport) unsigned TsmPluginApiVersion() { return TSM_API_VERSION; }
extern "C" __declspec(dllexport) int TsmPluginInit(const TsmHost* loader, TsmPluginInfo* info)
{
    host = loader;
    info->name = "Republic UI section example";
    info->version = "0.1";
    return 0;
}

extern "C" __declspec(dllexport) int TsmPluginStart()
{
    const auto* ui = static_cast<const WrsrRepublicUiApi*>(host->consume(WRSR_REPUBLIC_UI_SERVICE, WRSR_REPUBLIC_UI_VERSION));
    return ui && ui->size >= sizeof(*ui) && ui->addBuildingSection(&section) ? 0 : 1;
}
