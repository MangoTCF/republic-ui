#include "native_render.h"

#include <wincodec.h>

#include <algorithm>
#include <cstring>
#include <array>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "construction_actions.h"
#include "compact_widgets.h"
#include "imgui_impl_dx11.h"
#include "review_capture.h"
#include "tesmio_api.h"

namespace live_ui {
ID3D11DeviceContext* immediateContext(const TsmHost* host)
{
    const auto* engine = static_cast<const unsigned char*>(host->engineModule);
    auto* active = *reinterpret_cast<ID3D11DeviceContext* const*>(engine + 0x1d86c8);
    auto* context = *reinterpret_cast<ID3D11DeviceContext* const*>(engine + 0x1d8720);
    return active == context ? context : nullptr;
}

namespace {

template<class T> struct Release {
    void operator()(T* resource) const { if (resource) resource->Release(); }
};
template<class T> using Com = std::unique_ptr<T, Release<T>>;

struct Pixels {
    UINT width = 0, height = 0;
    std::vector<unsigned char> data;
};

constexpr size_t artworkCount = size_t(Art::count);
constexpr size_t firstIcon = size_t(Art::population);
constexpr std::array<const wchar_t*, artworkCount> paths{
    L"media_soviet/menu/background.png", L"media_soviet/menu/logo.png",
    L"media_soviet/menu/strip.png", L"media_soviet/menu/strip_wide.png",
    L"media_soviet/editor/interface_toppanel_new.png", L"media_soviet/editor/leftmenu_tabs.png",
    L"media_soviet/editor/bottommenu_level1.png", L"media_soviet/editor/window_mediumsmall.png",
    L"media_soviet/editor/window_mediumsmall_end.png", L"media_soviet/editor/interface_leftpanel.png",
    L"media_soviet/editor/interface_leftpanel_end.png",
    L"media_soviet/editor/bottommenu_group.png",
    L"media_soviet/editor/bottommenu_area.png",
    L"media_soviet/editor/blanksquare.png", L"media_soviet/editor/datetime_progress.png",
    L"media_soviet/editor/maintab_population.png", L"media_soviet/editor/maintab_trade.png",
    L"media_soviet/editor/maintab_storage.png", L"media_soviet/editor/maintab_system.png",
    L"media_soviet/editor/maintab_notifi_tab.png", L"media_soviet/editor/maintab_building.png",
    L"media_soviet/editor/bottomtab_roads.png", L"media_soviet/editor/bottomtab_railways.png",
    L"media_soviet/editor/bottomtab_electric.png", L"media_soviet/editor/bottomtab_water.png",
    L"media_soviet/editor/bottomtab_residential.png", L"media_soviet/editor/maintab_temperature.png",
    L"media_soviet/editor/workers_workers.png", L"media_soviet/resources/food.png",
    L"media_soviet/resources/clothes.png", L"media_soviet/resources/eletronics.png",
    L"media_soviet/editor/maintab_list.png", L"media_soviet/editor/maintab_const_offi.png",
    L"media_soviet/editor/maintab_lines.png", L"media_soviet/editor/maintab_veh_replace.png",
    L"media_soviet/editor/maintab_scripts.png", L"media_soviet/editor/maintab_timelapse.png",
    L"media_soviet/editor/maintab_qa.png",
    L"media_soviet/editor/currency_ruble.png", L"media_soviet/editor/currency_dollar.png",
    L"media_soviet/editor/speed_0x.png", L"media_soviet/editor/speed_1x.png", L"media_soviet/editor/speed_2x.png",
    L"media_soviet/editor/workers_workers_noedu.png", L"media_soviet/editor/status_health.png",
    L"media_soviet/editor/status_happiness.png",
    L"media_soviet/editor/trade_importexport.png", L"media_soviet/editor/trade_productionconsumption.png",
    L"media_soviet/editor/trade_prices.png", L"media_soviet/editor/trade_loanrub.png",
    L"media_soviet/editor/trade_tourism.png", L"media_soviet/editor/trade_crime.png",
    L"media_soviet/editor/residential_childsmall.png", L"media_soviet/editor/residential_childteen.png",
    L"media_soviet/editor/status_satiety.png", L"media_soviet/editor/status_soviet.png",
    L"media_soviet/editor/status_alcohol.png", L"media_soviet/editor/status_culture.png",
    L"media_soviet/editor/status_sport.png", L"media_soviet/editor/status_religion.png",
    L"media_soviet/editor/status_clothes.png", L"media_soviet/editor/btab_productivity_increase.png",
    L"media_soviet/editor/residential_childadult.png", L"media_soviet/editor/toppanel_health_lifespan.png",
    L"media_soviet/editor/workers_workers_loedu.png", L"media_soviet/editor/workers_workers_hiedu.png",
    L"media_soviet/editor/eletronic_radio.png", L"media_soviet/editor/eletronic_tv.png",
    L"media_soviet/editor/eletronic_computer.png", L"media_soviet/editor/icon_car.png",
    L"media_soviet/editor/workers_workers_noedu.png",
};

struct Graphics {
    struct Artwork {
        Com<ID3D11ShaderResourceView> view;
        ImVec2 dimensions{};
    };

    ImGuiContext* imgui = nullptr;
    ID3D11DeviceContext* context = nullptr;
    Com<ID3D11Device> device;
    std::array<Com<ID3D11ShaderResourceView>, firstIcon> large;
    Com<ID3D11ShaderResourceView> atlas;
    std::array<Sprite, artworkCount> sprites{};
    std::unordered_map<std::string, Artwork> illustrations;
    ImFont* heading = nullptr;
    LARGE_INTEGER tickFrequency{};
    LONGLONG previousTick = 0;
    bool retry = true;
};

Graphics gfx;
std::atomic<int> wheel{};
std::atomic<bool> mouseCapture{};
std::atomic<bool> textCapture{};
std::mutex textMutex;
std::vector<unsigned short> characters;

void flushCharacters(ImGuiIO* io = nullptr)
{
    const std::lock_guard lock(textMutex);
    if (io) for (const auto character : characters) io->AddInputCharacterUTF16(character);
    characters.clear();
}

ImTextureID textureId(ID3D11ShaderResourceView* texture)
{
    return ImTextureID(reinterpret_cast<uintptr_t>(texture));
}

Pixels decode(IWICImagingFactory* factory, const wchar_t* path)
{
    IWICBitmapDecoder* decoderRaw = nullptr;
    if (FAILED(factory->CreateDecoderFromFilename(path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                                   &decoderRaw))) return {};
    const Com<IWICBitmapDecoder> decoder(decoderRaw);
    IWICBitmapFrameDecode* frameRaw = nullptr;
    if (FAILED(decoder->GetFrame(0, &frameRaw))) return {};
    const Com<IWICBitmapFrameDecode> frame(frameRaw);
    IWICFormatConverter* converterRaw = nullptr;
    if (FAILED(factory->CreateFormatConverter(&converterRaw))) return {};
    const Com<IWICFormatConverter> converter(converterRaw);
    if (FAILED(converter->Initialize(frame.get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                      nullptr, 0, WICBitmapPaletteTypeCustom))) return {};
    Pixels image;
    if (FAILED(converter->GetSize(&image.width, &image.height)) || !image.width || !image.height ||
        image.width > 4096 || image.height > 4096) return {};
    image.data.resize(size_t(image.width) * image.height * 4);
    if (FAILED(converter->CopyPixels(nullptr, image.width * 4, UINT(image.data.size()), image.data.data()))) return {};
    return image;
}

Com<ID3D11ShaderResourceView> upload(const Pixels& image)
{
    if (image.data.empty()) return {};
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = image.width;
    desc.Height = image.height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA data{image.data.data(), image.width * 4, 0};
    ID3D11Texture2D* textureRaw = nullptr;
    if (FAILED(gfx.device->CreateTexture2D(&desc, &data, &textureRaw))) return {};
    const Com<ID3D11Texture2D> texture(textureRaw);
    ID3D11ShaderResourceView* view = nullptr;
    if (FAILED(gfx.device->CreateShaderResourceView(texture.get(), nullptr, &view))) return {};
    return Com<ID3D11ShaderResourceView>(view);
}

unsigned loadArtwork()
{
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(initialized) && initialized != RPC_E_CHANGED_MODE) return 0;
    unsigned loaded = 0;
    IWICImagingFactory* raw = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_IWICImagingFactory, reinterpret_cast<void**>(&raw)))) {
        const Com<IWICImagingFactory> factory(raw);
        for (size_t i = 0; i < firstIcon; ++i) {
            gfx.large[i] = upload(decode(factory.get(), paths[i]));
            gfx.sprites[i].image = textureId(gfx.large[i].get());
            loaded += bool(gfx.large[i]);
        }
        constexpr unsigned cell = 132, columns = 8;
        constexpr unsigned rows = (artworkCount - firstIcon + columns - 1) / columns;
        constexpr unsigned width = cell * columns, height = cell * rows;
        Pixels packed{width, height, std::vector<unsigned char>(width * height * 4)};
        std::array<bool, artworkCount> installed{};
        for (size_t index = firstIcon; index < artworkCount; ++index) {
            const auto icon = decode(factory.get(), paths[index]);
            if (icon.data.empty() || icon.width > cell - 2 || icon.height > cell - 2) continue;
            const auto item = unsigned(index - firstIcon);
            const unsigned x = item % columns * cell + 1, y = item / columns * cell + 1;
            for (unsigned row = 0; row < icon.height; ++row) {
                std::copy_n(icon.data.data() + row * icon.width * 4, icon.width * 4,
                            packed.data.data() + ((y + row) * width + x) * 4);
            }
            gfx.sprites[index].min = {float(x) / width, float(y) / height};
            gfx.sprites[index].max = {float(x + icon.width) / width, float(y + icon.height) / height};
            installed[index] = true;
        }
        gfx.atlas = upload(packed);
        if (gfx.atlas) {
            for (size_t index = firstIcon; index < artworkCount; ++index) {
                if (!installed[index]) continue;
                gfx.sprites[index].image = textureId(gfx.atlas.get());
                ++loaded;
            }
        }
    }
    if (SUCCEEDED(initialized)) CoUninitialize();
    return loaded;
}

bool addSelectedCjkFont(const TsmHost* host, ImFontAtlas* atlas)
{
    if (host->exeSize != 0xae9000) return false;
    using ConfigString = const char* (*)(const void*, const char*);
    const auto config = *reinterpret_cast<const ConfigString*>(host->exeBase + 0x8b1d60);
    const auto* language = config ? config(host->exeBase + 0xa07fd0, "LANGUAGE2") : nullptr;
    if (!language) return false;
    struct Locale {
        const char* table;
        const char* windowsFont;
        unsigned notoIndex;
    };
    constexpr Locale locales[]{
        {"sovietJapanese.btf", "C:/windows/Fonts/meiryo.ttc", 0},
        {"sovietKorean.btf", "C:/windows/Fonts/malgun.ttf", 1},
        {"sovietChinese.btf", "C:/windows/Fonts/msyh.ttc", 2},
        {"sovietChineseTraditional.btf", "C:/windows/Fonts/msjh.ttc", 3},
    };
    constexpr auto noto = "Z:/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc";
    for (const auto& locale : locales) {
        if (std::strcmp(language, locale.table)) continue;
        ImFontConfig options;
        options.MergeMode = true;
        if (GetFileAttributesA(locale.windowsFont) != INVALID_FILE_ATTRIBUTES)
            return atlas->AddFontFromFileTTF(locale.windowsFont, 17, &options) != nullptr;
        if (GetFileAttributesA(noto) == INVALID_FILE_ATTRIBUTES) return false;
        options.FontNo = locale.notoIndex;
        return atlas->AddFontFromFileTTF(noto, 17, &options) != nullptr;
    }
    return false;
}

bool initializeGraphics(const TsmHost* host, ID3D11DeviceContext* context)
{
    if (!gfx.retry) return false;
    gfx.retry = false;
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    if (!device) return false;
    gfx.device.reset(device);
    gfx.context = context;
    gfx.imgui = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.BackendPlatformName = "Republic UI C3D input";
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.MouseDrawCursor = true;
    const auto loadFont = [&](const char* path) {
        return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES ? io.Fonts->AddFontFromFileTTF(path, 17) : nullptr;
    };
    const auto addRubleGlyph = [&](ImFont* font) {
        if (font->IsGlyphInFont(0x20bd)) return;
        const char* paths[]{"C:/windows/Fonts/micross.ttf", "C:/windows/Fonts/segoeui.ttf"};
        static constexpr ImWchar ruble[]{0x20bd, 0x20bd, 0};
        for (const auto* path : paths) {
            if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) continue;
            ImFontConfig config;
            config.MergeMode = true;
            io.Fonts->AddFontFromFileTTF(path, 17, &config, ruble);
            if (font->IsGlyphInFont(0x20bd)) break;
        }
    };
    io.FontDefault = loadFont("C:/windows/Fonts/tahoma.ttf");
    if (!io.FontDefault) io.FontDefault = io.Fonts->AddFontDefault();
    addRubleGlyph(io.FontDefault);
    gfx.heading = addSelectedCjkFont(host, io.Fonts) ? io.FontDefault : loadFont("C:/windows/Fonts/tahomabd.ttf");
    if (!gfx.heading) gfx.heading = io.FontDefault;
    else addRubleGlyph(gfx.heading);
    if (!ImGui_ImplDX11_Init(device, context) || !ImGui_ImplDX11_CreateDeviceObjects()) {
        if (io.BackendRendererUserData) ImGui_ImplDX11_Shutdown();
        ImGui::DestroyContext(gfx.imgui);
        gfx.imgui = nullptr;
        host->log("Republic UI  D3D11 renderer initialization failed");
        return false;
    }
    QueryPerformanceFrequency(&gfx.tickFrequency);
    const auto count = loadArtwork();
    host->log("Republic UI  D3D11 renderer active, %u/%u stock textures loaded", count, unsigned(artworkCount));
    return true;
}

void releaseGraphics()
{
    if (gfx.imgui) {
        ImGui::SetCurrentContext(gfx.imgui);
        ImGui_ImplDX11_Shutdown();
        ImGui::DestroyContext(gfx.imgui);
    }
    gfx = Graphics{};
}

ImVec2 boundSize(ID3D11DeviceContext* context)
{
    ID3D11RenderTargetView* targetRaw = nullptr;
    context->OMGetRenderTargets(1, &targetRaw, nullptr);
    const Com<ID3D11RenderTargetView> target(targetRaw);
    if (!target) return {};
    ID3D11Resource* resourceRaw = nullptr;
    target->GetResource(&resourceRaw);
    const Com<ID3D11Resource> resource(resourceRaw);
    ID3D11Texture2D* textureRaw = nullptr;
    if (!resource || FAILED(resource->QueryInterface(IID_ID3D11Texture2D,
                                                      reinterpret_cast<void**>(&textureRaw)))) return {};
    const Com<ID3D11Texture2D> texture(textureRaw);
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    return {float(desc.Width), float(desc.Height)};
}

void input(const TsmHost* host, ImGuiIO& io)
{
    const auto* engine = static_cast<const unsigned char*>(host->engineModule);
    auto* c3dInput = host->exeBase + 0xa9ec50;
    if (!foreground()) {
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        io.AddMouseButtonEvent(0, false);
        io.AddFocusEvent(false);
        wheel = 0;
        if (textCapture.exchange(false)) flushCharacters();
        return;
    }
    io.AddFocusEvent(true);
    struct Point { float x, y, z; } mouse{};
    using MousePosition = Point* (*)(void*, Point*);
    const auto getMouse = reinterpret_cast<MousePosition>(engine + 0x7cc80);
    getMouse(c3dInput, &mouse);
    io.AddMousePosEvent(mouse.x, mouse.y);
    const auto left = reinterpret_cast<bool (*)(void*)>(engine + 0x4d400);
    io.AddMouseButtonEvent(0, left(c3dInput));
    io.AddMouseButtonEvent(1, (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
    io.AddMouseWheelEvent(0, float(wheel.exchange(0)) / WHEEL_DELTA);
    if (textCapture) flushCharacters(&io);

    constexpr struct { ImGuiKey imgui; int win32; } keys[]{
        {ImGuiKey_Escape, VK_ESCAPE}, {ImGuiKey_Tab, VK_TAB}, {ImGuiKey_Enter, VK_RETURN},
        {ImGuiKey_Space, VK_SPACE}, {ImGuiKey_LeftArrow, VK_LEFT}, {ImGuiKey_RightArrow, VK_RIGHT},
        {ImGuiKey_UpArrow, VK_UP}, {ImGuiKey_DownArrow, VK_DOWN},
        {ImGuiKey_Backspace, VK_BACK}, {ImGuiKey_Delete, VK_DELETE}, {ImGuiKey_Home, VK_HOME}, {ImGuiKey_End, VK_END},
        {ImGuiKey_A, 'A'}, {ImGuiKey_C, 'C'}, {ImGuiKey_V, 'V'}, {ImGuiKey_X, 'X'}, {ImGuiKey_Z, 'Z'}, {ImGuiKey_Y, 'Y'},
    };
    io.AddKeyEvent(ImGuiMod_Ctrl, (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0);
    io.AddKeyEvent(ImGuiMod_Shift, (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0);
    for (const auto& key : keys) io.AddKeyEvent(key.imgui, (GetAsyncKeyState(key.win32) & 0x8000) != 0);

    bool gamepadActive = false;
    if (host->exeSize == 0xae9000 && host->readablePtr) {
        int mode = 0;
        if (host->readablePtr(host->exeBase + 0xa1ef20 + 0xae18, sizeof mode))
            std::memcpy(&mode, host->exeBase + 0xa1ef20 + 0xae18, sizeof mode);
        gamepadActive = mode == 1;
    }
    if (gamepadActive) {
        io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
        void* xinput = nullptr;
        if (host->readablePtr(host->exeBase + 0xa9f330, sizeof xinput))
            std::memcpy(&xinput, host->exeBase + 0xa9f330, sizeof xinput);
        using XButton = bool (*)(void*, unsigned long);
        using XAxis = float (*)(void*);
        using CButton = bool (*)(void*, const char*);
        XButton xbutton = nullptr;
        XAxis xthumbX = nullptr, xthumbY = nullptr;
        CButton cbutton = nullptr;
        std::memcpy(&xbutton, host->exeBase + 0x8b2420, sizeof xbutton);
        std::memcpy(&xthumbX, host->exeBase + 0x8b1cb8, sizeof xthumbX);
        std::memcpy(&xthumbY, host->exeBase + 0x8b2418, sizeof xthumbY);
        std::memcpy(&cbutton, host->exeBase + 0x8b1878, sizeof cbutton);
        if (xinput && host->readablePtr(xinput, 16) && xbutton) {
            io.AddKeyEvent(ImGuiKey_GamepadDpadUp, xbutton(xinput, 0x0001));
            io.AddKeyEvent(ImGuiKey_GamepadDpadDown, xbutton(xinput, 0x0002));
            io.AddKeyEvent(ImGuiKey_GamepadDpadLeft, xbutton(xinput, 0x0004));
            io.AddKeyEvent(ImGuiKey_GamepadDpadRight, xbutton(xinput, 0x0008));
            io.AddKeyEvent(ImGuiKey_GamepadL1, xbutton(xinput, 0x0100));
            io.AddKeyEvent(ImGuiKey_GamepadR1, xbutton(xinput, 0x0200));
            const bool confirm = xbutton(xinput, 0x1000) || (cbutton && cbutton(c3dInput, "GAMEPAD_CONFIRM"));
            const bool cancel = xbutton(xinput, 0x2000) || (cbutton && cbutton(c3dInput, "GAMEPAD_CANCEL"));
            io.AddKeyEvent(ImGuiKey_GamepadFaceDown, confirm);
            io.AddKeyEvent(ImGuiKey_GamepadFaceRight, cancel);
            io.AddKeyEvent(ImGuiKey_GamepadFaceLeft, xbutton(xinput, 0x4000));
            io.AddKeyEvent(ImGuiKey_GamepadFaceUp, xbutton(xinput, 0x8000));
            if (xthumbX && xthumbY) {
                const float lx = xthumbX(xinput);
                const float ly = xthumbY(xinput);
                io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickLeft, lx < -0.25f, lx < -0.25f ? -lx : 0.f);
                io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickRight, lx > 0.25f, lx > 0.25f ? lx : 0.f);
                io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickUp, ly > 0.25f, ly > 0.25f ? ly : 0.f);
                io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickDown, ly < -0.25f, ly < -0.25f ? -ly : 0.f);
            }
        }
    } else {
        io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
    }
}

} // namespace

ImVec2 renderTargetSize(ID3D11DeviceContext* context) { return boundSize(context); }

bool beginFrame(const TsmHost* host, float scale)
{
    auto* context = immediateContext(host);
    if (!context) return false;
    if (gfx.context && gfx.context != context) releaseGraphics();
    const auto size = boundSize(context);
    if (size.x <= 0 || size.y <= 0) return false;
    if (!gfx.imgui && !initializeGraphics(host, context)) return false;
    ImGui::SetCurrentContext(gfx.imgui);
    auto& io = ImGui::GetIO();
    io.DisplaySize = size;
    io.DisplayFramebufferScale = {1, 1};
    LARGE_INTEGER tick;
    QueryPerformanceCounter(&tick);
    io.DeltaTime = gfx.previousTick && gfx.tickFrequency.QuadPart
        ? std::clamp(float(double(tick.QuadPart - gfx.previousTick) / double(gfx.tickFrequency.QuadPart)), .0001f, .20f)
        : 1.f / 60;
    gfx.previousTick = tick.QuadPart;
    auto& style = ImGui::GetStyle();
    style.FontSizeBase = 16;
    style.FontScaleMain = scale * std::clamp(size.x / 1240.f, .85f, 1.55f);
    input(host, io);
    ImGui_ImplDX11_NewFrame();
    ImGui::NewFrame();
    review::beginFrame();
    return true;
}

void endFrame(bool exclusiveInput)
{
    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    review::endFrame();
    mouseCapture = exclusiveInput || ImGui::GetIO().WantCaptureMouse;
    const bool wantsText = exclusiveInput || ImGui::GetIO().WantTextInput;
    if (textCapture.exchange(wantsText) && !wantsText) flushCharacters();
}

Sprite sprite(Art art) { return gfx.sprites[size_t(art)]; }

void* d3d11Device() { return gfx.device.get(); }

Sprite artworkSprite(std::string_view relativePath, ImVec2& dimensions)
{
    dimensions = {};
    if (!gfx.device || relativePath.empty() || relativePath.size() > 255 ||
        relativePath.front() == '/' || relativePath.find_first_of("\\:") != std::string_view::npos ||
        relativePath.find("..") != std::string_view::npos) return {};
    return fileSprite(relativePath, dimensions);
}

Sprite fileSprite(std::string_view path, ImVec2& dimensions)
{
    dimensions = {};
    if (!gfx.device || path.empty() || path.size() > 512) return {};
    const auto [it, fresh] = gfx.illustrations.try_emplace(std::string(path));
    auto& artwork = it->second;
    if (fresh) {
        const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(initialized) || initialized == RPC_E_CHANGED_MODE) {
            IWICImagingFactory* raw = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                          IID_IWICImagingFactory, reinterpret_cast<void**>(&raw)))) {
                const Com<IWICImagingFactory> factory(raw);
                const bool absolute = (path.size() >= 2 && path[1] == ':') || path.front() == '/' || path.front() == '\\';
                std::wstring full = absolute ? L"" : L"media_soviet/";
                const int size = static_cast<int>(path.size());
                const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(),
                                                       size, nullptr, 0);
                if (length > 0) {
                    const auto prefix = full.size();
                    full.resize(prefix + length);
                    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), size,
                                        full.data() + prefix, length);
                    const auto pixels = decode(factory.get(), full.c_str());
                    artwork.dimensions = {float(pixels.width), float(pixels.height)};
                    artwork.view = upload(pixels);
                }
            }
            if (SUCCEEDED(initialized)) CoUninitialize();
        }
    }
    dimensions = artwork.dimensions;
    return {textureId(artwork.view.get())};
}

Sprite managedSprite(const TsmHost* host, const void* managed)
{
    const auto* texture = static_cast<const unsigned char*>(managed);
    const auto* engine = static_cast<const unsigned char*>(host->engineModule);
    // The game owns these views for the current draw. The layout is the engine's D3D11 2D texture.
    if (!texture || !host->readablePtr(texture, 0x140) ||
        *reinterpret_cast<const void* const*>(texture) != engine + 0x188c58 ||
        *reinterpret_cast<const int*>(texture + 8) != 1) return {};
    auto* view = *reinterpret_cast<ID3D11ShaderResourceView* const*>(texture + 0x138);
    return view && host->readablePtr(view, sizeof(void*)) ? Sprite{textureId(view)} : Sprite{};
}

Sprite stockArtworkSprite(const TsmHost* host, std::string_view relative, ImVec2* dimensions)
{
    if (dimensions) *dimensions = {};
    if (!host || !host->exeBase || !host->readablePtr || host->exeSize != 0xae9000 || relative.empty() ||
        relative.size() > 255 || relative.front() == '/' || relative.front() == '\\' ||
        relative.find(':') != relative.npos || relative.find("..") != relative.npos) return {};
    const auto* engine = static_cast<const unsigned char*>(host->engineModule);
    const auto* create = *reinterpret_cast<const unsigned char* const*>(host->exeBase + 0x8b1518);
    if (!engine || create != engine + 0xb0610) return {};
    static std::string unavailable;
    static double retryAt = 0.;
    const double now = ImGui::GetTime();
    if (relative == unavailable && now < retryAt) return {};

    // C3D owns the cache and resolves both PNG and DDS paths through the current game directory.
    const std::string path(relative);
    using Create = void* (*)(const void*, const char*);
    auto* texture = static_cast<unsigned char*>(
        reinterpret_cast<Create>(create)(host->exeBase + 0xa34d90, path.c_str()));
    if (!texture || !host->readablePtr(texture, 0x140) ||
        *reinterpret_cast<const void* const*>(texture) != engine + 0x188c58) return {};
    if (!*reinterpret_cast<const int*>(texture + 8)) {
        using Load = int (*)(void*, const char*, int, int, int, int, int);
        reinterpret_cast<Load>(engine + 0x179f0)(texture, path.c_str(), 0, 0, 0, 0, 0);
    }
    const auto artwork = managedSprite(host, texture);
    if (!artwork.image) {
        unavailable = relative;
        retryAt = now + 2.;
    } else if (dimensions) {
        auto* view = *reinterpret_cast<ID3D11ShaderResourceView* const*>(texture + 0x138);
        ID3D11Resource* resourceRaw = nullptr;
        view->GetResource(&resourceRaw);
        const Com<ID3D11Resource> resource(resourceRaw);
        ID3D11Texture2D* imageRaw = nullptr;
        if (resource && SUCCEEDED(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&imageRaw)))) {
            const Com<ID3D11Texture2D> image(imageRaw);
            D3D11_TEXTURE2D_DESC desc{};
            image->GetDesc(&desc);
            *dimensions = {float(desc.Width), float(desc.Height)};
        }
    }
    return artwork;
}

Sprite gameSprite(const TsmHost* host, const void* game, std::size_t offset)
{
    if (!game || !host->readablePtr) return {};
    const auto* slot = static_cast<const unsigned char*>(game) + offset;
    return host->readablePtr(slot, sizeof(void*))
        ? managedSprite(host, *reinterpret_cast<const void* const*>(slot)) : Sprite{};
}

Sprite buildingBadgeSprite(const TsmHost* host, const void* game, construction::BuildingBadge badge)
{
    constexpr std::size_t slots[]{0, 0xb850, 0xb858, 0xb860, 0xb868, 0xb870, 0xb830, 0xb838};
    const auto index = static_cast<std::size_t>(badge);
    return index && index < std::size(slots) ? gameSprite(host, game, slots[index]) : Sprite{};
}

Sprite framedButtonFace(Sprite icon)
{
    const ImVec2 extent{icon.max.x - icon.min.x, icon.max.y - icon.min.y};
    const auto uv = [&](ImVec2 relative) {
        return ImVec2{icon.min.x + extent.x * relative.x, icon.min.y + extent.y * relative.y};
    };
    return {icon.image, uv(buttonFaceMin), uv(buttonFaceMax)};
}

bool stockCheckbox(const TsmHost* host, const void* game, const char* label, bool* value)
{
    const auto checked = gameSprite(host, game, 0xb4c0);
    const auto unchecked = gameSprite(host, game, 0xb4c8);
    if (!checked.image || !unchecked.image) return checkbox(label, value);
    constexpr ImVec4 clear{0, 0, 0, 0};
    ImGui::PushStyleColor(ImGuiCol_FrameBg, clear);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, clear);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, clear);
    ImGui::PushStyleColor(ImGuiCol_CheckMark, clear);
    const bool changed = checkbox(label, value);
    ImGui::PopStyleColor(4);
    if (ImGui::IsItemVisible()) {
        const auto min = ImGui::GetItemRectMin();
        const float side = ImGui::GetTextLineHeight();
        const auto tint = ImGui::IsItemHovered() ? ImVec4{1, 1, 1, 1} : ImVec4{.95f, .93f, .88f, 1};
        drawSpriteOverlay(*value ? checked : unchecked, min, {min.x + side, min.y + side}, ImGui::GetColorU32(tint));
    }
    return changed;
}

bool framedIconButton(const char* label, Sprite icon, float side, bool selected,
                      Sprite backing, float inset, ImVec4 ink)
{
    const bool clicked = icon.image ? ImGui::InvisibleButton(label, {side, side}, ImGuiButtonFlags_EnableNav)
                                    : ImGui::SmallButton(label);
    review::nameItem(label);
    if (icon.image && ImGui::IsItemVisible()) {
        const auto min = ImGui::GetItemRectMin();
        const auto max = ImGui::GetItemRectMax();
        const bool disabled = ImGui::GetStyle().Alpha < .99f;
        const bool active = !disabled && ImGui::IsItemActive();
        const bool hovered = !disabled && ImGui::IsItemHovered();
        auto* draw = ImGui::GetWindowDrawList();
        const ImVec4 tint = disabled ? ImVec4{ink.x * .50f, ink.y * .50f, ink.z * .50f, ink.w * .45f}
                                     : (hovered || active || selected) ? ImVec4{1.f, 1.f, 1.f, ink.w}
                                     : ImVec4{ink.x * .90f, ink.y * .90f, ink.z * .90f, ink.w};
        drawSpriteOverlay(backing, min, max, disabled ? IM_COL32(180, 180, 180, 110) : IM_COL32_WHITE);
        if (hovered || active || selected) {
            const ImU32 glow = active || selected ? IM_COL32(255, 224, 130, 96) : IM_COL32(255, 245, 205, 72);
            draw->AddRectFilled(min, max, glow, 2.f);
        }
        drawSpriteOverlay(icon, {min.x + inset, min.y + inset}, {max.x - inset, max.y - inset},
                          ImGui::GetColorU32(tint));
        if (hovered || active || selected) {
            const ImU32 border = active || selected ? IM_COL32(255, 210, 90, 255) : IM_COL32(255, 238, 175, 235);
            draw->AddRect(min, max, border, 2.f, 0, 1.5f);
        }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
        tooltip("%s", label);
    return clicked;
}

void drawSpriteOverlay(Sprite overlay, ImVec2 min, ImVec2 max, ImU32 tint)
{
    if (overlay.image) ImGui::GetWindowDrawList()->AddImage(overlay.image, min, max, overlay.min, overlay.max, tint);
}

void drawTextureRegion(Sprite sprite, ImVec2 pos, ImVec2 size, ImVec2 from, ImVec2 to, ImU32 tint)
{
    if (!sprite.image || size.x <= 0 || size.y <= 0) return;
    const ImVec2 extent{sprite.max.x - sprite.min.x, sprite.max.y - sprite.min.y};
    const auto uv = [&](ImVec2 value) {
        return ImVec2{sprite.min.x + value.x * extent.x, sprite.min.y + value.y * extent.y};
    };
    ImGui::GetWindowDrawList()->AddImage(sprite.image, pos, {pos.x + size.x, pos.y + size.y}, uv(from), uv(to), tint);
}

bool drawMeterWheels(const TsmHost* host, void* game, ImVec2 pos, ImVec2 size,
                     const std::array<float, 8>& wheels, bool separators)
{
    const auto whole = gameSprite(host, game, 0xbdc0);
    const auto fractional = gameSprite(host, game, 0xbdc8);
    if (!whole.image || !fractional.image) return false;

    const float step = size.x / (separators ? 8.6f : 8.f);
    for (int digit = 0; digit < 8; ++digit) {
        if (separators && (digit == 3 || digit == 6)) {
            const float dotY = pos.y + size.y * .83f;
            ImGui::GetWindowDrawList()->AddCircleFilled({pos.x + step * .15f, dotY}, step * .08f,
                                                        ImGui::GetColorU32(ImGuiCol_Text));
            pos.x += step * .3f;
        }
        const auto atlas = digit < 6 ? whole : fractional;
        const float wheel = wheels[digit];
        const float row = (wheel < 0.f ? wheel + 10.f : wheel) / 10;
        constexpr float inset = .5f / 512;
        if (row + .1f <= 1.f) {
            drawTextureRegion(atlas, pos, {step, size.y}, {0, row + inset}, {1, row + .1f - inset});
        } else {
            // Split the digit window at the atlas edge so 9 rolls into 0 with ImGui's clamped sampler.
            const float top = size.y * (1.f - row) * 10.f;
            drawTextureRegion(atlas, pos, {step, top}, {0, row}, {1, 1});
            drawTextureRegion(atlas, {pos.x, pos.y + top}, {step, size.y - top}, {0, 0}, {1, row - .9f});
        }
        pos.x += step;
    }
    return true;
}

bool drawMeterDigits(const TsmHost* host, void* game, ImVec2 pos, ImVec2 size, double amount)
{
    if (!std::isfinite(amount) || amount < 0 || amount >= 1'000'000) return false;
    char digits[12];
    std::snprintf(digits, sizeof digits, "%09.2f", std::min(amount, 999999.99));
    std::array<float, 8> wheels{};
    for (std::size_t digit = 0; digit < wheels.size(); ++digit)
        wheels[digit] = float(digits[digit < 6 ? digit : digit + 1] - '0');
    return drawMeterWheels(host, game, pos, size, wheels, false);
}

void drawTiledTexture(Sprite sprite, ImVec2 pos, ImVec2 size, ImVec2 from, ImVec2 to, ImVec2 period, ImU32 tint)
{
    if (!sprite.image || size.x <= 0 || size.y <= 0) return;
    if (period.x <= 0) period.x = size.x;
    if (period.y <= 0) period.y = size.y;

    // Mirrored repeats sample the same source edge at every seam.
    bool flipY = false;
    for (float y = 0; y < size.y; y += period.y, flipY = !flipY) {
        const float h = std::min(period.y, size.y - y);
        const float v0 = flipY ? to.y : from.y;
        const float v1 = flipY ? from.y : to.y;
        bool flipX = false;
        for (float x = 0; x < size.x; x += period.x, flipX = !flipX) {
            const float w = std::min(period.x, size.x - x);
            const float u0 = flipX ? to.x : from.x;
            const float u1 = flipX ? from.x : to.x;
            drawTextureRegion(sprite, {pos.x + x, pos.y + y}, {w, h}, {u0, v0},
                              {u0 + (u1 - u0) * w / period.x, v0 + (v1 - v0) * h / period.y}, tint);
        }
    }
}

void drawNineSlice(Sprite sprite, ImVec2 pos, ImVec2 size, PaperAxis horizontal, PaperAxis vertical)
{
    const auto positions = [](float start, float length, const PaperAxis& axis) {
        const float borders = axis.leading + axis.trailing;
        const float scale = borders > length ? length / borders : 1.f;
        return std::array{start, start + scale * axis.leading, start + length - scale * axis.trailing,
                          start + length};
    };
    if (!sprite.image || size.x <= 0 || size.y <= 0) return;
    const auto x = positions(pos.x, size.x, horizontal);
    const auto y = positions(pos.y, size.y, vertical);
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            drawTiledTexture(sprite, {x[col], y[row]}, {x[col + 1] - x[col], y[row + 1] - y[row]},
                {horizontal.uv[col], vertical.uv[row]}, {horizontal.uv[col + 1], vertical.uv[row + 1]},
                {col == 1 ? horizontal.period : 0.f, row == 1 ? vertical.period : 0.f});
        }
    }
}

Sprite stockSprite(Art art, const TsmHost* host, const void* game)
{
    const void* slot = nullptr;
    const auto* world = static_cast<const unsigned char*>(game);
    switch (art) {
    case Art::background: slot = host->exeBase + 0xa200e8; break;
    case Art::logo: slot = host->exeBase + 0xa200e0; break;
    case Art::titlePaper: slot = host->exeBase + 0xa200f0; break;
    case Art::savePaper: slot = host->exeBase + 0xa200f8; break;
    case Art::hudPaper: if (world) slot = world + 0xaec8; break;
    case Art::hudWell: if (world) slot = world + 0xb058; break;
    case Art::dayTicks: if (world) slot = world + 0xaf90; break;
    case Art::railPaper: if (world) slot = world + 0xbd48; break;
    case Art::shelfPaper: if (world) slot = world + 0xbd38; break;
    case Art::buildingPaper: if (world) slot = world + 0xafc0; break;
    case Art::buildingEnd: if (world) slot = world + 0xafc8; break;
    case Art::appPaper: if (world) slot = world + 0xaed0; break;
    case Art::appEnd: if (world) slot = world + 0xaed8; break;
    case Art::shelfGroup: if (world) slot = world + 0xbd20; break;
    case Art::shelfArea: if (world) slot = world + 0xbd30; break;
    default: break;
    }

    if (slot && host->readablePtr(slot, sizeof(void*))) {
        const auto asset = managedSprite(host, *static_cast<const void* const*>(slot));
        if (asset.image) return asset;
    }
    return sprite(art);
}

ImFont* headingFont() { return gfx.heading; }

static ImVec2 tooltipPadding()
{
    const auto padding = ImGui::GetStyle().WindowPadding;
    return {padding.x + 3.f, padding.y + 2.f};
}

static void tooltipV(const char* format, std::va_list arguments)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, tooltipPadding());
    ImGui::SetTooltipV(format, arguments);
    ImGui::PopStyleVar();
}

void tooltip(const char* format, ...)
{
    std::va_list arguments;
    va_start(arguments, format);
    tooltipV(format, arguments);
    va_end(arguments);
}

void itemTooltip(const char* format, ...)
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) return;
    std::va_list arguments;
    va_start(arguments, format);
    tooltipV(format, arguments);
    va_end(arguments);
}

bool beginItemTooltip(ImGuiHoveredFlags flags)
{
    if (!ImGui::IsItemHovered(flags)) return false;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, tooltipPadding());
    const bool visible = ImGui::BeginTooltip();
    ImGui::PopStyleVar();
    return visible;
}

bool capturesMouse() { return mouseCapture; }
bool capturesTextInput() { return textCapture; }
void releaseInput()
{
    mouseCapture = false;
    wheel = 0;
    if (textCapture.exchange(false)) flushCharacters();
}

void addWheel(int delta) { wheel.fetch_add(delta, std::memory_order_relaxed); }

bool addCharacter(WPARAM character)
{
    if (!textCapture) return false;
    const std::lock_guard lock(textMutex);
    if (!textCapture) return false;
    if (character >= 32 && character <= 0xffff) characters.push_back(static_cast<unsigned short>(character));
    return true;
}

bool foreground()
{
    DWORD process = 0;
    const auto window = GetForegroundWindow();
    return window && GetWindowThreadProcessId(window, &process) && process == GetCurrentProcessId();
}

bool takeToggle(int virtualKey, bool& previous)
{
    const bool down = foreground() && (GetAsyncKeyState(virtualKey) & 0x8000) != 0;
    const bool activated = down && !previous;
    previous = down;
    return activated;
}

bool takeToggleChord(int virtualKey, bool ctrl, bool shift, bool alt, bool& previous)
{
    const bool keyDown = foreground() && (GetAsyncKeyState(virtualKey) & 0x8000) != 0;
    const bool ctrlDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shiftDown = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool altDown = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    const bool down = keyDown && ctrlDown == ctrl && shiftDown == shift && altDown == alt;
    const bool activated = down && !previous;
    previous = down;
    return activated;
}

void discardClick(const TsmHost* host)
{
    const auto* engine = static_cast<const unsigned char*>(host->engineModule);
    reinterpret_cast<bool (*)(void*)>(engine + 0x4d530)(host->exeBase + 0xa9ec50);
}

} // namespace live_ui
