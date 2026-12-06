#include "hud_extras.h"
#include "compact_widgets.h"

#include "native_render.h"
#include "notifications_view.h"
#include "quick_tools.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

namespace live_ui {
namespace {

using Byte = unsigned char;
constexpr auto gameRva = 0xa1ef20;
constexpr auto worldLoadedRva = 0x9dec98;
constexpr auto cameraOffset = 0x40;
constexpr auto minimapOffset = 0xd4a0;
constexpr auto terrainOwnerRva = 0x9ddc88;
constexpr auto cityListRva = 0xa2f308;
constexpr auto cameraPositionRva = 0xa33dd0;
constexpr auto cameraYawRva = 0xa33de0;
constexpr auto cameraMarkerRva = 0xa2a868;
constexpr auto mapFrameRva = 0xa2a870;
constexpr auto minimapCityIconRva = 0xa2a2f0;
constexpr auto minimapOpenIconRva = 0xa2a330;
constexpr auto minimapScaleIconRva = 0xa2a3c8;
constexpr auto researchOnRva = 0xa3342b;
constexpr auto moveCameraRva = 0x0179b0;
constexpr auto cycleCameraRva = 0x017820;
constexpr auto stopCameraRva = 0x017840;
constexpr auto returnCameraRva = 0x017e80;
constexpr auto shouldReturnCameraRva = 0x017f50;

template<typename T> T read(const void* ptr, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const Byte*>(ptr) + offset, sizeof value);
    return value;
}

template<typename T> void write(void* ptr, std::size_t offset, const T& value)
{
    std::memcpy(static_cast<Byte*>(ptr) + offset, &value, sizeof value);
}

bool writable(void* ptr, std::size_t size)
{
    MEMORY_BASIC_INFORMATION memory{};
    if (!ptr || !VirtualQuery(ptr, &memory, sizeof memory) || memory.State != MEM_COMMIT ||
        (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
        !(memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
    const auto offset = reinterpret_cast<std::uintptr_t>(ptr) - reinterpret_cast<std::uintptr_t>(memory.BaseAddress);
    return offset <= memory.RegionSize && size <= memory.RegionSize - offset;
}

template<std::size_t N> bool bytesAt(const TsmHost* host, std::size_t rva, const Byte (&expected)[N])
{
    return rva < host->exeSize && N <= host->exeSize - rva &&
           std::memcmp(host->exeBase + rva, expected, N) == 0;
}

bool matchesGame(const TsmHost* host, const void* game)
{
    if (!host || !host->exeBase || !host->engineModule || !host->readablePtr ||
        host->exeSize != 0xae9000 || game != host->exeBase + gameRva ||
        !read<Byte>(host->exeBase, worldLoadedRva) ||
        read<std::uint16_t>(host->exeBase, 0) != IMAGE_DOS_SIGNATURE) return false;
    const auto pe = read<std::uint32_t>(host->exeBase, 0x3c);
    return pe <= host->exeSize - 0x58 &&
           read<std::uint32_t>(host->exeBase, pe) == IMAGE_NT_SIGNATURE &&
           read<std::uint16_t>(host->exeBase, pe + 4) == IMAGE_FILE_MACHINE_AMD64 &&
           read<std::uint32_t>(host->exeBase, pe + 8) == 0x6b05a574 &&
           read<std::uint32_t>(host->exeBase, pe + 0x50) == host->exeSize;
}

struct Terrain {
    Byte* widget{};
    float width{};
    float depth{};
    float elevation{};
    float waterline{};
    bool desert{};
    Sprite height;
    Sprite land;
    Sprite minerals;
    Sprite minerals2;
};

Terrain readTerrain(const TsmHost* host, void* game)
{
    constexpr Byte drawMap[]{0x48, 0x8b, 0xc4, 0x55, 0x53, 0x56, 0x57, 0x41, 0x56, 0x48, 0x8d, 0xa8, 0x28};
    constexpr Byte mapRoot[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0xc6, 0x05, 0x20, 0x87, 0x53, 0x00, 0x00};
    constexpr Byte position[]{0x8b, 0x81, 0x84, 0x08, 0x00, 0x00, 0x89, 0x02, 0x8b, 0x81, 0x88, 0x08, 0x00, 0x00};
    constexpr Byte height[]{0xf3, 0x0f, 0x10, 0x81, 0x9c, 0x08, 0x00, 0x00, 0xc3};
    const auto* engine = static_cast<const Byte*>(host->engineModule);
    if (!bytesAt(host, 0x4e42f0, drawMap) || !bytesAt(host, 0x4e77e0, mapRoot) ||
        !host->readablePtr(engine + 0xf9830, sizeof position) || !host->readablePtr(engine + 0xf9960, sizeof height) ||
        std::memcmp(engine + 0xf9830, position, sizeof position) ||
        std::memcmp(engine + 0xf9960, height, sizeof height)) return {};

    auto* widget = read<Byte*>(game, minimapOffset);
    const auto* owner = read<const Byte*>(host->exeBase, terrainOwnerRva);
    if (!host->readablePtr(widget, 0x6a) || !host->readablePtr(owner, 0xfb0)) return {};
    const auto* terrain = read<const Byte*>(owner, 0xf78);
    if (!host->readablePtr(terrain, 0x8f0)) return {};
    Terrain result;
    result.widget = widget;
    result.width = read<float>(terrain, 0x87c);
    result.depth = read<float>(terrain, 0x880);
    result.elevation = read<float>(terrain, 0x89c);
    result.waterline = read<float>(terrain, 0x888);
    if (!std::isfinite(result.width) || result.width <= 0 ||
        !std::isfinite(result.depth) || result.depth <= 0 ||
        !std::isfinite(result.elevation) || result.elevation <= 0 ||
        !std::isfinite(result.waterline)) return {};
    const auto climate = read<int>(terrain, 0x8ec);
    result.desert = climate == 1 || climate == 4;
    result.height = managedSprite(host, read<const void*>(terrain, 0x210));
    result.land = managedSprite(host, read<const void*>(terrain, 0x158));
    result.minerals = managedSprite(host, read<const void*>(owner, 0xfa0));
    result.minerals2 = managedSprite(host, read<const void*>(owner, 0xfa8));
    return result;
}

struct MapParameters {
    float elevation;
    float waterline;
    float desert;
    float layer;
    std::array<float, 4> channel;
};

template<typename T> struct Release {
    void operator()(T* ptr) const { if (ptr) ptr->Release(); }
};

template<typename T> using Com = std::unique_ptr<T, Release<T>>;

struct MapShader {
    ID3D11DeviceContext* context{};
    Com<ID3D11Device> device;
    Com<ID3D11PixelShader> pixel;
    Com<ID3D11Buffer> constants;
    ID3D11ShaderResourceView* previousView{};
    ID3D11Buffer* previousBuffer{};
} mapShader;

// Match the thresholds and land-mask channel mapping of the game's MinimapColors passes.
constexpr char mapShaderSource[] = R"hlsl(
Texture2D inputMap : register(t0);
Texture2D landMask : register(t1);
SamplerState linearSampler : register(s0);
cbuffer TerrainAppearance : register(b1)
{
    float elevation;
    float waterline;
    float desert;
    float layer;
    float4 channel;
};
float4 main(float4 position : SV_POSITION, float4 tint : COLOR0, float2 uv : TEXCOORD0) : SV_Target
{
    uv.y = 1 - uv.y;
    float4 sampleValue = inputMap.Sample(linearSampler, uv);
    if (layer > .5f) return float4(tint.rgb, saturate(dot(sampleValue, channel)));
    float height = sampleValue.r * elevation;
    float aboveSea = height + waterline;
    float east = inputMap.Sample(linearSampler, uv + float2(1.f / 2048.f, 0)).r * elevation;
    float shade = .85f + .3f * saturate((height - east) * .2f);
    bool arid = desert > .5f;
    float3 terrain = float3(251, 242, 185);
    if (aboveSea < 900) terrain = float3(205, 197, 141);
    if (aboveSea < 600) terrain = arid ? float3(215, 180, 145) : float3(209, 215, 145);
    if (aboveSea < 200) terrain = arid ? float3(196, 151, 118) : float3(167, 177, 112);
    if (aboveSea < 100) terrain = arid ? float3(233, 186, 142) : float3(140, 154, 86);
    if (aboveSea <  50) terrain = arid ? float3(231, 195, 167) : float3(122, 141, 90);
    if (aboveSea <=  0) terrain = aboveSea < -10 ? float3(75, 104, 121.45f) : float3(94, 130, 152);
    float4 land = landMask.Sample(linearSampler, uv);
    float3 features = float3(189, 179, 167);
    float opacity = land.b;
    if (arid && land.g > 0) {
        features = float3(32, 32, 41.4213f);
        opacity = land.g;
    } else if (land.r > 0) {
        features = float3(243, 229, 51);
        opacity = land.r;
    } else if (land.a > 0) {
        features = arid ? float3(58, 70, 58) : float3(32, 32, 41.4213f);
        opacity = land.a;
    }
    return float4(saturate(lerp(terrain, features, opacity) * (shade / 255.f)), 1);
}
)hlsl";

bool prepareMapShader(const TsmHost* host)
{
    auto* context = immediateContext(host);
    if (!context) return false;
    if (context == mapShader.context) return mapShader.pixel && mapShader.constants;
    mapShader = {};
    mapShader.context = context;
    ID3D11Device* device{};
    context->GetDevice(&device);
    mapShader.device.reset(device);
    if (!device) return false;
    ID3DBlob* compiled{};
    ID3DBlob* errors{};
    const auto result = D3DCompile(mapShaderSource, sizeof mapShaderSource - 1, "Republic minimap",
                                    nullptr, nullptr, "main", "ps_4_0", 0, 0, &compiled, &errors);
    const Com<ID3DBlob> code(compiled);
    const Com<ID3DBlob> diagnostics(errors);
    if (FAILED(result) || !code) {
        if (host->log && diagnostics) host->log("Republic UI minimap shader %s",
                                               static_cast<const char*>(diagnostics->GetBufferPointer()));
        return false;
    }
    ID3D11PixelShader* pixel{};
    if (FAILED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &pixel))) return false;
    mapShader.pixel.reset(pixel);
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = sizeof(MapParameters);
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ID3D11Buffer* constants{};
    if (FAILED(device->CreateBuffer(&desc, nullptr, &constants))) return false;
    mapShader.constants.reset(constants);
    return true;
}

struct MapDraw {
    MapParameters parameters;
    ID3D11ShaderResourceView* mask;
};

void bindMapShader(const ImDrawList*, const ImDrawCmd* cmd)
{
    const auto* draw = static_cast<const MapDraw*>(cmd->UserCallbackData);
    auto* context = mapShader.context;
    auto* constants = mapShader.constants.get();
    context->PSGetShaderResources(1, 1, &mapShader.previousView);
    context->PSGetConstantBuffers(1, 1, &mapShader.previousBuffer);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memcpy(mapped.pData, &draw->parameters, sizeof draw->parameters);
    context->Unmap(constants, 0);
    context->PSSetConstantBuffers(1, 1, &constants);
    context->PSSetShaderResources(1, 1, &draw->mask);
    context->PSSetShader(mapShader.pixel.get(), nullptr, 0);
}

void restoreMapShader(const ImDrawList*, const ImDrawCmd*)
{
    auto* context = mapShader.context;
    context->PSSetShaderResources(1, 1, &mapShader.previousView);
    context->PSSetConstantBuffers(1, 1, &mapShader.previousBuffer);
    if (mapShader.previousView) mapShader.previousView->Release();
    if (mapShader.previousBuffer) mapShader.previousBuffer->Release();
    mapShader.previousView = nullptr;
    mapShader.previousBuffer = nullptr;
}

void drawMapPass(ImDrawList* list, const Sprite& surface, const Sprite& mask,
                 const MapParameters& parameters, ImVec2 min, ImVec2 max)
{
    MapDraw draw{parameters, reinterpret_cast<ID3D11ShaderResourceView*>(static_cast<std::uintptr_t>(mask.image))};
    list->AddCallback(bindMapShader, &draw, sizeof draw);
    list->AddImage(surface.image, min, max, surface.min, surface.max);
    list->AddCallback(restoreMapShader);
    list->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState);
}

constexpr const char* mineralNames[]{"Coal", "Iron", "Oil", "Uranium", "Bauxite"};
constexpr const char* mineralKeys[]{"coal", "iron", "oil", "uranium", "bauxite"};
constexpr unsigned mineralChannels[]{2, 1, 0, 0, 1};
constexpr unsigned mineralCount = std::size(mineralNames);

bool mineralAvailable(const TsmHost* host, const Terrain& map, unsigned mineral)
{
    if (mineral >= mineralCount || !(mineral < 3 ? map.minerals.image : map.minerals2.image)) return false;
    if (!read<Byte>(host->exeBase, researchOnRva)) return true;
    const auto* research = read<const Byte*>(map.widget, 0x20 + sizeof(void*) * mineral);
    return !research || (host->readablePtr(research, 0x124) && read<float>(research, 0x120) >= 1.f);
}

int pinnedMineral(const Terrain& map)
{
    for (unsigned i = 0; i < mineralCount; ++i) {
        if (read<int>(map.widget, 4 + sizeof(int) * i) == 2) return int(i);
    }
    return -1;
}

ImVec2 minimapPosition(const Terrain& map, ImVec2 origin, float size, float x, float z)
{
    return {origin.x + std::clamp(.5f + x / map.width, 0.f, 1.f) * size,
            origin.y + std::clamp(.5f - z / map.depth, 0.f, 1.f) * size};
}

class MinimapLabelSpace {
public:
    MinimapLabelSpace(ImVec2 origin, float size) : origin(origin), cellsPerPixel(side / size) {}

    bool reserve(ImVec2 min, ImVec2 max, bool avoidOccupied = true)
    {
        const auto first = [](float edge) { return std::clamp(int(std::floor(edge)), 0, side - 1); };
        const auto end = [](float edge) { return std::clamp(int(std::ceil(edge)), 1, side); };
        const int x0 = first((min.x - origin.x) * cellsPerPixel), x1 = end((max.x - origin.x) * cellsPerPixel);
        const int y0 = first((min.y - origin.y) * cellsPerPixel), y1 = end((max.y - origin.y) * cellsPerPixel);
        if (avoidOccupied) {
            for (int y = y0; y < y1; ++y)
                if (std::find(rows[y].begin() + x0, rows[y].begin() + x1, true) != rows[y].begin() + x1)
                    return false;
        }
        for (int y = y0; y < y1; ++y)
            std::fill(rows[y].begin() + x0, rows[y].begin() + x1, true);
        return true;
    }

private:
    static constexpr int side = 96;
    std::array<std::array<bool, side>, side> rows{};
    ImVec2 origin;
    float cellsPerPixel;
};

void drawCities(const TsmHost* host, const Terrain& map, ImDrawList* list, ImVec2 min, float size)
{
    const auto first = read<std::uintptr_t>(host->exeBase, cityListRva);
    const auto end = read<std::uintptr_t>(host->exeBase, cityListRva + sizeof(void*));
    if (!first || end < first || (end - first) % sizeof(void*) || (end - first) / sizeof(void*) > 4096 ||
        !host->readablePtr(reinterpret_cast<const void*>(first), end - first)) return;
    constexpr int maxName = 96;
    struct CityLabel { ImVec2 anchor; char text[maxName * 4 + 1]; };
    std::vector<CityLabel> cities;
    cities.reserve((end - first) / sizeof(void*));
    MinimapLabelSpace space(min, size);
    const auto occupyPoint = [&space](ImVec2 point, float radius) {
        space.reserve({point.x - radius, point.y - radius}, {point.x + radius, point.y + radius}, false);
    };
    for (auto entry = end; entry > first;) {
        entry -= sizeof(void*);
        const auto* city = read<const Byte*>(reinterpret_cast<const void*>(entry), 0);
        if (!host->readablePtr(city, 0x10 + maxName * sizeof(wchar_t))) continue;
        const auto x = .5f + read<float>(city, 4) / map.width;
        const auto y = .5f - read<float>(city, 0xc) / map.depth;
        if (!(x > 0 && x < 1 && y > 0 && y < 1)) continue;
        const auto* name = reinterpret_cast<const wchar_t*>(city + 0x10);
        int length = 0;
        while (length < maxName && name[length]) ++length;
        CityLabel label{{min.x + x * size, min.y + y * size}, {}};
        const auto count = WideCharToMultiByte(CP_UTF8, 0, name, length, label.text, sizeof label.text - 1, nullptr, nullptr);
        if (count <= 0) continue;
        cities.push_back(label);
        occupyPoint(label.anchor, 2.f);
        list->AddCircleFilled(label.anchor, 1.5f, IM_COL32_WHITE);
    }

    const auto camera = read<std::array<float, 3>>(host->exeBase, cameraPositionRva);
    if (std::isfinite(camera[0]) && std::isfinite(camera[2]))
        occupyPoint(minimapPosition(map, min, size, camera[0], camera[2]), ImGui::GetFontSize() * 1.14f);

    const ImVec2 max{min.x + size, min.y + size};
    auto* font = ImGui::GetFont();
    const float textSize = ImGui::GetFontSize() * .7f;
    const float gap = std::max(5.f, textSize * .42f);
    const float inset = 4.f;
    const auto mouse = ImGui::GetIO().MousePos;
    const bool hoverMap = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(min, max) && !ImGui::IsMouseDown(0);
    const char* hovered = nullptr;
    float nearest = gap * gap;
    for (const auto& city : cities) {
        const auto extent = font->CalcTextSizeA(textSize, FLT_MAX, 0, city.text);
        const float width = extent.x, height = extent.y;
        const ImVec2 offsets[]{
            {gap, -height / 2}, {-gap - width, -height / 2},
            {-width / 2, -gap - height}, {-width / 2, gap},
            {gap, -gap - height}, {-gap - width, -gap - height},
            {gap, gap}, {-gap - width, gap},
        };
        bool placed = false;
        for (const auto offset : offsets) {
            const ImVec2 position{std::floor(city.anchor.x + offset.x), std::floor(city.anchor.y + offset.y)};
            const ImVec2 farEdge{position.x + width + 2, position.y + height + 2};
            if (position.x < min.x + inset || position.y < min.y + inset ||
                farEdge.x > max.x - inset || farEdge.y > max.y - inset ||
                !space.reserve({position.x - 1, position.y - 1}, farEdge)) continue;
            list->AddText(font, textSize, {position.x + 1, position.y + 1}, IM_COL32(29, 28, 22, 240), city.text);
            list->AddText(font, textSize, position, IM_COL32(255, 252, 221, 255), city.text);
            placed = true;
            break;
        }
        if (!placed && hoverMap) {
            const float dx = mouse.x - city.anchor.x, dy = mouse.y - city.anchor.y;
            const float distance = dx * dx + dy * dy;
            if (distance < nearest) {
                hovered = city.text;
                nearest = distance;
            }
        }
    }
    if (hovered) live_ui::tooltip("%s", hovered);
}

void drawCameraMarker(const TsmHost* host, const Terrain& map, ImDrawList* list, ImVec2 min, float size)
{
    const auto camera = read<std::array<float, 3>>(host->exeBase, cameraPositionRva);
    const auto yaw = read<float>(host->exeBase, cameraYawRva);
    if (!std::isfinite(camera[0]) || !std::isfinite(camera[2]) || !std::isfinite(yaw)) return;
    const auto position = minimapPosition(map, min, size, camera[0], camera[2]);
    const float length = ImGui::GetFontSize() * .8f;
    const float sine = std::sin(yaw);
    const float cosine = std::cos(yaw);
    const auto rotate = [&](float x, float y) {
        return ImVec2{position.x + x * cosine - y * sine, position.y + x * sine + y * cosine};
    };
    const auto marker = managedSprite(host, read<const void*>(host->exeBase, cameraMarkerRva));
    if (marker.image) {
        list->AddImageQuad(marker.image, rotate(-length, -length), rotate(length, -length),
                          rotate(length, length), rotate(-length, length));
    } else {
        list->AddTriangleFilled(rotate(0, -length), rotate(length * .5f, length * .5f),
                                rotate(-length * .5f, length * .5f), IM_COL32(248, 227, 129, 255));
    }
}

enum class CameraAction { None, Move, Cycle, Stop };
struct Commands {
    Byte* minimap{};
    std::array<float, 3> point{};
    CameraAction camera{};
    int open = -1;
    int cityLabels = -1;
    int mineral = -2;
} pending;

constexpr auto panelFlags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration |
                            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNavFocus;

bool minimapShortcut(const TsmHost* host)
{
    constexpr Byte keyCall[]{0x48, 0x8d, 0x15, 0x57, 0x79, 0x43, 0x00, 0x48, 0x8d, 0x0d, 0x38, 0x74, 0x5b, 0x00,
                             0xff, 0x15, 0xa2, 0xa4, 0x3c, 0x00};
    if (!foreground() || capturesTextInput() || read<Byte>(host->exeBase, 0xa1ff1e) ||
        !bytesAt(host, 0x4e780a, keyCall)) return false;
    using Button = bool (*)(void*, const char*);
    const auto pressed = read<Button>(host->exeBase, 0x8b1cc0);
    return pressed && pressed(host->exeBase + 0xa9ec50, "MINIMAP");
}

float drawMinimap(const TsmHost* host, void* game)
{
    const auto map = readTerrain(host, game);
    const auto display = ImGui::GetIO().DisplaySize;
    if (!map.widget || !map.height.image) return display.y;
    const float font = ImGui::GetFontSize();
    ImGui::SetNextWindowPos({display.x - font * .7f, display.y - font * 1.8f}, ImGuiCond_Always, {1, 1});
    ImGui::SetNextWindowBgAlpha(.97f);
    if (ImGui::Begin("##Republic minimap", nullptr, panelFlags)) {
        pending.minimap = map.widget;
        const bool open = read<Byte>(map.widget, 0) != 0;
        const float btnSide = font * 1.35f;
        const auto iconBtn = [&](const char* id, const Sprite& icon, const char* fallback, const char* tip, bool active = false) {
            bool clicked = false;
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {1.f, 1.f});
            if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            clicked = icon.image ? ImGui::ImageButton(id, icon.image, {btnSide, btnSide}, icon.min, icon.max)
                                 : ImGui::SmallButton(fallback);
            if (active) ImGui::PopStyleColor();
            ImGui::PopStyleVar();
            if (active && icon.image) {
                ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                                    IM_COL32(248, 227, 129, 255), 2.f, 0, 1.5f);
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) live_ui::tooltip("%s", tip);
            return clicked;
        };
        const auto openIcon = managedSprite(host, read<const void*>(host->exeBase, minimapOpenIconRva));
        if (iconBtn("##MinimapOpen", openIcon, open ? "Minimap -" : "Minimap +",
                    open ? "Hide minimap" : "Show minimap", open) || minimapShortcut(host))
            pending.open = !open;
        if (open) {
            static float mapScale = 1.f;
            ImGui::SameLine();
            const auto scaleIcon = managedSprite(host, read<const void*>(host->exeBase, minimapScaleIconRva));
            if (iconBtn("##MinimapScale", scaleIcon, "Size", "Resize minimap (LMB: cycle, RMB: reset)")) {
                mapScale = mapScale < 1.25f ? 1.3f : mapScale < 1.55f ? 1.6f : .85f;
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) mapScale = 1.f;
            ImGui::SameLine();
            const bool showCities = read<Byte>(map.widget, 0x1c) != 0;
            const auto cityIcon = managedSprite(host, read<const void*>(host->exeBase, minimapCityIconRva));
            if (iconBtn("##MinimapCities", cityIcon, "Names", "Toggle city names", showCities))
                pending.cityLabels = int(!showCities);
            const auto pinned = pinnedMineral(map);
            for (unsigned mineral = 0; mineral < mineralCount; ++mineral) {
                ImGui::SameLine();
                using ResourceLookup = const Byte* (*)(void*, const char*);
                const auto lookup = reinterpret_cast<ResourceLookup>(host->exeBase + 0x2c6380);
                const auto* res = lookup ? lookup(game, mineralKeys[mineral]) : nullptr;
                const Sprite resIcon = res && host->readablePtr(res, 0x50)
                    ? managedSprite(host, read<const void*>(res, 0x48)) : Sprite{};
                const bool avail = mineralAvailable(host, map, mineral);
                const bool active = pinned == int(mineral);
                char id[32], tip[96];
                std::snprintf(id, sizeof id, "##MinimapRes%u", mineral);
                std::snprintf(tip, sizeof tip, avail ? "%s" : "%s (research required)", mineralNames[mineral]);
                ImGui::BeginDisabled(!avail);
                if (iconBtn(id, resIcon, mineralNames[mineral], tip, active))
                    pending.mineral = active ? -1 : int(mineral);
                ImGui::EndDisabled();
            }
            const float size = std::min(font * 13.2f * mapScale, std::min(display.x * .31f, display.y * .48f));
            const auto min = ImGui::GetCursorScreenPos();
            const ImVec2 max{min.x + size, min.y + size};
            auto* list = ImGui::GetWindowDrawList();
            list->PushClipRect(min, max, true);
            if (prepareMapShader(host)) {
                MapParameters parameters{map.elevation, map.waterline, map.desert ? 1.f : 0.f, 0.f, {}};
                drawMapPass(list, map.height, map.land, parameters, min, max);
                if (pinned >= 0 && mineralAvailable(host, map, unsigned(pinned))) {
                    parameters.layer = 1;
                    parameters.channel[mineralChannels[pinned]] = 1;
                    drawMapPass(list, pinned < 3 ? map.minerals : map.minerals2, {}, parameters, min, max);
                }
            } else {
                list->AddImage(map.height.image, min, max, {0, 1}, {1, 0});
            }
            if (showCities) drawCities(host, map, list, min, size);
            const auto trim = managedSprite(host, read<const void*>(host->exeBase, mapFrameRva));
            if (trim.image) list->AddImage(trim.image, min, max, trim.min, trim.max);
            drawCameraMarker(host, map, list, min, size);
            list->PopClipRect();
            ImGui::InvisibleButton("Minimap terrain", {size, size});
            const auto& io = ImGui::GetIO();
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && ImGui::IsMousePosValid() &&
                (ImGui::IsItemActivated() || (ImGui::IsItemActive() && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)))) {
                const auto mouse = io.MousePos;
                const auto x = std::clamp((mouse.x - min.x) / size, 0.f, 1.f);
                const auto y = std::clamp((mouse.y - min.y) / size, 0.f, 1.f);
                pending.point = {(x - .5f) * map.width, read<float>(host->exeBase, cameraPositionRva + 4),
                                 (.5f - y) * map.depth};
                pending.camera = CameraAction::Move;
            }
            if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
    }
    const auto top = ImGui::GetWindowPos().y;
    ImGui::End();
    return top;
}

Byte* cameraController(const TsmHost* host, void* game)
{
    auto* camera = read<Byte*>(game, cameraOffset);
    return host->readablePtr(camera, 0x150) ? camera : nullptr;
}

bool cyclingAvailable(const TsmHost* host, const Byte* camera)
{
    if (!read<const void*>(camera, 0x78)) return false;
    for (const auto offset : {0x138, 0x140, 0x148}) {
        if (!host->readablePtr(read<const void*>(camera, offset), 0x58)) return false;
    }
    return true;
}

bool cameraButton(const Sprite& image, const char* name, const char* fallback)
{
    const auto size = ImGui::GetFontSize() * 1.65f;
    const bool clicked = image.image ? ImGui::ImageButton(name, image.image, {size, size}, image.min, image.max)
                                     : ImGui::SmallButton(fallback);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) live_ui::tooltip("%s", name);
    return clicked;
}

void drawFollowCamera(const TsmHost* host, void* game)
{
    const auto* camera = cameraController(host, game);
    if (!camera || !read<Byte>(camera, 0x5f)) return;
    const auto display = ImGui::GetIO().DisplaySize;
    const auto font = ImGui::GetFontSize();
    ImGui::SetNextWindowPos({display.x - font * .7f, font * 7.1f}, ImGuiCond_Always, {1, 0});
    ImGui::SetNextWindowBgAlpha(.97f);
    if (ImGui::Begin("##Follow camera controls", nullptr, panelFlags)) {
        if (cyclingAvailable(host, camera)) {
            const char* mode = read<Byte>(camera, 0x61) ? "First-person camera"
                             : read<Byte>(camera, 0x60) ? "Static follow camera" : "Dynamic follow camera";
            if (cameraButton(managedSprite(host, read<const void*>(game, 0xb430)), mode, "Camera mode"))
                pending.camera = CameraAction::Cycle;
            ImGui::SameLine();
        }
        if (cameraButton(managedSprite(host, read<const void*>(game, 0xb428)), "Stop following", "Stop following"))
            pending.camera = CameraAction::Stop;
    }
    ImGui::End();
}

void applyMinimap(const TsmHost* host, void* game, const Commands& commands)
{
    if (!commands.minimap || !(commands.open >= 0 || commands.cityLabels >= 0 || commands.mineral >= -1)) return;
    const auto map = readTerrain(host, game);
    if (map.widget != commands.minimap || !writable(map.widget, 0x1d)) return;
    if (commands.open >= 0) write(map.widget, 0, Byte(commands.open));
    if (commands.cityLabels >= 0) write(map.widget, 0x1c, Byte(commands.cityLabels));
    if (commands.mineral >= -1 &&
        (commands.mineral == -1 || mineralAvailable(host, map, unsigned(commands.mineral)))) {
        std::array<int, 6> modes{};
        if (commands.mineral >= 0) modes[commands.mineral] = 2;
        write(map.widget, 4, modes);
    }
}

void applyCamera(const TsmHost* host, void* game, const Commands& commands)
{
    if (commands.camera == CameraAction::None) return;
    auto* camera = cameraController(host, game);
    if (!writable(camera, 0x150)) return;
    if (commands.camera == CameraAction::Move) {
        constexpr Byte call[]{0xf3, 0x0f, 0x10, 0x15, 0xa9, 0xcb, 0x46, 0x00, 0xe8, 0x40, 0x26, 0xb3, 0xff};
        constexpr Byte move[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x48, 0x89, 0x70, 0x10, 0x57, 0x48};
        const auto map = readTerrain(host, game);
        if (map.widget != commands.minimap || !commands.minimap ||
            !bytesAt(host, 0x4e5363, call) || !bytesAt(host, moveCameraRva, move) ||
            !std::all_of(commands.point.begin(), commands.point.end(), [](float value) { return std::isfinite(value); }) ||
            std::abs(commands.point[0]) > map.width * .5f || std::abs(commands.point[2]) > map.depth * .5f) return;
        using Move = void (*)(void*, const float*, float);
        reinterpret_cast<Move>(host->exeBase + moveCameraRva)(camera, commands.point.data(), 20.f);
        return;
    }
    if (!read<Byte>(camera, 0x5f)) return;
    using Update = void (*)(void*);
    if (commands.camera == CameraAction::Cycle) {
        constexpr Byte call[]{0x49, 0x8b, 0x4e, 0x40, 0xe8, 0x12, 0xe9, 0xcd, 0xff};
        constexpr Byte cycle[]{0x80, 0x79, 0x61, 0x00, 0x0f, 0x85, 0xa6, 0xe4, 0xff, 0xff, 0x80, 0x79, 0x60};
        if (cyclingAvailable(host, camera) && bytesAt(host, 0x338f05, call) && bytesAt(host, cycleCameraRva, cycle))
            reinterpret_cast<Update>(host->exeBase + cycleCameraRva)(camera);
    } else {
        constexpr Byte call[]{0x49, 0x8b, 0x56, 0x40, 0x48, 0x8b, 0xca, 0xe8, 0x8f, 0xf2, 0xcd, 0xff};
        constexpr Byte decide[]{0x80, 0x79, 0x5f, 0x00, 0x74, 0x2a, 0x48, 0x8b, 0x41, 0x78, 0x48, 0x85, 0xc0};
        constexpr Byte back[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x40, 0x80, 0xb9, 0xc0, 0x00, 0x00, 0x00, 0x00};
        constexpr Byte stop[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0xf3, 0x0f, 0x10, 0x0d, 0xfe, 0xb0, 0x93};
        if (!bytesAt(host, 0x338cb5, call) || !bytesAt(host, shouldReturnCameraRva, decide) ||
            !bytesAt(host, returnCameraRva, back) || !bytesAt(host, stopCameraRva, stop)) return;
        const auto* vehicle = read<const Byte*>(camera, 0x78);
        if (vehicle) {
            if (!host->readablePtr(vehicle, 0x1a70)) return;
            const auto* type = read<const Byte*>(vehicle, 0x1748);
            if (type && !host->readablePtr(type, 0x295)) return;
        }
        using Decide = bool (*)(void*);
        if (reinterpret_cast<Decide>(host->exeBase + shouldReturnCameraRva)(camera))
            reinterpret_cast<Update>(host->exeBase + returnCameraRva)(camera);
        reinterpret_cast<Update>(host->exeBase + stopCameraRva)(camera);
    }
}

} // namespace

float drawWorldHudExtras(const TsmHost* host, void* game)
{
    pending = {};
    if (!matchesGame(host, game)) return ImGui::GetIO().DisplaySize.y;
    const auto minimapTop = drawMinimap(host, game);
    drawFollowCamera(host, game);
    drawNotificationTray(host, game);
    return minimapTop;
}

namespace {

std::string hintUtf8(const wchar_t* text, std::size_t limit)
{
    const auto* end = text ? std::wmemchr(text, L'\0', limit) : nullptr;
    if (!end || end == text) return {};
    const int length = static_cast<int>(end - text);
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return {};
    std::string out(static_cast<std::size_t>(bytes), '\0');
    if (!WideCharToMultiByte(CP_UTF8, 0, text, length, out.data(), bytes, nullptr, nullptr)) return {};
    return out;
}

std::string hintLocalized(const TsmHost* host, int id, int part = -1)
{
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Lookup>(host->exeBase, 0x8b1930);
    const auto* text = lookup && id > 0 ? lookup(host->exeBase + 0x9e15a0, id) : nullptr;
    if (!text || !host->readablePtr(text, sizeof(wchar_t))) return {};
    auto full = hintUtf8(text, 256);
    if (part < 0 || full.empty()) return full;
    std::size_t start = 0;
    for (int i = 0; i < part; ++i) {
        const auto slash = full.find('/', start);
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    const auto end = full.find('/', start);
    return full.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

struct ControlHintSpec {
    const char* action;
    int partOrControl;
    int labelOverride;
};

struct ResolvedHint {
    Sprite icon;
    std::string key;
    std::string label;
};

bool roadCurveCapable(const TsmHost* host, const void* game, const Byte* roadDef)
{
    if (!read<Byte>(game, 0xd34c) || !roadDef || !host->readablePtr(roadDef, 0x74a)) return false;
    if (read<Byte>(roadDef, 0x748) || read<Byte>(roadDef, 0x749) || read<const void*>(game, 0xf778)) return true;
    const auto vec = read<std::array<float, 3>>(roadDef, 0x328);
    return vec[0] != 0.f || vec[1] != 0.f || vec[2] != 0.f;
}

} // namespace

void drawControlHints(const TsmHost* host, const void* game, float bottomY)
{
    constexpr Byte hintsSig[]{0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
    if (!matchesGame(host, game) || !bytesAt(host, 0x09c500, hintsSig)) return;
    const bool gamepad = read<int>(game, 0xae18) == 1;
    const auto* tool = read<const Byte*>(game, 0xd4c8);
    if (!gamepad && !tool) return;
    if (tool && !host->readablePtr(tool, 0x2cc)) tool = nullptr;
    if (!gamepad && !tool) return;

    std::vector<ControlHintSpec> specs;
    const auto add = [&](const char* action, int partOrControl = -1, int labelOverride = 0) {
        specs.push_back({action, partOrControl, labelOverride});
    };

    if (gamepad) {
        if (read<Byte>(game, 0xae5c)) {
            add("", 0x7e3, 0);
            add("GAMEPAD_ADD_TO_QUICKTOOL", -1, 0);
        } else if (tool && read<const Byte*>(tool, 0x48)) {
            const auto* def = read<const Byte*>(tool, 0x48);
            add("GAMEPAD_CONFIRM", 0, 0);
            add("GAMEPAD_CANCEL", -1, 0);
            add("GAMEPAD_ROTATE_BUILDING_90", -1, 0);
            if (host->readablePtr(def, 0xb8b) && !read<Byte>(def, 0xb8a))
                add("GAMEPAD_MIRROR_BUILDING", -1, 0);
            add("GAMEPAD_ROTATE_BUILDING_LEFT", -1, 0);
            add("GAMEPAD_ROTATE_BUILDING_RIGHT", -1, 0);
        } else if (tool && read<const Byte*>(tool, 0x2b8)) {
            const auto* roadDef = read<const Byte*>(tool, 0x2b8);
            const int toolType = read<int>(tool, 0x2c0);
            const bool elevated = toolType == 10 || toolType == 0x14;
            add("GAMEPAD_CONFIRM", 0, 0);
            add("GAMEPAD_CANCEL", -1, 0);
            if (!elevated) add("GAMEPAD_ROAD_TERRAIN_FLATTEN", -1, 0);
            if (roadCurveCapable(host, game, roadDef)) {
                add("GAMEPAD_ROAD_CURVE_ADD", -1, 0);
                add("GAMEPAD_ROAD_CURVE_SUB", -1, 0);
            }
            if (elevated) {
                add("GAMEPAD_BRIDGE_HEIGHT_UP", -1, 0);
                add("GAMEPAD_BRIDGE_HEIGHT_DOWN", -1, 0);
            }
        } else {
            const int focus = read<int>(game, 0xae20);
            if (focus == 5) {
                add("GAMEPAD_CONFIRM", 1, 0);
                add("GAMEPAD_CANCEL", -1, 0);
                const auto first = read<std::uintptr_t>(game, 0xcb60);
                const auto last = read<std::uintptr_t>(game, 0xcb68);
                if (last > first && (last - first) / sizeof(void*) > 1) {
                    add("", 0x7d9, 0x138b8);
                    add("", 0x7da, 0x138b9);
                }
                add("", 0x7f9, 0x3780);
                add("", 0x7fa, 0x3781);
            } else if (focus == 0) {
                add("GAMEPAD_CONFIRM", 1, 0);
                add("GAMEPAD_CANCEL", -1, 0);
                add("GAMEPAD_QUICKTOOL_MENU", -1, 0);
                add("GAMEPAD_RADIAL_MENU", -1, 0);
                add("GAMEPAD_CAMERA_MOVE_CHANGE", -1, 0);
                add("GAMEPAD_CAMERA_ROTATE_CURSOR_MOVE_SWITCH", -1, 0);
            } else if (focus == 4 && read<const void*>(game, 0xc960)) {
                add("GAMEPAD_ADD_TO_QUICKTOOL", -1, 0);
            }
        }
    } else if (tool) {
        if (const auto* def = read<const Byte*>(tool, 0x48)) {
            add("BUILDING_90_ROTATE", -1, 0);
            if (host->readablePtr(def, 0xb8b) && !read<Byte>(def, 0xb8a))
                add("BUILDING_MIRROR", -1, 0);
            if (read<Byte>(tool, 0x2c8)) {
                add("BUILDING_UP", -1, 0x1389c);
                add("BUILDING_DOWN", -1, 0x1389d);
            }
            add("BUILDING_ROTATE", 0, 0);
            add("BUILDING_SLOW_ROTATE", -1, 0);
        } else if (const auto* roadDef = read<const Byte*>(tool, 0x2b8)) {
            const int toolType = read<int>(tool, 0x2c0);
            const bool elevated = toolType == 10 || toolType == 0x14;
            const bool batch = read<Byte>(tool, 0x2b6) != 0;
            if (roadCurveCapable(host, game, roadDef))
                add("BUILDING_ROTATE", 0, 0x13898);
            if (elevated) {
                if (!batch) add("TOGGLE_ZOOM_ROTATE", -1, 0x13899);
                add("BUILDING_UP", 0, 0);
                add("BUILDING_DOWN", 0, 0);
            }
            if (batch) add("TOGGLE_ZOOM_ROTATE", -1, elevated ? 0x1389a : 0x1389b);
        }
    }
    if (specs.empty()) return;

    struct ControlFunction {
        Byte raw[0xb8]{};
    };
    using GetFn = ControlFunction* (*)(void*, ControlFunction*, const char*);
    using GetStr = void (*)(void*, const char*, wchar_t*, const void*, bool, bool);
    using IndexToStr = void (*)(void*, int, char*);
    using GetImage = const Byte* (*)(void*, const char*);
    const auto getFn = read<GetFn>(host->exeBase, 0x8b19e0);
    const auto getStr = read<GetStr>(host->exeBase, 0x8b19d8);
    const auto indexToStr = read<IndexToStr>(host->exeBase, 0x8b19e8);
    const auto getImage = read<GetImage>(host->exeBase, 0x8b19d0);
    if (!getFn || !getStr || !indexToStr || !getImage) return;

    auto* c3dInput = const_cast<Byte*>(host->exeBase) + 0xa9ec50;
    const auto* lang = host->exeBase + 0x9e15a0;
    std::vector<ResolvedHint> hints;
    hints.reserve(specs.size());
    for (const auto& spec : specs) {
        ControlFunction fn{};
        getFn(c3dInput, &fn, spec.action);
        ResolvedHint item;
        if (gamepad) {
            const int controlIndex = fn.raw[0] == 0 ? spec.partOrControl : read<int>(fn.raw, 0x50);
            char controlName[128]{};
            indexToStr(c3dInput, controlIndex, controlName);
            const auto* image = controlName[0] ? getImage(c3dInput, controlName) : nullptr;
            if (image && host->readablePtr(image, 0x50) && read<int>(image, 0x40) > 0)
                item.icon = managedSprite(host, read<const void*>(image, 0x48));
            if (!item.icon.image && controlName[0]) item.key = controlName;
        }
        if (!item.icon.image && item.key.empty() && spec.action[0]) {
            wchar_t keyWide[256]{};
            getStr(c3dInput, reinterpret_cast<const char*>(fn.raw), keyWide, lang, false, false);
            item.key = hintUtf8(keyWide, std::size(keyWide));
        }
        const int labelId = spec.labelOverride ? spec.labelOverride : read<int>(fn.raw, 0x44);
        item.label = hintLocalized(host, labelId, spec.labelOverride ? -1 : spec.partOrControl);
        if (item.label.empty() && !item.icon.image && item.key.empty()) continue;
        hints.push_back(std::move(item));
    }
    if (hints.empty()) return;

    const auto display = ImGui::GetIO().DisplaySize;
    const float font = ImGui::GetFontSize();
    ImGui::SetNextWindowPos({display.x * .5f, std::max(font * 3.f, bottomY)}, ImGuiCond_Always, {.5f, 1.f});
    ImGui::SetNextWindowBgAlpha(.94f);
    constexpr auto hintFlags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration |
                               ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                               ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing;
    if (ImGui::Begin("##Control hints", nullptr, hintFlags)) {
        const float iconSize = font * 1.35f;
        const ImVec4 keyColor = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
        for (std::size_t i = 0; i < hints.size(); ++i) {
            if (i) {
                ImGui::SameLine(0.f, font * .9f);
            }
            const auto& h = hints[i];
            if (h.icon.image) {
                ImGui::Image(h.icon.image, {iconSize, iconSize}, h.icon.min, h.icon.max);
                if (!h.label.empty()) ImGui::SameLine(0.f, font * .3f);
            } else if (!h.key.empty()) {
                ImGui::TextColored(keyColor, "[%s]", h.key.c_str());
                if (!h.label.empty()) ImGui::SameLine(0.f, font * .3f);
            }
            if (!h.label.empty()) ImGui::TextUnformatted(h.label.c_str());
        }
    }
    ImGui::End();
}

void applyWorldHudExtras(const TsmHost* host, void* game)
{
    const auto commands = pending;
    pending = {};
    if (!matchesGame(host, game)) return;
    applyMinimap(host, game, commands);
    applyCamera(host, game, commands);
    applyQuickTools(host, game);
    applyNotificationTray(host, game);
}

} // namespace live_ui
