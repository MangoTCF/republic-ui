#include "new_game_view.h"
#include "compact_widgets.h"
#include "simulation_rules.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <string_view>
#include <unordered_map>

#include "native_render.h"
#include "tesmio_api.h"
#include "review_capture.h"

namespace live_ui {
namespace {

using Byte = unsigned char;

constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t selectorOffset = 0x5074;
constexpr std::size_t mapsBegin = 0xd38;
constexpr std::size_t mapsEnd = 0xd40;
constexpr std::size_t selectedMap = 0xd50;
constexpr std::size_t pageOffset = 0x5c88;
constexpr std::size_t mapRecordSize = 0x718;
constexpr int mapsPerPage = 8;
constexpr int mapSelector = 0x63;
constexpr int setupSelector = 3;
constexpr std::size_t randomStage = 0x14df9;
constexpr std::size_t missingItems = 0xadd1;
constexpr std::size_t pendingLaunch = 0x9dec9a;
constexpr std::size_t campaignLaunch = 0x9ddc74;
constexpr std::size_t archiveLaunch = 0x9ddc77;
constexpr std::size_t launchPath = 0x9deca0;

struct Maps {
    const Byte* first = nullptr;
    int count = 0;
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

std::string text(const TsmHost* host, const wchar_t* wide, int capacity)
{
    if (!wide || !host->readablePtr(wide, sizeof(wchar_t) * capacity)) return {};
    const auto* end = std::wmemchr(wide, L'\0', capacity);
    if (!end || end == wide) return {};
    const int count = static_cast<int>(end - wide);
    const int length = WideCharToMultiByte(CP_UTF8, 0, wide, count, nullptr, 0, nullptr, nullptr);
    if (!length) return {};
    std::string result(static_cast<std::size_t>(length), '\0');
    if (!WideCharToMultiByte(CP_UTF8, 0, wide, count, result.data(), length, nullptr, nullptr)) return {};
    return result;
}

std::string localized(const TsmHost* host, int id, const char* fallback)
{
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Lookup>(host->exeBase, 0x8b1930);
    const auto* label = lookup ? lookup(host->exeBase + 0x9e15a0, id) : nullptr;
    auto translated = text(host, label, 256);
    return translated.empty() ? fallback : translated;
}

bool matchesGame(const TsmHost* host, const void* game, int selector = mapSelector)
{
    constexpr std::size_t setupRva = 0x2a0300;
    constexpr Byte signature[]{0x48, 0x89, 0x5c, 0x24, 0x18, 0x55, 0x56, 0x57,
                               0x48, 0x8d, 0xac, 0x24, 0x90, 0xfd, 0xff, 0xff};
    return host && host->exeBase && host->exeSize == 0xae9000 && game == host->exeBase + gameRva &&
           read<int>(game, selectorOffset) == selector && read<int>(game, 0x5480) <= 0 && !read<Byte>(game, 0xadd0) &&
           !read<Byte>(host->exeBase, 0x9dec98) && !read<Byte>(host->exeBase, pendingLaunch) &&
           !std::memcmp(host->exeBase + setupRva, signature, sizeof signature);
}

Maps maps(const TsmHost* host, const void* game)
{
    const auto begin = read<std::uintptr_t>(game, mapsBegin);
    const auto end = read<std::uintptr_t>(game, mapsEnd);
    if (!begin || end <= begin || (end - begin) % mapRecordSize || (end - begin) / mapRecordSize > 2048) return {};
    const auto* first = reinterpret_cast<const Byte*>(begin);
    if (!host->readablePtr(first, end - begin)) return {};
    return {first, static_cast<int>((end - begin) / mapRecordSize)};
}

const char* terminated(const Byte* record, std::size_t offset, std::size_t capacity)
{
    const auto* value = reinterpret_cast<const char*>(record + offset);
    return std::memchr(value, 0, capacity) ? value : nullptr;
}

CustomMap readMap(const TsmHost* host, Maps list, int index)
{
    if (index < 0 || index >= list.count) return {};
    const auto* record = list.first + mapRecordSize * static_cast<std::size_t>(index);
    const int family = read<int>(record, 0x30c);
    const auto* label = family != 3 ? read<const wchar_t*>(record, 0) : nullptr;
    const auto* inlineLabel = reinterpret_cast<const wchar_t*>(record + 8);
    const auto* folder = terminated(record, 0x208, 0x104);
    const bool newer = record[0x310];
    const bool missingPack = record[0x311];
    const bool store = record[0x313];
    const auto* url = terminated(record, 0x314, 256);
    CustomMap map;
    map.index = index;
    map.canContinue = !newer && !missingPack && !store && folder && *folder;
    map.canViewStore = !newer && !missingPack && store && url && !std::strncmp(url, "https://", 8);
    map.name = text(host, label ? label : inlineLabel, 256);
    if (map.name.empty()) map.name = folder && *folder ? folder : "Unavailable map";
    if (family == 1 || family == 2) map.description = localized(host, 0x2f4 + family, "");
    else if (family == 3) map.description = localized(host, 0x9ca3, "Workshop map");
    if (family == 3) map.preview = "terrain5/previewimage.png";
    else if (folder && *folder) map.preview = std::string(folder) + "/previewimage.png";
    if (newer) map.unavailableReason = localized(host, 0x2ee, "This map requires a newer game version.");
    else if (missingPack || store) map.unavailableReason = localized(host, 0xded0, "DLC content is required");
    return map;
}

Sprite thumbnail(const TsmHost* host, const std::string& path)
{
    if (path.empty()) return {};
    static ID3D11DeviceContext* previousContext = nullptr;
    static std::unordered_map<std::string, const void*> cached;
    auto* context = immediateContext(host);
    if (context != previousContext) {
        cached.clear();
        previousContext = context;
    }
    if (const auto found = cached.find(path); found != cached.end()) return managedSprite(host, found->second);
    using Create = void* (*)(void*, const char*);
    const auto create = read<Create>(host->exeBase, 0x8b1518);
    auto* texture = create ? create(host->exeBase + 0xa34d90, path.c_str()) : nullptr;
    if (!texture || !host->readablePtr(texture, sizeof(void*))) return {};
    const auto* vtable = read<const Byte*>(texture, 0);
    if (!vtable || !host->readablePtr(vtable, 0x18)) return {};
    using Load = void (*)(void*, const char*, int, int, int, int);
    const auto load = read<Load>(vtable, 0x10);
    if (!load) return {};
    load(texture, path.c_str(), 0, 0, 1, 0);
    cached.emplace(path, texture);
    return managedSprite(host, texture);
}

void sound(const TsmHost* host, void* game, const char* key)
{
    if (!read<void*>(game, 0xfda8)) return;
    const auto play = reinterpret_cast<void (*)(void*, const char*, bool)>(host->exeBase + 0x422e60);
    play(game, key, true);
}

using simulation::Choice;
using simulation::rules;

constexpr Choice difficulties[]{
    {0x2e4, "Very easy"}, {0x2e5, "Easy"}, {0x2e6, "Medium"}, {0x2e7, "Hard"},
    {0xe6aa, "Realistic"}, {0x2e8, "Custom"},
};
constexpr Choice years[]{
    {0x2ea, "1960"}, {0, "1970"}, {0, "1980"}, {0, "1930"},
    {0, "1940"}, {0, "1950"}, {0, "1920"},
};
constexpr Choice initialBuildings[]{
    {0x9a96, "Don't build anything"}, {0x9a97, "Build cities"}, {0x9a98, "Build cities and roads"},
};
struct Slider {
    std::size_t offset;
    Choice label;
};
constexpr Slider terrainSliders[]{
    {0x14058, {0x9a91, "Amount of lakes"}}, {0x14060, {0x9a92, "Amount of hills"}},
    {0x14070, {0x9a9a, "Terrain height"}}, {0x14078, {0x9a94, "Tree density"}},
    {0x14080, {0x9a95, "Forest amount"}}, {0x14088, {0x9a9d, "Rivers"}},
};
constexpr Slider townSlider{0x14068, {0x9a93, "Amount of towns"}};

struct Terrain {
    NewGameSetupAction action;
    Choice label;
    const char* path;
};
constexpr Terrain randomMaps[]{
    {NewGameSetupAction::Temperate, {0x9f03, "Create new default map"}, "terrainblank"},
    {NewGameSetupAction::Desert, {0x9f04, "Create new desert map"}, "dlc2/terrains_new/terrain_desert"},
    {NewGameSetupAction::Jungle, {0x9f05, "Create new jungle map"}, "dlc2/terrains_new/terrain_jungle"},
    {NewGameSetupAction::Siberia, {0x9f06, "Create new Siberian map"}, "dlc2/terrains_new/terrain_siberia"},
};

std::string caption(const TsmHost* host, Choice choice)
{
    auto label = choice.id ? localized(host, choice.id, choice.fallback) : choice.fallback;
    const auto end = label.find_last_not_of(" \r\n\t");
    if (end != std::string::npos) label.resize(end + 1);
    return label;
}

const Byte* setupMap(const TsmHost* host, const void* game, int index)
{
    const auto list = maps(host, game);
    if (index < 0 || index >= list.count) return nullptr;
    const auto* record = list.first + mapRecordSize * static_cast<std::size_t>(index);
    const auto* folder = terminated(record, 0x208, 0x104);
    if (!folder || !*folder || record[0x310] || record[0x311] || record[0x313]) return nullptr;
    return record;
}

using ReadProfile = const std::uint64_t* (*)(void*, std::uint64_t*);

struct ProfileIdentity {
    void* account = nullptr;
    ReadProfile query = nullptr;
};

ProfileIdentity profileIdentity(const TsmHost* host, const void* game)
{
    const auto* owner = read<const Byte*>(game, 0xd450);
    if (!owner || !host->readablePtr(owner, 0x50)) return {};
    auto* account = read<void*>(owner, 0x48);
    if (!account || !host->readablePtr(account, sizeof(void*))) return {};
    const auto* methods = read<const Byte*>(account, 0);
    if (!methods || !host->readablePtr(methods, 0x18)) return {};
    const auto query = read<ReadProfile>(methods, 0x10);
    if (!query || !host->readablePtr(reinterpret_cast<const void*>(query), 1)) return {};
    return {account, query};
}

bool matchesSetup(const TsmHost* host, const void* game)
{
    constexpr Byte owner[]{0x48, 0x8b, 0xc4, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
    constexpr Byte mapList[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18};
    constexpr Byte verify[]{0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56};
    constexpr Byte difficulty[]{0x8b, 0x81, 0x58, 0x0d, 0, 0, 0x85, 0xc0, 0x75, 0x72};
    constexpr Byte preset[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9, 0x85, 0xd2};
    constexpr Byte resetLimits[]{0x33, 0xc0, 0x48, 0xc7, 0x81, 0xb0, 0x0d, 0, 0};
    return matchesGame(host, game, setupSelector) && !read<Byte>(game, missingItems) &&
           !read<Byte>(game, 0xadd3) && !std::memcmp(host->exeBase + 0x294480, owner, sizeof owner) &&
           !std::memcmp(host->exeBase + 0x290a20, mapList, sizeof mapList) &&
           !std::memcmp(host->exeBase + 0x45f450, verify, sizeof verify) &&
           !std::memcmp(host->exeBase + 0x293dd0, difficulty, sizeof difficulty) &&
           !std::memcmp(host->exeBase + 0x294070, preset, sizeof preset) &&
           !std::memcmp(host->exeBase + 0x2a0220, resetLimits, sizeof resetLimits);
}

int choiceRow(const TsmHost* host, Choice label, const Choice* choices, int count,
              int current, int lower, int upper, int visibleCount = -1)
{
    auto heading = caption(host, label);
    heading += "###";
    heading += std::to_string(label.id);
    const auto currentLabel = current >= 0 && current < count ? caption(host, choices[current]) : std::string{};
    int selection = current;
    ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x * .52f, 260 * ImGui::GetStyle().FontScaleMain));
    if (live_ui::beginCombo(heading.c_str(), currentLabel.c_str())) {
        const int shown = visibleCount < 0 ? count : std::min(count, visibleCount);
        for (int i = 0; i < shown; ++i) {
            ImGui::PushID(i);
            ImGui::BeginDisabled(i < lower || i > upper);
            if (ImGui::Selectable(caption(host, choices[i]).c_str(), i == current)) selection = i;
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return selection;
}

void clampSetup(void* game)
{
    const auto populationMinimum = read<float>(game, 0xdac);
    const auto populationMaximum = read<float>(game, 0xdb0);
    if (populationMinimum <= populationMaximum)
        write(game, 0xd54, std::clamp(read<float>(game, 0xd54), populationMinimum, populationMaximum));
    for (const auto& rule : rules) {
        const int low = read<int>(game, rule.lower);
        const int high = read<int>(game, rule.lower + sizeof(int));
        if (rule.value != 0xd68 && rule.value != 0xd6c && low <= high)
            write(game, rule.value, std::clamp(read<int>(game, rule.value), low, high));
    }
    const int low = read<int>(game, 0xe24);
    const int high = read<int>(game, 0xe28);
    if (low <= high) write(game, 0xd98, std::clamp(read<int>(game, 0xd98), low, high));
}

void drawRules(const TsmHost* host, void* game, const Byte* record)
{
    clampSetup(game);
    if (read<int>(record, 0x308) > 0) {
        const float minimum = std::clamp(read<float>(game, 0xdac), 0.f, 1.f);
        const float maximum = std::clamp(read<float>(game, 0xdb0), minimum, 1.f);
        const float current = read<float>(game, 0xd54);
        const float scale = ImGui::GetStyle().FontScaleMain;
        const auto label = caption(host, {0x280, "Population"});
        char percent[20];
        std::snprintf(percent, sizeof percent, "%.0f%%", static_cast<double>(current) * 100.0);
        ImGui::BeginDisabled(current <= minimum);
        if (ImGui::Button("-##population")) write(game, 0xd54, std::max(minimum, current - .1f));
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::ProgressBar(current, {170 * scale, ImGui::GetFrameHeight()}, percent);
        ImGui::SameLine();
        ImGui::BeginDisabled(current >= maximum);
        if (ImGui::Button("+##population")) write(game, 0xd54, std::min(maximum, current + .1f));
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextUnformatted(label.c_str());
    }

    const auto detectDifficulty = reinterpret_cast<int (*)(const void*)>(host->exeBase + 0x293dd0);
    const auto setDifficulty = reinterpret_cast<void (*)(void*, int)>(host->exeBase + 0x294070);
    const int difficulty = detectDifficulty(game);
    const int newDifficulty = choiceRow(host, {0x2ce, "Overall difficulty"}, difficulties, 6, difficulty, 0, 4);
    if (newDifficulty != difficulty) {
        setDifficulty(game, newDifficulty);
        sound(host, game, "gui_click");
    }

    for (const auto& rule : rules) {
        const int current = read<int>(game, rule.value);
        const int low = read<int>(game, rule.lower);
        const int high = read<int>(game, rule.lower + sizeof(int));
        // Education choice eligibility uses the displayed index, and its stored value runs in reverse.
        const int shown = rule.reverse ? 1 - current : current;
        const int selection = choiceRow(host, rule.label, rule.choices, rule.count, shown, low, high);
        if (selection != shown) {
            write(game, rule.value, rule.reverse ? 1 - selection : selection);
            sound(host, game, "gui_click");
        }
    }

    const int year = read<int>(game, 0xd98);
    const int nextYear = choiceRow(host, {0x2e9, "Year of start"}, years, 7, year,
                                   read<int>(game, 0xe24), read<int>(game, 0xe28),
                                   read<Byte>(host->exeBase, 0x9e083a) ? 7 : 3);
    if (year != nextYear) {
        write(game, 0xd98, nextYear);
        sound(host, game, "gui_click");
    }
}

void* sliderState(const TsmHost* host, const void* game, Slider slider)
{
    auto* state = read<void*>(game, slider.offset);
    return state && host->readablePtr(state, 0x18) ? state : nullptr;
}

bool initializedSlider(const TsmHost* host, const void* game, Slider slider)
{
    const auto* state = sliderState(host, game, slider);
    if (!state) return false;
    const double value = read<double>(state, 0x10);
    return std::isfinite(value) && value >= 0.0 && value <= 1.0;
}

void limitTerrain(const TsmHost* host, void* game, std::size_t preserved)
{
    const auto* kept = sliderState(host, game, terrainSliders[preserved]);
    auto* adjusted = sliderState(host, game, terrainSliders[1 - preserved]);
    constexpr double limit = .8 / .6;
    const auto old = read<double>(adjusted, 0x10);
    const auto bounded = std::min(old, limit - read<double>(kept, 0x10));
    if (old != bounded) write(adjusted, 0x10, bounded);
}

void drawRandomMap(const TsmHost* host, void* game)
{
    constexpr double min = 0.0;
    constexpr double max = 1.0;
    limitTerrain(host, game, 0);
    for (std::size_t i = 0; i < std::size(terrainSliders); ++i) {
        const auto slider = terrainSliders[i];
        auto* state = sliderState(host, game, slider);
        auto value = read<double>(state, 0x10);
        const auto label = caption(host, slider.label);
        bool changed;
        if (slider.offset == 0x14088) {
            int rivers = static_cast<int>(value * 5);
            changed = ImGui::SliderInt(label.c_str(), &rivers, 0, 5, "~%d", ImGuiSliderFlags_AlwaysClamp);
            if (changed) value = static_cast<double>(rivers) / 5;
        } else {
            changed = ImGui::SliderScalar(label.c_str(), ImGuiDataType_Double, &value,
                                          &min, &max, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        }
        if (!changed) continue;
        write(state, 0x10, value);
        if (i < 2) limitTerrain(host, game, i);
    }

    const int mode = read<int>(game, 0x14010);
    const int selected = choiceRow(host, {0x9a99, "Initial buildings"}, initialBuildings, 3, mode, 0, 2);
    if (selected != mode) write(game, 0x14010, selected);
    if (selected) {
        auto* state = sliderState(host, game, townSlider);
        auto value = read<double>(state, 0x10);
        const auto label = caption(host, townSlider.label);
        if (ImGui::SliderScalar(label.c_str(), ImGuiDataType_Double, &value,
                                &min, &max, "%.2f", ImGuiSliderFlags_AlwaysClamp))
            write(state, 0x10, value);
    }
}

} // namespace

CustomMapPage readCustomMaps(const TsmHost* host, const void* game)
{
    if (!matchesGame(host, game)) return {};
    const auto list = maps(host, game);
    if (!list.first) return {};
    CustomMapPage result;
    result.count = list.count;
    result.page = std::clamp(read<int>(game, pageOffset), 0, std::max(0, list.count - 1) / mapsPerPage);
    result.selected = read<int>(game, selectedMap);
    result.selectedMap = readMap(host, list, result.selected);
    result.title = localized(host, 0x258, "Custom game");
    const int first = result.page * mapsPerPage;
    const int end = std::min(first + mapsPerPage, list.count);
    result.maps.reserve(static_cast<std::size_t>(end - first));
    for (int i = first; i < end; ++i) result.maps.push_back(readMap(host, list, i));
    return result;
}

CustomMapCommand drawCustomMaps(const TsmHost* host, const CustomMapPage& page)
{
    using Action = CustomMapCommand::Action;
    CustomMapCommand command;
    if (!page) return command;
    const float scale = ImGui::GetStyle().FontScaleMain;
    const auto area = ImGui::GetContentRegionAvail();
    const int columns = std::clamp(static_cast<int>(area.x / (195 * scale)), 1, 4);
    ImGui::BeginChild("##custom-map-list", {0, std::max(80.f, area.y - 78 * scale)});
    if (ImGui::BeginTable("##map-tiles", columns, ImGuiTableFlags_SizingStretchSame)) {
        for (const auto& map : page.maps) {
            ImGui::TableNextColumn();
            ImGui::PushID(map.index);
            const float width = ImGui::GetContentRegionAvail().x;
            const float side = std::clamp(width - 12 * scale, 48 * scale, 132 * scale);
            const bool selected = page.selected == map.index;
            if (selected) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
            const auto asset = thumbnail(host, map.preview);
            bool pressed = asset.image && ImGui::ImageButton("##preview", asset.image, {side, side}, asset.min, asset.max);
            if (asset.image) review::nameItem((map.name + " preview").c_str());
            if (asset.image && ImGui::IsItemHovered()) live_ui::tooltip("%s", map.name.c_str());
            pressed |= ImGui::Button("##title", {std::max(1.f, width), 48 * scale});
            review::nameItem(map.name.c_str());
            if (selected) ImGui::PopStyleColor();
            const auto low = ImGui::GetItemRectMin();
            const auto high = ImGui::GetItemRectMax();
            auto* draw = ImGui::GetWindowDrawList();
            draw->PushClipRect(low, high, true);
            draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {low.x + 5 * scale, low.y + 4 * scale},
                          ImGui::GetColorU32(ImGuiCol_Text), map.name.c_str(), nullptr, width - 10 * scale);
            draw->PopClipRect();
            if (ImGui::IsItemHovered() && !map.description.empty()) live_ui::tooltip("%s", map.description.c_str());
            if (pressed) command = {selected && (map.canContinue || map.canViewStore) ? Action::Continue : Action::Select, map.index};
            if (!map.unavailableReason.empty()) ImGui::TextDisabled("%s", map.unavailableReason.c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    if (ImGui::Button(localized(host, 0x266, "Back").c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        command = {Action::Back};
    ImGui::SameLine();
    const int total = std::max(0, page.count - 1) / mapsPerPage + 1;
    ImGui::BeginDisabled(page.page <= 0);
    if (ImGui::ArrowButton("##previous", ImGuiDir_Left)) command = {Action::Previous};
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Text("%d / %d", page.page + 1, total);
    ImGui::SameLine();
    ImGui::BeginDisabled(page.page + 1 >= total);
    if (ImGui::ArrowButton("##next", ImGuiDir_Right)) command = {Action::Next};
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!page.selectedMap.canContinue && !page.selectedMap.canViewStore);
    if (ImGui::Button(page.selectedMap.canViewStore ? "View store" : localized(host, 0x2ef, "Continue").c_str()))
        command = {Action::Continue, page.selected};
    ImGui::EndDisabled();
    if (!page.selectedMap.name.empty()) ImGui::TextUnformatted(page.selectedMap.name.c_str());
    return command;
}

bool applyCustomMapAction(const TsmHost* host, void* game, const CustomMapPage& page, CustomMapCommand command)
{
    using Action = CustomMapCommand::Action;
    if (command.action == Action::None || !page || !matchesGame(host, game)) return false;
    const auto list = maps(host, game);
    const int lastPage = std::max(0, list.count - 1) / mapsPerPage;
    if (list.count != page.count || std::clamp(read<int>(game, pageOffset), 0, lastPage) != page.page) return false;
    if (command.action == Action::Back) {
        write(game, selectorOffset, 1);
        sound(host, game, "gui_cancel");
        return true;
    }
    if (command.action == Action::Next || command.action == Action::Previous) {
        const int offset = command.action == Action::Next ? 1 : -1;
        write(game, pageOffset, std::clamp(page.page + offset, 0, lastPage));
        sound(host, game, "gui_click");
        return true;
    }
    const auto map = readMap(host, list, command.index);
    if (map.index < 0) return false;
    if (command.action == Action::Select) {
        write(game, selectedMap, map.index);
        sound(host, game, "gui_click");
        return true;
    }
    if (command.action != Action::Continue || map.index != read<int>(game, selectedMap)) return false;
    if (map.canViewStore) {
        const auto* record = list.first + mapRecordSize * static_cast<std::size_t>(map.index);
        const auto* url = terminated(record, 0x314, 256);
        if (!url) return false;
        std::memcpy(static_cast<Byte*>(game) + 0x5488, url, std::strlen(url) + 1);
        write(game, 0x5480, 0x15c02);
        write(game, 0x5484, 0xded0);
        sound(host, game, "gui_click");
        return true;
    }
    if (!map.canContinue) return false;
    write(game, selectorOffset, setupSelector);
    write<Byte>(game, randomStage, 0);
    const auto setup = reinterpret_cast<void (*)(void*, bool)>(host->exeBase + 0x2a0300);
    setup(game, false);
    sound(host, game, "gui_confirm");
    return true;
}

NewGameSetup readNewGameSetup(const TsmHost* host, const void* game)
{
    if (!matchesSetup(host, game) || !profileIdentity(host, game).query) return {};
    const int index = read<int>(game, selectedMap);
    const auto* record = setupMap(host, game, index);
    if (!record) return {};
    const auto* folder = reinterpret_cast<const char*>(record + 0x208);
    if (read<Byte>(game, randomStage) && !std::strcmp(folder, "terrainblank")) {
        const int mode = read<int>(game, 0x14010);
        if (mode < 0 || mode > 2 || !initializedSlider(host, game, townSlider)) return {};
        for (auto slider : terrainSliders) {
            if (!initializedSlider(host, game, slider)) return {};
        }
        return {index, true, caption(host, {0x9a90, "Random map settings"})};
    }

    const auto* label = read<int>(record, 0x30c) != 3 ? read<const wchar_t*>(record, 0) : nullptr;
    auto name = text(host, label ? label : reinterpret_cast<const wchar_t*>(record + 8), 256);
    return {index, false, name.empty() ? folder : name};
}

NewGameSetupAction drawNewGameSetup(const TsmHost* host, void* game, const NewGameSetup& setup)
{
    using Action = NewGameSetupAction;
    const auto* record = setupMap(host, game, setup.mapIndex);
    if (!record) return Action::None;

    const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    ImGui::BeginChild("##new-republic-fields", {0, -footer});
    if (setup.random) drawRandomMap(host, game);
    else drawRules(host, game, record);
    ImGui::EndChild();

    if (ImGui::Button(caption(host, {0x266, "Back"}).c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        return Action::Back;
    ImGui::SameLine();
    if (!setup.random) {
        const bool random = !std::strcmp(reinterpret_cast<const char*>(record + 0x208), "terrainblank");
        const Choice next = random ? Choice{0x2ef, "Continue"} : Choice{0x29f, "Start a new game"};
        return ImGui::Button(caption(host, next).c_str()) ? Action::Start : Action::None;
    }

    const bool ownsBiomes = read<Byte>(host->exeBase, 0x9e0839) != 0;
    if (live_ui::beginCombo("##biomes", caption(host, {0x29f, "Start a new game"}).c_str(), ImGuiComboFlags_WidthFitPreview)) {
        Action action = Action::None;
        for (const auto& map : randomMaps) {
            ImGui::BeginDisabled(!ownsBiomes && map.action != Action::Temperate);
            if (ImGui::Selectable(caption(host, map.label).c_str())) action = map.action;
            if (!ownsBiomes && map.action != Action::Temperate &&
                ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                live_ui::tooltip("%s", caption(host, {0xded0, "DLC content is required"}).c_str());
            ImGui::EndDisabled();
        }
        ImGui::EndCombo();
        return action;
    }
    return Action::None;
}

bool applyNewGameSetup(const TsmHost* host, void* game, const NewGameSetup& setup, NewGameSetupAction action)
{
    using Action = NewGameSetupAction;
    if (action == Action::None || !setup || !matchesSetup(host, game) ||
        read<int>(game, selectedMap) != setup.mapIndex) return false;
    const auto* record = setupMap(host, game, setup.mapIndex);
    if (!record) return false;
    const auto* folder = reinterpret_cast<const char*>(record + 0x208);
    const bool generated = !std::strcmp(folder, "terrainblank");
    if (setup.random != (generated && read<Byte>(game, randomStage) != 0)) return false;

    if (action == Action::Back) {
        if (setup.random) {
            write<Byte>(game, randomStage, 0);
        } else {
            const auto updateList = reinterpret_cast<void (*)(void*)>(host->exeBase + 0x290a20);
            updateList(game);
            write(game, pageOffset, read<int>(game, selectedMap) / mapsPerPage);
            write(game, selectorOffset, mapSelector);
            write<Byte>(game, missingItems, 0);
        }
        sound(host, game, "gui_cancel");
        return true;
    }
    if (setup.random) {
        const auto terrain = std::find_if(std::begin(randomMaps), std::end(randomMaps),
                                          [action](const Terrain& map) { return map.action == action; });
        if (terrain == std::end(randomMaps) ||
            (action != Action::Temperate && !read<Byte>(host->exeBase, 0x9e0839))) return false;
        folder = terrain->path;
    } else if (action != Action::Start) {
        return false;
    }

    constexpr char defaultName[] = "default";
    constexpr wchar_t defaultCaption[] = L"default";
    auto* state = static_cast<Byte*>(game);
    if (generated && !setup.random) {
        std::memcpy(state + 0xa20, defaultName, sizeof defaultName);
        std::memcpy(state + 0x720, defaultCaption, sizeof defaultCaption);
        write<Byte>(game, randomStage, 1);
        write<Byte>(host->exeBase, archiveLaunch, 0);
        const auto resetLimits = reinterpret_cast<void (*)(void*)>(host->exeBase + 0x2a0220);
        resetLimits(game);
        sound(host, game, "gui_confirm");
        return true;
    }

    using FullPath = void (*)(char*, const char*);
    const auto fullPath = read<FullPath>(host->exeBase, 0x8b13d0);
    const auto profile = profileIdentity(host, game);
    if (!fullPath || !profile.query) return false;
    std::uint64_t storage = 0;
    const auto* identity = profile.query(profile.account, &storage);
    if (!identity || !host->readablePtr(identity, sizeof(*identity))) return false;
    const auto profileName = std::to_string(*identity);

    std::memcpy(state + 0xa20, defaultName, sizeof defaultName);
    std::memcpy(state + 0x720, defaultCaption, sizeof defaultCaption);
    write<Byte>(game, missingItems, 0);
    char header[256]{};
    char absolute[1024]{};
    std::snprintf(header, sizeof header, "%s/headerE.bin", folder);
    fullPath(absolute, header);
    if (!setup.random) {
        const auto verify = reinterpret_cast<void (*)(void*, const char*)>(host->exeBase + 0x45f450);
        verify(game, absolute);
        if (read<std::uintptr_t>(game, 0xf78) != read<std::uintptr_t>(game, 0xf80)) {
            write<Byte>(game, missingItems, 1);
            write<Byte>(host->exeBase, archiveLaunch, 0);
            sound(host, game, "gui_confirm");
            return true;
        }
    }

    // The title dispatcher consumes this state to hand off to the game's loading worker.
    const bool campaign = !std::strcmp(folder, "campaign1") || !std::strcmp(folder, "campaign2") ||
                          !std::strcmp(folder, "campaign3") || !std::strcmp(folder, "dlc5/campaign_map");
    write<Byte>(game, 0x10c0, 0);
    write<Byte>(game, 0xd498, 0);
    write<Byte>(host->exeBase, campaignLaunch, campaign ? 1 : 0);
    write<Byte>(host->exeBase, archiveLaunch, 0);
    if (campaign) {
        constexpr char campaignName[] = "campaign_map";
        std::memcpy(state + 0xa20, campaignName, sizeof campaignName);
    }
    std::memcpy(state + 0xd458, profileName.c_str(), profileName.size() + 1);
    std::memcpy(host->exeBase + launchPath, folder, std::strlen(folder) + 1);
    sound(host, game, "gui_confirm");
    write<Byte>(host->exeBase, pendingLaunch, 1);
    return true;
}

} // namespace live_ui
