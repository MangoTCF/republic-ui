#include "building_placement.h"

#include "tesmio_api.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace construction {
namespace {

using Byte = unsigned char;
using Position = std::array<float, 3>;
using LanguageString = const wchar_t* (*)(const void*, int);

constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t worldLoadedRva = 0x9dec98;
constexpr std::size_t languageRva = 0x9e15a0;
constexpr std::size_t languageStringIatRva = 0x8b1930;
constexpr std::size_t borderDistanceRva = 0x4356b0;
constexpr std::size_t rubleCostRva = 0x2c6660;
constexpr std::size_t dollarCostRva = 0x2c6720;

constexpr std::size_t toolOffset = 0xd4c8;
constexpr std::size_t toolDefinitionOffset = 0x48;
constexpr std::size_t toolNameOffset = 0x40;
constexpr std::size_t buildingNameOffset = 0x280;
constexpr std::size_t buildingTypeOffset = 0x368;
constexpr std::size_t cursorPositionOffset = 0xf9c;
constexpr std::size_t placementStatusOffset = 0x11ab0;
constexpr std::size_t placementReasonOffset = 0x11ab4;
constexpr std::size_t placementErrorIconsOffset = 0x11a60;
constexpr std::size_t connectionStatusOffset = 0xf6dc;
constexpr std::size_t connectionReasonOffset = 0xf6e0;
constexpr std::size_t connectionIconsOffset = 0xf7f0;
constexpr std::size_t phaseListOffset = 0x378;
constexpr std::size_t phaseSize = 0x21b8;
constexpr std::size_t phaseMaterialsOffset = 8;
constexpr std::size_t materialSize = 0x10;
constexpr std::size_t resourcesOffset = 0xc350;
constexpr std::size_t resourceSize = 0x380;
constexpr std::size_t resourceNameOffset = 0x40;
constexpr std::size_t resourceTypeOffset = 0x44;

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

    constexpr Byte mapBuilding[]{0x48, 0x8b, 0x52, 0x48, 0x49, 0x8b, 0xce, 0xe8, 0xf3, 0x63, 0xfa, 0xff};
    constexpr Byte status[]{0x41, 0x89, 0x8d, 0xb0, 0x1a, 0x01, 0x00, 0x41, 0x89, 0x8d, 0xb4, 0x1a, 0x01, 0x00};
    constexpr Byte reason[]{0x41, 0x8b, 0x96, 0xb4, 0x1a, 0x01, 0x00, 0x85, 0xd2, 0x0f, 0x88};
    constexpr Byte phases[]{0x49, 0x8b, 0x86, 0x78, 0x03, 0x00, 0x00, 0x48, 0x8b, 0x4c, 0x07, 0x10,
                            0x48, 0x2b, 0x4c, 0x07, 0x08, 0x48, 0xc1, 0xf9, 0x04};
    constexpr Byte distance[]{0x4c, 0x8b, 0xdc, 0x56, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec, 0x90,
                               0x00, 0x00, 0x00, 0x48, 0x8b, 0x81, 0xf0, 0xfc, 0x00, 0x00};
    constexpr Byte cost[]{0x4c, 0x8b, 0x0a, 0x45, 0x33, 0xd2, 0x4c, 0x8b, 0x5a, 0x08, 0x0f, 0x57,
                           0xe4, 0x4d, 0x2b, 0xd9, 0x0f, 0x28, 0xd4, 0x49, 0xc1, 0xfb, 0x04};
    return bytesAt(host, 0x3313c1, mapBuilding) && bytesAt(host, 0x2d7886, status) &&
           bytesAt(host, 0x347473, reason) && bytesAt(host, 0x7ea4d3, phases) &&
           bytesAt(host, borderDistanceRva, distance) && bytesAt(host, rubleCostRva, cost) &&
           bytesAt(host, dollarCostRva, cost);
}

struct Span {
    const Byte* first = nullptr;
    std::size_t count = 0;
    bool valid = false;

    const Byte* at(std::size_t index, std::size_t stride) const { return first + index * stride; }
};

Span span(const TsmHost* host, const void* owner, std::size_t offset, std::size_t stride, std::size_t limit)
{
    const auto start = read<std::uintptr_t>(owner, offset);
    const auto end = read<std::uintptr_t>(owner, offset + sizeof(void*));
    if (start == end) return {nullptr, 0, true};
    if (!start || end < start || (end - start) % stride || (end - start) / stride > limit) return {};
    const auto* data = reinterpret_cast<const Byte*>(start);
    if (!host->readablePtr(data, end - start)) return {};
    return {data, (end - start) / stride, true};
}

std::string identifier(const void* source, std::size_t limit)
{
    const auto* start = static_cast<const char*>(source);
    const auto* end = static_cast<const char*>(std::memchr(source, 0, limit));
    return end ? std::string(start, end) : std::string{};
}

struct Model {
    const TsmHost* host;
    void* game;
    LanguageString lookup;

    std::string label(int id) const
    {
        if (id <= 0 || !lookup) return {};
        const auto* text = lookup(host->exeBase + languageRva, id);
        constexpr int limit = 384;
        if (!text || !host->readablePtr(text, limit * sizeof(wchar_t))) return {};
        int length = 0;
        while (length < limit && text[length]) ++length;
        if (!length) return {};
        char buffer[limit * 4]{};
        const int size = WideCharToMultiByte(CP_UTF8, 0, text, length, buffer, sizeof buffer, nullptr, nullptr);
        return {buffer, static_cast<std::size_t>(std::max(0, size))};
    }

    float deliveryRate(Position position, FundingMode mode) const
    {
        if (std::all_of(position.begin(), position.end(), [](float value) { return value == 0; })) return 0;
        using Distance = float (*)(void*, const float*, int);
        const auto distance = reinterpret_cast<Distance>(host->exeBase + borderDistanceRva);
        const bool rubles = mode == FundingMode::Rubles;
        const float meters = distance(game, position.data(), rubles ? 1 : 0);
        const float base = read<float>(game, rubles ? 0xeb8 : 0xeb4);
        const float multiplier = read<float>(game, rubles ? 0x1373c : 0x13744);
        return (meters / 1000.0f) * base * multiplier;
    }
};

void readStatus(const Model& model, const Byte* definition, BuildingPlacement& result)
{
    const auto* game = model.game;
    if (read<Byte>(game, 0xfec) || read<Byte>(game, 0xfee) || read<Byte>(game, 0xff3)) return;
    const auto status = read<int>(game, placementStatusOffset);
    if (status == -1) result.status = PlacementStatus::Valid;
    else if (status == 10) result.status = PlacementStatus::NeedsFlattening;
    else if (status >= 0 && status < 6) result.status = PlacementStatus::Blocked;

    if (result.status == PlacementStatus::Blocked || result.status == PlacementStatus::NeedsFlattening) {
        result.reason = model.label(read<int>(game, placementReasonOffset));
        if (status != 10)
            result.errorTexture = read<const void*>(game, placementErrorIconsOffset + status * sizeof(void*));
    }
    if (result.status == PlacementStatus::Valid || read<int>(definition, buildingTypeOffset) == 7) {
        const auto connection = read<int>(game, connectionStatusOffset);
        if (connection >= 0 && connection < 10) {
            result.connectionNotice = model.label(read<int>(game, connectionReasonOffset));
            result.connectionTexture = read<const void*>(game, connectionIconsOffset + connection * sizeof(void*));
        }
    }
}

struct Quantity {
    const Byte* resource;
    float value;
};

static_assert(sizeof(Quantity) == materialSize && offsetof(Quantity, value) == 8);

struct QuantityList {
    const Quantity* first;
    const Quantity* end;
};

bool readQuantities(const Model& model, const Byte* definition, std::vector<Quantity>& quantities)
{
    const auto phases = span(model.host, definition, phaseListOffset, phaseSize, 256);
    if (!phases.valid || !phases.count) return false;
    const auto resources = span(model.host, model.game, resourcesOffset, resourceSize, 4096);
    if (!resources.valid || !resources.count) return false;
    const auto resourceStart = reinterpret_cast<std::uintptr_t>(resources.first);
    for (std::size_t i = 0; i < phases.count; ++i) {
        const auto* phase = phases.at(i, phaseSize);
        const auto materials = span(model.host, phase, phaseMaterialsOffset, materialSize, 4096);
        if (!materials.valid) return false;
        for (std::size_t j = 0; j < materials.count; ++j) {
            const auto* material = materials.at(j, materialSize);
            const float amount = read<float>(material, 8);
            if (!std::isfinite(amount)) return false;
            if (amount == 0) continue;
            const auto* resource = read<const Byte*>(material, 0);
            const auto resourceOffset = reinterpret_cast<std::uintptr_t>(resource) - resourceStart;
            if (resourceOffset % resourceSize || resourceOffset / resourceSize >= resources.count) return false;
            const auto previous = std::find_if(quantities.begin(), quantities.end(), [resource](const Quantity& item) {
                return item.resource == resource;
            });
            if (previous == quantities.end()) quantities.push_back({resource, amount});
            else previous->value += amount;
        }
    }
    return !quantities.empty() && std::all_of(quantities.begin(), quantities.end(), [](const Quantity& item) {
        return std::isfinite(item.value);
    });
}

void summarize(const Model& model, const Byte* definition, BuildingPlacement& result)
{
    std::vector<Quantity> quantities;
    if (!readQuantities(model, definition, quantities)) return;
    result.summaryAvailable = true;
    for (const auto& item : quantities) {
        if (item.value <= 0) continue;
        const auto type = read<int>(item.resource, resourceTypeOffset);
        if (type == -1) result.workdays += item.value;
        else {
            auto name = model.label(read<int>(item.resource, resourceNameOffset));
            if (name.empty()) name = identifier(item.resource, 32);
            if (!name.empty()) result.materials.push_back({std::move(name), item.value, type >= 0});
        }
    }
    if (result.funding == FundingMode::Planning) return;
    const auto position = read<Position>(model.game, cursorPositionOffset);
    if (!std::all_of(position.begin(), position.end(), [](float value) { return std::isfinite(value); })) return;
    const float rate = model.deliveryRate(position, result.funding);
    if (!std::isfinite(rate)) return;
    using EstimateCost = float (*)(void*, const QuantityList*, bool, float);
    const auto rva = result.funding == FundingMode::Rubles ? rubleCostRva : dollarCostRva;
    const auto estimate = reinterpret_cast<EstimateCost>(model.host->exeBase + rva);
    const QuantityList list{quantities.data(), quantities.data() + quantities.size()};
    const float cost = estimate(model.game, &list, false, rate);
    result.costAvailable = std::isfinite(cost) && cost >= 0;
    if (result.costAvailable) result.estimatedCost = cost;
}

} // namespace

float buildingWorkdays(const TsmHost* host, void* game, const void* definition)
{
    if (!matchesGame(host, game) || !host->readablePtr(definition, phaseListOffset + 2 * sizeof(void*))) return 0;
    std::vector<Quantity> quantities;
    if (!readQuantities(Model{host, game, nullptr}, static_cast<const Byte*>(definition), quantities)) return 0;
    float workdays = 0.f;
    for (const auto& item : quantities) {
        if (item.value > 0 && read<int>(item.resource, resourceTypeOffset) == -1) workdays += item.value;
    }
    return workdays;
}

bool readBuildingPlacement(const TsmHost* host, void* game, BuildingPlacement& result)
{
    result = {};
    if (!matchesGame(host, game)) return false;
    const auto* tool = read<const Byte*>(game, toolOffset);
    if (!tool || !host->readablePtr(tool, toolDefinitionOffset + sizeof(void*))) return false;
    const auto* definition = read<const Byte*>(tool, toolDefinitionOffset);
    if (!definition || !host->readablePtr(definition, phaseListOffset + 2 * sizeof(void*))) return false;

    const auto lookup = read<LanguageString>(host->exeBase, languageStringIatRva);
    const Model model{host, game, lookup};
    result.name = model.label(read<int>(definition, buildingNameOffset));
    if (result.name.empty()) result.name = model.label(read<int>(tool, toolNameOffset));
    if (result.name.empty()) result.name = identifier(tool, 64);
    result.funding = fundingState(game).mode;
    readStatus(model, definition, result);
    summarize(model, definition, result);
    return true;
}

} // namespace construction
