#include "building_controls.h"

#include "tesmio_api.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <utility>

namespace native {
namespace {

using Byte = unsigned char;
constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t worldLoadedRva = 0x9dec98;
constexpr std::size_t languageRva = 0x9e15a0;
constexpr std::size_t languageIatRva = 0x8b1930;
constexpr std::size_t resumeConstructionRva = 0x178ea0;
constexpr std::size_t suspendConstructionRva = 0x179d70;
constexpr std::size_t fundConstructionRva = 0x178e80;

constexpr std::size_t windowsOffset = 0xcb60;
constexpr std::size_t objectOffset = 0x240;
constexpr std::size_t definitionOffset = 0x318;
constexpr std::size_t definitionTypeOffset = 0x368;
constexpr std::size_t definitionSubtypeOffset = 0x36c;
constexpr std::size_t workerCapacityOffset = 0xa1c;
constexpr std::size_t engineerCapacityOffset = 0xa20;
constexpr std::size_t workerLimitOffset = 0xdec;
constexpr std::size_t engineerLimitOffset = 0xdf0;
constexpr std::size_t constructionWorkerLimitOffset = 0x630;
constexpr std::size_t constructionProgressOffset = 0x604;
constexpr std::size_t constructionFundingOffset = 0x608;
constexpr std::size_t constructionRunningOffset = 0x879;
constexpr std::size_t networkOffset = 0x5d0;
constexpr std::size_t networkSiteOffset = 0x138;
constexpr std::size_t notifyCompletionOffset = 0xe10;
constexpr std::size_t notifyProductionOffset = 0x1270;
constexpr std::size_t randomColorOffset = 0x1271;
constexpr std::size_t stopAfterQueueOffset = 0x1272;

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

    constexpr Byte workerLimit[]{0x89, 0x8a, 0xec, 0x0d, 0x00, 0x00, 0x41, 0x8b, 0x88, 0x20, 0x0a, 0x00, 0x00};
    constexpr Byte education[]{0x80, 0xb9, 0x94, 0x00, 0x00, 0x00, 0x00};
    constexpr Byte siteLimit[]{0x41, 0x8b, 0xbe, 0x30, 0x06, 0x00, 0x00, 0xf3, 0x41, 0x0f, 0x59, 0xf1};
    constexpr Byte finish[]{0x41, 0x88, 0x86, 0x10, 0x0e, 0x00, 0x00};
    constexpr Byte production[]{0x41, 0x88, 0x86, 0x70, 0x12, 0x00, 0x00};
    constexpr Byte color[]{0x41, 0x88, 0x8e, 0x71, 0x12, 0x00, 0x00};
    constexpr Byte queue[]{0x41, 0x88, 0x8e, 0x72, 0x12, 0x00, 0x00};
    constexpr Byte resume[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0xb8, 0x0e, 0x00, 0x00, 0x48, 0x8b, 0xc4};
    constexpr Byte suspend[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x50, 0x10, 0x48, 0x89, 0x48, 0x08};
    constexpr Byte fund[]{0x44, 0x88, 0x82, 0x08, 0x06, 0x00, 0x00, 0x44, 0x88, 0x8a, 0x09, 0x06, 0x00, 0x00,
                          0xe9, 0xdd, 0x0e, 0x00, 0x00};
    return bytesAt(host, 0x7a64f0, workerLimit) && bytesAt(host, 0x7d768f, education) &&
           bytesAt(host, 0x7c1d21, siteLimit) && bytesAt(host, 0x7c19b3, finish) &&
           bytesAt(host, 0x7d9b1a, production) && bytesAt(host, 0x7d4a1b, color) &&
           bytesAt(host, 0x7d4ae3, queue) && bytesAt(host, resumeConstructionRva, resume) &&
           bytesAt(host, suspendConstructionRva, suspend) && bytesAt(host, fundConstructionRva, fund);
}

struct Span {
    const Byte* first = nullptr;
    std::size_t count = 0;
    bool valid = false;

    const Byte* at(std::size_t index, std::size_t stride) const { return first + index * stride; }
};

Span span(const TsmHost* host, const void* owner, std::size_t offset, std::size_t stride, std::size_t limit)
{
    const auto first = read<std::uintptr_t>(owner, offset);
    const auto end = read<std::uintptr_t>(owner, offset + sizeof(void*));
    if (first == end) return {nullptr, 0, true};
    if (!first || end < first || (end - first) % stride || (end - first) / stride > limit) return {};
    const auto* data = reinterpret_cast<const Byte*>(first);
    if (!host->readablePtr(data, end - first)) return {};
    return {data, (end - first) / stride, true};
}

bool writable(Byte* address, std::size_t size)
{
    MEMORY_BASIC_INFORMATION memory{};
    if (!VirtualQuery(address, &memory, sizeof memory) || memory.State != MEM_COMMIT || memory.Protect & PAGE_GUARD ||
        !(memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
    const auto offset = reinterpret_cast<std::uintptr_t>(address) - reinterpret_cast<std::uintptr_t>(memory.BaseAddress);
    return offset < memory.RegionSize && size <= memory.RegionSize - offset;
}

struct Building {
    Byte* object = nullptr;
    const Byte* definition = nullptr;
    int type = -1;
    int subtype = -1;
    bool reconstructionWindow = false;
};

Building selectedBuilding(const TsmHost* host, void* game, const void* selected)
{
    const auto windows = span(host, game, windowsOffset, sizeof(void*), 512);
    for (std::size_t i = 0; i < windows.count; ++i) {
        const auto* window = read<const Byte*>(windows.at(i, sizeof(void*)), 0);
        if (!selected || window != selected || !host->readablePtr(window, 0x24c) || window[0] || window[1]) continue;
        const int kind = read<int>(window, 0x34);
        if ((kind != 0 && kind != 0x21) || read<int>(window, 0x248) || read<int>(window, 0x23c)) continue;
        auto* object = read<Byte*>(window, objectOffset);
        if (!object || !host->readablePtr(object, 0x1314)) continue;
        const auto* definition = read<const Byte*>(object, definitionOffset);
        if (!definition) return {object, nullptr, -1, -1, kind == 0x21};
        if (!host->readablePtr(definition, engineerCapacityOffset + sizeof(int))) continue;
        return {object, definition, read<int>(definition, definitionTypeOffset),
                read<int>(definition, definitionSubtypeOffset), kind == 0x21};
    }
    return {};
}

bool inRange(int value, int max)
{
    return value >= 0 && value <= max;
}

float amount(float value)
{
    return std::isfinite(value) && value >= 0 ? value : -1.f;
}

bool factoryBody(int type)
{
    return type == 6 || type == 0x11 || type == 0x46 || type == 0x61 || type == 0x62;
}

bool workerBody(int type)
{
    // Every body that ends with the stock worker-limit row (0x7a6140): audited from its 32 call sites.
    // Added over the old list: 1 passenger/labor pickup stations, 0xa kindergarten, 0x1c rail construction office,
    // 0x2c container loader, 0x30 control tower, 0x6c repair office, 0x6d vehicle scrapping, 0x6e rocket testing.
    constexpr int types[]{1, 3, 4, 7, 0xa, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x25, 0x27, 0x28, 0x29, 0x2c,
                          0x30, 0x32, 0x33, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x5c, 0x6c, 0x6d, 0x6e};
    return factoryBody(type) || std::find(std::begin(types), std::end(types), type) != std::end(types);
}

constexpr std::size_t phaseStride = 0x21b8;
constexpr std::size_t materialStride = 0x10;

bool isRepair(const void* game, const Byte* object, float progress, const Span& phases)
{
    return progress >= 1.f && read<Byte>(object, constructionRunningOffset) && read<int>(game, 0x5e4) > 0 &&
           phases.count && read<unsigned>(phases.first, 4) - 0x12u < 2;
}

BuildingSwitch readSwitch(Byte* object, std::size_t offset, bool available)
{
    if (!available) return {};
    const auto value = read<Byte>(object, offset);
    return {value <= 1 && writable(object + offset, 1), value != 0};
}

std::string resourceName(const TsmHost* host, const Byte* resource);
std::string localizedName(const TsmHost* host, int id);

void readConstructionMaterials(const TsmHost* host, const void* game, const Span& phases, BuildingConstruction& result)
{
    const auto* workdays = read<const Byte*>(game, 0xc368);
    if (result.reconstruction) {
        const auto entries = span(host, phases.first, 8, materialStride, 256);
        for (std::size_t i = 0; i < entries.count; ++i) {
            const auto* entry = entries.at(i, materialStride);
            if (read<const Byte*>(entry, 0) != workdays) continue;
            const float done = amount(read<float>(entry, 8));
            const float required = amount(read<float>(entry, 0xc));
            if (done >= 0.f && required > 0.f)
                result.progress = std::clamp(done / required, 0.f, 1.f);
            break;
        }
    }

    // Stock picks the first stage whose cumulative endpoint exceeds progress.
    const auto phaseCount = result.reconstruction ? std::size_t{1} : phases.count;
    result.stageCount = static_cast<int>(phaseCount);
    std::vector<const Byte*> resources;
    float start = 0.f;
    for (std::size_t index = 0; index < phaseCount; ++index) {
        const auto* phase = phases.at(index, phaseStride);
        const float end = result.reconstruction ? 1.f : read<float>(phase, 0);
        if (!std::isfinite(end) || end < start) break;
        const float fraction = end > start ? std::clamp((result.progress - start) / (end - start), 0.f, 1.f)
                                           : float(result.progress >= end);
        const bool current = result.stage == 0 && (result.progress < end || index + 1 == phaseCount);
        if (current) {
            result.stage = static_cast<int>(index + 1);
            result.stageProgress = fraction;
            constexpr int phaseLabels[]{0x5a0, 0x5a1, 0x5a2, 0x5a3, 0x5a4, 0x5a5, 0x5a6, 0,
                                        0x5a8, 0x5a9, 0x5aa, 0x5ae, 0x5ac, 0x5ad, 0x5ab, 0, 0x5af};
            const auto type = read<unsigned>(phase, 4);
            if (type < std::size(phaseLabels)) result.stageName = localizedName(host, phaseLabels[type]);
        }
        const auto entries = span(host, phase, 8, materialStride, 256);
        for (std::size_t i = 0; i < entries.count; ++i) {
            const auto* entry = entries.at(i, materialStride);
            const float required = amount(read<float>(entry, 0xc));
            const auto* resource = read<const Byte*>(entry, 0);
            if (required <= 0.f || !resource || !host->readablePtr(resource, 0x50)) continue;
            const bool labor = resource == workdays || read<int>(resource, 0x44) == -1;
            const float delivered = labor ? required * fraction : std::max(0.f, amount(read<float>(entry, 8)));
            const float supplied = fraction >= 1.f ? required : delivered;
            // Stock separates material already delivered from material consumed by this stage.
            const float used = std::min(supplied, required * fraction);
            const float needed = std::max(0.f, required - supplied);
            const auto found = std::find(resources.begin(), resources.end(), resource);
            const auto slot = static_cast<std::size_t>(found - resources.begin());
            if (found == resources.end()) {
                const bool volume = resource == read<const Byte*>(game, 0xc428) || resource == read<const Byte*>(game, 0xc430);
                auto name = labor ? localizedName(host, 0x209) : resourceName(host, resource);
                if (labor && name.empty()) name = "Workdays";
                if (name.empty()) continue;
                resources.push_back(resource);
                result.materials.push_back({std::move(name), read<const void*>(resource, 0x48),
                                            labor ? "days" : volume ? "m³" : "t", labor, {}, {}});
            }
            auto& line = result.materials[slot];
            line.total.used += used;
            line.total.required += required;
            line.total.needed += needed;
            if (current) {
                line.stage.onSite += std::max(0.f, delivered - used);
                line.stage.used += used;
                line.stage.required += required;
            }
        }
        start = end;
    }
}

BuildingConstruction readConstruction(const TsmHost* host, void* game, const Building& building)
{
    BuildingConstruction result;
    auto* object = building.object;
    const float progress = read<float>(object, constructionProgressOffset);
    if (!std::isfinite(progress)) return result;
    const auto* network = read<const Byte*>(object, networkOffset);
    const bool demolition = read<Byte>(object, 0xea8) != 0;
    const auto flags = read<std::uint16_t>(object, constructionFundingOffset);
    const auto running = read<Byte>(object, constructionRunningOffset);
    const bool unfinished = progress < 1.f && !read<Byte>(object, 0x1198);
    const bool networkSite = !building.definition && network &&
                             host->readablePtr(network, networkSiteOffset + sizeof(void*)) &&
                             read<const Byte*>(network, networkSiteOffset) == object;
    if (networkSite && unfinished && flags == 0 && running <= 1 && writable(object + constructionRunningOffset, 1)) {
        result.canSetRunning = true;
        result.running = running == 1;
        const int label = demolition ? (result.running ? 0x10ee : 0x10ef) : (result.running ? 0x58a : 0x58f);
        result.runningAction = localizedName(host, label);
        if (result.runningAction.empty())
            result.runningAction = demolition ? (result.running ? "Suspend demolition" : "Continue demolition")
                                              : (result.running ? "Suspend construction" : "Continue construction");
    }
    if (demolition) return result;
    const auto phases = span(host, object, 0x610, phaseStride, 256);
    const bool repair = isRepair(game, object, progress, phases);
    if (!repair && progress >= 1.f && !network) return result;

    result.available = true;
    result.reconstruction = repair;
    result.replacingMachines = repair && read<unsigned>(phases.first, 4) == 0x13;
    result.progress = repair ? 0.f : std::clamp(progress, 0.f, 1.f);
    readConstructionMaterials(host, game, phases, result);
    const auto workers = span(host, object, repair ? 0xc20 : 0xbc0, sizeof(void*), 10000);
    if (workers.valid) result.workers = static_cast<int>(workers.count);
    result.workerLimit = read<int>(object, constructionWorkerLimitOffset);
    const bool specialized = network && host->readablePtr(network, 0x130) && read<int>(network, 0x12c) == 1;
    const bool machineAssigned = read<const void*>(object, 0xc70) != read<const void*>(object, 0xc78);
    result.canSetWorkerLimit = (building.reconstructionWindow || !repair) && (!specialized || !machineAssigned) &&
                               result.progress < 1.f && inRange(result.workerLimit, 32767) &&
                               writable(object + constructionWorkerLimitOffset, sizeof(int));
    result.notifyWhenFinished = readSwitch(object, notifyCompletionOffset, result.progress < 1.f);
    if (flags == 1) result.funding = BuildingFunding::Rubles;
    else if (flags == 0x100) result.funding = BuildingFunding::Dollars;
    result.running = running != 0 || result.funding != BuildingFunding::AssignedOffices;
    const bool editSite = building.definition && result.progress < 1.f && !read<Byte>(object, 0x1198) &&
                          writable(object + constructionFundingOffset, sizeof(std::uint16_t)) &&
                          writable(object + constructionRunningOffset, 1);
    result.canSetRunning |= editSite && !repair && flags == 0;
    result.canFund = editSite && flags == 0 && !read<Byte>(game, 0x1450a);
    result.canCancelFunding = editSite && (flags == 1 || flags == 0x100);
    return result;
}


BuildingWorkforce readWorkforce(const TsmHost* host, const Building& building)
{
    BuildingWorkforce result;
    if (!workerBody(building.type)) return result;
    const auto basic = read<int>(building.definition, workerCapacityOffset);
    const auto educated = read<int>(building.definition, engineerCapacityOffset);
    if (!inRange(basic, 32767) || !inRange(educated, 32767) || (!basic && !educated)) return result;
    result.workerCapacity = basic;
    result.engineerCapacity = educated;
    result.workerLabel = localizedName(host, 0x7d3);
    result.engineerLabel = localizedName(host, 0x7e6);
    result.maxLabel = localizedName(host, 0x7d4);
    if (basic) result.workerLimit = read<int>(building.object, workerLimitOffset);
    if (educated) result.engineerLimit = read<int>(building.object, engineerLimitOffset);
    // The factory-family body draws the editable row only when it has ordinary jobs.
    result.editable = (basic || !factoryBody(building.type)) &&
        writable(building.object + workerLimitOffset, 2 * sizeof(int));
    const auto workers = span(host, building.object, 0xbc0, sizeof(void*), 10000);
    if (!workers.valid) return result;
    int engineerCount = 0;
    for (std::size_t i = 0; i < workers.count; ++i) {
        const auto* person = read<const Byte*>(workers.at(i, sizeof(void*)), 0);
        if (!person || !host->readablePtr(person, 0x95)) return result;
        if (read<Byte>(person, 0x94)) ++engineerCount;
    }
    if (basic) result.workers = static_cast<int>(workers.count) - engineerCount;
    if (educated) result.engineers = engineerCount;
    return result;
}

std::string localizedName(const TsmHost* host, int id)
{
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Lookup>(host->exeBase, languageIatRva);
    constexpr int limit = 128;
    const auto* label = lookup && id > 0 ? lookup(host->exeBase + languageRva, id) : nullptr;
    if (label && host->readablePtr(label, limit * sizeof(wchar_t))) {
        int length = 0;
        while (length < limit && label[length]) ++length;
        if (length) {
            char utf8[limit * 4]{};
            const auto size = WideCharToMultiByte(CP_UTF8, 0, label, length, utf8, sizeof utf8, nullptr, nullptr);
            if (size > 0) return {utf8, static_cast<std::size_t>(size)};
        }
    }
    return {};
}

std::string resourceName(const TsmHost* host, const Byte* resource)
{
    auto label = localizedName(host, read<int>(resource, 0x40));
    if (!label.empty()) return label;
    const auto* raw = reinterpret_cast<const char*>(resource);
    const auto* end = static_cast<const char*>(std::memchr(raw, 0, 32));
    return end ? std::string(raw, end) : std::string{};
}

std::vector<BuildingResourceRate> resourceRates(const TsmHost* host, const void* game, const Byte* definition,
                                                std::size_t offset)
{
    const auto items = span(host, definition, offset, 0x10, 256);
    std::vector<BuildingResourceRate> rates;
    rates.reserve(items.count);
    for (std::size_t i = 0; i < items.count; ++i) {
        const auto* item = items.at(i, 0x10);
        const auto* resource = read<const Byte*>(item, 0);
        const float value = amount(read<float>(item, 8));
        if (value <= 0 || !resource || !host->readablePtr(resource, 0x50)) continue;
        auto name = resourceName(host, resource);
        const bool volume = resource == read<const Byte*>(game, 0xc428) || resource == read<const Byte*>(game, 0xc430);
        // Stock picks the unit from resource+0x44 (-1 workdays, -2 electricity MWh, -5 heat GJ); see 0x803c63-0x804010.
        const int kind = read<int>(resource, 0x44);
        auto unit = [&](int id, const char* fallback) {
            auto label = localizedName(host, id);
            return label.empty() ? std::string(fallback) : label;
        };
        std::string units;
        float scaled = value;
        if (volume) {
            using ReadInt = int (*)(const void*, const char*);
            const auto setting = read<ReadInt>(host->exeBase, 0x8b10c8);
            const bool imperial = setting && setting(host->exeBase + 0xa07fd0, "UNITS_METRIC_IMPERIAL");
            units = imperial ? unit(0x360f, "gal") : unit(0x35fe, "m³");
        } else if (kind == -2) units = unit(0x24f, "MWh");
        else if (kind == -5) {
            // Stock FUN_1407a3230 multiplies heat production by 0.02 before displaying in GJ.
            scaled *= 0.02f;
            units = unit(0x35f0, "GJ");
        }
        else if (kind == -1) units = unit(0x209, "workdays");
        else if (kind >= 0) units = unit(0x24e, "t");
        if (!name.empty()) rates.push_back({std::move(name), scaled, volume, std::move(units), read<const void*>(resource, 0x48)});
    }
    return rates;
}

BuildingProduction readProduction(const TsmHost* host, const void* game, const Building& building)
{
    BuildingProduction result;
    const bool factory = factoryBody(building.type);
    const bool vehicles = building.type == 0x28;
    if (!factory && !vehicles) return result;
    const auto efficiency = amount(read<float>(building.object, 0xde0));
    if (efficiency >= 0) result.efficiency = std::min(efficiency, 1.f);
    if (factory) {
        result.outputs = resourceRates(host, game, building.definition, 0x8c8);
        result.inputs = resourceRates(host, game, building.definition, 0x898);
    }
    const bool disabledWaterSource = (building.type == 0x61 || building.type == 0x62) &&
                                     read<const void*>(building.definition, 0x8c8) == read<const void*>(building.definition, 0x8d0);
    result.notifyWhenStops = readSwitch(building.object, notifyProductionOffset, !disabledWaterSource);
    result.stopAfterQueue = readSwitch(building.object, stopAfterQueueOffset, vehicles);
    result.randomColor = readSwitch(building.object, randomColorOffset, vehicles && building.subtype != 0x2b);
    return result;
}

BuildingUtilities readUtilities(const TsmHost* host, void* game, const Building& building)
{
    BuildingUtilities result;
    const auto storage = span(host, building.object, 0x970, 0xe0, 256);
    bool heatTank = false;
    const Byte* electricity = nullptr;
    for (std::size_t i = 0; i < storage.count; ++i) {
        const auto* store = storage.at(i, 0xe0);
        const int type = read<int>(store, 0x90);
        if (type == 0xe) heatTank = true;
        if (type == 9) electricity = store;
    }
    const bool usesPower = read<float>(building.definition, 0x98c) != 0 ||
                           read<float>(building.definition, 0x990) != 0 ||
        (building.type >= 0 && building.type < 0x24 && (0x980080000ull >> building.type & 1));
    if (read<int>(game, 0x5d8) && electricity && usesPower) {
        const auto connections = span(host, building.object, 0xa10, 0x60, 256);
        for (std::size_t i = 0; i < connections.count; ++i) {
            const auto type = read<int>(connections.at(i, 0x60), 0);
            if (type == 7) {
                result.nominalVoltage = 110'000.f;
                break;
            }
            if (type == 8) result.nominalVoltage = 22'000.f;
        }
        result.voltage = amount(read<float>(building.object, 0x1128) * result.nominalVoltage);
        result.wattage = amount(read<float>(electricity, 0xb0));
        result.maximumWattage = amount(read<float>(electricity, 0x8c));
    }
    if (read<int>(game, 0x5d8) && read<int>(game, 0x5e8) && building.type != 0x15) {
        const auto* heat = read<const float*>(building.object, 0x1048);
        const auto* capacity = read<const float*>(building.object, 0x1060);
        const bool selfHeatedResidence = building.type == 2 && host->readablePtr(building.definition, 0xaf9) &&
                                         read<Byte>(building.definition, 0xaf8);
        if (heat && !selfHeatedResidence && (building.type < 0x46 || building.type > 0x48)) {
            const float temperature = read<float>(building.object, 0x1084);
            if (std::isfinite(temperature) && temperature >= -100.0f && temperature <= 150.0f)
                result.roomTemperature = temperature;
        }
        if (heatTank && heat && capacity && host->readablePtr(heat, sizeof(float)) &&
            host->readablePtr(capacity, sizeof(float))) {
            const float load = read<float>(heat, 0);
            const float limit = read<float>(capacity, 0);
            const float ambient = std::max(0.0f, read<float>(game, 0xe58));
            const float temperature = limit > 0.0f ? (load / limit) * (90.0f - ambient) + ambient : 0.0f;
            if (std::isfinite(temperature) && temperature >= -100.0f && temperature <= 200.0f)
                result.heatWaterTemperature = temperature;
        }
        if (result.roomTemperature || result.heatWaterTemperature) {
            using ReadInt = int (*)(const void*, const char*);
            const auto setting = read<ReadInt>(host->exeBase, 0x8b10c8);
            result.fahrenheit = setting && setting(host->exeBase + 0xa07fd0, "UNITS_METRIC_IMPERIAL");
        }
    }
    return result;
}

struct WaterStorage {
    const Byte* tank = nullptr;
    const Byte* sewage = nullptr;
    const Byte* drain = nullptr;
    bool distributionInlet = false;
};

WaterStorage waterStorage(const TsmHost* host, void* game, const Building& building)
{
    WaterStorage result;
    if (!read<int>(game, 0x5dc) || building.type == 0x22) return result;
    const auto storage = span(host, building.object, 0x970, 0xe0, 256);
    const auto inlet = read<int>(building.definition, 0xa48);
    const auto sewer = read<int>(building.definition, 0xa4c);
    for (std::size_t i = 0; i < storage.count; ++i) {
        const auto* store = storage.at(i, 0xe0);
        const auto type = read<int>(store, 0x90);
        if (type == 0xf && (!result.tank || int(i) == inlet)) {
            result.tank = store;
            result.distributionInlet = int(i) == inlet;
        }
        if (type == 0x10) {
            if (int(i) == sewer || (!result.sewage && building.type >= 0x5d && building.type <= 0x5f))
                result.sewage = store;
            if (read<int>(store, 0x88) == 0x15) result.drain = store;
        }
    }
    return result;
}

void readWaterMix(const TsmHost* host, void* game, const Byte* tank, float& volume, float& quality)
{
    const auto mix = span(host, tank, 0, 0x10, 2);
    if (mix.count != 2 || read<const void*>(mix.first, 0) != read<const void*>(game, 0xc428) ||
        read<const void*>(mix.first, 0x10) != read<const void*>(game, 0xc430)) return;
    const float clean = amount(read<float>(mix.first, 8));
    const float impurities = amount(read<float>(mix.first, 0x18));
    if (clean < 0 || impurities < 0 || !std::isfinite(clean + impurities)) return;
    volume = clean + impurities;
    if (volume > 0) quality = clean / volume;
}

BuildingWater readWater(const TsmHost* host, void* game, const Building& building)
{
    BuildingWater result;
    const auto storage = waterStorage(host, game, building);
    const bool valve = read<int>(game, 0x5dc) && building.type == 0x5a && building.subtype != 0x23 &&
                       host->readablePtr(building.object + 0x133c, 1);
    if (!storage.tank && !storage.sewage && !valve) return result;
    result.available = true;
    using ReadInt = int (*)(const void*, const char*);
    const auto setting = read<ReadInt>(host->exeBase, 0x8b10c8);
    result.imperial = setting && setting(host->exeBase + 0xa07fd0, "UNITS_METRIC_IMPERIAL");
    if (valve) {
        result.pump = read<float>(building.definition, 0xa28) > 0;
        result.valve = {true, read<Byte>(building.object, 0x133c) != 0};
    }
    if (storage.tank) {
        result.daily = amount(read<float>(building.object, 0x1310));
        result.total = amount(read<float>(building.object, 0x1308));
        result.capacity = amount(read<float>(storage.tank, 0x8c));
        readWaterMix(host, game, storage.tank, result.stored, result.quality);
        result.canDrain = storage.drain != nullptr;
        if (storage.drain) {
            float volume = -1.f, purity = -1.f;
            readWaterMix(host, game, storage.drain, volume, purity);
            const float capacity = amount(read<float>(storage.drain, 0x8c));
            result.drainFull = volume >= 0.f && capacity >= 0.f && volume >= capacity;
        }
    }
    if (storage.sewage) {
        result.sewageCapacity = amount(read<float>(storage.sewage, 0x8c));
        float mixturePurity = -1.f;
        readWaterMix(host, game, storage.sewage, result.sewage, mixturePurity);
        result.sewageFill = amount(read<float>(building.object, 0x10b4));
        if (result.sewage >= 0 && result.sewageCapacity > 0) {
            const float compartmentFill = result.sewage / result.sewageCapacity;
            if (building.type == 0x5d || result.sewageFill <= 0) result.sewageFill = compartmentFill;
        }
        float purity = read<float>(building.object, 0x10b0);
        if (!std::isfinite(purity) || purity < 0.f || purity > 1.f ||
            (read<float>(building.object, 0x10b4) <= 0.f && mixturePurity >= 0)) purity = mixturePurity;
        if (result.sewageFill > 0 && purity >= 0)
            result.sewagePollution = 1.f - (building.type == 0x5d ? std::min(purity, .6f) : purity);
        if (building.type == 0x5f) result.sewageDischarge = amount(read<float>(building.object, 0x1318));
    }
    if (host->readablePtr(building.object + 0x1320, 2 * sizeof(void*))) {
        const auto ports = span(host, building.object, 0xa10, 0x60, 256);
        const auto pressures = span(host, building.object, 0x1320, sizeof(float), 256);
        int inlets = 0, outlets = 0;
        for (std::size_t i = 0; i < std::min(ports.count, pressures.count); ++i) {
            const auto* port = ports.at(i, 0x60);
            if (read<int>(port, 0) != 0x13) continue;
            const float pressure = read<float>(pressures.at(i, sizeof(float)), 0);
            if (!std::isfinite(pressure) || pressure < 0.f) continue;
            const auto* segment = read<const Byte*>(port, 0x28);
            const bool connected = segment && host->readablePtr(segment + 0x141, 1) && segment[0x141];
            if (port[4]) result.connections.push_back({pressure, ++inlets, int(i), false, connected});
            if (port[5]) result.connections.push_back({pressure, ++outlets, int(i), true, connected});
        }
        const auto pressure = amount(read<float>(building.object, 0x10a8));
        if (storage.distributionInlet && pressure >= 0)
            result.connections.push_back({pressure, inlets + 1, -1, false, false});
        std::stable_partition(result.connections.begin(), result.connections.end(), [](const auto& port) {
            return !port.outlet;
        });
    }
    return result;
}

bool setWaterControl(const TsmHost* host, void* game, const Building& building, BuildingControl control, int value)
{
    if (!read<int>(game, 0x5dc)) return false;
    if (control == BuildingControl::WaterValve) {
        if (building.type != 0x5a || building.subtype == 0x23 || !inRange(value, 1) ||
            !writable(building.object + 0x133c, 1)) return false;
        write<Byte>(building.object, 0x133c, value);
        return true;
    }
    const auto storage = waterStorage(host, game, building);
    if (!storage.tank || !writable(building.object + 0x1308, 2 * sizeof(float))) return false;
    if (control == BuildingControl::ResetWaterMeter) {
        write(building.object, 0x1308, 0.f);
        return true;
    }
    if (!storage.drain) return false;
    constexpr Byte transferSignature[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x48, 0x08, 0x57, 0x48, 0x81, 0xec, 0xb0, 0, 0, 0};
    if (!bytesAt(host, 0x1a3540, transferSignature)) return false;
    float stored = -1.f, quality = -1.f, sewage = -1.f, purity = -1.f;
    readWaterMix(host, game, storage.tank, stored, quality);
    readWaterMix(host, game, storage.drain, sewage, purity);
    if (stored <= 0.f || sewage < 0.f || sewage >= read<float>(storage.drain, 0x8c)) return false;
    using PowerTime = float (*)(void*, float, bool, bool);
    const auto timer = read<PowerTime>(host->exeBase, 0x8b1030);
    const float quantity = timer ? timer(static_cast<Byte*>(game) - 0x30, .001f, false, false) * .25f : 0.f;
    if (!std::isfinite(quantity) || quantity <= 0.f) return false;
    using Transfer = float (*)(void*, const void*, const void*, float);
    const auto transfer = reinterpret_cast<Transfer>(host->exeBase + 0x1a3540);
    const float drained = transfer(nullptr, storage.tank, storage.drain, quantity);
    if (!std::isfinite(drained) || drained <= 0.f) return false;
    write(building.object, 0x1308, read<float>(building.object, 0x1308) + drained);
    write(building.object, 0x130c, read<float>(building.object, 0x130c) + drained * 60.f);
    return true;
}

bool availableBody(const Building& building)
{
    return building.definition && !read<Byte>(building.object, 0xea8) && !read<Byte>(building.object, 0x1198) &&
           read<float>(building.object, constructionProgressOffset) >= 1.f;
}

bool setSwitch(Byte* object, std::size_t offset, BuildingSwitch control, int value)
{
    if (!control.available || !inRange(value, 1)) return false;
    write<Byte>(object, offset, static_cast<Byte>(value));
    return true;
}

bool setWorkforce(const TsmHost* host, const Building& building, int value)
{
    const auto workforce = readWorkforce(host, building);
    const auto max = workforce.workerCapacity ? workforce.workerCapacity : workforce.engineerCapacity;
    if (!workforce.editable || !inRange(value, max)) return false;
    if (workforce.workerCapacity) {
        write(building.object, workerLimitOffset, value);
        if (workforce.engineerCapacity) {
            // Stock applies the ordinary worker fraction to engineering positions and truncates it.
            const float fraction = static_cast<float>(value) / static_cast<float>(workforce.workerCapacity);
            const auto engineers = static_cast<int>(fraction * static_cast<float>(workforce.engineerCapacity));
            write(building.object, engineerLimitOffset, engineers);
        }
    } else write(building.object, engineerLimitOffset, value);
    return true;
}

bool setConstruction(const TsmHost* host, void* game, const Building& building, BuildingControl control, int value)
{
    const auto state = readConstruction(host, game, building);
    if (!state.available && control != BuildingControl::ConstructionRunning) return false;
    switch (control) {
    case BuildingControl::ConstructionWorkerLimit:
        if (!state.canSetWorkerLimit || !inRange(value, 32767)) return false;
        write(building.object, constructionWorkerLimitOffset, value);
        return true;
    case BuildingControl::NotifyWhenFinished:
        return setSwitch(building.object, notifyCompletionOffset, state.notifyWhenFinished, value);
    case BuildingControl::ConstructionRunning:
        if (!state.canSetRunning || !inRange(value, 1) || state.running == (value != 0)) return false;
        if (value) reinterpret_cast<void (*)(void*, void*, bool)>(host->exeBase + resumeConstructionRva)(game, building.object, true);
        else reinterpret_cast<void (*)(void*, void*)>(host->exeBase + suspendConstructionRva)(game, building.object);
        return true;
    case BuildingControl::ConstructionFunding: {
        if (!inRange(value, static_cast<int>(BuildingFunding::Dollars))) return false;
        const auto funding = static_cast<BuildingFunding>(value);
        if (funding == BuildingFunding::AssignedOffices) {
            if (!state.canCancelFunding) return false;
            write<std::uint16_t>(building.object, constructionFundingOffset, 0);
            if (!state.reconstruction) write<Byte>(building.object, constructionRunningOffset, 0);
        } else {
            if (!state.canFund) return false;
            using Fund = void (*)(void*, void*, bool, bool);
            reinterpret_cast<Fund>(host->exeBase + fundConstructionRva)(game, building.object,
                funding == BuildingFunding::Rubles, funding == BuildingFunding::Dollars);
        }
        return true;
    }
    default:
        return false;
    }
}

} // namespace

BuildingControls buildingControls(const TsmHost* host, void* game, const void* window)
{
    BuildingControls result;
    if (!matchesGame(host, game)) return result;
    const auto building = selectedBuilding(host, game, window);
    if (!building.object) return result;
    result.construction = readConstruction(host, game, building);
    if (result.construction.isNewConstruction() || !availableBody(building)) return result;
    result.workforce = readWorkforce(host, building);
    result.production = readProduction(host, game, building);
    result.utilities = readUtilities(host, game, building);
    result.water = readWater(host, game, building);
    return result;
}

bool setBuildingControl(const TsmHost* host, void* game, const void* window, BuildingControl control, int value)
{
    if (!matchesGame(host, game)) return false;
    const auto building = selectedBuilding(host, game, window);
    if (!building.object) return false;
    switch (control) {
    case BuildingControl::ConstructionWorkerLimit:
    case BuildingControl::ConstructionRunning:
    case BuildingControl::ConstructionFunding:
    case BuildingControl::NotifyWhenFinished:
        return setConstruction(host, game, building, control, value);
    default:
        break;
    }
    if (!availableBody(building) || readConstruction(host, game, building).isNewConstruction()) return false;
    if (control == BuildingControl::WorkerLimit) return setWorkforce(host, building, value);
    switch (control) {
    case BuildingControl::WaterValve:
    case BuildingControl::ResetWaterMeter:
    case BuildingControl::DrainWater:
        return setWaterControl(host, game, building, control, value);
    default:
        break;
    }
    const auto production = readProduction(host, game, building);
    switch (control) {
    case BuildingControl::NotifyWhenProductionStops:
        return setSwitch(building.object, notifyProductionOffset, production.notifyWhenStops, value);
    case BuildingControl::StopAfterProductionQueue:
        return setSwitch(building.object, stopAfterQueueOffset, production.stopAfterQueue, value);
    case BuildingControl::RandomVehicleColor:
        return setSwitch(building.object, randomColorOffset, production.randomColor, value);
    default:
        return false;
    }
}

} // namespace native
