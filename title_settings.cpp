#include "title_settings.h"
#include "compact_widgets.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <utility>

#include <windows.h>

#include "imgui.h"
#include "native_render.h"
#include "simulation_rules.h"
#include "system_actions.h"
#include "tesmio_api.h"
#include "review_capture.h"

namespace live_ui {
namespace {

using Byte = unsigned char;

constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t configRva = 0xa07fd0;
constexpr std::size_t settingsMenuRva = 0x27fa40;
constexpr std::size_t selectorOffset = 0x5074;
constexpr std::size_t pressedOffset = 0x5068;
constexpr std::size_t selectedOffset = 0x506c;
constexpr std::size_t snapshotOffset = 0xadb8;
constexpr std::size_t activeSidebarOffset = 0xc6f0;
constexpr std::size_t activeSettingsOffset = 0xc6fc;
constexpr std::size_t saveWorldSettingsRva = 0x355ab0;
constexpr std::size_t inputRva = 0xa9ec50;
constexpr std::size_t currentInputProfile = 0xa9f344;
constexpr std::size_t inputProfiles = 0xa9f348;
constexpr std::size_t inputRecordSize = 0xb4;
constexpr std::size_t bindingModal = 0xada4;
constexpr std::size_t bindingRow = 0xada8;
constexpr std::size_t bindingStage = 0xadb4;

constexpr std::size_t audioRefreshRva = 0x4229a0;
constexpr std::size_t soundRva = 0x422e60;
constexpr std::size_t guiScaleRva = 0x28b5f0;
constexpr std::size_t resolutionHeightRva = 0x9e0370;
constexpr std::size_t notificationsRefreshRva = 0x4eaeb0;
constexpr std::size_t terrainRva = 0x9ddc88;
constexpr std::size_t drawDistanceRva = 0x9dc078;
constexpr std::size_t fogDistanceRva = 0x9dc07c;
constexpr std::size_t shadowRendererRva = 0x9e03a0;
constexpr std::size_t refreshShadowsRva = 0x011000;
constexpr std::size_t refreshDetailsRva = 0x011210;
constexpr std::size_t refreshEffectsRva = 0x012540;

enum GraphicsUpdate : unsigned {
    Distance = 1u << 0, Trees = 1u << 1, Terrain = 1u << 2,
    Shadows = 1u << 3, Details = 1u << 4, Effects = 1u << 5,
};

unsigned graphicsUpdates = 0;

struct Setting {
    enum class Type { Toggle, Slider, Choice, Distance, GuiSize };
    enum class Group { Audio, Interface, Controls, Autosave, Windows, Loading, Detail, Effects, Warnings, Popups };

    const char* key;
    int locale;
    const char* fallback;
    Group group;
    Type type = Type::Toggle;
    int options = 0;
    int optionLocale = 0;
    unsigned refresh = 0;
};

using Group = Setting::Group;
using Type = Setting::Type;

constexpr Setting general[]{
    {"VOLUME_SOUND", 0x2ac, "Sound 3D volume", Group::Audio, Type::Slider},
    {"VOLUME_SOUND_UI", 0x2ad, "Sound UI volume", Group::Audio, Type::Slider},
    {"VOLUME_MUSIC", 0x2ae, "Music volume", Group::Audio, Type::Slider},
    {"GUI_SIZE", 0x379a, "In-game GUI size", Group::Interface, Type::GuiSize, 9, 0x379c},
    {"UNITS_METRIC_IMPERIAL", 0x13893, "Units", Group::Interface, Type::Choice, 2, 0x13894},
    {"BOTTOM_MENU_LEVEL_2_SCALE", 0x13890, "Bottom menu tool size", Group::Interface, Type::Slider},
    {"BOTTOM_MENU_LEVEL_1_SCALE", 0x13891, "Bottom menu category size", Group::Interface, Type::Slider},
    {"USE_MENU_ZOOM", 0x138b7, "Use UI zoom with controller", Group::Interface},
    {"BOTTOM_MENU_ON_TOP", 0x13892, "Place bottom menu at the top", Group::Interface},
    {"SHOW_CONTROL_HINTS", 0x13897, "Show tool control tips", Group::Controls},
    {"AUTOSAVE_INTERVAL", 0x37a8, "Autosave interval", Group::Autosave, Type::Choice, 7, 0x37a9},
    {"AUTOSAVE_NUM", 0x37b2, "Autosave slots", Group::Autosave, Type::Choice, 3, 0x37b3},
    {"AUTOSAVE_TO_ZIP", 0x37b0, "Save autosaves to ZIP", Group::Autosave},
    {"WINDOW_AUTOCLOSING", 0x37c7, "Auto-close windows", Group::Windows},
    {"WINDOW_OPEN_ON_LEFT", 0x37c8, "Open windows on the left", Group::Windows},
    {"WINDOW_PAUSE", 0x37ba, "Pause while Alt-Tab", Group::Windows},
    {"WINDOW_MINIMIZE", 0x37b9, "Minimize while Alt-Tab", Group::Windows},
    {"FASTINIT_BUILDINGS", 0x37c4, "Fast building initialization", Group::Loading},
    {"FASTINIT_VEHICLES", 0x37c5, "Fast vehicle initialization", Group::Loading},
    {"TRAINS_ON_LEFT_SIDE", 0x4e9d, "Trains use the left side", Group::Loading},
};

constexpr Setting graphics[]{
    {"GRAPHIC_DRAWDISTANCE", 0x2c27, "Draw distance", Group::Detail, Type::Distance, 3, 0x2c30, Distance},
    {"GRAPHIC_TREEDETAIL", 0x2c2b, "Tree detail", Group::Detail, Type::Choice, 3, 0x2c30, Trees},
    {"GRAPHIC_CLOUDSDETAIL", 0x2c2a, "Cloud detail", Group::Detail, Type::Choice, 4, 0x2c2f},
    {"GRAPHIC_TERRAINDETAIL", 0x2c28, "Terrain detail", Group::Detail, Type::Choice, 3, 0x2c30, Terrain},
    {"GRAPHIC_SHADOWDETAIL", 0x2c25, "Shadows", Group::Detail, Type::Choice, 5, 0x2c53, Shadows},
    {"GRAPHIC_DOFDETAIL", 0x2c24, "Depth of field", Group::Effects, Type::Choice, 2, 0x2c43, Effects},
    {"GRAPHIC_SMOOTHPARTICLES", 0x2c26, "Particles", Group::Effects, Type::Choice, 2, 0x2c30, Effects},
    {"GRAPHIC_SSAO", 0x2c4a, "Ambient occlusion", Group::Effects, Type::Choice, 3, 0x2c45, Effects},
    {"GRAPHIC_WATER", 0x2c52, "Water", Group::Effects, Type::Choice, 2, 0x2c46, Effects},
    {"GRAPHIC_GRASS", 0x2c29, "Grass", Group::Effects, Type::Choice, 3, 0x2c45, Details},
    {"GRAPHIC_CITIZENS", 0x2c4b, "Citizens", Group::Effects, Type::Choice, 3, 0x2c2f, Details},
};

constexpr Setting warnings[]{
    {"WARNING_MESSAGE_TRAFFIC_JAM", 0x3ad9, "Traffic jams", Group::Warnings},
    {"WARNING_MESSAGE_TRAIN_COLLISION", 0x3ada, "Train collisions", Group::Warnings},
    {"WARNING_MESSAGE_TRAIN_SIGNAL", 0x3adb, "Train signals", Group::Warnings},
    {"WARNING_MESSAGE_CITIZEN_POLICY", 0x3ade, "Citizen needs", Group::Warnings},
    {"WARNING_MESSAGE_CITIZEN_CRIME", 0x3ae1, "Crime", Group::Warnings},
    {"WARNING_MESSAGE_CITIZEN_HAPINESS", 0x3aa0, "Happiness", Group::Warnings},
    {"WARNING_MESSAGE_CITIZEN_LOYALTY", 0x3ad7, "Loyalty", Group::Warnings},
    {"WARNING_MESSAGE_CITIZEN_HEALTH", 0x3a9f, "Citizen health", Group::Warnings},
    {"WARNING_MESSAGE_CITIZEN_UNEMPLOYED", 0x3aa3, "Unemployment", Group::Warnings},
    {"WARNING_MESSAGE_CITIZEN_AMBULANCE", 0x3aa1, "Ambulances", Group::Warnings},
    {"WARNING_MESSAGE_BUILDING_HEATING", 0x3a9c, "Heating", Group::Warnings},
    {"WARNING_MESSAGE_BUILDING_ELECTRIC", 0x3a9b, "Electricity", Group::Warnings},
    {"WARNING_MESSAGE_FIRES", 0x3af8, "Fires", Group::Warnings},
    {"MESSAGE_POPUP_RED", 0x3af9, "Red messages", Group::Popups},
    {"MESSAGE_POPUP_YELLOW", 0x3afa, "Yellow messages", Group::Popups},
    {"MESSAGE_POPUP_GREEN", 0x3afb, "Green messages", Group::Popups},
    {"MESSAGE_POPUP_BLUE", 0x3afc, "Blue messages", Group::Popups},
};

template<class T> T read(const void* ptr, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const Byte*>(ptr) + offset, sizeof value);
    return value;
}

template<class T> void write(void* ptr, std::size_t offset, T value)
{
    std::memcpy(static_cast<Byte*>(ptr) + offset, &value, sizeof value);
}

std::string text(const TsmHost* host, int id, const char* fallback)
{
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Lookup>(host->exeBase, 0x8b1930);
    const auto* label = lookup ? lookup(host->exeBase + 0x9e15a0, id) : nullptr;
    if (!label || !host->readablePtr(label, 256 * sizeof(wchar_t))) return fallback;
    const auto* end = std::wmemchr(label, L'\0', 256);
    if (!end || end == label) return fallback;
    const int length = static_cast<int>(end - label);
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, label, length, nullptr, 0, nullptr, nullptr);
    if (!bytes) return fallback;
    std::string result(static_cast<std::size_t>(bytes), '\0');
    if (!WideCharToMultiByte(CP_UTF8, 0, label, length, result.data(), bytes, nullptr, nullptr)) return fallback;
    for (std::size_t i = 0; (i = result.find("%%", i)) != std::string::npos; ++i) result.erase(i, 1);
    return result;
}

struct Bindings {
    const Byte* first = nullptr;
    std::size_t count = 0;
};

Bindings bindings(const TsmHost* host)
{
    constexpr Byte signature[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18};
    if (std::memcmp(host->exeBase + 0x28ae90, signature, sizeof signature)) return {};
    const auto index = read<int>(host->exeBase, currentInputProfile);
    if (index < 0 || index > 1) return {};
    const auto offset = inputProfiles + static_cast<std::size_t>(index) * 0x18;
    const auto first = read<std::uintptr_t>(host->exeBase, offset);
    const auto end = read<std::uintptr_t>(host->exeBase, offset + sizeof(void*));
    if (!first || end < first || (end - first) % inputRecordSize || (end - first) / inputRecordSize > 2048 ||
        !host->readablePtr(reinterpret_cast<const void*>(first), end - first)) return {};
    return {reinterpret_cast<const Byte*>(first), (end - first) / inputRecordSize};
}

bool controlsDirty(const TsmHost* host)
{
    const auto same = read<bool (*)(const void*)>(host->exeBase, 0x8b2398);
    return same && !same(host->exeBase + inputRva);
}

void drawControls(const TsmHost* host, void* game)
{
    const auto records = bindings(host);
    const auto describe = read<void (*)(const void*, const char*, wchar_t*, const void*, bool, bool)>(host->exeBase, 0x8b19d8);
    if (!records.count || !describe) return;
    const int state = read<int>(game, bindingModal);
    if (state >= 0) ImGui::OpenPopup("Change binding");
    if (ImGui::BeginPopupModal("Change binding", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const int row = read<int>(game, bindingRow);
        const bool valid = row >= 0 && static_cast<std::size_t>(row) < records.count;
        if (state == 2) {
            ImGui::TextWrapped("%s", text(host, 0x378f, "The previous binding for this input was cleared.").c_str());
            if (ImGui::Button("OK") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                write(game, bindingModal, -1);
                ImGui::CloseCurrentPopup();
            }
        } else if (state < 0 || !valid || ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            write(game, bindingModal, -1);
            write(game, bindingStage, 0);
            ImGui::CloseCurrentPopup();
        } else {
            ImGui::SameLine();
            const int locale = read<int>(records.first + static_cast<std::size_t>(row) * inputRecordSize, 0x44);
            ImGui::TextWrapped("%s", text(host, locale, "Control").c_str());
            ImGui::TextUnformatted(state == 1 ? "Press the second input." : "Press the new key or move the axis.");
            // This helper only runs native input capture and conflict resolution.
            if (foreground()) reinterpret_cast<void (*)(void*)>(host->exeBase + 0x28ae90)(game);
            if (read<int>(game, bindingModal) == -1) ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (!ImGui::BeginTable("Control bindings", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) return;
    for (std::size_t i = 0; i < records.count; ++i) {
        const auto* row = records.first + i * inputRecordSize;
        const int kind = read<int>(row, 0x4c);
        const int locale = read<int>(row, 0x44);
        if (locale == 100 || (kind != 0 && kind != 1 && kind != 3)) continue;
        const auto title = text(host, locale, "Control");
        wchar_t native[512]{};
        describe(host->exeBase + inputRva, reinterpret_cast<const char*>(row), native,
                 host->exeBase + 0x9e15a0, false, false);
        native[std::size(native) - 1] = L'\0';
        char value[2048]{};
        WideCharToMultiByte(CP_UTF8, 0, native, -1, value, sizeof value, nullptr, nullptr);
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(title.c_str());
        ImGui::TableNextColumn();
        ImGui::BeginDisabled(read<Byte>(row, 0x42) || state >= 0);
        const std::string binding = std::string(value[0] ? value : "Unbound") + "###bind";
        if (ImGui::Button(binding.c_str(), {-1, 0})) {
            write(game, bindingRow, static_cast<int>(i));
            write(game, bindingStage, 10);
            write(game, bindingModal, 0);
        }
        review::nameItem(title.c_str());
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    ImGui::EndTable();
}

bool applyControls(const TsmHost* host, void* game, TitleSettingsAction action, bool inWorld)
{
    using Action = TitleSettingsAction;
    const auto restore = read<void (*)(void*)>(host->exeBase, 0x8b23b0);
    const auto defaults = read<void (*)(void*)>(host->exeBase, 0x8b23b8);
    const auto remember = read<void (*)(void*)>(host->exeBase, 0x8b23a8);
    const auto save = read<void (*)(void*, const char*, bool)>(host->exeBase, 0x8b23c0);
    if (!restore || !defaults || !remember || !save || read<int>(game, bindingModal) >= 0) return false;
    auto* input = host->exeBase + inputRva;
    if (action == Action::Discard) {
        restore(input);
        return true;
    }
    if (action == Action::ResetControls) defaults(input);
    else if (action != Action::Back && action != Action::Save) return false;
    save(input, "controls.ini", true);
    remember(input);
    if (action != Action::ResetControls)
        write(game, inWorld ? activeSettingsOffset : selectorOffset, inWorld ? -1 : 6);
    return true;
}

template<class T> T* configValue(const TsmHost* host, void* config, const char* key, std::size_t rva)
{
    if (!config || !host->readablePtr(config, 0xa0)) return nullptr;
    using Exists = bool (*)(const void*, const char*);
    using Lookup = T* (*)(void*, const char*);
    const auto exists = read<Exists>(host->exeBase, 0x8b1d58);
    const auto lookup = read<Lookup>(host->exeBase, rva);
    auto* value = exists && lookup && exists(config, key) ? lookup(config, key) : nullptr;
    return value && host->readablePtr(value, sizeof(T)) ? value : nullptr;
}

int* integer(const TsmHost* host, void* config, const char* key)
{
    return configValue<int>(host, config, key, 0x8b19c0);
}

float* bias(const TsmHost* host, void* config)
{
    return configValue<float>(host, config, "CONTROLLER_BIAS", 0x8b2290);
}

void refreshGui(const TsmHost* host, void* game)
{
    const auto refresh = reinterpret_cast<void (*)()>(host->exeBase + guiScaleRva);
    refresh();
    write<Byte>(game, 0xadc0, 1);
}

void refreshAudio(const TsmHost* host, void* game)
{
    if (!read<void*>(game, 0xfda0) || !read<void*>(game, 0xfda8)) return;
    const auto refresh = reinterpret_cast<void (*)(void*)>(host->exeBase + audioRefreshRva);
    refresh(game);
}

void playSettingsClick(const TsmHost* host, void* game)
{
    if (!read<void*>(game, 0xfda8)) return;
    const auto play = reinterpret_cast<void (*)(void*, const char*, bool)>(host->exeBase + soundRva);
    play(game, "gui_click", true);
}

void refreshNotifications(const TsmHost* host, void* game)
{
    const auto refresh = reinterpret_cast<void (*)(void*)>(host->exeBase + notificationsRefreshRva);
    refresh(game);
}

bool graphicsBuild(const TsmHost* host)
{
    constexpr Byte shadow[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x40};
    constexpr Byte details[]{0x48, 0x89, 0x4c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x40};
    constexpr Byte effects[]{0x48, 0x89, 0x4c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x50};
    constexpr Byte terrainCalls[]{0xff, 0x15, 0x1e, 0x44, 0x62, 0, 0x48, 0x8b, 0x8b, 0x78, 0x0f, 0, 0};
    return !std::memcmp(host->exeBase + refreshShadowsRva, shadow, sizeof shadow) &&
           !std::memcmp(host->exeBase + refreshDetailsRva, details, sizeof details) &&
           !std::memcmp(host->exeBase + refreshEffectsRva, effects, sizeof effects) &&
           !std::memcmp(host->exeBase + 0x28d0ec, terrainCalls, sizeof terrainCalls);
}

unsigned changedGraphics(const TsmHost* host, void* config, void* snapshot)
{
    unsigned updates = 0;
    for (const auto& setting : graphics) {
        const auto* current = integer(host, config, setting.key);
        const auto* saved = integer(host, snapshot, setting.key);
        if (current && saved && *current != *saved) updates |= setting.refresh;
    }
    return updates;
}

void refreshGraphics(const TsmHost* host, unsigned updates)
{
    if (!updates) return;
    if (updates & Details) reinterpret_cast<void (*)()>(host->exeBase + refreshDetailsRva)();
    if (updates & Effects) reinterpret_cast<void (*)()>(host->exeBase + refreshEffectsRva)();
    if (updates & Shadows) {
        reinterpret_cast<void (*)()>(host->exeBase + refreshShadowsRva)();
        const auto* shadow = integer(host, host->exeBase + configRva, "GRAPHIC_SHADOWDETAIL");
        auto* renderer = read<void*>(host->exeBase, shadowRendererRva);
        if (shadow && host->readablePtr(renderer, 0x7d)) write<Byte>(renderer, 0x7c, *shadow == 4);
    }

    auto* terrain = read<void*>(host->exeBase, terrainRva);
    if (!host->readablePtr(terrain, 0x1068)) return;
    auto* config = read<void*>(terrain, 0xe8);
    if (updates & Distance) {
        if (const auto* distance = integer(host, config, "GRAPHIC_DRAWDISTANCE")) {
            write(host->exeBase, drawDistanceRva, float(*distance));
            write(host->exeBase, fogDistanceRva, float(*distance) * .875f);
        }
    }
    if (updates & Trees) {
        using BillboardDistance = void (*)(void*, float);
        const auto update = read<BillboardDistance>(host->exeBase, 0x8b1120);
        const auto* detail = integer(host, config, "GRAPHIC_TREEDETAIL");
        auto* forest = read<void*>(terrain, 0x1060);
        if (update && detail && host->readablePtr(forest, sizeof(void*)))
            update(forest, *detail == 2 && !read<Byte>(terrain, 0x18) ? 1.7f : 1.f);
    }
    if (updates & Terrain) {
        using Shader = void* (*)(void*, const char*);
        using Detail = void (*)(void*, int, int);
        using Quadtree = void (*)(void*, float, float);
        const auto shader = read<Shader>(host->exeBase, 0x8b1510);
        const auto detail = read<Detail>(host->exeBase, 0x8b10a8);
        const auto quadtree = read<Quadtree>(host->exeBase, 0x8b15e0);
        const auto* value = integer(host, config, "GRAPHIC_TERRAINDETAIL");
        auto* textures = read<void*>(terrain, 0);
        auto* state = read<void*>(terrain, 0xf78);
        auto* tree = read<void*>(terrain, 0xf80);
        if (!shader || !detail || !quadtree || !value || !host->readablePtr(textures, sizeof(void*)) ||
            !host->readablePtr(state, sizeof(void*)) || !host->readablePtr(tree, sizeof(void*))) return;
        auto* terrainShader = shader(textures, *value == 2 ? "default_terrain.ini" : "default_terrain_old.ini");
        if (!terrainShader) return;
        write(terrain, 0xf88, terrainShader);
        detail(state, 1, 0);
        quadtree(tree, 15.f, 10.f);
    }
}

const char* groupLabel(Group group)
{
    switch (group) {
    case Group::Audio: return "Audio";
    case Group::Interface: return "Interface";
    case Group::Controls: return "Controller";
    case Group::Autosave: return "Autosave";
    case Group::Windows: return "Windows";
    case Group::Loading: return "Game behavior";
    case Group::Detail: return "Detail";
    case Group::Effects: return "Effects";
    case Group::Warnings: return "Warning messages";
    case Group::Popups: return "Message pop-ups";
    }
    return "";
}

const char* optionFallback(const Setting& setting, int index)
{
    static constexpr const char* level[]{"Low", "Normal", "High", "Very high", "Ultra"};
    static constexpr const char* sizes[]{"40%", "55%", "70%", "85%", "100%", "115%", "130%", "145%", "160%"};
    static constexpr const char* intervals[]{"1 minute", "3 minutes", "5 minutes", "10 minutes", "20 minutes", "60 minutes", "Never"};
    static constexpr const char* slots[]{"5", "10", "20"};
    if (setting.type == Type::GuiSize) return sizes[index];
    if (setting.optionLocale == 0x37a9) return intervals[index];
    if (setting.optionLocale == 0x37b3) return slots[index];
    if (setting.optionLocale == 0x13894) return index ? "Imperial" : "Metric";
    if (setting.optionLocale == 0x2c43) return index ? "On" : "Off";
    const int fromNormal = setting.optionLocale == 0x2c30 || setting.optionLocale == 0x2c46;
    return level[index + fromNormal];
}

std::string optionText(const TsmHost* host, const Setting& setting, int index)
{
    return text(host, setting.optionLocale + index, optionFallback(setting, index));
}

bool drawChoice(const TsmHost* host, const Setting& setting, int& value, const char* label, int low, int high)
{
    const int current = std::clamp(value, low, high);
    const bool disabled = low == high;
    if (disabled) ImGui::BeginDisabled();
    const bool opened = live_ui::beginCombo("##setting", optionText(host, setting, current).c_str());
    review::nameItem(label);
    if (disabled) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            live_ui::tooltip(text(host, 0x37b6, "Only one GUI size is available at this resolution.").c_str());
        ImGui::EndDisabled();
    }
    if (!opened) return false;
    const int previous = value;
    for (int i = low; i <= high; ++i) {
        if (ImGui::Selectable(optionText(host, setting, i).c_str(), i == current)) value = i;
        if (i == current) ImGui::SetItemDefaultFocus();
    }
    ImGui::EndCombo();
    return value != previous;
}

bool drawPercent(const TsmHost* host, void* game, int& value, const char* label)
{
    const int previous = value;
    const float button = ImGui::GetFrameHeight();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x - button * 2 -
                                      ImGui::GetStyle().ItemSpacing.x * 2);
    ImGui::BeginDisabled(value <= 0);
    if (ImGui::Button("-##decrease", {button, button})) {
        playSettingsClick(host, game);
        value = std::max(0, value - 5);
    }
    review::nameItem((std::string{"Decrease "} + label).c_str());
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(width);
    ImGui::SliderInt("##setting", &value, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp);
    review::nameItem(label);
    ImGui::SameLine();
    ImGui::BeginDisabled(value >= 100);
    if (ImGui::Button("+##increase", {button, button})) {
        playSettingsClick(host, game);
        value = std::min(100, value + 5);
    }
    review::nameItem((std::string{"Increase "} + label).c_str());
    ImGui::EndDisabled();
    return value != previous;
}

bool drawSetting(const TsmHost* host, void* game, const Setting& setting, int& value, const char* label)
{
    constexpr std::array<int, 3> drawDistance{3000, 4500, 7000};
    if (setting.type == Type::Toggle) {
        bool checked = value != 0;
        const bool changed = live_ui::checkbox("##setting", &checked);
        review::nameItem(label);
        if (!changed) return false;
        value = checked;
        return true;
    }
    if (setting.type == Type::Slider) return drawPercent(host, game, value, label);
    if (setting.type != Type::Distance) return drawChoice(host, setting, value, label, 0, setting.options - 1);
    int choice = value > 6000 ? 2 : value > 4000 ? 1 : 0;
    if (!drawChoice(host, setting, choice, label, 0, setting.options - 1)) return false;
    value = drawDistance[static_cast<std::size_t>(choice)];
    return true;
}

bool visibleSetting(const TsmHost* host, void* config, const Setting& setting)
{
    if (std::strcmp(setting.key, "WINDOW_OPEN_ON_LEFT") == 0) {
        const auto* close = integer(host, config, "WINDOW_AUTOCLOSING");
        return close && *close;
    }
    if (std::strcmp(setting.key, "WINDOW_MINIMIZE") == 0) {
        const auto* pause = integer(host, config, "WINDOW_PAUSE");
        return pause && !*pause;
    }
    return true;
}

void nextField(const std::string& label)
{
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextWrapped("%s", label.c_str());
    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(-1);
}

void drawGuiSize(const TsmHost* host, void* game, const Setting& setting, int& value, const std::string& label)
{
    const auto customLabel = text(host, 0x379b, "Custom GUI size");
    nextField(customLabel);
    bool custom = value != -1;
    const bool changed = live_ui::checkbox("##custom-size", &custom);
    review::nameItem(customLabel.c_str());
    if (changed) {
        value = custom ? 0 : -1;
        refreshGui(host, game);
    }
    if (!custom) return;
    // Effective preset bounds from C3D's GUI scale update.
    const int height = read<int>(host->exeBase, resolutionHeightRva);
    int low = 0;
    int high = setting.options - 1;
    if (height < 950) low = high = 4;
    else if (height < 1050) { low = 3; high = 4; }
    else if (height < 1250) { low = 2; high = 4; }
    else if (height < 1500) { low = 1; high = 5; }
    nextField(label);
    if (drawChoice(host, setting, value, label.c_str(), low, high)) refreshGui(host, game);
}

bool drawWorldRules(const TsmHost* host, void* game)
{
    bool dirty = false;
    if (!ImGui::BeginTable("##world-rules", 2, ImGuiTableFlags_SizingStretchProp)) return false;
    ImGui::TableSetupColumn("Option", ImGuiTableColumnFlags_WidthStretch, 1.5f);
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 1.f);
    for (const auto& rule : simulation::rules) {
        if (!rule.pending) continue;
        const auto readRule = [&](std::size_t offset) {
            return rule.byte ? int(read<Byte>(game, offset)) : read<int>(game, offset);
        };
        const int low = read<int>(game, rule.lower);
        const int high = read<int>(game, rule.lower + sizeof(int));
        const auto stored = [&](int option) { return rule.reverse ? 1 - option : option; };
        const int original = readRule(rule.current);
        const int pending = readRule(rule.pending);
        const int shown = stored(pending);
        const auto label = text(host, rule.label.id, rule.label.fallback);
        const auto preview = shown >= 0 && shown < rule.count
            ? text(host, rule.choices[shown].id, rule.choices[shown].fallback) : "Unavailable";
        int selected = shown;
        nextField(label);
        ImGui::PushID(rule.label.id);
        ImGui::BeginDisabled(low >= high);
        const bool open = live_ui::beginCombo("##rule", preview.c_str());
        review::nameItem(label.c_str());
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && low >= high)
            live_ui::tooltip("This setting is fixed for this republic");
        if (open) {
            for (int i = 0; i < rule.count; ++i) {
                ImGui::PushID(i);
                ImGui::BeginDisabled(stored(i) < low || stored(i) > high);
                const auto option = text(host, rule.choices[i].id, rule.choices[i].fallback);
                if (ImGui::Selectable(option.c_str(), i == shown)) selected = i;
                if (i == shown) ImGui::SetItemDefaultFocus();
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        ImGui::PopID();
        if (selected != shown) {
            if (rule.byte) write(game, rule.pending, Byte(stored(selected)));
            else write(game, rule.pending, stored(selected));
        }
        dirty |= stored(selected) != original;
    }
    ImGui::EndTable();
    return dirty;
}

bool drawPage(const TsmHost* host, void* game, TitleSettingsPage page)
{
    if (page == TitleSettingsPage::WorldRules) return drawWorldRules(host, game);
    void* config = host->exeBase + configRva;
    auto* snapshot = read<void*>(game, snapshotOffset);
    const auto* start = page == TitleSettingsPage::General ? general : page == TitleSettingsPage::Graphics ? graphics : warnings;
    const auto* end = page == TitleSettingsPage::General ? std::end(general) :
                      page == TitleSettingsPage::Graphics ? std::end(graphics) : std::end(warnings);
    bool dirty = false;
    bool firstGroup = true;
    Group group{};
    if (!ImGui::BeginTable("##title-options", 2, ImGuiTableFlags_SizingStretchProp)) return false;
    ImGui::TableSetupColumn("Option", ImGuiTableColumnFlags_WidthStretch, 1.5f);
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    for (const auto* setting = start; setting != end; ++setting) {
        auto* current = integer(host, config, setting->key);
        if (!current) continue;
        const auto* original = integer(host, snapshot, setting->key);
        dirty |= original && *current != *original;
        if (!visibleSetting(host, config, *setting)) continue;
        if (firstGroup || group != setting->group) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::SeparatorText(groupLabel(setting->group));
            group = setting->group;
            firstGroup = false;
        }
        const auto label = text(host, setting->locale, setting->fallback);
        ImGui::PushID(setting->key);
        if (setting->type == Type::GuiSize) {
            const int previous = *current;
            drawGuiSize(host, game, *setting, *current, label);
            dirty |= original ? *current != *original : *current != previous;
            ImGui::PopID();
            continue;
        }
        nextField(label);
        if (drawSetting(host, game, *setting, *current, label.c_str())) {
            dirty |= !original || *current != *original;
            graphicsUpdates |= setting->refresh;
            if (group == Group::Audio) refreshAudio(host, game);
            else if (group == Group::Popups) refreshNotifications(host, game);
            else if (std::strcmp(setting->key, "AUTOSAVE_INTERVAL") == 0) write<float>(game, 0, 0.f);
        }
        ImGui::PopID();
        if (std::strcmp(setting->key, "SHOW_CONTROL_HINTS") == 0) {
            auto* sensitivity = bias(host, config);
            const auto* originalBias = bias(host, snapshot);
            if (sensitivity && std::isfinite(*sensitivity)) {
                dirty |= originalBias && *originalBias != *sensitivity;
                const auto sensitivityLabel = text(host, 0x13896, "Controller dead zone");
                nextField(sensitivityLabel);
                int percent = static_cast<int>(100.f * std::clamp(*sensitivity, 0.f, 1.f));
                ImGui::PushID("CONTROLLER_BIAS");
                if (drawPercent(host, game, percent, sensitivityLabel.c_str())) {
                    *sensitivity = static_cast<float>(percent) * .01f;
                    dirty |= !originalBias || *originalBias != *sensitivity;
                }
                ImGui::PopID();
            }
        }
    }
    ImGui::EndTable();
    return dirty;
}

bool matchesGame(const TsmHost* host, const void* game)
{
    constexpr Byte menuSignature[]{0x40, 0x57, 0x48, 0x83, 0xec, 0x30, 0x48, 0xc7, 0x44, 0x24, 0x20, 0xfe, 0xff, 0xff, 0xff};
    return host && host->exeBase && host->exeSize == 0xae9000 && game == host->exeBase + gameRva &&
           !std::memcmp(host->exeBase + settingsMenuRva, menuSignature, sizeof menuSignature) &&
           !read<Byte>(host->exeBase, 0x9dec98) && !read<Byte>(host->exeBase, 0x9dec9a) &&
           !read<Byte>(game, 0xadd0) && read<int>(game, 0x5480) <= 0;
}

bool openCategory(const TsmHost* host, void* game, TitleSettingsAction action)
{
    int row = -1;
    switch (action) {
    case TitleSettingsAction::General: row = 0; break;
    case TitleSettingsAction::Warnings: row = 1; break;
    case TitleSettingsAction::Graphics: row = 2; break;
    case TitleSettingsAction::Controls: row = 3; break;
    case TitleSettingsAction::Back: row = 4; break;
    default: return false;
    }
    const auto previous = read<int>(game, selectedOffset);
    write(game, 0x11e0, 0);
    write(game, pressedOffset, 1);
    write(game, selectedOffset, row);
    const auto stock = reinterpret_cast<void (*)(void*)>(host->exeBase + settingsMenuRva);
    stock(game);
    write(game, pressedOffset, 0);
    write(game, selectedOffset, previous);
    return read<int>(game, selectorOffset) != 6;
}

bool closeSettings(const TsmHost* host, void* game, TitleSettingsAction action, TitleSettingsPage page)
{
    void* config = host->exeBase + configRva;
    auto* snapshot = read<void*>(game, snapshotOffset);
    if (action == TitleSettingsAction::Discard) {
        using Assign = void* (*)(void*, const void*);
        const auto assign = read<Assign>(host->exeBase, 0x8b2510);
        if (!assign) return false;
        assign(config, snapshot);
        if (page == TitleSettingsPage::General) {
            refreshAudio(host, game);
            refreshGui(host, game);
        }
        refreshNotifications(host, game);
        return true;
    }
    if (action != TitleSettingsAction::Save && action != TitleSettingsAction::Back) return false;
    using Save = int (*)(void*);
    using Destroy = void (*)(void*);
    using Release = void (*)(void*, std::size_t);
    const auto save = read<Save>(host->exeBase, 0x8b19c8);
    const auto destroy = read<Destroy>(host->exeBase, 0x8b1d78);
    const auto release = reinterpret_cast<Release>(host->exeBase + 0x890c04);
    if (!save || !destroy) return false;
    save(config);
    destroy(snapshot);
    release(snapshot, 0xa0);
    write<void*>(game, snapshotOffset, nullptr);
    write(game, selectorOffset, 6);
    return true;
}

} // namespace

TitleSettingsPage readTitleSettings(const TsmHost* host, const void* game)
{
    if (!matchesGame(host, game)) return TitleSettingsPage::None;
    const int selector = read<int>(game, selectorOffset);
    if (selector == 6) return TitleSettingsPage::Menu;
    if (selector == 5 && bindings(host).count) return TitleSettingsPage::Controls;
    const auto* snapshot = read<const void*>(game, snapshotOffset);
    if (!snapshot || !host->readablePtr(snapshot, 0xa0) || read<int>(game, 0xada4) != -1) return TitleSettingsPage::None;
    switch (selector) {
    case 7: return TitleSettingsPage::General;
    case 9: return TitleSettingsPage::Graphics;
    case 0x22: return TitleSettingsPage::Warnings;
    default: return TitleSettingsPage::None;
    }
}

std::string titleSettingsHeading(const TsmHost* host, TitleSettingsPage page)
{
    switch (page) {
    case TitleSettingsPage::General: return text(host, 0x2a9, "General settings");
    case TitleSettingsPage::Graphics: return text(host, 0x2aa, "Graphics settings");
    case TitleSettingsPage::Controls: return text(host, 0x2ab, "Control settings");
    case TitleSettingsPage::Warnings: return text(host, 0x3aeb, "Warning messages");
    case TitleSettingsPage::WorldRules: return text(host, 0x2af, "Game settings");
    default: return text(host, 0x25a, "Settings");
    }
}

TitleSettingsAction drawTitleSettings(const TsmHost* host, void* game, TitleSettingsPage page)
{
    graphicsUpdates = 0;
    auto action = TitleSettingsAction::None;
    if (page == TitleSettingsPage::None) return action;
    const float scale = ImGui::GetStyle().FontScaleMain;
    const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (page == TitleSettingsPage::Menu) {
        constexpr struct { int locale; const char* text; TitleSettingsAction action; } rows[]{
            {0x2a9, "General settings", TitleSettingsAction::General},
            {0x3aeb, "Warning messages", TitleSettingsAction::Warnings},
            {0x2aa, "Graphics settings", TitleSettingsAction::Graphics},
            {0x2ab, "Control settings", TitleSettingsAction::Controls},
            {0x266, "Back", TitleSettingsAction::Back},
        };
        for (const auto& row : rows) {
            if (ImGui::Button(text(host, row.locale, row.text).c_str(), {-1, 38 * scale})) action = row.action;
        }
        return escape ? TitleSettingsAction::Back : action;
    }

    const float available = ImGui::GetContentRegionAvail().y;
    ImGui::BeginChild("##settings-scroll", {0, std::max(64.f, available - 48 * scale)});
    const bool controls = page == TitleSettingsPage::Controls;
    const bool capturing = controls && read<int>(game, bindingModal) >= 0;
    if (controls) drawControls(host, game);
    const bool dirty = controls ? controlsDirty(host) : drawPage(host, game, page);
    ImGui::EndChild();
    if (controls && (capturing || read<int>(game, bindingModal) >= 0)) return action;
    if (graphicsUpdates && read<Byte>(host->exeBase, 0x9dec98)) action = TitleSettingsAction::RefreshGraphics;
    if (controls) {
        const bool confirmingDefaults = ImGui::IsPopupOpen("Restore default bindings?");
        if (ImGui::Button("Restore defaults")) ImGui::OpenPopup("Restore default bindings?");
        if (ImGui::BeginPopupModal("Restore default bindings?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Restore the game's default control bindings?");
            if (ImGui::Button("Cancel") || escape) ImGui::CloseCurrentPopup();
            ImGui::SameLine();
            if (ImGui::Button("Restore")) {
                action = TitleSettingsAction::ResetControls;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        if (action != TitleSettingsAction::None || confirmingDefaults ||
            ImGui::IsPopupOpen("Restore default bindings?")) return action;
    }
    if (!dirty) {
        if (ImGui::Button(text(host, 0x266, "Back").c_str(), {110 * scale, 32 * scale}) || escape)
            action = TitleSettingsAction::Back;
        return action;
    }
    if (ImGui::Button(text(host, 0x3792, "Save settings").c_str(), {0, 32 * scale})) action = TitleSettingsAction::Save;
    ImGui::SameLine();
    constexpr const char* discardPopup = "Discard changes?##title-settings";
    const bool discardOpen = ImGui::IsPopupOpen(discardPopup);
    if (ImGui::Button("Discard changes", {0, 32 * scale}) || (escape && !discardOpen))
        ImGui::OpenPopup(discardPopup);
    if (ImGui::BeginPopupModal(discardPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(text(host, 0x3790, "Really discard changes?").c_str());
        if (ImGui::Button(text(host, 0x26a, "Cancel").c_str(), {98 * scale, 32 * scale}) ||
            (escape && discardOpen)) ImGui::CloseCurrentPopup();
        ImGui::SameLine();
        if (ImGui::Button(text(host, 0x26b, "Confirm").c_str(), {98 * scale, 32 * scale})) {
            action = TitleSettingsAction::Discard;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    return action;
}

bool applyTitleSettings(const TsmHost* host, void* game, TitleSettingsPage page, TitleSettingsAction action)
{
    if (action == TitleSettingsAction::None || page == TitleSettingsPage::None || readTitleSettings(host, game) != page)
        return false;
    if (page == TitleSettingsPage::Menu) return openCategory(host, game, action);
    if (page == TitleSettingsPage::Controls) return applyControls(host, game, action, false);
    return closeSettings(host, game, action, page);
}

TitleSettingsPage readWorldSettings(const TsmHost* host, const void* game)
{
    using Page = TitleSettingsPage;
    constexpr Byte signature[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x50, 0x48, 0x63, 0x81, 0xfc, 0xc6, 0, 0};
    if (!host || !host->exeBase || host->exeSize != 0xae9000 || game != host->exeBase + gameRva ||
        !read<Byte>(host->exeBase, 0x9dec98) || read<Byte>(host->exeBase, 0x9dec9a) ||
        std::memcmp(host->exeBase + saveWorldSettingsRva, signature, sizeof signature)) return Page::None;

    const int page = read<int>(game, activeSettingsOffset);
    if (page < 0 || page >= 5) return Page::None;
    const auto* sidebar = read<const Byte*>(game, activeSidebarOffset);
    if (!sidebar || !host->readablePtr(sidebar, 0x58) || std::memcmp(sidebar + 1, "system", 7)) return Page::None;
    const auto first = read<std::uintptr_t>(sidebar, 0x48);
    const auto end = read<std::uintptr_t>(sidebar, 0x50);
    constexpr std::size_t stride = 0x50;
    const auto required = static_cast<std::size_t>(page + 1) * stride;
    if (!first || end < first || end - first < required ||
        !host->readablePtr(reinterpret_cast<const void*>(first), required)) return Page::None;
    const auto* key = reinterpret_cast<const char*>(first) + page * stride;
    if (!std::memcmp(key, "controls", sizeof "controls") && bindings(host).count) return Page::Controls;
    if (read<int>(game, bindingModal) != -1) return Page::None;
    if (!std::memcmp(key, "map_settings", sizeof "map_settings") && !read<Byte>(game, 0x10c0))
        return Page::WorldRules;
    const auto* snapshot = read<const void*>(game, snapshotOffset);
    if (!snapshot || !host->readablePtr(snapshot, 0xa0)) return Page::None;
    if (!std::memcmp(key, "audio", sizeof "audio")) return Page::General;
    if (!std::memcmp(key, "graphic", sizeof "graphic") && graphicsBuild(host)) return Page::Graphics;
    if (!std::memcmp(key, "notification_settings", sizeof "notification_settings")) return Page::Warnings;
    return Page::None;
}

bool applyWorldSettings(const TsmHost* host, void* game, TitleSettingsPage page, TitleSettingsAction action)
{
    using Action = TitleSettingsAction;
    if (action == Action::None || page == TitleSettingsPage::None || readWorldSettings(host, game) != page)
        return false;
    if (page == TitleSettingsPage::Controls) return applyControls(host, game, action, true);
    const auto updates = std::exchange(graphicsUpdates, 0u);
    if (page == TitleSettingsPage::WorldRules) {
        if (action == Action::Discard) native::snapshotWorldRules(game);
        else if (action == Action::Back) write(game, activeSettingsOffset, -1);
        else if (action == Action::Save)
            reinterpret_cast<void (*)(void*)>(host->exeBase + saveWorldSettingsRva)(game);
        else return false;
        return true;
    }
    if (action == Action::RefreshGraphics && page == TitleSettingsPage::Graphics) {
        refreshGraphics(host, updates);
        return true;
    }
    if (action == Action::Discard) {
        using Assign = void* (*)(void*, const void*);
        const auto assign = read<Assign>(host->exeBase, 0x8b2510);
        if (!assign) return false;
        auto* config = host->exeBase + configRva;
        auto* snapshot = read<void*>(game, snapshotOffset);
        const auto* currentSize = integer(host, config, "GUI_SIZE");
        const auto* originalSize = integer(host, snapshot, "GUI_SIZE");
        const bool changedSize = currentSize && originalSize && *currentSize != *originalSize;
        const auto restoredGraphics = page == TitleSettingsPage::Graphics ? changedGraphics(host, config, snapshot) : 0u;
        assign(config, snapshot);
        if (page == TitleSettingsPage::General) {
            refreshAudio(host, game);
            if (changedSize) refreshGui(host, game);
        }
        if (restoredGraphics) refreshGraphics(host, restoredGraphics);
        refreshNotifications(host, game);
        return true;
    }
    if (action != Action::Save && action != Action::Back) return false;
    if (page == TitleSettingsPage::Graphics) refreshGraphics(host, updates);
    const auto commit = reinterpret_cast<void (*)(void*)>(host->exeBase + saveWorldSettingsRva);
    commit(game);
    write(game, activeSettingsOffset, -1);
    return true;
}

} // namespace live_ui
