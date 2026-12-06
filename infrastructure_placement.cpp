#include "infrastructure_placement.h"

#include "tesmio_api.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>

namespace construction {
namespace {

using Byte = unsigned char;
using Point = std::array<float, 3>;
using LanguageString = const wchar_t* (*)(const void*, int);
using MouseDown = bool (*)(const void*);

constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t worldLoadedRva = 0x9dec98;
constexpr std::size_t languageRva = 0x9e15a0;
constexpr std::size_t languageIatRva = 0x8b1930;
constexpr std::size_t inputRva = 0xa9ec50;
constexpr std::size_t mouseDownIatRva = 0x8b1960;
constexpr std::size_t controlTextIatRva = 0x8b19d8;
constexpr std::size_t summaryResetRva = 0x3e3450;
constexpr std::size_t summaryBuildRva = 0x3e3470;
constexpr std::size_t cableLengthRva = 0x549860;
constexpr std::size_t runwayLengthRva = 0x54a5d0;
constexpr std::size_t roadToolRva = 0x3ece90;

constexpr std::size_t activeToolOffset = 0xd4c8;
constexpr std::size_t dragOffset = 0xd34c;
constexpr std::size_t heightOffset = 0xfc0;
constexpr std::size_t toolTitleOffset = 0x40;
constexpr std::size_t toolBuildingOffset = 0x48;
constexpr std::size_t toolNetworkOffset = 0x2b8;
constexpr std::size_t toolModeOffset = 0x2c0;
constexpr std::size_t previewOffset = 0x408;
constexpr std::size_t validOffset = 0x315;
constexpr std::size_t errorIconOffset = 0x318;
constexpr std::size_t errorTextOffset = 0x31c;
constexpr std::size_t noticeOffset = 0x320;
constexpr std::size_t startOffset = 0x428;
constexpr std::size_t endOffset = 0x430;
constexpr std::size_t lengthOffset = 0x524;
constexpr std::size_t shapeOffset = 0x528;
constexpr std::size_t materialsOffset = 0xf7b8;
constexpr std::size_t dollarCostOffset = 0xf7d0;
constexpr std::size_t rubleCostOffset = 0xf7d4;

struct Network {
    std::size_t context;
    std::size_t errors;
    bool needsShape = false;
    int lengthCaption = 0x3f8;
};

// Native preview sources and the parallel ten-entry error image arrays.
constexpr Network networks[]{
    {0xf840, 0xf7f0, true}, {0xf8a0, 0xf850}, {0xf8f8, 0xf8a8},
    {0xfb90, 0xfb40}, {0xf950, 0xf900}, {0xfb38, 0xfae8},
    {0xfab8, 0xfa68}, {0xfac0, 0xfa68}, {0xf9a8, 0xf958},
    {0xfa08, 0xf9b8, true}, {0xfae0, 0xf7f0, true, 0xb00},
    {0xfad0, 0xf7f0, true, 0xb0d}, {0xfa60, 0xfa10},
};

template<class T> T read(const void* ptr, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const Byte*>(ptr) + offset, sizeof value);
    return value;
}

template<std::size_t N> bool bytesAt(const TsmHost* host, std::size_t rva, const Byte (&expected)[N])
{
    return rva < host->exeSize && N <= host->exeSize - rva &&
           std::memcmp(host->exeBase + rva, expected, N) == 0;
}

bool matchesGame(const TsmHost* host, const void* game)
{
    if (!host || !host->exeBase || !host->readablePtr || host->exeSize != 0xae9000 ||
        game != host->exeBase + gameRva || !read<Byte>(host->exeBase, worldLoadedRva) ||
        read<std::uint16_t>(host->exeBase, 0) != IMAGE_DOS_SIGNATURE) return false;
    const auto pe = read<std::uint32_t>(host->exeBase, 0x3c);
    if (pe > host->exeSize - 0x58 || read<std::uint32_t>(host->exeBase, pe) != IMAGE_NT_SIGNATURE ||
        read<std::uint16_t>(host->exeBase, pe + 4) != IMAGE_FILE_MACHINE_AMD64 ||
        read<std::uint32_t>(host->exeBase, pe + 8) != 0x6b05a574 ||
        read<std::uint32_t>(host->exeBase, pe + 0x50) != host->exeSize) return false;
    constexpr Byte reset[]{0x48, 0x8b, 0x81, 0xb8, 0xf7, 0, 0, 0x48, 0x89, 0x81, 0xc0, 0xf7, 0, 0};
    constexpr Byte estimate[]{0x40, 0x53, 0x41, 0x54, 0x41, 0x55, 0x48, 0x81, 0xec, 0x90, 0, 0, 0};
    constexpr Byte networkLength[]{0xf3, 0x0f, 0x10, 0xb1, 0x24, 0x05, 0, 0};
    return bytesAt(host, summaryResetRva, reset) && bytesAt(host, summaryBuildRva, estimate) &&
           bytesAt(host, 0x349e65, networkLength);
}

bool starts(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

bool isStockTool(const TsmHost* host, const void* game, const Byte* tool, const Network& network,
                 std::string_view key)
{
    switch (network.context) {
    case 0xf840: {
        constexpr Byte classifier[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xda};
        if (!starts(key, "road_") || !bytesAt(host, roadToolRva, classifier)) return false;
        const auto isRoad = reinterpret_cast<bool (*)(const void*, const void*)>(host->exeBase + roadToolRva);
        return isRoad(game, tool);
    }
    case 0xf8a0: return key == "conveyor" || key == "bulk" || key == "conveyor_cancel";
    case 0xf8f8: return key == "pipe" || key == "pipe_underground" || key == "pipe_steam" || key == "pipe_cancel";
    case 0xfb90: return starts(key, "waterpipe_") || starts(key, "sewagepipe_");
    case 0xf950: return starts(key, "fence_");
    case 0xfb38: return starts(key, "heating_pipe_");
    case 0xfab8: return starts(key, "eletric_high") || starts(key, "eletric_uhigh");
    case 0xfac0: return starts(key, "eletric_low") || starts(key, "eletric_ulow");
    case 0xf9a8: return key == "rail_wood" || key == "rail_concrete" || starts(key, "rail_eletric") ||
                        starts(key, "rail_bridge") || starts(key, "rail_tunel") ||
                        key == "rail_metro" || key == "rail_destroy" || starts(key, "rail_semaphore");
    case 0xfa08: return starts(key, "pedestrianway") || starts(key, "pedestrianpilliers_") ||
                        key == "pedestrian_tunel";
    case 0xfae0: return key == "create_cableway" || key == "erase_cableway";
    case 0xfad0: return starts(key, "create_airroad") || key == "erase_airroad";
    case 0xfa60: return starts(key, "factoryconnection");
    default: return false;
    }
}

struct Context {
    const Byte* tool{};
    const Byte* system{};
    const Network* network{};
    std::string_view key;
};

Context getContext(const TsmHost* host, const void* game)
{
    if (!matchesGame(host, game)) return {};
    const auto* tool = read<const Byte*>(game, activeToolOffset);
    if (!tool || !host->readablePtr(tool, toolModeOffset + sizeof(int)) ||
        read<const Byte*>(tool, toolBuildingOffset)) return {};
    const auto* text = reinterpret_cast<const char*>(tool);
    const auto* last = static_cast<const char*>(std::memchr(tool, 0, 64));
    if (!last || !*text) return {};
    const std::string_view key(text, last - text);
    const auto* system = read<const Byte*>(tool, toolNetworkOffset);
    if (!system || !host->readablePtr(system, 0x6c0)) return {};
    for (const auto& network : networks) {
        if (system == read<const Byte*>(game, network.context) && isStockTool(host, game, tool, network, key))
            return {tool, system, &network, key};
    }
    return {};
}

std::string utf8(const wchar_t* text, int limit)
{
    if (!text || !*text) return {};
    int length = 0;
    while (length < limit && text[length]) ++length;
    char buffer[384 * 4]{};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, length, buffer, sizeof buffer, nullptr, nullptr);
    return {buffer, static_cast<std::size_t>(std::max(0, size))};
}

struct Model {
    const TsmHost* host;
    void* game;

    std::string label(int id) const
    {
        if (id <= 0) return {};
        const auto lookup = read<LanguageString>(host->exeBase, languageIatRva);
        if (!lookup) return {};
        const auto* text = lookup(host->exeBase + languageRva, id);
        constexpr int limit = 384;
        if (!text || !host->readablePtr(text, limit * sizeof(wchar_t))) return {};
        return utf8(text, limit);
    }

    bool mouseDown() const
    {
        const auto down = read<MouseDown>(host->exeBase, mouseDownIatRva);
        return down && down(host->exeBase + inputRva);
    }

    std::string controlText(const char* key) const
    {
        using GetControlText = void (*)(void*, const char*, wchar_t*, void*, bool, bool);
        const auto lookup = read<GetControlText>(host->exeBase, controlTextIatRva);
        if (!lookup) return {};
        wchar_t result[1024]{};
        lookup(host->exeBase + inputRva, key, result, host->exeBase + languageRva, false, false);
        return utf8(result, 384);
    }
};

bool canAdjustHeight(const Context& context)
{
    const auto key = context.key;
    if (key.find("_cancel") != std::string_view::npos) return false;
    // The stock update handler changes placement height only for these tool families.
    return starts(key, "road_bridge") || starts(key, "rail_bridge") ||
           starts(key, "rail_tunel") || starts(key, "road_tunel") ||
           starts(key, "pedestrianpilliers_") || key == "pedestrian_tunel" ||
           starts(key, "eletric_u") || starts(key, "waterpipe_") || starts(key, "sewagepipe_") ||
           starts(key, "heating_pipe_") || key == "pipe" || key == "pipe_steam" || key == "pipe_underground" ||
           key == "conveyor" || key == "bulk";
}

void readControls(const Model& model, const Context& context, InfrastructurePlacement& result)
{
    result.heightAdjustable = canAdjustHeight(context);
    if (!result.heightAdjustable) return;
    const float offset = read<float>(model.game, heightOffset);
    if (std::isfinite(offset)) result.heightOffsetMeters = offset;
    auto raise = model.controlText("BUILDING_UP");
    auto lower = model.controlText("BUILDING_DOWN");
    if (raise.empty() || lower.empty()) result.heightControls = "Raise or lower the preview (default E / Q)";
    else result.heightControls = raise + " / " + lower + "  Raise or lower the preview";
}

bool readEndpoints(const Model& model, const Context& context, Point& start, Point& end)
{
    const auto* first = read<const Byte*>(context.system, startOffset);
    const auto* last = read<const Byte*>(context.system, endOffset);
    if (!first || !last || !model.host->readablePtr(first, 0x10) ||
        !model.host->readablePtr(last, 0x10)) return false;
    start = read<Point>(first, 4);
    end = read<Point>(last, 4);
    for (std::size_t i = 0; i < start.size(); ++i) {
        if (!std::isfinite(start[i]) || !std::isfinite(end[i])) return false;
    }
    return true;
}

float previewLength(const Model& model, const Context& context, const Point& start, const Point& end)
{
    const auto offset = context.network->context;
    if (offset == 0xfae0) {
        constexpr Byte cable[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18};
        if (bytesAt(model.host, cableLengthRva, cable)) {
            const auto length = reinterpret_cast<float (*)(const void*)>(model.host->exeBase + cableLengthRva);
            return length(context.system);
        }
    }
    if (offset == 0xfad0) {
        constexpr Byte runway[]{0x48, 0x8b, 0xc4, 0x88, 0x50, 0x10, 0x48, 0x89, 0x48, 0x08};
        if (bytesAt(model.host, runwayLengthRva, runway)) {
            const auto length = reinterpret_cast<float (*)(const void*, bool)>(model.host->exeBase + runwayLengthRva);
            return length(context.system, false);
        }
    }
    if ((offset == 0xfab8 || offset == 0xfac0) && read<int>(context.tool, toolModeOffset) != 20)
        return std::hypot(end[0] - start[0], end[1] - start[1], end[2] - start[2]);
    return read<float>(context.system, lengthOffset);
}

void readMaterials(const Model& model, InfrastructurePlacement& result)
{
    constexpr std::size_t stride = 0x10;
    const auto start = read<std::uintptr_t>(model.game, materialsOffset);
    const auto end = read<std::uintptr_t>(model.game, materialsOffset + sizeof(void*));
    if (!start || end <= start || (end - start) % stride || (end - start) / stride > 128 ||
        !model.host->readablePtr(reinterpret_cast<const void*>(start), end - start)) return;
    const auto* rows = reinterpret_cast<const Byte*>(start);
    const auto count = (end - start) / stride;
    result.materials.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto* row = rows + i * stride;
        const auto* resource = read<const Byte*>(row, 0);
        const float amount = read<float>(row, 8);
        if (!resource || !model.host->readablePtr(resource, 0x48) || !(amount > 0) || !std::isfinite(amount))
            continue;
        const int type = read<int>(resource, 0x44);
        if (type == -1) {
            result.workdays += amount;
            continue;
        }
        auto name = model.label(read<int>(resource, 0x40));
        if (name.empty()) {
            const auto* raw = reinterpret_cast<const char*>(resource);
            name.assign(raw, std::find(raw, raw + 32, '\0'));
        }
        result.materials.push_back({std::move(name), amount, type >= 0});
    }
}

void readSummary(const Model& model, const Context& context, InfrastructurePlacement& result)
{
    const auto reset = reinterpret_cast<void (*)(void*)>(model.host->exeBase + summaryResetRva);
    const auto accumulate = reinterpret_cast<void (*)(void*, const void*)>(model.host->exeBase + summaryBuildRva);
    reset(model.game);
    accumulate(model.game, context.system + previewOffset);
    readMaterials(model, result);
    if (result.funding != FundingMode::Planning) {
        const auto costOffset = result.funding == FundingMode::Rubles ? rubleCostOffset : dollarCostOffset;
        const float cost = read<float>(model.game, costOffset);
        if (std::isfinite(cost) && cost >= 0) {
            result.estimatedCost = cost;
            result.costAvailable = true;
        }
    }
    reset(model.game);
}

} // namespace

bool infrastructurePlacementActive(const TsmHost* host, void* game)
{
    return getContext(host, game).network != nullptr;
}

bool readInfrastructurePlacement(const TsmHost* host, void* game, InfrastructurePlacement& result)
{
    result = {};
    const auto context = getContext(host, game);
    if (!context.network) return false;

    const Model model{host, game};
    result.name = model.label(read<int>(context.tool, toolTitleOffset));
    if (result.name.empty()) result.name.assign(context.key);
    result.funding = fundingState(game).mode;
    readControls(model, context, result);

    const bool showsOneWayError = context.key == "factoryconnection_oneway";
    result.dragging = read<Byte>(game, dragOffset) && model.mouseDown();
    if (!result.dragging && !showsOneWayError) return true;
    const int icon = read<int>(context.system, errorIconOffset);
    const auto valid = read<Byte>(context.system, validOffset);
    if (!valid && icon >= 0) {
        result.status = PlacementStatus::Blocked;
        result.reason = model.label(read<int>(context.system, errorTextOffset));
        if (icon < 10) result.errorTexture = read<const void*>(game, context.network->errors + icon * sizeof(void*));
        return true;
    }
    if (!result.dragging || valid != 1) return true;

    Point start{}, end{};
    if (!readEndpoints(model, context, start, end)) return true;
    result.status = PlacementStatus::Valid;
    result.notice = model.label(read<int>(context.system, noticeOffset));
    result.lengthLabel = model.label(context.network->lengthCaption);
    const float length = previewLength(model, context, start, end);
    if (!std::isfinite(length) || length < 0) return true;
    result.lengthMeters = length;
    result.elevationChangeMeters = end[1] - start[1];
    if (length > 0.01f) result.gradePercent = 100.0f * result.elevationChangeMeters / length;
    result.summaryAvailable = true;

    if (!context.network->needsShape || read<int>(context.system, shapeOffset) >= 0)
        readSummary(model, context, result);
    return true;
}

} // namespace construction
