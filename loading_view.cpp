#include "loading_view.h"

#include "imgui_impl_dx11.h"
#include "native_render.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>

namespace live_ui {
namespace {

using Byte = unsigned char;
using Worker = void (*)(const Byte*);
using EndPanel = void (*)(void*);
using DeleteLock = void (WINAPI *)(LPCRITICAL_SECTION);

const TsmHost* host = nullptr;
Worker stockWorker = nullptr;
EndPanel stockEndPanel = nullptr;
DeleteLock stockDeleteLock = nullptr;
std::atomic<bool> enabled{true};
std::atomic<bool> announced{};
std::atomic<bool> painted{};
bool installed = false;
constexpr std::size_t stateRva = 0xa9fea0;
constexpr std::size_t deviceLockRva = 0x1d86d0;
constexpr std::size_t deviceLockInitializedRva = 0x1d8729;

class LoadingDeviceLock {
public:
    LoadingDeviceLock()
    {
        auto* engine = static_cast<Byte*>(host->engineModule);
        if (!engine[deviceLockInitializedRva]) return;
        lock = reinterpret_cast<LPCRITICAL_SECTION>(engine + deviceLockRva);
        EnterCriticalSection(lock);
    }

    LoadingDeviceLock(const LoadingDeviceLock&) = delete;
    LoadingDeviceLock& operator=(const LoadingDeviceLock&) = delete;

    ~LoadingDeviceLock()
    {
        if (lock) LeaveCriticalSection(lock);
    }

    explicit operator bool() const { return lock != nullptr; }

private:
    LPCRITICAL_SECTION lock = nullptr;
};

template<typename T> T read(const Byte* base, std::size_t offset)
{
    T value;
    std::memcpy(&value, base + offset, sizeof value);
    return value;
}

std::string utf8(const wchar_t* raw, int limit)
{
    if (!raw) return {};
    int length = 0;
    while (length < limit && raw[length]) ++length;
    if (!length) return {};
    const auto size = WideCharToMultiByte(CP_UTF8, 0, raw, length, nullptr, 0, nullptr, nullptr);
    std::string text(static_cast<std::size_t>(size), '\0');
    if (size) WideCharToMultiByte(CP_UTF8, 0, raw, length, text.data(), size, nullptr, nullptr);
    return text;
}

std::string label(int key, const char* fallback)
{
    using Translate = const wchar_t* (*)(const void*, int);
    const auto translate = read<Translate>(host->exeBase, 0x8b1930);
    auto text = key > 0 && translate ? utf8(translate(host->exeBase + 0x9e15a0, key), 512) : std::string{};
    return text.empty() ? fallback : text;
}

struct LoadingRenderer {
    const Byte* state;
    ID3D11DeviceContext* deviceContext = nullptr;
    ImGuiContext* context = nullptr;
    bool attempted = false;

    ~LoadingRenderer()
    {
        if (!context) return;
        // The native loader joins this worker before destroying the device lock.
        LoadingDeviceLock deviceLock;
        auto* previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(context);
        ImGui_ImplDX11_Shutdown();
        ImGui::DestroyContext(context);
        ImGui::SetCurrentContext(previous == context ? nullptr : previous);
    }

    bool initialize(ID3D11DeviceContext* immediate)
    {
        if (context) return deviceContext == immediate;
        if (attempted) return false;
        attempted = true;
        ID3D11Device* device = nullptr;
        immediate->GetDevice(&device);
        if (!device) return false;
        context = ImGui::CreateContext();
        ImGui::SetCurrentContext(context);
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        constexpr auto font = "C:/windows/Fonts/tahoma.ttf";
        if (GetFileAttributesA(font) != INVALID_FILE_ATTRIBUTES) io.FontDefault = io.Fonts->AddFontFromFileTTF(font, 17);
        if (!io.FontDefault) io.FontDefault = io.Fonts->AddFontDefault();
        const bool ok = ImGui_ImplDX11_Init(device, immediate) && ImGui_ImplDX11_CreateDeviceObjects();
        device->Release();
        if (!ok) {
            if (io.BackendRendererUserData) ImGui_ImplDX11_Shutdown();
            ImGui::DestroyContext(context);
            context = nullptr;
        }
        deviceContext = ok ? immediate : nullptr;
        return ok;
    }
};

thread_local LoadingRenderer* workerRenderer = nullptr;

void image(ImDrawList* draw, Sprite texture, ImVec2 min, ImVec2 max)
{
    if (texture.image) draw->AddImage(texture.image, min, max, texture.min, texture.max);
}

void loadingFrame(LoadingRenderer& renderer)
{
    const auto* state = renderer.state;
    const float clock = read<float>(state, 0x184);
    const float fade = read<float>(state, 0x188);
    // The native worker owns its intro and outgoing fade.
    if ((read<Byte>(host->exeBase, 0x9dc08a) && clock <= 10.f) || fade > .15f) return;
    // The worker already holds the stage lock. Use the same device lock as stock C3D draws.
    LoadingDeviceLock deviceLock;
    if (!deviceLock) return;
    auto* immediate = immediateContext(host);
    if (!immediate) return;
    const auto area = renderTargetSize(immediate);
    if (area.x < 400 || area.y < 300) return;
    auto* previous = ImGui::GetCurrentContext();
    if (!renderer.initialize(immediate)) {
        ImGui::SetCurrentContext(previous);
        return;
    }
    ImGui::SetCurrentContext(renderer.context);
    auto& io = ImGui::GetIO();
    io.DisplaySize = area;
    io.DeltaTime = 1.f / 60.f;
    const float scale = std::clamp(area.y / 900.f, .75f, 1.65f);
    auto& style = ImGui::GetStyle();
    style.FontSizeBase = 18;
    style.FontScaleMain = scale;
    style.WindowPadding = {22 * scale, 16 * scale};
    style.Colors[ImGuiCol_Text] = {.24f, .14f, .09f, 1};
    style.Colors[ImGuiCol_WindowBg] = {.91f, .84f, .71f, 1};
    ImGui_ImplDX11_NewFrame();
    ImGui::NewFrame();
    review::beginFrame();
    auto* draw = ImGui::GetBackgroundDrawList();
    draw->AddRectFilled({0, 0}, area, IM_COL32(29, 22, 18, 255));
    const auto photo = managedSprite(host, read<const void*>(state, 0x168));
    const auto frame = managedSprite(host, read<const void*>(state, 0x170));
    const auto star = managedSprite(host, read<const void*>(state, 0x48));
    const float width = std::min({area.x * .72f, area.y * 1.03f, 820 * scale});
    const float pictureHeight = width * .62f;
    const float top = (area.y - pictureHeight - 160 * scale) / 2;
    const float left = (area.x - width) / 2;
    if (photo.image) {
        image(draw, frame, {left - 16 * scale, top - 13 * scale},
                         {left + width + 16 * scale, top + pictureHeight + 13 * scale});
        image(draw, photo, {left, top}, {left + width, top + pictureHeight});
    } else {
        const float side = 132 * scale;
        image(draw, star, {(area.x - side) / 2, top + (pictureHeight - side) / 2},
                          {(area.x + side) / 2, top + (pictureHeight + side) / 2});
    }
    ImGui::SetNextWindowPos({left, top + pictureHeight + 22 * scale});
    ImGui::SetNextWindowSize({width, 0});
    ImGui::Begin("##republic-loading", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                             ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize);
    const auto location = photo.image ? label(read<int>(state, 0x58), "") : std::string{};
    const auto region = location.empty() ? std::string{} : label(read<int>(state, 0x5c), "");
    const int year = read<int>(state, 0x60);
    if (!location.empty() && !region.empty() && year > 0) {
        ImGui::TextWrapped("%s (%s %d)", location.c_str(), region.c_str(), year);
        ImGui::Separator();
    }
    auto stage = utf8(reinterpret_cast<const wchar_t*>(state + 0x2a4), 511);
    ImGui::TextColored({.52f, .18f, .14f, 1}, "%s", label(0x14a, "Loading").c_str());
    if (!stage.empty()) ImGui::TextWrapped("%s", stage.c_str());
    const auto track = ImGui::GetCursorScreenPos();
    const auto trackWidth = ImGui::GetContentRegionAvail().x;
    auto* panel = ImGui::GetWindowDrawList();
    panel->AddRectFilled(track, {track.x + trackWidth, track.y + 4 * scale}, IM_COL32(208, 183, 142, 255), 2 * scale);
    const float progress = std::isfinite(clock) ? float((1.0 - std::cos(double(clock) * 2.8)) / 2.0) : .5f;
    const float segment = track.x + trackWidth * .76f * progress;
    panel->AddRectFilled({segment, track.y}, {segment + trackWidth * .24f, track.y + 4 * scale},
                         IM_COL32(141, 45, 37, 255), 2 * scale);
    ImGui::Dummy({trackWidth, 8 * scale});
    const auto hint = label(read<int>(state, 0x6a8), "");
    if (!hint.empty() && read<Byte>(state, 0x6ac)) {
        ImGui::TextColored({.52f, .18f, .14f, 1}, "%s", label(0x14c, "Hint").c_str());
        ImGui::TextWrapped("%s", hint.c_str());
    }
    ImGui::End();
    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    review::endFrame();
    ImGui::SetCurrentContext(previous);
    painted.store(true, std::memory_order_relaxed);
    if (!announced.exchange(true)) host->log("Republic UI  rendered ImGui loading worker");
}

void endPanel(void* panel)
{
    const auto* caller = __builtin_return_address(0);
    stockEndPanel(panel);
    if (installed && workerRenderer && enabled.load(std::memory_order_relaxed) && caller == host->exeBase + 0x4d325f)
        loadingFrame(*workerRenderer);
}

void worker(const Byte* state)
{
    if (state != host->exeBase + stateRva) return stockWorker(state);
    LoadingRenderer renderer{state};
    workerRenderer = &renderer;
    stockWorker(state);
    workerRenderer = nullptr;
}

void WINAPI deleteLoadingLock(LPCRITICAL_SECTION lock)
{
    const auto* caller = __builtin_return_address(0);
    stockDeleteLock(lock);
    if (caller != host->exeBase + 0x4d234c || !painted.exchange(false, std::memory_order_relaxed)) return;
    // The native join has completed before the second loading lock is destroyed.
    const auto* engine = static_cast<const Byte*>(host->engineModule);
    reinterpret_cast<void (*)(const Byte*)>(engine + 0x57b50)(host->exeBase + 0x9e0fc0);
    host->log("Republic UI  cleared the loading font batch");
}

} // namespace

bool installLoadingView(const TsmHost* loader)
{
    host = loader;
    constexpr Byte workerCode[]{0x48, 0x8b, 0xc4, 0x55, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56,
                                0x48, 0x8d, 0x6c, 0x24, 0x80, 0x48, 0x81, 0xec, 0x80, 0x01, 0, 0};
    constexpr Byte endCode[]{0xff, 0x15, 0x39, 0xe7, 0x3d, 0x00};
    constexpr Byte finishCode[]{0xff, 0x15, 0x2c, 0x05, 0x3e, 0x00};
    constexpr Byte resetCode[]{0xe9, 0x2b, 0x0a, 0, 0};
    constexpr Byte lockStartCode[]{0x48, 0x83, 0xec, 0x28, 0x48, 0x8d, 0x0d, 0x25, 0x28, 0x1c, 0x00,
                                   0xff, 0x15, 0x5f, 0x62, 0x15, 0x00, 0xc6, 0x05, 0x71, 0x28, 0x1c, 0x00, 0x01};
    constexpr Byte lockDestroyCode[]{0x48, 0x8d, 0x0d, 0x09, 0x28, 0x1c, 0x00, 0xc6, 0x05, 0x5b, 0x28,
                                     0x1c, 0x00, 0x00, 0x48, 0xff, 0x25, 0x43, 0x62, 0x15, 0x00};
    const auto* engine = static_cast<const Byte*>(host->engineModule);
    if (!engine || std::memcmp(engine + 0x57b50, resetCode, sizeof resetCode) ||
        std::memcmp(engine + 0x15ea0, lockStartCode, sizeof lockStartCode) ||
        std::memcmp(engine + 0x15ec0, lockDestroyCode, sizeof lockDestroyCode) ||
        std::memcmp(host->exeBase + 0x4d2346, finishCode, sizeof finishCode) ||
        std::memcmp(host->exeBase + 0x4d3259, endCode, sizeof endCode)) return false;
    void* previous = nullptr;
    if (!host->patchIat(host->exeModule, "C3DDLL64.dll", "?EndDraw@C3D_PANEL2D@@QEAAXXZ",
                        reinterpret_cast<void*>(endPanel), &previous, "Republic UI loading draw")) return false;
    stockEndPanel = reinterpret_cast<EndPanel>(previous);
    previous = nullptr;
    if (!host->installInlineHook(host->exeBase + 0x4d2490, reinterpret_cast<void*>(worker), &previous,
                                 workerCode, sizeof workerCode, "Republic UI loading worker")) return false;
    stockWorker = reinterpret_cast<Worker>(previous);
    previous = nullptr;
    if (!host->patchIat(host->exeModule, "KERNEL32.dll", "DeleteCriticalSection",
                        reinterpret_cast<void*>(deleteLoadingLock), &previous, "Republic UI loading teardown")) return false;
    stockDeleteLock = reinterpret_cast<DeleteLock>(previous);
    return installed = true;
}

void enableLoadingView(bool active) { enabled.store(active, std::memory_order_relaxed); }

} // namespace live_ui
