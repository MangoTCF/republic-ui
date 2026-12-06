#include "terrain_editor_view.h"
#include "compact_widgets.h"
#include "construction_actions.h"
#include "dialog_view.h"

#include "native_actions.h"
#include "native_render.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace live_ui {
namespace {

using Byte = unsigned char;
constexpr auto gameRva = 0xa1ef20;
constexpr auto worldLoadedRva = 0x9dec98;
constexpr auto editorMode = 0x10c0;
constexpr auto terrainOwnerRva = 0x9ddc88;
constexpr auto toolRegistryOffset = 0xd320;
constexpr auto activeToolOffset = 0xd4c8;
constexpr auto cityMixOffset = 0x14090;

template<typename T> T read(const void* ptr, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const Byte*>(ptr) + offset, sizeof value);
    return value;
}

template<typename T> void write(void* ptr, std::size_t offset, T value)
{
    std::memcpy(static_cast<Byte*>(ptr) + offset, &value, sizeof value);
}

template<std::size_t N> bool bytesAt(const TsmHost* host, std::size_t rva, const Byte (&expected)[N])
{
    return rva < host->exeSize && N <= host->exeSize - rva &&
           std::memcmp(host->exeBase + rva, expected, N) == 0;
}

enum class Page { Terrain, Generator, Erosion, Cities, Borders, Rocks, Trees, Resources };

bool panelBuild(const TsmHost* host, Page page)
{
    constexpr std::size_t callSites[]{0x33d9b6, 0x33d9d6, 0x33d9f6, 0x33da16, 0x33da46, 0x33da76, 0x33daa6, 0x33dac3};
    constexpr Byte calls[][5]{
        {0xe8, 0x65, 0xb8, 0xf0, 0xff}, {0xe8, 0x65, 0x2a, 0xf2, 0xff},
        {0xe8, 0xa5, 0x0d, 0xf2, 0xff}, {0xe8, 0xc5, 0xe9, 0xf1, 0xff},
        {0xe8, 0xe5, 0xd2, 0xf1, 0xff}, {0xe8, 0x85, 0xc4, 0xf0, 0xff},
        {0xe8, 0x95, 0xdb, 0xf0, 0xff}, {0xe8, 0x78, 0x07, 0xf1, 0xff}
    };
    const auto index = static_cast<std::size_t>(page);
    return bytesAt(host, callSites[index], calls[index]);
}

bool worldBuild(const TsmHost* host, const void* game)
{
    if (!host || !host->exeBase || !host->readablePtr || host->exeSize != 0xae9000 ||
        game != host->exeBase + gameRva || !read<Byte>(host->exeBase, worldLoadedRva) ||
        read<std::uint16_t>(host->exeBase, 0) != IMAGE_DOS_SIGNATURE) return false;
    const auto pe = read<std::uint32_t>(host->exeBase, 0x3c);
    return pe <= host->exeSize - 0x58 &&
           read<std::uint32_t>(host->exeBase, pe) == IMAGE_NT_SIGNATURE &&
           read<std::uint16_t>(host->exeBase, pe + 4) == IMAGE_FILE_MACHINE_AMD64 &&
           read<std::uint32_t>(host->exeBase, pe + 8) == 0x6b05a574 &&
           read<std::uint32_t>(host->exeBase, pe + 0x50) == host->exeSize;
}

bool matchesGame(const TsmHost* host, const void* game)
{
    return worldBuild(host, game) && read<Byte>(game, editorMode);
}

struct Span {
    const Byte* first{};
    std::size_t count{};
    std::size_t stride{};
    bool valid{};
    const Byte* row(std::size_t index) const { return first + index * stride; }
};

Span span(const TsmHost* host, const void* owner, std::size_t offset, std::size_t stride, std::size_t capacity)
{
    const auto start = read<std::uintptr_t>(owner, offset);
    const auto end = read<std::uintptr_t>(owner, offset + sizeof(void*));
    if (end == start) return {nullptr, 0, stride, true};
    if (!start || end < start || (end - start) % stride || (end - start) / stride > capacity) return {};
    const auto* first = reinterpret_cast<const Byte*>(start);
    if (!host->readablePtr(first, end - start)) return {};
    return {first, (end - start) / stride, stride, true};
}

struct Terrain {
    Byte* owner{};
    const Byte* data{};
    float width{};
    float depth{};
    float elevation{};
    float offset{};
};

Terrain terrain(const TsmHost* host)
{
    constexpr Byte position[]{0x8b, 0x81, 0x84, 0x08, 0x00, 0x00, 0x89, 0x02, 0x8b, 0x81, 0x88, 0x08, 0x00, 0x00};
    constexpr Byte height[]{0xf3, 0x0f, 0x10, 0x81, 0x9c, 0x08, 0x00, 0x00, 0xc3};
    const auto* engine = static_cast<const Byte*>(host->engineModule);
    if (!engine || !host->readablePtr(engine + 0xf9830, sizeof position) || !host->readablePtr(engine + 0xf9960, sizeof height) ||
        std::memcmp(engine + 0xf9830, position, sizeof position) || std::memcmp(engine + 0xf9960, height, sizeof height)) return {};
    auto* owner = read<Byte*>(host->exeBase, terrainOwnerRva);
    if (!host->readablePtr(owner, 0xf80)) return {};
    const auto* config = read<const Byte*>(owner, 0xf78);
    if (!host->readablePtr(config, 0x8f0)) return {};
    return {owner, config, read<float>(config, 0x87c), read<float>(config, 0x880),
            read<float>(config, 0x89c), read<float>(config, 0x888)};
}

std::string localized(const TsmHost* host, int id, const char* fallback)
{
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Lookup>(host->exeBase, 0x8b1930);
    if (!lookup || id <= 0) return fallback;
    const auto* text = lookup(host->exeBase + 0x9e15a0, id);
    constexpr int limit = 192;
    if (!host->readablePtr(text, sizeof(wchar_t) * limit)) return fallback;
    const auto* end = std::wmemchr(text, L'\0', limit);
    if (!end || end == text) return fallback;
    std::array<char, limit * 4> utf8{};
    const int count = WideCharToMultiByte(CP_UTF8, 0, text, int(end - text), utf8.data(), int(utf8.size()), nullptr, nullptr);
    return count > 0 ? std::string(utf8.data(), std::size_t(count)) : std::string(fallback);
}

std::optional<double> slider(const TsmHost* host, const void* game, std::size_t offset)
{
    const auto* control = read<const Byte*>(game, offset);
    if (!host->readablePtr(control, 0x18)) return {};
    const auto value = read<double>(control, 0x10);
    return std::isfinite(value) && value >= 0 && value <= 1 ? std::optional<double>(value) : std::nullopt;
}

void value(const char* label, double measurement, const char* unit = "")
{
    if (std::isfinite(measurement)) ImGui::Text("%s  %.2f%s", label, measurement, unit);
}

void normalized(const TsmHost* host, const void* game, std::size_t offset, const char* label,
                double scale, double shift = 0.0, const char* unit = "")
{
    if (const auto raw = slider(host, game, offset)) value(label, *raw * scale + shift, unit);
}

bool setSlider(const TsmHost* host, void* game, std::size_t offset, double normalized)
{
    constexpr Byte signature[]{0x66, 0x0f, 0x2f, 0x0d, 0x58, 0x95, 0x8a, 0x00, 0x76, 0x0f};
    auto* control = read<void*>(game, offset);
    if (!std::isfinite(normalized) || !bytesAt(host, 0x0a8240, signature) || !host->readablePtr(control, 0x18))
        return false;
    const auto set = reinterpret_cast<void (*)(void*, double)>(host->exeBase + 0x0a8240);
    set(control, normalized);
    return true;
}

bool editSlider(const TsmHost* host, void* game, std::size_t offset, const char* label, const char* format,
                double scale = 1.0, double shift = 0.0)
{
    const auto raw = slider(host, game, offset);
    if (!raw || !std::isfinite(scale) || !std::isfinite(shift) || scale <= 0.0) return false;
    const double upper = shift + scale;
    double measurement = *raw * scale + shift;
    return ImGui::SliderScalar(label, ImGuiDataType_Double, &measurement, &shift, &upper, format,
                              ImGuiSliderFlags_AlwaysClamp) &&
           setSlider(host, game, offset, (measurement - shift) / scale);
}

bool editFlag(void* owner, std::size_t offset, const char* label)
{
    bool enabled = read<Byte>(owner, offset) != 0;
    if (!live_ui::checkbox(label, &enabled)) return false;
    write(owner, offset, static_cast<Byte>(enabled));
    return true;
}

std::string_view toolKey(const Byte* tool)
{
    const auto* key = reinterpret_cast<const char*>(tool);
    const auto* end = static_cast<const char*>(std::memchr(tool, 0, 64));
    return end ? std::string_view(key, end - key) : std::string_view{};
}

struct ToolLabel {
    const char* key;
    const char* fallback;
};

const Byte* findTool(const Span& registry, std::string_view key)
{
    for (std::size_t i = 0; i < registry.count; ++i) {
        const auto* tool = registry.row(i);
        if (toolKey(tool) == key) return tool;
    }
    return nullptr;
}

void toolLine(const TsmHost* host, const Byte* tool, const char* fallback, const char* status = nullptr)
{
    const auto image = managedSprite(host, read<const void*>(tool, 0x58));
    if (image.image) {
        const auto size = ImGui::GetTextLineHeight() * 1.15f;
        ImGui::Image(image.image, {size, size}, image.min, image.max);
        ImGui::SameLine();
    }
    const auto name = localized(host, read<int>(tool, 0x40), fallback);
    if (status) ImGui::Text("%s  (%s)", name.c_str(), status);
    else ImGui::TextUnformatted(name.c_str());
}

template<std::size_t N> void toolList(const TsmHost* host, void* game, const ToolLabel (&entries)[N])
{
    const auto registry = span(host, game, toolRegistryOffset, 0x2d0, 16384);
    if (!registry.valid || !registry.count) return;
    ImGui::SeparatorText("Tools");
    const auto* active = read<const Byte*>(game, activeToolOffset);
    for (const auto& entry : entries) {
        const auto* tool = findTool(registry, entry.key);
        if (!tool) continue;
        const auto image = managedSprite(host, read<const void*>(tool, 0x58));
        if (image.image) {
            const auto size = ImGui::GetTextLineHeight() * 1.15f;
            ImGui::Image(image.image, {size, size}, image.min, image.max);
            ImGui::SameLine();
        }
        const auto title = localized(host, read<int>(tool, 0x40), entry.fallback);
        ImGui::PushID(entry.key);
        if (ImGui::Selectable(title.c_str(), active == tool)) {
            const int index = static_cast<int>((tool - registry.first) / registry.stride);
            if (active == tool) construction::cancelPlacement(game);
            else construction::activateCatalogueTool(game, index, entry.key);
        }
        ImGui::PopID();
    }
}

enum class Brush { HeightMap, Surface, Erosion, Trees };

void brush(const TsmHost* host, void* game, Brush mode, const Terrain& map = {})
{
    constexpr Byte entry[]{0x48, 0x8b, 0xc4, 0x53, 0x55, 0x56, 0x57, 0x41, 0x54};
    if (!bytesAt(host, 0x24e950, entry)) return;
    ImGui::SeparatorText("Brush");
    const bool innerChanged = editSlider(host, game, 0x1128, "Inner range", "%.1f m", 499.5, 0.5);
    bool outerChanged = false;
    bool strengthChanged = false;
    bool limitChanged = false;
    bool limitToggled = false;
    if (mode != Brush::Trees) {
        outerChanged = editSlider(host, game, 0x1130, "Outer range", "%.1f m", 499.5, 0.5);
        strengthChanged = editSlider(host, game, 0x1138, "Strength", "%.1f %%", 100);
    }
    if (mode == Brush::HeightMap || mode == Brush::Surface) {
        limitToggled = editFlag(game, 0x10c2, "Limit");
        const bool enabled = read<Byte>(game, 0x10c2) != 0;
        if (enabled && mode == Brush::HeightMap)
            limitChanged = editSlider(host, game, 0x1140, "Limit height", "%.1f m", map.elevation, map.offset);
        if (enabled && mode == Brush::Surface)
            limitChanged = editSlider(host, game, 0x1140, "Limit strength", "%.1f %%", 100);
    }

    // Stock brush UI keeps each normalized slider and its placement-engine value in sync.
    if (innerChanged || outerChanged) {
        auto inner = slider(host, game, 0x1128);
        auto outer = slider(host, game, 0x1130);
        if (mode != Brush::Trees && inner && outer && *inner > *outer) {
            if (outerChanged && setSlider(host, game, 0x1128, *outer)) inner = outer;
            else if (innerChanged && setSlider(host, game, 0x1130, *inner)) outer = inner;
        }
        if (inner) write(game, 0x110c, static_cast<float>(*inner) * 499.5f + .5f);
        if (outer) write(game, 0x1110, static_cast<float>(*outer) * 499.5f + .5f);
    }
    if (strengthChanged) {
        if (const auto raw = slider(host, game, 0x1138)) write(game, 0x1114, static_cast<float>(*raw));
    }
    if (limitChanged || limitToggled) {
        if (const auto raw = slider(host, game, 0x1140)) write(game, 0x1118, static_cast<float>(*raw));
    }
    value("Cursor height", read<float>(game, 0xfa0), " m");
}

bool ready(const TsmHost* host, void* game, Page page)
{
    return matchesGame(host, game) && panelBuild(host, page);
}

} // namespace

bool terrainEditorActive(const TsmHost* host, void* game)
{
    return ready(host, game, Page::Terrain);
}

bool drawEditorTerrain(const TsmHost* host, void* game)
{
    if (!ready(host, game, Page::Terrain)) return false;
    const auto map = terrain(host);
    if (!map.data) return false;
    if (std::isfinite(map.width) && std::isfinite(map.depth) && map.width > 0 && map.depth > 0)
        ImGui::Text("Map size  %.2f × %.2f km", double(map.width) / 1000, double(map.depth) / 1000);
    value("Terrain height", map.elevation, " m");
    value("Terrain offset", map.offset, " m");
    editFlag(map.owner, 0x1a, localized(host, 0x32ef, "Show texture").c_str());
    editFlag(map.owner, 0x1c, localized(host, 0x195, "Wireframe").c_str());
    editFlag(map.owner, 0x1d, localized(host, 0x199, "Topography").c_str());
    editFlag(map.owner, 0x1e, localized(host, 0x21f, "Water").c_str());
    brush(host, game, Brush::HeightMap, map);
    constexpr ToolLabel tools[]{{"terrain_raise_editor", "Raise terrain"}, {"terrain_lower_editor", "Lower terrain"},
        {"terrain_level_editor", "Level terrain"}, {"terrain_smooth_editor", "Smooth terrain"},
        {"terrain_fromcenter_editor", "Terrain height from center"}};
    toolList(host, game, tools);
    return true;
}

bool drawEditorGenerator(const TsmHost* host, void* game)
{
    if (!ready(host, game, Page::Generator)) return false;
    constexpr const char* algorithms[]{"Diamond", "Perlin", "Diamond and Perlin"};
    const int selected = read<int>(game, 0x13d88);
    if (selected >= 0 && selected < int(std::size(algorithms)))
        ImGui::Text("Base algorithm  %s", algorithms[selected]);
    if (selected == 0 || selected == 2) value("Diamond coefficient", read<float>(game, 0x13d84));
    if (selected == 1 || selected == 2) {
        value("Perlin scale X", read<float>(game, 0x13d8c));
        value("Perlin scale Y", read<float>(game, 0x13d90));
        value("Perlin height", read<float>(game, 0x13d94));
        value("Perlin multiplier", read<float>(game, 0x13d98));
    }
    ImGui::SeparatorText("Terrain balance");
    constexpr const char* layers[]{"Lakes", "Flats", "Hills"};
    for (std::size_t i = 0; i < std::size(layers); ++i) value(layers[i], read<float>(game, 0x13d50 + i * sizeof(float)));
    ImGui::SeparatorText("Terrain weights");
    for (std::size_t i = 0; i < std::size(layers); ++i) value(layers[i], read<float>(game, 0x13d5c + i * sizeof(float)));
    return true;
}

bool drawEditorErosion(const TsmHost* host, void* game)
{
    if (!ready(host, game, Page::Erosion)) return false;
    editSlider(host, game, 0x13e50, "Erosion angle", "%.1f°", 80, 10);
    editSlider(host, game, 0x13e58, "Rain scale", "%.2f", 1, .01);
    brush(host, game, Brush::Erosion);
    constexpr ToolLabel tools[]{{"terrain_drop_rain", "Rainfall over terrain"}, {"terrain_drop_water", "Drop water"}};
    toolList(host, game, tools);
    return true;
}

bool drawEditorCities(const TsmHost* host, void* game)
{
    if (!ready(host, game, Page::Cities)) return false;
    normalized(host, game, 0x1168, "City area", 500, 50, " m");
    normalized(host, game, 0x11b0, "Road distance", 12, 8, " m");
    const auto buildings = span(host, game, cityMixOffset, sizeof(void*), 1024);
    if (!buildings.valid) return true;
    ImGui::SeparatorText("Building mix");
    if (!buildings.count) ImGui::TextDisabled("No buildings selected");
    const auto selected = read<unsigned>(game, 0x140b4);
    if (ImGui::BeginChild("Building mix", {0, 0})) {
        for (std::size_t i = 0; i < buildings.count; ++i) {
            const auto* tool = read<const Byte*>(buildings.row(i), 0);
            if (!host->readablePtr(tool, 0x60)) continue;
            const auto name = std::string(toolKey(tool));
            toolLine(host, tool, name.empty() ? "Building" : name.c_str(), i == selected ? "selected" : nullptr);
        }
    }
    ImGui::EndChild();
    return true;
}

bool drawEditorBorders(const TsmHost* host, void* game)
{
    if (!ready(host, game, Page::Borders)) return false;
    const auto map = terrain(host);
    if (!map.data) return false;
    const auto edges = span(host, map.data, 0x8b8, sizeof(int), 16384);
    if (!edges.valid) return false;
    std::array<std::size_t, 3> countries{};
    for (std::size_t i = 0; i < edges.count; ++i) {
        const auto country = read<unsigned>(edges.row(i), 0);
        ++countries[country < 2 ? country : 2];
    }
    ImGui::Text("Border sections  %zu", edges.count);
    ImGui::Text("Soviet sections  %zu", countries[1]);
    ImGui::Text("Western sections  %zu", countries[0]);
    if (countries[2]) ImGui::Text("Unclassified sections  %zu", countries[2]);
    constexpr ToolLabel tools[]{{"border_place_polygon", "Place border point"}, {"border_insert_polygon", "Insert border point"},
        {"border_move_polygon", "Move border point"}, {"border_soviet", "Soviet border"}, {"border_west", "Western border"}};
    toolList(host, game, tools);
    return true;
}

bool drawEditorRocks(const TsmHost* host, void* game)
{
    if (!ready(host, game, Page::Rocks)) return false;
    const auto map = terrain(host);
    if (map.data) {
        ImGui::SeparatorText("Generation limits");
        normalized(host, game, 0x1168, "Height start", map.elevation, map.offset, " m");
        normalized(host, game, 0x1170, "Height end", map.elevation, map.offset, " m");
        normalized(host, game, 0x1178, "Height fall", map.elevation, 0, " m");
        normalized(host, game, 0x1180, "Angle start", 90, 0, "°");
        normalized(host, game, 0x1188, "Angle end", 90, 0, "°");
        normalized(host, game, 0x1190, "Angle fall", 90, 0, "°");
    }
    brush(host, game, Brush::Surface);
    constexpr ToolLabel rocks[]{{"paint_rock", "Paint rocks"}, {"erase_rock", "Erase rocks"}};
    constexpr ToolLabel desert[]{{"paint_rock", "Paint rocks"}, {"erase_rock", "Erase rocks"},
                                 {"paint_oasis", "Paint oasis"}, {"erase_oasis", "Erase oasis"}};
    const int climate = map.data ? read<int>(map.data, 0x8ec) : 0;
    if (climate == 1 || climate == 4) toolList(host, game, desert);
    else toolList(host, game, rocks);
    return true;
}

bool drawEditorTrees(const TsmHost* host, void* game)
{
    if (!ready(host, game, Page::Trees)) return false;
    editFlag(game, 0x10dc, localized(host, 0x32e0, "Add trees on click").c_str());
    editFlag(game, 0x10dd, localized(host, 0x3311, "Building and road collision").c_str());
    const auto* owner = read<const Byte*>(host->exeBase, terrainOwnerRva);
    auto* forest = host->readablePtr(owner, 0x1068) ? read<void*>(owner, 0x1060) : nullptr;
    using ClearCursor = void (*)(void*, int, float, void*);
    const auto clear = read<ClearCursor>(host->exeBase, 0x8b1130);
    const bool canSetLine = clear && forest && host->readablePtr(forest, 1);
    ImGui::BeginDisabled(!canSetLine);
    if (editFlag(game, 0x10de, localized(host, 0x330c, "Tree line").c_str()))
        clear(forest, 0, 0.0f, nullptr);
    ImGui::EndDisabled();
    brush(host, game, Brush::Trees);
    constexpr ToolLabel tools[]{{"paint_trees", "Paint trees"}, {"erase_trees", "Erase trees"}};
    toolList(host, game, tools);
    if (ImGui::CollapsingHeader("Automatic forest generation")) {
        editSlider(host, game, 0x13d28, localized(host, 0x9a8b, "Trees multiplier X").c_str(), "%.1f", 200, 1);
        editSlider(host, game, 0x13d30, localized(host, 0x9a8c, "Trees multiplier Z").c_str(), "%.1f", 200, 1);
        editSlider(host, game, 0x13d38, localized(host, 0x9a8d, "Placement precision").c_str(), "%.0f", 15, 1);
        editSlider(host, game, 0x13d40, localized(host, 0x9a8e, "Trees number").c_str(), "%.0f", 300, 1);
        editSlider(host, game, 0x13d48, localized(host, 0x9a8f, "Trees radius").c_str(), "%.1f", 500, 1);
        const bool erase = ImGui::Button(localized(host, 0x9a89, "Delete all trees").c_str());
        ImGui::SameLine();
        const bool fill = ImGui::Button("Fill map with trees");
        if (erase || fill) {
            if (read<const Byte*>(game, activeToolOffset)) construction::cancelPlacement(game);
            requestTreeConfirmation(host, game, fill);
        }
    }
    if (ImGui::CollapsingHeader("Planting selection")) {
        constexpr ToolLabel species[]{
            {"tree_poplar", "Poplar"}, {"tree_beech", "Beech"}, {"tree_pine", "Pine"}, {"tree_bush", "Bush"},
            {"tree_acacia", "Acacia"}, {"afgan_bush", "Afghan bush"}, {"afghan_tree", "Afghan tree"},
            {"afghan_small_tree", "Small Afghan tree"}, {"palma1", "Palm"}, {"palma2", "Palm"},
            {"tallkriak1", "Tall bush"}, {"tallkriak2", "Tall bush"}, {"leafkriak_green", "Leafy bush"},
            {"fjord_oldpine", "Old pine"}, {"fjord_pine", "Pine"}, {"fjord_bush", "Bush"}, {"fjord_small_bush", "Small bush"}
        };
        const auto registry = span(host, game, toolRegistryOffset, 0x2d0, 16384);
        bool found = false;
        for (std::size_t i = 0; i < std::size(species); ++i) {
            if (!read<Byte>(game, 0x10c6 + i)) continue;
            if (const auto* tool = findTool(registry, species[i].key)) {
                toolLine(host, tool, species[i].fallback);
                found = true;
            }
        }
        if (!found) ImGui::TextDisabled("No trees selected");
    }
    return true;
}

bool drawEditorResources(const TsmHost* host, void* game)
{
    if (!ready(host, game, Page::Resources)) return false;
    brush(host, game, Brush::Surface);
    constexpr ToolLabel tools[]{{"paint_coal", "Paint coal"}, {"erase_coal", "Erase coal"},
        {"paint_iron", "Paint iron"}, {"erase_iron", "Erase iron"}, {"paint_oil", "Paint oil"}, {"erase_oil", "Erase oil"},
        {"paint_uranium", "Paint uranium"}, {"erase_uranium", "Erase uranium"},
        {"paint_bauxite", "Paint bauxite"}, {"erase_bauxite", "Erase bauxite"}};
    toolList(host, game, tools);
    return true;
}

namespace {

constexpr std::size_t measurementOwner = 0xd4f0;
constexpr char measurementTool[] = "measurement";
using Position = std::array<float, 3>;

bool measuring(const TsmHost* host, const void* game)
{
    const auto* tool = read<const void*>(game, activeToolOffset);
    return tool && host->readablePtr(tool, sizeof measurementTool) &&
        std::memcmp(tool, measurementTool, sizeof measurementTool) == 0;
}

struct Measurements {
    Byte* state{};
    Span points;
    Span segments;

    bool valid() const { return state && points.valid && segments.valid &&
        segments.count == (points.count ? points.count - 1 : 0); }
};

Measurements measurements(const TsmHost* host, const void* game)
{
    auto* state = read<Byte*>(game, measurementOwner);
    if (!host->readablePtr(state, 0x451)) return {};
    return {state, span(host, state, 0x10, sizeof(Position), 4096), span(host, state, 0x28, 0x30, 4095)};
}

template<class Fn> Fn measurementAction(const TsmHost* host, std::size_t rva)
{
    return reinterpret_cast<Fn>(host->exeBase + rva);
}

bool canUpdateMeasurement(const TsmHost* host)
{
    constexpr Byte remove[]{0x40, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0x41, 0x10};
    constexpr Byte segment[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10};
    constexpr Byte totals[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x48, 0x08, 0x55, 0x56, 0x57};
    constexpr Byte graph[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x8b, 0x91, 0xb0, 0x00, 0x00, 0x00};
    return bytesAt(host, 0x61c090, remove) && bytesAt(host, 0x61c200, segment) &&
        bytesAt(host, 0x61c300, totals) && bytesAt(host, 0x03a490, graph);
}

void resetMeasurementSummary(const TsmHost* host, Byte* state)
{
    std::memset(state + 0x40, 0, 0x34);
    write(state, 0xc8, read<const void*>(state, 0xc0));
    measurementAction<void (*)(void*)>(host, 0x03a490)(state + 0x288);
}

void eraseMeasurementPoints(const TsmHost* host, const Measurements& view, bool all)
{
    if (!view.valid() || !view.points.count || !canUpdateMeasurement(host)) return;
    const auto erase = measurementAction<void (*)(void*, int)>(host, 0x61c090);
    const int last = static_cast<int>(view.points.count) - 1;
    for (int i = last; i >= (all ? 0 : last); --i) erase(view.state, i);
    if (all || last <= 1) resetMeasurementSummary(host, view.state);
    else {
        measurementAction<void (*)(void*, int, bool)>(host, 0x61c200)(view.state, last - 1, true);
        measurementAction<void (*)(void*)>(host, 0x61c300)(view.state);
    }
    write(view.state, 0x448, -1);
    write(view.state, 0x44c, -1);
}

void refreshMeasurement(const TsmHost* host, const Measurements& view)
{
    if (!read<Byte>(view.state, 0x450) || !canUpdateMeasurement(host)) return;
    write<Byte>(view.state, 0x450, 0);
    if (!view.segments.count) return;
    const auto update = measurementAction<void (*)(void*, int, bool)>(host, 0x61c200);
    for (std::size_t i = 1; i < view.points.count; ++i) update(view.state, static_cast<int>(i), false);
    measurementAction<void (*)(void*)>(host, 0x61c300)(view.state);
}

struct MeasurementUnits {
    float factor = 1.f;
    const char* symbol = "m";
};

MeasurementUnits measurementUnits(const TsmHost* host)
{
    const auto setting = read<int (*)(const void*, const char*)>(host->exeBase, 0x8b10c8);
    return setting && setting(host->exeBase + 0xa07fd0, "UNITS_METRIC_IMPERIAL")
        ? MeasurementUnits{3.2808f, "ft"} : MeasurementUnits{};
}

float horizontalDistance(const Position& a, const Position& b)
{
    return std::hypot(a[0] - b[0], a[2] - b[2]);
}

struct ElevationSample {
    float distance;
    float height;
    int segment;
    int index;
};

void measurementPlot(const TsmHost* host, const Measurements& view, MeasurementUnits units)
{
    if (!view.segments.count) {
        ImGui::TextDisabled("Add at least two points to see the elevation profile.");
        return;
    }
    std::vector<ElevationSample> samples;
    const auto budget = std::max<std::size_t>(2, 1024 / view.segments.count);
    float distance = 0;
    for (std::size_t i = 0; i < view.segments.count; ++i) {
        const auto segment = span(host, view.segments.row(i), 0x18, 0x24, 65536);
        if (!segment.valid || segment.count < 2) return;
        const auto origin = read<Position>(segment.first, 8);
        const auto step = std::max<std::size_t>(1, (segment.count - 1) / budget);
        for (std::size_t j = 0;; j = std::min(j + step, segment.count - 1)) {
            const auto position = read<Position>(segment.row(j), 8);
            const float x = distance + horizontalDistance(position, origin);
            if (!std::isfinite(x) || !std::isfinite(position[1])) return;
            samples.push_back({x * units.factor, position[1] * units.factor, static_cast<int>(i), static_cast<int>(j)});
            if (j + 1 == segment.count) {
                distance = x;
                break;
            }
        }
    }
    if (samples.size() < 2 || samples.back().distance <= 0.001f) return;
    const float minimum = read<float>(view.state, 0x40) * units.factor;
    const float maximum = read<float>(view.state, 0x44) * units.factor;
    if (!std::isfinite(minimum) || !std::isfinite(maximum) || maximum < minimum) return;
    const float margin = std::max(.5f, (maximum - minimum) * .06f);
    const float yMin = minimum - margin;
    const float yMax = maximum + margin;
    const ImVec2 size{ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 7.f};
    if (size.x <= 0) return;
    ImGui::InvisibleButton("Elevation profile", size);
    review::nameItem("Elevation chart");
    const auto origin = ImGui::GetItemRectMin();
    const auto end = ImGui::GetItemRectMax();
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(origin, end, ImGui::GetColorU32(ImGuiCol_FrameBg));
    const auto grid = ImGui::GetColorU32(ImGuiCol_Border, .55f);
    for (int line = 1; line < 4; ++line) {
        const float y = origin.y + size.y * (line * .25f);
        draw->AddLine({origin.x, y}, {end.x, y}, grid);
    }
    const auto project = [&](const ElevationSample& sample) -> ImVec2 {
        const auto normalized = std::clamp((sample.height - yMin) / (yMax - yMin), 0.f, 1.f);
        return {origin.x + size.x * (sample.distance / samples.back().distance), end.y - size.y * normalized};
    };
    const auto selectedColor = ImGui::GetColorU32(ImGuiCol_CheckMark);
    const auto lineColor = ImGui::GetColorU32(ImGuiCol_Text, .88f);
    for (std::size_t i = 1; i < samples.size(); ++i)
        draw->AddLine(project(samples[i - 1]), project(samples[i]), lineColor, 2.f);
    if (ImGui::IsItemHovered()) {
        const float mouseX = ImGui::GetIO().MousePos.x;
        const float target = (mouseX - origin.x) / size.x * samples.back().distance;
        auto nearest = std::lower_bound(samples.begin(), samples.end(), target,
                                       [](const ElevationSample& sample, float value) { return sample.distance < value; });
        if (nearest == samples.end()) --nearest;
        else if (nearest != samples.begin() && target - (nearest - 1)->distance < nearest->distance - target) --nearest;
        const auto point = project(*nearest);
        draw->AddLine({point.x, origin.y}, {point.x, end.y}, selectedColor);
        draw->AddCircleFilled(point, 4.f, selectedColor);
        ImGui::SetTooltip("Segment %d\nDistance %.1f %s\nElevation %.2f %s", nearest->segment + 1,
                          double(nearest->distance), units.symbol, double(nearest->height), units.symbol);
        write(view.state, 0x44c, nearest->segment);
        write(view.state, 0x448, nearest->index);
    }
    const auto heightAxis = localized(host, 0x4e92, "Height");
    const auto distanceAxis = localized(host, 0x1c3, "Ground distance");
    ImGui::TextDisabled("%s (%.1f–%.1f %s) / %s (0–%.0f %s)", heightAxis.c_str(), double(yMin), double(yMax),
                        units.symbol, distanceAxis.c_str(), double(samples.back().distance), units.symbol);
}

} // namespace

bool measurementWindowSupported(const TsmHost* host, void* game, const void* window)
{
    if (!window || !worldBuild(host, game) || !host->readablePtr(window, 0x24c) ||
        read<Byte>(window, 0) || read<Byte>(window, 1) || read<int>(window, 0x34) != 0x1d ||
        read<int>(window, 0x38) != 0x97fa || read<int>(window, 0x248) != 4 || read<int>(window, 0x23c) ||
        read<const void*>(window, 0x240)) return false;
    constexpr Byte frame[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x40};
    constexpr Byte input[]{0x48, 0x8b, 0xc4, 0x53, 0x56, 0x57, 0x41, 0x56, 0x41, 0x57};
    return bytesAt(host, 0x848540, frame) && bytesAt(host, 0x61f3d0, input) && measurements(host, game).valid();
}

const void* activeMeasurementWindow(const TsmHost* host, void* game)
{
    if (!worldBuild(host, game)) return nullptr;
    const auto list = span(host, game, 0xcb60, sizeof(void*), 1024);
    for (std::size_t i = 0; i < list.count; ++i) {
        const auto* window = read<const void*>(list.row(i), 0);
        if (measurementWindowSupported(host, game, window)) return window;
    }
    return nullptr;
}

void leaveMeasurement(const TsmHost* host, void* game, const void* window, bool stopPicking)
{
    if (!window || activeMeasurementWindow(host, game) != window) return;
    if (measuring(host, game)) {
        write<const void*>(game, activeToolOffset, nullptr);
        auto* state = read<Byte*>(game, measurementOwner);
        write<std::uint16_t>(state, 0x429, 0);
        write(state, 0x42c, -1);
    }
    if (!stopPicking && !native::releaseDetachedWindow(game, window))
        write<Byte>(const_cast<void*>(window), 0, 1);
}

void drawMeasurementView(const TsmHost* host, void* game, const void* window)
{
    if (!measurementWindowSupported(host, game, window)) return;
    const auto view = measurements(host, game);
    refreshMeasurement(host, view);
    const auto units = measurementUnits(host);
    const bool active = measuring(host, game);
    constexpr Byte lookup[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10};
    const auto* tool = read<const void*>(game, activeToolOffset);
    ImGui::BeginDisabled(tool && !active);
    if (ImGui::Button(active ? "Pause picking" : "Pick points on map")) {
        if (active) leaveMeasurement(host, game, window, true);
        else if (bytesAt(host, 0x03d8d0, lookup)) {
            const auto find = measurementAction<const void* (*)(void*, const char*)>(host, 0x03d8d0);
            const auto* record = find(game, measurementTool);
            if (record) write(game, activeToolOffset, record);
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Close")) {
        leaveMeasurement(host, game, window, false);
        return;
    }
    const std::array options{
        std::pair{0x1bc, "Show terrain height"}, std::pair{0x1bd, "Show bridge pillar distances"},
        std::pair{0x1be, "Show segment details"},
    };
    for (std::size_t i = 0; i < options.size(); ++i) {
        const auto [id, fallback] = options[i];
        const auto label = localized(host, id, fallback);
        bool checked = read<Byte>(view.state, 0x444 + i) != 0;
        if (live_ui::checkbox(label.c_str(), &checked)) write(view.state, 0x444 + i, static_cast<Byte>(checked));
    }
    ImGui::Separator();
    ImGui::Text("Measurement points (%zu)", view.points.count);
    const auto countLabel = "Measurement points (" + std::to_string(view.points.count) + ")";
    review::nameHoverRegion(countLabel.c_str());
    ImGui::BeginDisabled(!view.points.count || !canUpdateMeasurement(host));
    const bool remove = ImGui::SmallButton("Delete last point");
    ImGui::SameLine();
    const bool clear = ImGui::SmallButton("Clear points");
    ImGui::EndDisabled();
    if (remove || clear) {
        eraseMeasurementPoints(host, view, clear);
        return;
    }
    if (view.points.count < 2) {
        ImGui::TextWrapped("Click to add points. Drag a point on the map to move it.");
        return;
    }
    if (!active) {
        write(view.state, 0x448, -1);
        write(view.state, 0x44c, -1);
    }
    if (ImGui::BeginTabBar("Measurements")) {
        if (ImGui::BeginTabItem("Elevation profile")) {
            const auto unit = units.factor == 1.f ? " m" : " ft";
            value("Air distance", read<float>(view.state, 0x48) * units.factor, unit);
            value("Ground distance", read<float>(view.state, 0x4c) * units.factor, unit);
            ImGui::Text("Elevation change  %+.2f %s", double(read<float>(view.state, 0x50) * units.factor), units.symbol);
            ImGui::Text("Elevation range  %.2f to %.2f %s", double(read<float>(view.state, 0x40) * units.factor),
                        double(read<float>(view.state, 0x44) * units.factor), units.symbol);
            measurementPlot(host, view, units);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Points")) {
            if (ImGui::BeginTable("Point coordinates", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                                  {0, ImGui::GetTextLineHeightWithSpacing() * 8.f})) {
                for (const auto* column : {"Point", "Map X", "Map Z", "Elevation"}) ImGui::TableSetupColumn(column);
                ImGui::TableHeadersRow();
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(view.points.count));
                while (clipper.Step()) {
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                        const auto point = read<Position>(view.points.row(i), 0);
                        ImGui::PushID(i);
                        ImGui::TableNextColumn();
                        const auto label = "P" + std::to_string(i + 1);
                        ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_SpanAllColumns);
                        if (ImGui::IsItemHovered()) write(view.state, 0x44c, i);
                        for (const int axis : {0, 2, 1}) {
                            ImGui::TableNextColumn();
                            ImGui::Text("%.1f %s", double(point[axis] * units.factor), units.symbol);
                        }
                        ImGui::PopID();
                    }
                }
                ImGui::EndTable();
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Road types")) {
            if (ImGui::BeginTable("Terrain suitability", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("Road type");
                ImGui::TableSetupColumn(localized(host, 0x1c8, "Direct").c_str());
                ImGui::TableSetupColumn(localized(host, 0x1c9, "With grading").c_str());
                ImGui::TableHeadersRow();
                for (int i = 0; i < 3; ++i) {
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(localized(host, 0x1cb + i, "Road").c_str());
                    for (int column = 0; column < 2; ++column) {
                        ImGui::TableNextColumn();
                        const bool feasible = i == 2 || read<Byte>(view.state, 0x70 + i * 2 + column);
                        ImGui::TextUnformatted(feasible ? "Suitable" : "Too steep");
                    }
                }
                ImGui::EndTable();
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

void renderMeasurementMarkers(const TsmHost* host, void* game, const void* window)
{
    if (!measurementWindowSupported(host, game, window)) return;
    const auto view = measurements(host, game);
    constexpr Byte markers[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x78, 0x18};
    if (view.points.count && bytesAt(host, 0x61e2b0, markers))
        measurementAction<void (*)(void*)>(host, 0x61e2b0)(view.state);
    if (!measuring(host, game) || ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) ||
        (!read<Byte>(view.state, 0x444) && !read<Byte>(view.state, 0x445) &&
         !read<Byte>(view.state, 0x446))) return;
    // The map input handler formats localized height, bridge and segment details here.
    constexpr int limit = 1024;
    auto* text = reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(game) + 0xd640);
    const auto* end = std::wmemchr(text, L'\0', limit);
    if (!end) return;
    while (text < end && (*text == L'\r' || *text == L'\n')) ++text;
    std::array<char, limit * 4> utf8{};
    const int count = WideCharToMultiByte(CP_UTF8, 0, text, int(end - text), utf8.data(), int(utf8.size()), nullptr, nullptr);
    if (count > 0) ImGui::SetTooltip("%s", utf8.data());
}

} // namespace live_ui
