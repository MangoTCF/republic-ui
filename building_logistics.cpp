#include "building_logistics.h"
#include "compact_widgets.h"

#include "native_actions.h"
#include "native_render.h"
#include "network_view.h"
#include "object_list_icons.h"
#include "object_view.h"
#include "replacement_view.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <windows.h>

#include <algorithm>
#include <cfloat>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace live_ui {
namespace {

using Byte = unsigned char;
constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t windowsOffset = 0xcb60;
constexpr std::size_t storageOffset = 0x970;
constexpr std::size_t storageStride = 0xe0;
constexpr std::size_t cargoStride = 0x10;
constexpr std::size_t cargoLimitsOffset = 0x18;
constexpr std::size_t cargoShareOffset = 8;
constexpr std::size_t cargoLimitEnabledOffset = 0xc;
constexpr std::size_t officeTasksOffset = 0xd38;
constexpr std::size_t parkedVehiclesOffset = 0xc70;
constexpr std::size_t buildingNameRva = 0x351600;
constexpr std::size_t vehicleNameRva = 0x351ef0;
constexpr std::size_t openWindowRva = 0x7242f0;

enum BuildingType {
    CargoStation = 0, PassengerStation = 1, Shop = 3, Warehouse = 5, Factory = 6, RoadDepot = 0xe, RailDepot = 0xf,
    RailConstructionOffice = 0x1c, FuelStation = 0x22, ShipDock = 0x2a,
    RoadDistribution = 0x2b, ContainerFacility = 0x2c, ForkliftGarage = 0x2d, AircraftParking = 0x2f,
    RailDistribution = 0x34, WaterTreatment = 0x61, SewageTreatment = 0x62, WasteStand = 0x69,
};

template<class T> T read(const void* ptr, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const Byte*>(ptr) + offset, sizeof value);
    return value;
}

template<class T> void write(void* ptr, std::size_t offset, const T& value)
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
        game != host->exeBase + gameRva || !read<Byte>(host->exeBase, 0x9dec98) ||
        read<std::uint16_t>(host->exeBase, 0) != IMAGE_DOS_SIGNATURE) return false;
    const auto pe = read<std::uint32_t>(host->exeBase, 0x3c);
    return pe <= host->exeSize - 0x58 && read<std::uint32_t>(host->exeBase, pe) == IMAGE_NT_SIGNATURE &&
           read<std::uint16_t>(host->exeBase, pe + 4) == IMAGE_FILE_MACHINE_AMD64 &&
           read<std::uint32_t>(host->exeBase, pe + 8) == 0x6b05a574 &&
           read<std::uint32_t>(host->exeBase, pe + 0x50) == host->exeSize;
}

struct Span {
    Byte* first = nullptr;
    std::size_t count = 0;
    bool valid = false;
};

Span span(const TsmHost* host, const void* object, std::size_t offset, std::size_t stride, std::size_t limit)
{
    const auto first = read<std::uintptr_t>(object, offset);
    const auto end = read<std::uintptr_t>(object, offset + sizeof(void*));
    if (end < first || (end - first) % stride || (end - first) / stride > limit ||
        (end != first && (!first || !host->readablePtr(reinterpret_cast<const void*>(first), end - first)))) return {};
    return {reinterpret_cast<Byte*>(first), (end - first) / stride, true};
}

bool writable(const void* object, std::size_t size)
{
    auto address = reinterpret_cast<std::uintptr_t>(object);
    if (!address || size > UINTPTR_MAX - address) return false;
    const auto end = address + size;
    while (address < end) {
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(reinterpret_cast<const void*>(address), &memory, sizeof memory) || memory.State != MEM_COMMIT ||
            (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
            !(memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
        const auto boundary = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
        if (boundary <= address) return false;
        address = boundary;
    }
    return true;
}

struct Building {
    Byte* window = nullptr;
    Byte* object = nullptr;
    const Byte* definition = nullptr;
    int type = -1;
    int subtype = -1;
};

bool hasLogisticsControls(int type)
{
    switch (type) {
    case CargoStation: case Shop: case Warehouse: case Factory: case RoadDepot: case RailDepot:
    case RailConstructionOffice: case FuelStation: case ShipDock: case AircraftParking:
    case RoadDistribution: case RailDistribution: case ForkliftGarage: case ContainerFacility:
    case WaterTreatment: case SewageTreatment: case WasteStand:
        return true;
    default: return false;
    }
}

Building currentBuilding(const TsmHost* host, const void* game, const void* selected)
{
    if (!matchesGame(host, game)) return {};
    const auto list = span(host, game, windowsOffset, sizeof(void*), 1024);
    for (std::size_t i = 0; i < list.count; ++i) {
        auto* window = read<Byte*>(list.first, i * sizeof(void*));
        if (!selected || window != selected || !host->readablePtr(window, 0x24c) || window[0] || read<int>(window, 0x34) ||
            read<int>(window, 0x248) != 0) continue;
        if (window[1] || read<int>(window, 0x23c) != 0) return {};
        auto* object = read<Byte*>(window, 0x240);
        if (!object || !host->readablePtr(object, 0x1199)) return {};
        const auto* definition = read<const Byte*>(object, 0x318);
        if (!definition || !host->readablePtr(definition, 0xafc)) return {};
        const int type = read<int>(definition, 0x368);
        if (!(read<float>(object, 0x604) >= 1.0f) || read<void*>(object, 0x5d0) ||
            read<Byte>(object, 0xea8) || read<Byte>(object, 0x1198)) return {};
        return {window, object, definition, type, read<int>(definition, 0x36c)};
    }
    return {};
}

std::string utf8(const TsmHost* host, const wchar_t* text)
{
    constexpr int limit = 192;
    if (!text || !host->readablePtr(text, limit * sizeof(wchar_t))) return {};
    int length = 0;
    while (length < limit && text[length]) ++length;
    char buffer[limit * 4]{};
    const auto size = WideCharToMultiByte(CP_UTF8, 0, text, length, buffer, sizeof buffer, nullptr, nullptr);
    return {buffer, static_cast<std::size_t>(std::max(0, size))};
}

std::string translate(const TsmHost* host, int key)
{
    using Lang = const wchar_t* (*)(const void*, int);
    const auto get = read<Lang>(host->exeBase, 0x8b1930);
    return get && key > 0 ? utf8(host, get(host->exeBase + 0x9e15a0, key)) : std::string{};
}

std::string cargoName(const TsmHost* host, const Byte* resource)
{
    auto name = translate(host, read<int>(resource, 0x40));
    if (!name.empty()) return name;
    const auto* raw = reinterpret_cast<const char*>(resource);
    return {raw, std::find(raw, raw + 32, '\0')};
}

bool isDistribution(int type)
{
    return type == RoadDistribution || type == RailDistribution || type == ForkliftGarage;
}

template<std::size_t N> bool officeFlag(const TsmHost* host, void* game, const Building& building, std::size_t rva,
                                       const Byte (&expected)[N], bool fallback = false)
{
    if (!bytesAt(host, rva, expected)) return fallback;
    return reinterpret_cast<bool (*)(void*, const void*)>(host->exeBase + rva)(game, building.object);
}

bool hasVehicles(int type)
{
    return type == CargoStation || type == RoadDepot || type == RailDepot || type == ShipDock ||
           isDistribution(type) || type == ContainerFacility;
}

bool stationHasFuelCompartment(const Building& building)
{
    return (building.type == CargoStation || building.type == PassengerStation) &&
           (building.subtype == 0x13 || building.subtype == 0x21);
}

bool mayBuyResources(const TsmHost* host, const void* game, const Building& building)
{
    constexpr Byte signature[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10};
    if (!bytesAt(host, 0x446600, signature) ||
        read<const void*>(building.definition, 0x3a8) == read<const void*>(building.definition, 0x3b0)) return false;
    if (building.type == CargoStation &&
        (read<int>(game, 0x5d8) != 2 || (building.subtype != 0x13 && building.subtype != 0x21))) return false;
    const auto allowed = reinterpret_cast<bool (*)(const void*, const void*)>(host->exeBase + 0x446600);
    return allowed(game, building.object);
}

using OpenWindow = void* (*)(void*, unsigned, const void*, int, unsigned, int, int, const wchar_t*, const void*);

OpenWindow openWindow(const TsmHost* host)
{
    constexpr Byte signature[]{0x48, 0x8b, 0xc4, 0x44, 0x89, 0x48, 0x20, 0x89, 0x50, 0x10};
    return bytesAt(host, openWindowRva, signature) ? reinterpret_cast<OpenWindow>(host->exeBase + openWindowRva) : nullptr;
}

void purchaseResources(const TsmHost* host, void* game, const Building& building, unsigned currency)
{
    constexpr Byte prepare[]{0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18};
    const auto open = openWindow(host);
    if (!open || read<Byte>(game, 0x1450a) || !bytesAt(host, 0x18d7e0, prepare) ||
        !mayBuyResources(host, game, building)) return;
    reinterpret_cast<void (*)(void*, const void*, bool)>(host->exeBase + 0x18d7e0)(game, building.object, false);
    open(game, 2, building.object, 0, currency, 0, 0, nullptr, building.window);
}

bool canBuyVehicles(const Building& building)
{
    if (building.type == AircraftParking)
        return building.subtype != 0x2d && building.subtype != 0x30 && read<int>(building.definition, 0xa30) > 0;
    const bool passengerCableway = building.type == PassengerStation && building.subtype == 0x20;
    return building.type == RoadDepot || building.type == RailDepot ||
           ((hasVehicles(building.type) || building.type == RailConstructionOffice || passengerCableway) &&
            read<int>(building.definition, 0xa30) > 0);
}

void purchaseVehicles(const TsmHost* host, void* game, const Building& building, unsigned currency)
{
    constexpr Byte prepare[]{0x4c, 0x8b, 0xdc, 0x4d, 0x89, 0x43, 0x18, 0x89, 0x54, 0x24, 0x10};
    const auto open = openWindow(host);
    if (!open || !canBuyVehicles(building) || !bytesAt(host, 0x3fcc20, prepare)) return;
    if (building.type == RailConstructionOffice && !railOfficeVehiclePurchaseContext(host, game, building.object, currency)) return;
    if (read<Byte>(game, 0x1450a) &&
        vehicleImportAccess(host, game, building.window, building.object, currency, true) != VehicleImportAccess::Available) return;
    write(game, 0x129c8, -1);
    reinterpret_cast<void (*)(void*, unsigned, const void*, float, bool)>(host->exeBase + 0x3fcc20)
        (game, currency, building.object, 0.0f, false);
    open(game, 3, building.object, 0, currency, 0, 0, nullptr, building.window);
}

void purchaseControls(const TsmHost* host, void* game, const Building& building)
{
    const auto purchases = buildingPurchases(host, game, building.window);
    if (purchases.resources) {
        const auto mode = read<int>(building.object, 0x9e8);
        if (mode == 3 || mode == 4) ImGui::Text("Auto-purchase active (%s)", mode == 3 ? "USD" : "RUB");
        if (ImGui::Button("Buy resources (RUB)")) purchaseResources(host, game, building, 4);
        ImGui::SameLine();
        if (ImGui::Button("Buy resources (USD)")) purchaseResources(host, game, building, 3);
    }
    if (purchases.vehicles) {
        const auto buy = [&](const char* caption, unsigned currency, int notice) {
            ImGui::BeginDisabled(notice > 0);
            if (ImGui::Button(caption)) purchaseVehicles(host, game, building, currency);
            ImGui::EndDisabled();
            if (notice > 0 && live_ui::beginItemTooltip(ImGuiHoveredFlags_AllowWhenDisabled)) {
                const auto message = translate(host, notice);
                ImGui::TextUnformatted(message.c_str());
                review::nameHoverRegion(message.c_str());
                ImGui::EndTooltip();
            }
        };
        if (purchases.rubleVehicleNotice >= 0) buy("Buy vehicles (RUB)", 2, purchases.rubleVehicleNotice);
        if (purchases.dollarVehicleNotice >= 0) {
            if (purchases.rubleVehicleNotice >= 0) ImGui::SameLine();
            buy("Buy vehicles (USD)", 1, purchases.dollarVehicleNotice);
        }
    }
    bool sameRow = false;
    for (const int currency : {2, 1}) {
        const int notice = usedVehiclePurchaseNotice(host, game, building.object, currency);
        if (!notice) continue;
        if (sameRow) ImGui::SameLine();
        const bool available = notice == 0x10d3;
        ImGui::BeginDisabled(!available);
        if (ImGui::Button(currency == 2 ? "Purchase used vehicle (RUB)" : "Purchase used vehicle (USD)"))
            openUsedVehiclePurchase(host, game, building.object, building.window, currency);
        if (!available && beginItemTooltip(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
            const auto message = translate(host, notice);
            const auto* fallback = notice == 0x10e4 ? "No compatible used vehicle" : "No used vehicle to sell";
            ImGui::TextUnformatted(message.empty() ? fallback : message.c_str());
            ImGui::EndTooltip();
        }
        ImGui::EndDisabled();
        sameRow = true;
    }
}

struct Cargo {
    std::string name;
    float quantity;
    float fullCapacity;
    const void* icon;
    const Byte* resource;
};

struct Storage {
    Byte* object = nullptr;
    Span cargo;
    Span limits;
    std::vector<Cargo> rows;
    float fill = 0;
    bool editable = false;
    bool limited = false;
    bool water = false;
    bool discardable = false;
};

bool resourceStorage(unsigned transport)
{
    return transport <= 6 || transport == 0xb || (transport >= 0xf && transport <= 0x13);
}

bool hasResourceStorage(const TsmHost* host, const Building& building)
{
    const auto stores = span(host, building.object, storageOffset, storageStride, 128);
    for (std::size_t i = 0; i < stores.count; ++i) {
        const auto* store = stores.first + i * storageStride;
        if (building.type != WasteStand && read<unsigned>(store, 0x88) - 5U < 2) continue;
        if (resourceStorage(read<unsigned>(store, 0x90)) && read<float>(store, 0x8c) > 0 &&
            span(host, store, 0, cargoStride, 256).count) return true;
    }
    return false;
}

bool canDiscard(const TsmHost* host, const Storage& storage)
{
    constexpr Byte signature[]{0x45, 0x32, 0xc0, 0x44, 0x38, 0x05, 0x8f, 0xa1, 0x8f, 0x00};
    return storage.cargo.count && writable(storage.cargo.first, storage.cargo.count * cargoStride) &&
           bytesAt(host, 0x124d90, signature) &&
           reinterpret_cast<bool (*)(const void*)>(host->exeBase + 0x124d90)(storage.object);
}

Storage readStorage(const TsmHost* host, const Building& building, Byte* storage, std::size_t index)
{
    Storage result;
    const unsigned transport = read<unsigned>(storage, 0x90);
    const auto slot = read<unsigned>(storage, 0x88);
    const float capacity = read<float>(storage, 0x8c);
    if (!resourceStorage(transport) || !(capacity > 0) || !std::isfinite(capacity)) return result;
    const auto cargo = span(host, storage, 0, cargoStride, 256);
    if (!cargo.valid || !cargo.count) return result;
    result.object = storage;
    result.cargo = cargo;
    result.water = transport == 0xf || transport == 0x10;
    result.limits = span(host, storage, cargoLimitsOffset, cargoStride, 256);
    const bool hasShares = cargo.count > 1 && result.limits.count == cargo.count;
    result.editable = transport <= 5 && ((building.type == Warehouse && building.subtype != 0x1d) ||
        (building.type == Shop && (transport < 2 || transport > 4))) &&
        index != read<unsigned>(building.definition, 0xa48) && index != read<unsigned>(building.definition, 0xa4c) &&
        slot != 5 && slot != 6 && slot != 9 && hasShares &&
        writable(result.limits.first, result.limits.count * cargoStride);
    result.limited = hasShares && read<float>(result.limits.first, cargoLimitEnabledOffset) > 0.5f;

    const auto factorOffset = transport <= 6 ? 0xcc + static_cast<std::size_t>(transport) * 0x20 : 0;
    result.rows.reserve(cargo.count);
    for (std::size_t i = 0; i < cargo.count; ++i) {
        const auto* row = cargo.first + i * cargoStride;
        const auto* resource = read<const Byte*>(row, 0);
        const auto quantity = read<float>(row, 8);
        if (!resource || !host->readablePtr(resource, std::max<std::size_t>(0x54, factorOffset + sizeof(float))) ||
            !std::isfinite(quantity) || quantity < 0) return {};
        const float factor = factorOffset ? read<float>(resource, factorOffset) : 1.f;
        if (!std::isfinite(factor) || factor < 0) return {};
        if (factor > 0) result.fill += (quantity / factor) / capacity;
        if (result.editable && read<int>(resource, 0x44) < 0) result.editable = false;
        result.rows.push_back({cargoName(host, resource), quantity, factor * capacity,
                               read<const void*>(resource, 0x48), resource});
    }
    if (!std::isfinite(result.fill)) return {};
    if (result.water) {
        const auto* water = result.rows.front().resource;
        result.rows = {{transport == 0xf ? "Water" : "Sewage", result.fill * capacity, capacity,
                        read<const void*>(water, 0x48), water}};
    }
    result.discardable = canDiscard(host, result);
    return result;
}

void setLimits(const Storage& storage, bool enabled)
{
    for (std::size_t i = 0; i < storage.limits.count; ++i) {
        auto* row = storage.limits.first + i * cargoStride;
        write(row, cargoLimitEnabledOffset, enabled ? 1.0f : 0.0f);
        if (enabled) write(row, cargoShareOffset, 1.0f / float(storage.limits.count));
    }
}

void setExclusive(const Storage& storage, std::size_t index)
{
    for (std::size_t i = 0; i < storage.limits.count; ++i) {
        auto* row = storage.limits.first + i * cargoStride;
        write(row, cargoShareOffset, i == index ? 1.0f : 0.0f);
        write(row, cargoLimitEnabledOffset, 1.0f);
    }
}

void changeShare(const Storage& storage, std::size_t index, float delta)
{
    auto* row = storage.limits.first + index * cargoStride;
    const float previous = read<float>(row, cargoShareOffset);
    if (!std::isfinite(previous) || previous < 0.0f || previous > 1.0f) return;
    float others = 0.0f;
    for (std::size_t i = 0; i < storage.limits.count; ++i) {
        if (i == index) continue;
        const float share = read<float>(storage.limits.first + i * cargoStride, cargoShareOffset);
        if (!std::isfinite(share) || share < 0.0f || share > 1.0f) return;
        others += share;
    }
    if (delta < 0.0f && others > 0.0f && others < 0.05f) return;
    const float share = std::clamp(previous + delta, 0.0f, 1.0f);
    write(row, cargoShareOffset, share);
    for (std::size_t i = 0; i < storage.limits.count; ++i) {
        if (i == index) continue;
        auto* other = storage.limits.first + i * cargoStride;
        float amount = 0.0f;
        if (others >= 0.05f) amount = read<float>(other, cargoShareOffset) / others * (1.0f - share);
        else if (delta < 0.0f) amount = (1.0f - share) / float(storage.limits.count - 1);
        write(other, cargoShareOffset, amount);
    }
}

std::string storageName(const TsmHost* host, const Byte* storage)
{
    constexpr Byte signature[]{0x85, 0xc9, 0x75, 0x06, 0xb8, 0x35, 0x08, 0x00, 0x00, 0xc3};
    std::string name;
    if (bytesAt(host, 0x2bdae0, signature)) {
        const auto label = reinterpret_cast<int (*)(unsigned, unsigned)>(host->exeBase + 0x2bdae0);
        name = translate(host, label(read<unsigned>(storage, 0x90), read<unsigned>(storage, 0x88)));
    }
    if (name.empty()) name = "Storage";
    if (read<Byte>(storage, 0x84)) name += " (Import)";
    else if (read<Byte>(storage, 0x85)) name += " (Export)";
    return name;
}

void discardStorage(const TsmHost* host, const Storage& storage, const Cargo* row, float amount)
{
    if (!canDiscard(host, storage)) return;
    if (!row || storage.water) {
        // Water and impurities are one stock. Removing part of it preserves its quality.
        const float fraction = row ? std::clamp(amount / row->quantity, 0.f, 1.f) : 1.f;
        for (std::size_t i = 0; i < storage.cargo.count; ++i) {
            auto* entry = storage.cargo.first + i * cargoStride;
            write(entry, 8, read<float>(entry, 8) * (1.f - fraction));
        }
        return;
    }
    for (std::size_t i = 0; i < storage.cargo.count; ++i) {
        auto* entry = storage.cargo.first + i * cargoStride;
        if (read<const Byte*>(entry, 0) != row->resource) continue;
        write(entry, 8, std::max(0.f, read<float>(entry, 8) - amount));
        return;
    }
}

void discardResourceControl(const TsmHost* host, const Storage& storage, const Cargo& row, const char* units)
{
    auto* state = ImGui::GetStateStorage();
    const auto key = ImGui::GetID("discard amount");
    ImGui::BeginDisabled(!storage.discardable || row.quantity <= 0);
    if (ImGui::SmallButton("Discard")) {
        state->SetFloat(key, row.quantity);
        ImGui::OpenPopup("Discard resource");
    }
    review::nameItem(("Discard " + row.name).c_str());
    ImGui::EndDisabled();
    if (!ImGui::BeginPopup("Discard resource")) return;
    ImGui::Text("Discard %s", row.name.c_str());
    ImGui::TextDisabled("On hand  %.2f %s", double(row.quantity), units);
    float amount = state->GetFloat(key);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
    if (ImGui::InputFloat("Amount", &amount, 0, 0, "%.2f")) state->SetFloat(key, amount);
    ImGui::BeginDisabled(!storage.discardable || !std::isfinite(amount) || amount <= 0 || row.quantity <= 0);
    if (ImGui::Button("Confirm discard")) {
        discardStorage(host, storage, &row, std::min(amount, row.quantity));
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void discardAllControl(const TsmHost* host, const Storage& storage, const std::string& title)
{
    const bool stocked = std::any_of(storage.rows.begin(), storage.rows.end(), [](const auto& row) {
        return row.quantity > 0;
    });
    ImGui::BeginDisabled(!storage.discardable || !stocked);
    if (ImGui::SmallButton("Discard all")) ImGui::OpenPopup("Discard all stock");
    ImGui::EndDisabled();
    if (!ImGui::BeginPopup("Discard all stock")) return;
    ImGui::Text("Discard all resources in %s?", title.c_str());
    ImGui::BeginDisabled(!storage.discardable || !stocked);
    if (ImGui::Button("Confirm discard all")) {
        discardStorage(host, storage, nullptr, 0);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

constexpr char copyWasteSettingsTool[] = "building_copy_transfer";
constexpr std::size_t wasteKindsOffset = 0x12118;
constexpr std::size_t mixedWasteOffset = 0xc458;
constexpr std::size_t mixedWasteAssignmentOffset = 0xc4a8;
constexpr std::size_t biologicalWasteOffset = 0xc488;
constexpr std::size_t fertilizerOffset = 0xc490;

const void* logisticsTool(const TsmHost* host, void* game, const char* key);
void selectLogisticsTool(const TsmHost* host, void* game, const Building& building, const char* key, bool toggle = false);

bool bigWasteCompartment(const Byte* storage)
{
    return read<int>(storage, 0x88) == 9 && read<int>(storage, 0x90) == 0x11;
}

struct WasteContainer {
    Byte* object;
    Span cargo;
    Span assignments;
    const Byte* assigned;
    const Byte* contents;
    float tonnes;
    float capacity;
    bool empty;
    bool nearlyEmpty;
};

WasteContainer readWasteContainer(const TsmHost* host, void* game, Byte* storage)
{
    constexpr Byte identify[]{0x48, 0x83, 0xec, 0x08, 0x45, 0x33, 0xc9, 0x48, 0x89, 0x5c, 0x24, 0x10};
    if (read<int>(storage, 0x90) != 0x11 || !bytesAt(host, 0x1b5a30, identify)) return {};
    const auto cargo = span(host, storage, 0, cargoStride, 256);
    const auto assignments = span(host, storage, cargoLimitsOffset, cargoStride, 256);
    const float capacity = read<float>(storage, 0x8c);
    if (!cargo.valid || !assignments.valid || !std::isfinite(capacity) || capacity < 0.f) return {};
    bool empty = true, nearlyEmpty = true;
    float tonnes = 0.f;
    for (std::size_t i = 0; i < cargo.count; ++i) {
        const float amount = read<float>(cargo.first + i * cargoStride, 8);
        tonnes += amount;
        empty &= amount <= 0.f;
        nearlyEmpty &= amount <= 0.0001f;
    }
    if (!std::isfinite(tonnes) || tonnes < 0.f) return {};
    const Byte* assigned = nullptr;
    for (std::size_t i = 0; i < assignments.count; ++i) {
        const auto* entry = assignments.first + i * cargoStride;
        if (!(read<float>(entry, cargoShareOffset) >= 1.f)) continue;
        assigned = read<const Byte*>(entry, 0);
        break;
    }
    if (assigned == read<const Byte*>(game, mixedWasteAssignmentOffset))
        assigned = read<const Byte*>(game, mixedWasteOffset);
    const auto identifyContents = reinterpret_cast<const Byte* (*)(void*, const void*, float)>(host->exeBase + 0x1b5a30);
    return {storage, cargo, assignments, assigned, identifyContents(game, storage, 0.f), tonnes, capacity, empty, nearlyEmpty};
}

std::vector<WasteContainer> wasteContainers(const TsmHost* host, void* game, const Building& building)
{
    if (building.type != Warehouse) return {};
    const auto stores = span(host, building.object, storageOffset, storageStride, 128);
    std::vector<WasteContainer> bins;
    for (std::size_t index = 0; index < stores.count; ++index) {
        auto* storage = stores.first + index * storageStride;
        if (!bigWasteCompartment(storage)) continue;
        if (!read<Byte>(game, 9) && (index == read<unsigned>(building.definition, 0xa48) ||
                                    index == read<unsigned>(building.definition, 0xa4c))) continue;
        const auto bin = readWasteContainer(host, game, storage);
        if (bin.object) bins.push_back(bin);
    }
    return bins;
}

std::vector<const Byte*> wasteKinds(const TsmHost* host, void* game)
{
    const auto kinds = span(host, game, wasteKindsOffset, sizeof(void*), 128);
    std::vector<const Byte*> resources;
    for (std::size_t i = 0; i < kinds.count; ++i) {
        const auto* kind = read<const Byte*>(kinds.first, i * sizeof(void*));
        if (kind && host->readablePtr(kind, 0x50) && std::find(resources.begin(), resources.end(), kind) == resources.end())
            resources.push_back(kind);
    }
    return resources;
}

bool canAssignWaste(const WasteContainer& bin)
{
    return bin.assignments.count && writable(bin.assignments.first, bin.assignments.count * cargoStride);
}

int wasteChoiceIndex(void* game, const WasteContainer& bin, const Byte* resource)
{
    if (resource == read<const Byte*>(game, mixedWasteOffset))
        resource = read<const Byte*>(game, mixedWasteAssignmentOffset);
    for (std::size_t i = 0; i < bin.cargo.count; ++i)
        if (read<const Byte*>(bin.cargo.first + i * cargoStride, 0) == resource)
            return i < bin.assignments.count ? static_cast<int>(i) : -1;
    return -1;
}

void bioWasteCallout(void* game, int stage)
{
    if (!ImGui::IsItemVisible() || read<int>(game, 0x13494) > stage) return;
    const auto min = ImGui::GetItemRectMin();
    const auto max = ImGui::GetItemRectMax();
    if (read<int>(game, 0x13494) < stage) {
        write(game, 0x13494, stage);
        write(game, 0x134a0, (min.x + max.x) * .5f);
        write(game, 0x134a4, (min.y + max.y) * .5f);
    }
    ImGui::GetWindowDrawList()->AddRect(min, max, IM_COL32(172, 87, 30, 255), 0.f, 2.f);
}

bool drawWasteChoices(const TsmHost* host, void* game, const WasteContainer& bin,
                      const std::vector<const Byte*>& resources, bool editable, int tutorialStage, bool inlineChoices)
{
    const auto* bio = read<const Byte*>(game, biologicalWasteOffset);
    const auto* compost = read<const Byte*>(game, fertilizerOffset);
    const auto* effective = !bin.assigned || (bin.assigned == bio && !bin.nearlyEmpty) ? bin.contents : bin.assigned;
    constexpr Byte setIndex[]{0x4d, 0x63, 0xd0, 0x48, 0x85, 0xd2, 0x0f, 0x84, 0xc2, 0, 0, 0};
    editable &= canAssignWaste(bin) && bytesAt(host, 0x44d1b0, setIndex);
    bool changed = false;
    if (inlineChoices && !ImGui::BeginTable("Waste choices", 2)) return false;
    for (const auto* resource : resources) {
        if (inlineChoices) ImGui::TableNextColumn();
        const auto key = wasteChoiceIndex(game, bin, resource);
        const bool selected = key >= 0 && read<float>(bin.assignments.first + key * cargoStride, cargoShareOffset) > 0.f;
        const bool allowed = !effective || resource == effective || bin.nearlyEmpty || (resource == bio && effective == compost);
        ImGui::PushID(resource);
        ImGui::BeginDisabled(!editable || !allowed);
        objectListIcon(managedSprite(host, read<const void*>(resource, 0x48)));
        if (ImGui::Selectable(cargoName(host, resource).c_str(), selected)) {
            using Set = void (*)(void*, void*, int);
            reinterpret_cast<Set>(host->exeBase + 0x44d1b0)(game, bin.object, selected ? -1 : key);
            changed = true;
        }
        if (tutorialStage && resource == bio) bioWasteCallout(game, tutorialStage);
        if (!allowed && beginItemTooltip(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::TextUnformatted("The container still holds incompatible waste.");
            ImGui::EndTooltip();
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    if (inlineChoices) ImGui::EndTable();
    return changed;
}

void drawWastePicker(const TsmHost* host, void* game, const Building& building, const WasteContainer& bin,
                     const std::vector<const Byte*>& resources, bool editable, bool tutorial, unsigned slot)
{
    const auto title = translate(host, 0x86c);
    ImGui::SeparatorText(title.empty() ? "Store this item" : title.c_str());
    ImGui::TextDisabled("Container %u   %.2f / %.2f t", slot, double(bin.tonnes), double(bin.capacity));
    if (drawWasteChoices(host, game, bin, resources, editable, tutorial ? 2 : 0, false)) ImGui::CloseCurrentPopup();
    const auto storage = readStorage(host, building, bin.object, 0);
    if (editable && storage.discardable && !bin.empty && ImGui::TreeNode("Stored waste")) {
        discardAllControl(host, storage, "this container");
        for (const auto& row : storage.rows) {
            if (row.quantity <= 0.f) continue;
            ImGui::PushID(row.resource);
            ImGui::Text("%s   %.2f t", row.name.c_str(), double(row.quantity));
            ImGui::SameLine();
            discardResourceControl(host, storage, row, "t");
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    if (ImGui::Button("Close")) ImGui::CloseCurrentPopup();
}

void drawInlineWasteChoices(const TsmHost* host, void* game, const Building& building, Byte* storage)
{
    constexpr Byte branch[]{0x83, 0x7d, 0xa8, 0x11, 0x0f, 0x85};
    if (building.type == 0x69 || read<int>(storage, 0x90) != 0x11 || read<Byte>(storage, 0x84) ||
        read<Byte>(storage, 0x85) || !bytesAt(host, 0x741007, branch)) return;
    const auto bin = readWasteContainer(host, game, storage);
    if (!bin.object || !canAssignWaste(bin)) return;
    const auto resources = wasteKinds(host, game);
    if (resources.empty()) return;
    const auto windows = span(host, game, windowsOffset, sizeof(void*), 1024);
    const bool front = windows.count && read<const void*>(windows.first, 0) == building.window;
    const bool tutorial = front && read<int>(game, 0x13230) != -1 &&
                          read<const void*>(game, 0x133f0) == building.object &&
                          std::memcmp(static_cast<Byte*>(game) + 0x13400, "SetForBio", sizeof "SetForBio") == 0;
    const auto title = translate(host, 0x86c);
    ImGui::SeparatorText(title.empty() ? "Store this item" : title.c_str());
    if (drawWasteChoices(host, game, bin, resources, front && !read<void*>(game, 0xd4c8), tutorial ? 1 : 0, true))
        write<Byte>(game, 0x130d0, 0);
}

void drawBulkWasteAssignments(const TsmHost* host, void* game, const std::vector<WasteContainer>& bins,
                             const std::vector<const Byte*>& resources, bool editable)
{
    constexpr Byte setResource[]{0x4d, 0x8b, 0xc8, 0x48, 0x85, 0xd2, 0x0f, 0x84, 0xc2, 0, 0, 0};
    const bool ready = editable && bytesAt(host, 0x44d0e0, setResource) &&
                       std::all_of(bins.begin(), bins.end(), canAssignWaste);
    if (!ImGui::TreeNode("Bulk container assignments")) return;
    if (ImGui::BeginTable("Waste types", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Waste");
        ImGui::TableSetupColumn("Containers");
        ImGui::TableHeadersRow();
        for (const auto* resource : resources) {
            const auto assigned = std::count_if(bins.begin(), bins.end(), [resource](const WasteContainer& bin) {
                return bin.assigned == resource;
            });
            const auto name = cargoName(host, resource);
            ImGui::PushID(resource);
            ImGui::TableNextColumn();
            objectListIcon(managedSprite(host, read<const void*>(resource, 0x48)));
            ImGui::TextUnformatted(name.c_str());
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!ready);
            const auto label = assigned ? std::string("Clear (") + std::to_string(assigned) + ")" : "Assign compatible";
            if (ImGui::SmallButton(label.c_str())) {
                using Set = void (*)(void*, void*, const void*);
                const auto set = reinterpret_cast<Set>(host->exeBase + 0x44d0e0);
                for (const auto& bin : bins) {
                    if (assigned ? bin.assigned == resource : (bin.empty || bin.contents == resource))
                        set(game, bin.object, assigned ? nullptr : resource);
                }
                write<Byte>(game, 0x130d0, 0);
            }
            review::nameItem(((assigned ? "Clear " : "Assign ") + name + (assigned ? " assignments" : " to compatible containers")).c_str());
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::TreePop();
}

bool drawBigWasteContainers(const TsmHost* host, void* game, const Building& building)
{
    const auto bins = wasteContainers(host, game, building);
    if (bins.empty()) return false;
    const auto resources = wasteKinds(host, game);
    const auto windows = span(host, game, windowsOffset, sizeof(void*), 1024);
    const bool front = windows.count && read<const void*>(windows.first, 0) == building.window;
    const auto* activeTool = read<const void*>(game, 0xd4c8);
    const auto* copyTool = logisticsTool(host, game, copyWasteSettingsTool);
    const bool copying = copyTool && activeTool == copyTool;
    const bool editable = front && !activeTool;
    const bool tutorial = front && read<int>(game, 0x13230) != -1 &&
                          read<const void*>(game, 0x133f0) == building.object &&
                          std::memcmp(static_cast<Byte*>(game) + 0x13400, "BioWaste", sizeof "BioWaste") == 0;
    float capacity = 0.f, tonnes = 0.f;
    for (const auto& bin : bins) {
        capacity += bin.capacity;
        tonnes += bin.tonnes;
    }
    const auto title = translate(host, 0x100b);
    ImGui::SeparatorText(title.empty() ? "Large garbage containers" : title.c_str());
    char amount[72];
    std::snprintf(amount, sizeof amount, "%.2f / %.2f t", double(tonnes), double(capacity));
    ImGui::ProgressBar(capacity > 0.f ? std::clamp(tonnes / capacity, 0.f, 1.f) : 0.f, {-1, 0}, amount);
    ImGui::BeginDisabled(!front || !copyTool || (activeTool && !copying));
    if (ImGui::SmallButton(copying ? "Cancel copying container settings" : "Copy container settings"))
        selectLogisticsTool(host, game, building, copyWasteSettingsTool, true);
    ImGui::EndDisabled();
    if (resources.empty()) return true;
    if (ImGui::TreeNodeEx("Container assignments", ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto* bio = read<const Byte*>(game, biologicalWasteOffset);
        bool showTutorial = tutorial;
        for (std::size_t i = 0; i < bins.size(); ++i) {
            const auto& bin = bins[i];
            ImGui::PushID(bin.object);
            const auto* display = !bin.assigned || (bin.assigned == bio && !bin.nearlyEmpty) ? bin.contents : bin.assigned;
            if (display && host->readablePtr(display, 0x50))
                objectListIcon(managedSprite(host, read<const void*>(display, 0x48)));
            const auto assignment = bin.assigned && host->readablePtr(bin.assigned, 0x50) ? cargoName(host, bin.assigned) : "Any waste";
            const auto label = "Container " + std::to_string(i + 1) + "  " + assignment;
            ImGui::BeginDisabled(!editable || !canAssignWaste(bin));
            if (ImGui::SmallButton(label.c_str())) ImGui::OpenPopup("Container contents");
            review::nameItem(("Select waste for container " + std::to_string(i + 1)).c_str());
            if (showTutorial && bin.empty && bin.assigned != bio && ImGui::IsItemVisible()) {
                bioWasteCallout(game, 1);
                showTutorial = false;
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::Text("%.2f / %.2f t", double(bin.tonnes), double(bin.capacity));
            if (bin.contents && bin.contents != bin.assigned && host->readablePtr(bin.contents, 0x50)) {
                ImGui::SameLine();
                ImGui::TextDisabled("%s", cargoName(host, bin.contents).c_str());
            }
            if (ImGui::BeginPopup("Container contents")) {
                drawWastePicker(host, game, building, bin, resources, editable, tutorial, static_cast<unsigned>(i + 1));
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    drawBulkWasteAssignments(host, game, bins, resources, editable);
    return true;
}

struct WasteStandSlot {
    Byte* object;
    Span cargo;
    Span assignments;
    const Byte* resource;
    float capacity;
    float tonnes;
    float fill;
    float unit;
    int role;
    bool visible;
    bool unassigned;
};

constexpr std::size_t wasteStandDensityOffset = 0xcc + 0x11 * 0x20;

float wasteStandDisplayUnit(const TsmHost* host, const Building& building)
{
    const auto modelStores = span(host, building.definition, 0x3a8, storageStride, 128);
    if (!modelStores.count) return 0.f;
    const auto positions = span(host, modelStores.first, 0xc8, 0xbc, 512);
    const float capacity = read<float>(modelStores.first, 0x8c);
    return positions.count && std::isfinite(capacity) && capacity > 0.f ? capacity / positions.count : 0.f;
}

int wasteStandCompositionMinimum(float share, bool finerSteps)
{
    if (share > .51f) return 50;
    if (finerSteps && share > .39f) return 40;
    if (finerSteps && share > .29f) return 30;
    if (finerSteps && share > .24f) return 25;
    if (share > .19f) return 20;
    if (finerSteps && share > .14f) return 15;
    if (share > .09f) return 10;
    if (share > .049f) return 5;
    if (finerSteps && share > .019f) return 2;
    return 0;
}

void drawWasteCompositionContent(const TsmHost* host, const void* game, const Span& cargo, float capacity, bool tooltip)
{
    const bool exact = read<Byte>(game, 9) && read<Byte>(host->exeBase, 0xa9ec60);
    const auto* mixed = read<const Byte*>(game, mixedWasteOffset);
    const auto* mixedAssignment = read<const Byte*>(game, mixedWasteAssignmentOffset);
    const auto* hazardous = read<const Byte*>(game, 0xc4a0);
    const auto* fertilizer = read<const Byte*>(game, fertilizerOffset);
    struct Component {
        const Byte* resource;
        float tonnes;
        double fill;
        bool finerSteps;
    };
    std::vector<Component> contents;
    float fill = 0.f;
    float totalTonnes = 0.f;
    for (std::size_t i = 0; i < cargo.count; ++i) {
        const auto* entry = cargo.first + i * cargoStride;
        const auto* resource = read<const Byte*>(entry, 0);
        const float amount = read<float>(entry, 8);
        if (!(amount > 0.f) || !resource) continue;
        totalTonnes += amount;
        const auto* densityResource = resource == mixed ? mixedAssignment : resource;
        if (!densityResource || !host->readablePtr(densityResource, wasteStandDensityOffset + sizeof(float))) continue;
        const bool finerSteps = resource == hazardous || resource == fertilizer;
        double part = 0.0;
        if (!exact) {
            const float mass = capacity * read<float>(densityResource, wasteStandDensityOffset);
            if (!(mass > 0.f)) continue;
            fill += amount / mass;
            part = std::min(double(amount) / mass, 1.0);
        }
        if (resource == mixedAssignment && mixed) resource = mixed;
        if (host->readablePtr(resource, 0x50)) contents.push_back({resource, amount, part, finerSteps});
    }
    if (contents.empty() || (!exact && !(fill > 0.f))) {
        if (!tooltip) ImGui::TextDisabled("Empty (0.00 t)");
        return;
    }
    if (tooltip && !beginItemTooltip()) return;
    const float totalFill = std::min(fill, 1.f);
    const auto composition = translate(host, 0x109c);
    const auto units = translate(host, 0x24e);
    const char* u = units.empty() ? "t" : units.c_str();
    if (tooltip) {
        const auto collection = translate(host, 0x10fa);
        ImGui::TextDisabled("%s", collection.empty() ? "This storage is emptied by technical services" : collection.c_str());
        ImGui::SeparatorText(composition.empty() ? "Composition of waste" : composition.c_str());
        review::nameHoverRegion("Composition of waste");
    } else {
        ImGui::Text("%.2f %s of waste", double(totalTonnes), u);
        ImGui::TextDisabled("%s:", composition.empty() ? "Composition of waste" : composition.c_str());
    }
    for (const auto& component : contents) {
        const auto name = cargoName(host, component.resource);
        const auto icon = live_ui::managedSprite(host, read<const void*>(component.resource, 0x48));
        if (!tooltip && icon.image) {
            const float sz = ImGui::GetTextLineHeight();
            ImGui::Image(icon.image, {sz, sz}, icon.min, icon.max);
            ImGui::SameLine();
        }
        if (exact) ImGui::Text("%s  %.2f %s", name.c_str(), double(component.tonnes), u);
        else if (contents.size() > 1) {
            const auto share = static_cast<float>(component.fill / totalFill);
            ImGui::Text("%s  (> %d%%)", name.c_str(), wasteStandCompositionMinimum(share, component.finerSteps));
        }
        else ImGui::TextUnformatted(name.c_str());
    }
    if (tooltip) ImGui::EndTooltip();
}

void drawWasteComposition(const TsmHost* host, const void* game, const Span& cargo, float capacity)
{
    drawWasteCompositionContent(host, game, cargo, capacity, true);
}

bool standFitsAfterRemoving(const WasteStandSlot& slot)
{
    return slot.tonnes <= std::max(0.f, slot.capacity - slot.unit);
}

bool standCanReceive(const WasteStandSlot& source, const WasteStandSlot& target,
                     const Byte* bio, const Byte* fertilizer)
{
    // The stand's native add operation uses corresponding indices of the two waste vectors.
    const Byte* assignedResource = nullptr;
    unsigned assignedTypes = 0;
    for (std::size_t i = 0; i < target.assignments.count; ++i) {
        const auto* entry = target.assignments.first + i * cargoStride;
        if (read<float>(entry, cargoShareOffset) == 0.f) continue;
        assignedResource = read<const Byte*>(entry, 0);
        ++assignedTypes;
    }
    const bool biological = bio && assignedTypes == 1 && assignedResource == bio;
    for (std::size_t i = 0; i < target.assignments.count; ++i) {
        const auto* entry = source.cargo.first + i * cargoStride;
        const float amount = read<float>(entry, 8);
        const float share = read<float>(target.assignments.first + i * cargoStride, cargoShareOffset);
        if (share > 0.f && amount > 0.f) continue;
        if (!share && (!amount || (amount > 0.f && biological &&
                                   read<const Byte*>(entry, 0) == fertilizer))) continue;
        return false;
    }
    return true;
}

struct WasteStandView {
    Span stores;
    std::vector<WasteStandSlot> slots;
    int fullWarning = 0;
    bool separationWarning = false;
    bool valid = false;
};

const WasteStandView& wasteStandView(const TsmHost* host, void* game, const Building& building)
{
    struct Entry { const void* object; WasteStandView view; };
    static int frame = -1;
    static const void* previousGame = nullptr;
    static std::vector<Entry> views;
    if (frame != ImGui::GetFrameCount() || previousGame != game) {
        frame = ImGui::GetFrameCount();
        previousGame = game;
        views.clear();
    }
    const auto previous = std::find_if(views.begin(), views.end(), [&](const Entry& entry) {
        return entry.object == building.object;
    });
    if (previous != views.end()) return previous->view;
    views.push_back({building.object, {}});
    auto& view = views.back().view;

    constexpr Byte identify[]{0x48, 0x83, 0xec, 0x08, 0x45, 0x33, 0xc9, 0x48, 0x89, 0x5c, 0x24, 0x10};
    using Identify = const Byte* (*)(void*, const void*, float);
    const auto identifyContents = bytesAt(host, 0x1b5a30, identify) ? reinterpret_cast<Identify>(host->exeBase + 0x1b5a30) : nullptr;
    const auto* mixed = read<const Byte*>(game, mixedWasteOffset);
    const auto* mixedAssignment = read<const Byte*>(game, mixedWasteAssignmentOffset);
    const auto* bio = read<const Byte*>(game, biologicalWasteOffset);
    view.separationWarning = read<Byte>(game, 0xcc78) != 0;
    const bool needsEducation = read<Byte>(game, 0x1450b) && !read<Byte>(game, 0x11810);
    view.stores = span(host, building.object, storageOffset, storageStride, 128);
    view.valid = view.stores.valid;
    const auto excluded1 = read<unsigned>(building.definition, 0xa48);
    const auto excluded2 = read<unsigned>(building.definition, 0xa4c);
    int installed = 0, full = 0;
    for (std::size_t index = 0; index < view.stores.count; ++index) {
        auto* storage = view.stores.first + index * storageStride;
        const int role = read<int>(storage, 0x88);
        if (read<int>(storage, 0x90) != 0x11) continue;
        if (role != 5 && role != 6) {
            if (needsEducation && !view.separationWarning) {
                const auto bin = readWasteContainer(host, game, storage);
                const auto* effective = !bin.assigned || (bin.assigned == bio && !bin.nearlyEmpty) ? bin.contents : bin.assigned;
                view.separationWarning = bin.object && bin.capacity > 0.f && effective && effective != mixed;
            }
            continue;
        }
        const auto cargo = span(host, storage, 0, cargoStride, 256);
        const auto assignments = span(host, storage, cargoLimitsOffset, cargoStride, 256);
        const auto positions = span(host, storage, 0xc8, 0xbc, 512);
        const float capacity = read<float>(storage, 0x8c);
        if (!cargo.valid || !assignments.valid || !positions.valid || assignments.count > cargo.count ||
            !std::isfinite(capacity) || capacity < 0.f || capacity > 100000.f) {
            view.valid = false;
            continue;
        }
        float tonnes = 0.f, fill = 0.f;
        const Byte* resource = nullptr;
        bool unassigned = true, nearlyEmpty = true;
        for (std::size_t i = 0; i < cargo.count; ++i) {
            const auto* entry = cargo.first + i * cargoStride;
            const float amount = read<float>(entry, 8);
            if (!std::isfinite(amount)) view.valid = false;
            tonnes += amount;
            nearlyEmpty &= amount <= 0.0001f;
            if (capacity > 0.f && amount != 0.f) {
                const auto* material = read<const Byte*>(entry, 0);
                if (!material || !host->readablePtr(material, wasteStandDensityOffset + sizeof(float))) continue;
                const float mass = capacity * read<float>(material, wasteStandDensityOffset);
                if (std::isfinite(mass) && mass != 0.f) fill += amount / mass;
            }
        }
        for (std::size_t i = 0; i < assignments.count; ++i) {
            const auto* assignment = assignments.first + i * cargoStride;
            const float share = read<float>(assignment, cargoShareOffset);
            if (!std::isfinite(share)) view.valid = false;
            unassigned &= share == 0.f;
            if (share >= 1.f && !resource) resource = read<const Byte*>(assignment, 0);
        }
        if (!std::isfinite(tonnes)) continue;
        if (resource == mixedAssignment) resource = mixed;
        if (capacity > 0.f && needsEducation && !view.separationWarning) {
            const auto* effective = resource;
            if ((!effective || (effective == bio && !nearlyEmpty)) && identifyContents)
                effective = identifyContents(game, storage, 0.f);
            view.separationWarning = effective && effective != mixed;
        }
        if (!resource) resource = mixed;
        if (capacity >= .0001f) {
            ++installed;
            if (fill >= 1.f) ++full;
        }
        view.slots.push_back({storage, cargo, assignments, resource, capacity, tonnes, fill, role == 5 ? .12f : 6.5f,
                              role, index != excluded1 && index != excluded2, unassigned});
    }
    if (full) view.fullWarning = full == installed ? 0x1005 : 0x1006;
    return view;
}

std::string wasteStandWarningText(const TsmHost* host, int key)
{
    auto text = translate(host, key);
    if (!text.empty()) return text;
    if (key == 0x1005) return "All garbage containers are full";
    if (key == 0x1006) return "At least one garbage container is full";
    return "Waste separation research is required";
}

void drawWasteStand(const TsmHost* host, void* game, const Building& building)
{
    constexpr char copyToolKey[] = "building_copy_waste";
    constexpr Byte addGuard[]{0x48, 0x8b, 0xc4, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
    constexpr Byte removeGuard[]{0x48, 0x8b, 0xc4, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec, 0x80, 0, 0, 0};
    constexpr Byte overflowGuard[]{0x41, 0x88, 0x87, 0x70, 0x12, 0x00, 0x00};
    constexpr Byte disposalGuard[]{0x41, 0x88, 0x87, 0xbf, 0x11, 0x00, 0x00};
    constexpr Byte soundGuard[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x57,
                                0x48, 0x83, 0xec, 0x30, 0x80, 0x79, 0x3c, 0x00};
    const auto* mixed = read<const Byte*>(game, mixedWasteOffset);
    const auto* bio = read<const Byte*>(game, biologicalWasteOffset);
    const auto* fertilizer = read<const Byte*>(game, fertilizerOffset);
    const auto windows = span(host, game, windowsOffset, sizeof(void*), 1024);
    const bool front = windows.count && read<const void*>(windows.first, 0) == building.window;
    const auto* activeTool = read<const void*>(game, 0xd4c8);
    const int scenario = read<int>(game, 0x13230);
    const bool tutorial = scenario != -1 && read<const void*>(game, 0x133f0) == building.object &&
                          std::memcmp(static_cast<Byte*>(game) + 0x13400, "BioWaste", sizeof "BioWaste") == 0;
    const auto& view = wasteStandView(host, game, building);
    const auto& stores = view.stores;
    const auto& slots = view.slots;
    const auto first = std::find_if(slots.begin(), slots.end(), [](const auto& slot) { return slot.visible; });
    if (first == slots.end()) return;
    const auto localized = [host](int key, const char* fallback) {
        auto text = translate(host, key);
        return text.empty() ? std::string(fallback) : text;
    };
    const bool smallBins = first->role == 5;
    ImGui::SeparatorText(localized(smallBins ? 0x100a : 0x100b,
                                  smallBins ? "Small garbage containers" : "Large garbage containers").c_str());
    if (view.fullWarning) {
        const auto warning = wasteStandWarningText(host, view.fullWarning);
        ImGui::TextColored({.66f, .15f, .09f, 1.f}, "%s", warning.c_str());
        review::nameHoverRegion(view.fullWarning == 0x1005 ? "All containers full warning" : "Some containers full warning");
    }
    if (view.separationWarning) {
        const auto warning = wasteStandWarningText(host, 0x10f8);
        ImGui::TextColored({.66f, .15f, .09f, 1.f}, "%s", warning.c_str());
        review::nameHoverRegion("Waste separation research warning");
    }

    const auto setting = [&](std::size_t offset, const std::string& label, bool supported) {
        auto* field = building.object + offset;
        if (!supported || !host->readablePtr(field, 1)) return;
        bool enabled = *field != 0;
        ImGui::BeginDisabled(!front || !writable(field, 1));
        if (stockCheckbox(host, game, label.c_str(), &enabled)) *field = enabled;
        ImGui::EndDisabled();
    };
    setting(0x1270, localized(0x3ae7, "Notify if waste storage overflows"), bytesAt(host, 0x7ca901, overflowGuard));
    setting(0x11bf, localized(0x1111, "Prohibit waste disposal"), bytesAt(host, 0x7ca9d3, disposalGuard));

    const bool separation = std::count_if(slots.begin(), slots.end(), [](const auto& slot) { return slot.visible; }) > 1;
    if (std::any_of(slots.begin(), slots.end(), [mixed](const auto& slot) { return slot.resource && slot.resource != mixed; })) {
        const auto* copyTool = logisticsTool(host, game, copyToolKey);
        const bool copying = copyTool && activeTool == copyTool;
        const auto copyLabel = localized(0x1107, "Copy container settings to another building");
        ImGui::BeginDisabled(!front || !copyTool || (activeTool && !copying));
        if (ImGui::SmallButton(copying ? "Cancel copying container settings" : copyLabel.c_str()))
            selectLogisticsTool(host, game, building, copyToolKey, true);
        ImGui::EndDisabled();
    }

    const bool editable = view.valid && front && !activeTool;
    const auto writableSlots = [&] {
        return writable(stores.first, stores.count * storageStride) &&
               std::all_of(slots.begin(), slots.end(), [](const auto& slot) {
                   return !slot.cargo.count || writable(slot.cargo.first, slot.cargo.count * cargoStride);
               });
    };
    const auto containerCount = localized(0x10a4, "Containers");
    const auto addLabel = localized(0x10a5, "Add a separation container");
    const auto removeLabel = localized(0x10a6, "Remove a separation container");
    using Adjust = unsigned char (*)(void*, void*, void*);
    const auto add = bytesAt(host, 0x1b6070, addGuard) ? reinterpret_cast<Adjust>(host->exeBase + 0x1b6070) : nullptr;
    const auto remove = bytesAt(host, 0x1b6570, removeGuard) ? reinterpret_cast<Adjust>(host->exeBase + 0x1b6570) : nullptr;
    const auto addIcon = separation ? gameSprite(host, game, 0xb500) : Sprite{};
    const auto removeIcon = separation ? gameSprite(host, game, 0xb508) : Sprite{};
    const float displayUnit = wasteStandDisplayUnit(host, building);
    if (!ImGui::BeginTable("Waste stand", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) return;
    ImGui::TableSetupColumn("Waste");
    ImGui::TableSetupColumn("Stored / Capacity");
    ImGui::TableSetupColumn(containerCount.c_str());
    ImGui::TableHeadersRow();
    for (const auto& slot : slots) {
        if (!slot.visible) continue;
        const auto resource = slot.resource && host->readablePtr(slot.resource, 0x50) ? slot.resource : nullptr;
        const auto name = resource ? cargoName(host, resource) : std::string("Mixed waste");
        const bool peersMatch = std::all_of(slots.begin(), slots.end(), [&](const auto& other) {
            return other.role != slot.role || other.cargo.count == slot.cargo.count;
        });
        const auto peer = [&](const auto& other) { return other.object != slot.object && other.role == slot.role; };
        const bool canAdd = editable && add && peersMatch && std::any_of(slots.begin(), slots.end(), [&](const auto& other) {
            return peer(other) && other.capacity > .01f && (standFitsAfterRemoving(other) ||
                (other.capacity >= other.unit && standCanReceive(other, slot, bio, fertilizer)));
        });
        const bool canRemove = editable && remove && peersMatch && slot.capacity > .01f &&
            std::any_of(slots.begin(), slots.end(), [&](const auto& other) {
                return peer(other) && (standFitsAfterRemoving(slot) || (slot.capacity >= slot.unit && other.unassigned));
            });
        ImGui::PushID(slot.object);
        ImGui::TableNextColumn();
        if (resource) objectListIcon(managedSprite(host, read<const void*>(resource, 0x48)));
        ImGui::TextUnformatted(name.c_str());
        ImGui::TableNextColumn();
        char amount[72];
        std::snprintf(amount, sizeof amount, "%.2f / %.2f t", double(slot.tonnes), double(slot.capacity));
        const bool overfilled = slot.tonnes > slot.capacity;
        if (overfilled) ImGui::PushStyleColor(ImGuiCol_Text, {.66f, .15f, .09f, 1.f});
        ImGui::ProgressBar(std::isfinite(slot.fill) ? std::clamp(slot.fill, 0.f, 1.f) : 0.f, {-1.f, 0.f}, amount);
        if (overfilled) ImGui::PopStyleColor();
        if (slot.tonnes > 0.f) {
            review::nameHoverRegion(("Waste composition for " + name).c_str());
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) drawWasteComposition(host, game, slot.cargo, slot.capacity);
        }
        ImGui::TableNextColumn();
        const float modelCount = displayUnit > 0.f ? (slot.capacity + .1f) / displayUnit : 0.f;
        const int count = displayUnit > 0.f && modelCount < static_cast<float>(INT_MAX) ? static_cast<int>(modelCount)
                          : static_cast<int>(std::lround(slot.capacity / slot.unit));
        ImGui::Text("%d", count);
        if (separation) {
            const auto adjustment = [&](const char* button, Sprite icon, const std::string& label, bool enabled,
                                        bool callout, Adjust action, void* firstArg, const char* blocked) {
                ImGui::SameLine();
                ImGui::BeginDisabled(!enabled);
                const float side = ImGui::GetTextLineHeight();
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {0.f, 0.f});
                const bool clicked = icon.image ? ImGui::ImageButton(button, icon.image, {side, side}, icon.min, icon.max)
                                                : ImGui::SmallButton(button);
                ImGui::PopStyleVar();
                if (clicked && writableSlots() && action(firstArg, building.object, slot.object) &&
                    read<const void*>(game, 0xfda8) && bytesAt(host, 0x422e60, soundGuard))
                    reinterpret_cast<void (*)(void*, const char*, bool)>(host->exeBase + 0x422e60)(game, "gui_click", true);
                review::nameItem((label + " for " + name).c_str());
                if (callout) bioWasteCallout(game, 1);
                if (beginItemTooltip(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::TextUnformatted(label.c_str());
                    if (!enabled && scenario < 0 && editable) ImGui::TextUnformatted(blocked);
                    ImGui::EndTooltip();
                }
                ImGui::EndDisabled();
            };
            const bool tutorialAdd = tutorial && bio && slot.resource == bio;
            adjustment("-##remove", removeIcon, removeLabel, canRemove && scenario < 0, false, remove, nullptr,
                       slot.capacity <= .01f ? "This waste category has no containers." : "There is no room to move this container's waste.");
            adjustment("+##add", addIcon, addLabel, canAdd && (scenario == -1 || tutorialAdd), tutorialAdd, add, game,
                       "No container can be reassigned to this waste category.");
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

std::size_t stationFuelSlot(const TsmHost* host, const void* game, const Building& building)
{
    if (!stationHasFuelCompartment(building)) return SIZE_MAX;
    const auto* fuel = read<const void*>(game, 0xc380);
    if (!fuel) return SIZE_MAX;
    const auto stores = span(host, building.object, storageOffset, storageStride, 128);
    for (std::size_t end = stores.count; end > 0; --end) {
        const auto index = end - 1;
        const auto cargo = span(host, stores.first + index * storageStride, 0, cargoStride, 256);
        if (cargo.count && read<const void*>(cargo.first, 0) == fuel) return index;
    }
    return SIZE_MAX;
}

const char* internalWasteSpritePath(const void* game, const Span& cargo, float capacity)
{
    const auto* hazardous = read<const Byte*>(game, 0xc4a0);
    const auto* bio = read<const Byte*>(game, biologicalWasteOffset);
    const auto* plastic = read<const Byte*>(game, 0xc478);
    const auto* metal = read<const Byte*>(game, 0xc480);
    const auto* burnable = read<const Byte*>(game, 0xc470);
    const auto* construction = read<const Byte*>(game, 0xc468);
    const Byte* dominant = nullptr;
    float best = 0.f;
    for (std::size_t i = 0; i < cargo.count; ++i) {
        const auto* entry = cargo.first + i * cargoStride;
        const auto* res = read<const Byte*>(entry, 0);
        const float amount = read<float>(entry, 8);
        if (!(amount > 0.f) || !res) continue;
        if (res == hazardous) return capacity >= 1.f ? "editor/big_container_toxic.png" : "editor/small_container_toxic.png";
        if (amount > best) { best = amount; dominant = res; }
    }
    if (dominant == bio) return capacity >= 1.f ? "editor/big_container_bio.png" : "editor/small_container_bio.png";
    if (dominant == plastic) return capacity >= 1.f ? "editor/big_container_plastic.png" : "editor/small_container_plastic.png";
    if (dominant == metal) return capacity >= 1.f ? "editor/big_container_steel.png" : "editor/small_container_steel.png";
    if (dominant == construction && capacity >= 1.f) return "editor/big_container_construction.png";
    if (dominant == burnable) return capacity >= 1.f ? "editor/big_container_aluminium.png" : "editor/small_container_aluminium.png";
    return capacity >= 1.f ? "editor/big_container.png" : "editor/small_container.png";
}

void drawInternalWasteStand(const TsmHost* host, void* game, const Storage& storage, const Byte* nativeStorage,
                            const std::string& title, float scale)
{
    const float fill = std::clamp(storage.fill, 0.f, 1.f);
    const float capacity = read<float>(nativeStorage, 0x8c);
    const bool big = capacity >= 1.f;
    ImVec2 dims{};
    const auto bin = artworkSprite(internalWasteSpritePath(game, storage.cargo, capacity), dims);
    // Exact non-transparent pixel bounds in 128x128 stock container PNGs:
    // big_container*: (3, 42, 125, 86) = 122x44; small_container*: (6, 10, 121, 118) = 115x108.
    const float u0 = big ? 3.f / 128.f : 6.f / 128.f;
    const float v0 = big ? 42.f / 128.f : 10.f / 128.f;
    const float u1 = big ? 125.f / 128.f : 121.f / 128.f;
    const float v1 = big ? 86.f / 128.f : 118.f / 128.f;
    const float width = (big ? 88.f : 36.f) * scale;
    const float height = (big ? 32.f : 34.f) * scale;
    ImGui::BeginGroup();
    const auto pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy({width, height});
    if (bin.image) {
        auto* draw = ImGui::GetWindowDrawList();
        const ImVec2 extent{bin.max.x - bin.min.x, bin.max.y - bin.min.y};
        const ImVec2 cropMin{bin.min.x + extent.x * u0, bin.min.y + extent.y * v0};
        const ImVec2 cropMax{bin.min.x + extent.x * u1, bin.min.y + extent.y * v1};
        const float cropH = cropMax.y - cropMin.y;
        draw->AddImage(bin.image, pos, {pos.x + width, pos.y + height}, cropMin, cropMax, IM_COL32(255, 255, 255, 65));
        if (fill > 0.f) {
            const float topFrac = 1.f - fill;
            const ImVec2 fillMin{pos.x, pos.y + height * topFrac};
            const ImVec2 fillMax{pos.x + width, pos.y + height};
            const ImVec2 uvMin{cropMin.x, cropMin.y + cropH * topFrac};
            draw->AddImage(bin.image, fillMin, fillMax, uvMin, cropMax, IM_COL32(255, 255, 255, 255));
        }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        if (fill > 0.f) {
            review::nameHoverRegion("Internal waste composition");
            drawWasteComposition(host, game, storage.cargo, capacity);
        } else if (beginItemTooltip()) {
            ImGui::Text("%s  0%%", title.c_str());
            ImGui::EndTooltip();
        }
    }
    char pct[16];
    std::snprintf(pct, sizeof pct, "%.0f%%", double(fill * 100.f));
    const float textWidth = ImGui::CalcTextSize(pct).x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, (width - textWidth) * .5f));
    ImGui::TextUnformatted(pct);
    ImGui::EndGroup();
}

void storageControls(const TsmHost* host, void* game, const Building& building, std::size_t fuelSlot = SIZE_MAX,
                     std::size_t excludedSlot = SIZE_MAX, bool handledBigWaste = false)
{
    const auto stores = span(host, building.object, storageOffset, storageStride, 128);
    const bool stationFuel = fuelSlot != SIZE_MAX;
    constexpr Byte overflowGuard[]{0x88, 0x86, 0x70, 0x12, 0x00, 0x00};
    bool showOverflow = building.type == Warehouse && building.subtype != 0x1d &&
                        bytesAt(host, 0x7545a7, overflowGuard) && writable(building.object + 0x1270, 1);
    bool firstCompartment = true;
    for (std::size_t index = 0; index < stores.count; ++index) {
        if ((stationFuel && index != fuelSlot) || index == excludedSlot) continue;
        auto* nativeStorage = stores.first + index * storageStride;
        if (building.type == ShipDock) {
            const auto transport = read<unsigned>(nativeStorage, 0x90);
            const auto slot = read<unsigned>(nativeStorage, 0x88);
            if (transport == 9 || transport == 0xe || slot == 5 || slot == 6 ||
                index == read<unsigned>(building.definition, 0xa48) ||
                index == read<unsigned>(building.definition, 0xa4c) ||
                (transport - 0xfu < 2 && !read<int>(game, 0x5dc))) continue;
        }
        if (building.type == AircraftParking) {
            const auto transport = read<unsigned>(nativeStorage, 0x90);
            const auto slot = read<unsigned>(nativeStorage, 0x88);
            if (transport == 9 || transport == 0xe || slot == 5 || slot == 6 ||
                (!read<Byte>(game, 9) && (index == read<unsigned>(building.definition, 0xa48) ||
                                          index == read<unsigned>(building.definition, 0xa4c))) ||
                (transport - 0xfu < 2 && !read<int>(game, 0x5dc)) ||
                (building.subtype == 0x2d && read<float>(nativeStorage, 0x8c) == 0.f)) continue;
        }
        if (showOverflow && read<int>(nativeStorage, 0x90) == 0x11) {
            bool notify = read<Byte>(building.object, 0x1270) != 0;
            if (stockCheckbox(host, game, "Notify if waste storage overflows", &notify)) write<Byte>(building.object, 0x1270, notify);
            showOverflow = false;
        }
        if (handledBigWaste && bigWasteCompartment(nativeStorage)) continue;
        auto storage = readStorage(host, building, nativeStorage, index);
        if (!storage.object || storage.rows.empty()) continue;
        ImGui::PushID(static_cast<int>(index));
        // Internal garbage stands (roles 5 and 6 on ordinary buildings) are rendered with diegetic instruments on Overview.
        const unsigned role = read<unsigned>(nativeStorage, 0x88);
        if (building.type != WasteStand && role - 5U < 2) {
            ImGui::PopID();
            continue;
        }
        auto title = storageName(host, nativeStorage);
        if (title.empty()) title = "Storage";
        std::string fuelCaption, fuelHeader;
        if (stationFuel) {
            const auto& fuel = storage.rows.front();
            char amount[64];
            std::snprintf(amount, sizeof amount, "%.2f / %.2f t", double(fuel.quantity), double(fuel.fullCapacity));
            fuelCaption = fuel.name + "  " + amount;
            fuelHeader = fuelCaption + "###Station fuel";
        }
        const bool treatment = building.type == WaterTreatment || building.type == SewageTreatment;
        const bool startOpen = treatment ? read<unsigned>(nativeStorage, 0x90) <= 6 : firstCompartment;
        const auto initialState = startOpen ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None;
        firstCompartment = false;
        const bool open = ImGui::CollapsingHeader(stationFuel ? fuelHeader.c_str() : title.c_str(), initialState);
        if (stationFuel) review::nameItem(fuelCaption.c_str());
        if (open) {
            char full[32];
            std::snprintf(full, sizeof full, "%.0f%% full", double(storage.fill * 100));
            ImGui::ProgressBar(std::clamp(storage.fill, 0.0f, 1.0f), {-1, 0}, full);
            if (storage.editable && stockCheckbox(host, game, "Limit amount", &storage.limited)) setLimits(storage, storage.limited);
            if (storage.editable) ImGui::SameLine();
            discardAllControl(host, storage, title);
            drawInlineWasteChoices(host, game, building, nativeStorage);
            const bool wasteStorage = read<int>(nativeStorage, 0x90) == 0x11 && (!storage.editable || !storage.limited);
            if (wasteStorage) {
                drawWasteCompositionContent(host, game, storage.cargo, read<float>(nativeStorage, 0x8c), false);
                ImGui::PopID();
                continue;
            }
            const auto& style = ImGui::GetStyle();
            const float gap = style.ItemSpacing.x;
            const float digits = std::max(ImGui::CalcTextSize("100%").x, ImGui::CalcTextSize("88%").x);
            const float adjustWidth = digits + ImGui::CalcTextSize("-+").x + 4.f * style.FramePadding.x + 2.f * gap;
            const char* units = storage.water ? "m³" : "t";
            if (ImGui::BeginTable("Cargo", storage.editable ? 4 : 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
                ImGui::TableSetupColumn("Resource");
                ImGui::TableSetupColumn("On hand");
                if (storage.editable) ImGui::TableSetupColumn("Allocation", ImGuiTableColumnFlags_WidthFixed,
                    std::max(adjustWidth, ImGui::CalcTextSize("Store only").x + 2.f * style.FramePadding.x));
                ImGui::TableSetupColumn("##Discard", ImGuiTableColumnFlags_WidthFixed,
                    ImGui::CalcTextSize("Discard").x + 2.f * style.FramePadding.x);
                ImGui::TableHeadersRow();
                for (std::size_t i = 0; i < storage.rows.size(); ++i) {
                    const auto& row = storage.rows[i];
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::TableNextColumn();
                    const auto icon = live_ui::managedSprite(host, row.icon);
                    if (icon.image) {
                        const float size = ImGui::GetTextLineHeight();
                        ImGui::Image(icon.image, {size, size}, icon.min, icon.max);
                        ImGui::SameLine();
                    }
                    ImGui::TextUnformatted(row.name.c_str());
                    ImGui::TableNextColumn();
                    const float storedShare = storage.limited
                        ? read<float>(storage.limits.first + i * cargoStride, cargoShareOffset) : 1.0f;
                    const float share = std::isfinite(storedShare) ? std::clamp(storedShare, 0.0f, 1.0f) : 1.0f;
                    char amount[64];
                    std::snprintf(amount, sizeof amount, "%.2f / %.2f %s", double(row.quantity), double(share * row.fullCapacity), units);
                    ImGui::TextUnformatted(amount);
                    if (stationFuel) review::nameHoverRegion(amount);
                    if (storage.editable) {
                        ImGui::TableNextColumn();
                        if (storage.limited) {
                            if (ImGui::SmallButton("-")) changeShare(storage, i, -0.05f);
                            ImGui::SameLine();
                            const float left = ImGui::GetCursorPosX();
                            char percent[8];
                            std::snprintf(percent, sizeof percent, "%.0f%%", double(100.0f * share));
                            ImGui::SetCursorPosX(left + digits - ImGui::CalcTextSize(percent).x);
                            ImGui::TextUnformatted(percent);
                            ImGui::SameLine(0.f, 0.f);
                            ImGui::SetCursorPosX(left + digits + gap);
                            if (ImGui::SmallButton("+")) changeShare(storage, i, 0.05f);
                        } else if (ImGui::SmallButton("Store only")) setExclusive(storage, i);
                    }
                    ImGui::TableNextColumn();
                    discardResourceControl(host, storage, row, units);
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
        ImGui::PopID();
    }
}

void showShop(const TsmHost* host, void* game, const Building& building)
{
    const auto customers = span(host, building.object, 0xbd8, sizeof(void*), 65536);
    const float capacity = read<float>(building.object, 0xddc);
    if (customers.valid && std::isfinite(capacity) && capacity >= 0 && capacity < 1e6f) {
        const int served = std::min(static_cast<int>(customers.count), static_cast<int>(capacity));
        const char* customersLabel = building.subtype == 0x22 ? "Guests" : "Shoppers";
        ImGui::Text("%s  %d / %d", customersLabel, served, static_cast<int>(capacity));
        if (const int waiting = static_cast<int>(customers.count) - served; waiting > 0) ImGui::Text("Waiting  %d", waiting);
    }
    constexpr Byte notifyGuard[]{0x41, 0x88, 0x87, 0x6d, 0x12, 0x00, 0x00};
    if (bytesAt(host, 0x75e56c, notifyGuard) && writable(building.object + 0x126d, 1)) {
        bool notify = read<Byte>(building.object, 0x126d) != 0;
        if (stockCheckbox(host, game, "Notify if goods are missing", &notify)) write<Byte>(building.object, 0x126d, notify);
    }
}

std::string buildingName(const TsmHost* host, void* game, const void* object)
{
    constexpr Byte signature[]{0x40, 0x55, 0x41, 0x56, 0x41, 0x57, 0xb8, 0x60, 0x10, 0, 0};
    if (!bytesAt(host, buildingNameRva, signature)) return {};
    using Format = void (*)(void*, const void*, int, bool, bool);
    reinterpret_cast<Format>(host->exeBase + buildingNameRva)(game, object, 256, true, false);
    return utf8(host, reinterpret_cast<const wchar_t*>(static_cast<Byte*>(game) + 0x1185c));
}

void showCargoConnections(const TsmHost* host, void* game, const Building& building)
{
    constexpr Byte signature[]{0x48, 0x8b, 0xc4, 0x4c, 0x89, 0x40, 0x18, 0x48, 0x89, 0x50, 0x10};
    if (!bytesAt(host, 0x4485f0, signature)) return;
    using Query = void (*)(void*, const void*, const void*, float, bool, bool, bool);
    reinterpret_cast<Query>(host->exeBase + 0x4485f0)(game, building.object, nullptr, 0.f, false, false, false);
    const auto connections = span(host, game, 0x14560, 0x68, 65536);
    const auto open = openWindow(host);
    bool hasStorage = false;
    const void* selected = nullptr;
    for (std::size_t i = 0; i < connections.count; ++i) {
        const auto* row = connections.first + i * 0x68;
        const auto* target = read<const Byte*>(row, 0x30);
        if (!target || target == building.object || !host->readablePtr(target, 0x320)) continue;
        const auto* definition = read<const void*>(target, 0x318);
        if (!definition || !host->readablePtr(definition, 0x36c) || read<int>(definition, 0x368) == CargoStation) continue;
        const auto resources = span(host, row, 0, sizeof(void*), 1024);
        const auto stores = span(host, row, 0x38, sizeof(void*), 128);
        unsigned liquidTransport = 0;
        for (std::size_t j = 0; j < stores.count; ++j) {
            const auto* store = read<const Byte*>(stores.first, j * sizeof(void*));
            if (!store || !host->readablePtr(store, 0x94)) continue;
            const auto transport = read<unsigned>(store, 0x90);
            if (transport - 0xfu >= 2) continue;
            liquidTransport = transport;
            break;
        }
        const void* liquid = nullptr;
        const void* hiddenComponent = nullptr;
        float mixture = 0.f;
        bool imperial = false;
        if (liquidTransport) {
            liquid = read<const void*>(game, liquidTransport == 0xf ? 0xc428 : 0xc430);
            hiddenComponent = read<const void*>(game, liquidTransport == 0xf ? 0xc430 : 0xc428);
            for (std::size_t j = 0; j < resources.count; ++j) {
                const auto* entry = read<const Byte*>(resources.first, j * sizeof(void*));
                if (!entry || !host->readablePtr(entry, cargoStride) || read<const void*>(entry, 0) != hiddenComponent) continue;
                const auto amount = read<float>(entry, 8);
                if (std::isfinite(amount) && amount >= 0.f) mixture += amount;
            }
            using ReadInt = int (*)(const void*, const char*);
            const auto setting = read<ReadInt>(host->exeBase, 0x8b10c8);
            imperial = setting && setting(host->exeBase + 0xa07fd0, "UNITS_METRIC_IMPERIAL");
        }
        if (!hasStorage) ImGui::SeparatorText("Connected storage");
        hasStorage = true;
        const auto name = buildingName(host, game, target);
        ImGui::PushID(target);
        if (objectListName(buildingListIcon(host, game, definition), name.c_str())) selected = target;
        review::nameItem(name.c_str());
        if (resources.count && ImGui::BeginTable("Available cargo", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
            ImGui::TableSetupColumn("Resource", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Available", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("9999.99 m³").x);
            for (std::size_t j = 0; j < resources.count; ++j) {
                const auto* entry = read<const Byte*>(resources.first, j * sizeof(void*));
                if (!entry || !host->readablePtr(entry, cargoStride)) continue;
                const auto* resource = read<const Byte*>(entry, 0);
                const float amount = read<float>(entry, 8);
                if (!resource || resource == hiddenComponent || !host->readablePtr(resource, 0x54) ||
                    !std::isfinite(amount) || amount < 0.f) continue;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const auto icon = managedSprite(host, read<const void*>(resource, 0x48));
                if (icon.image) {
                    const float size = ImGui::GetTextLineHeight();
                    ImGui::Image(icon.image, {size, size}, icon.min, icon.max);
                    ImGui::SameLine();
                }
                const auto label = cargoName(host, resource);
                ImGui::TextUnformatted(label.c_str());
                ImGui::TableNextColumn();
                char quantity[48];
                const bool volume = resource == liquid;
                const float available = volume ? (amount + mixture) * (imperial ? 264.17206f : 1.f) : amount;
                std::snprintf(quantity, sizeof quantity, "%.2f %s", double(available), volume ? (imperial ? "gal" : "m³") : "t");
                if (available > 0.f) ImGui::TextUnformatted(quantity);
                else ImGui::TextDisabled("%s", quantity);
                review::nameHoverRegion((label + " " + quantity).c_str());
            }
            ImGui::EndTable();
        }
        ImGui::PopID();
    }
    if (selected && open) open(game, 2, selected, 0, 0, 0, 0, nullptr, building.window);
}

constexpr Byte vehicleNameGuard[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10};
using VehicleName = const wchar_t* (*)(void*, const void*, int);

constexpr std::size_t trainParent = 0x398, trainCars = 0x3a0, trainSection = 0x4c0, trainMode = 0x182c;
constexpr std::size_t railLength = 0x7aa4, fixedSections = 0x7c58, depotLength = 0xbf4;
constexpr std::size_t depotDragRva = 0x9e0ba8;
constexpr const char* depotPayload = "RAIL_DEPOT_VEHICLE";

struct RailCar {
    const Byte* vehicle = nullptr;
    const Byte* definition = nullptr;
};

struct Consist {
    RailCar lead;
    std::vector<RailCar> cars;
};

RailCar railCar(const TsmHost* host, const void* vehicle)
{
    const auto* bytes = static_cast<const Byte*>(vehicle);
    if (!bytes || !host->readablePtr(bytes, trainMode + sizeof(int))) return {};
    const auto* definition = read<const Byte*>(bytes, 0x1748);
    return definition && host->readablePtr(definition, 0x9718) ? RailCar{bytes, definition} : RailCar{};
}

bool inConsist(const Consist& train, const void* car)
{
    return train.lead.vehicle == car ||
        std::any_of(train.cars.begin(), train.cars.end(), [car](auto member) { return member.vehicle == car; });
}

RailCar draggableCar(const Consist& train, RailCar car, int index)
{
    const int section = read<int>(car.vehicle, trainSection);
    if (section <= 0 || index < 0 || section > index + 1) return car;
    return section == index + 1 ? train.lead : train.cars[index - section];
}

bool mayCarryVehicles(const TsmHost* host, const Consist& train)
{
    const auto* workers = read<const void*>(host->exeBase, 0xa2b288);
    const auto carriesWorkers = [&](RailCar car) {
        const auto cargo = span(host, car.vehicle, 0x3b8, 0x10, 4096);
        return cargo.count && read<const void*>(cargo.first, 0) == workers;
    };
    if (carriesWorkers(train.lead)) return false;
    for (const auto& car : train.cars)
        if (read<int>(car.vehicle, trainMode) == 0 && carriesWorkers(car)) return false;
    const auto flags = span(host, train.lead.definition, 0x9708, sizeof(int), 4096);
    for (std::size_t i = 0; i < flags.count; ++i)
        if (read<int>(flags.first, i * sizeof(int)) == 0x18) return false;
    return flags.valid;
}

enum class DepotAction { None, Couple, Insert, Carry, Detach };
struct DepotMove {
    DepotAction action = DepotAction::None;
    const void* source = nullptr;
    const void* target = nullptr;
    const void* before = nullptr;
};

enum DepotResult { Changed = -1, TooLong = 6, CannotCarry = 11, Unavailable = 12 };

bool depotActionsAvailable(const TsmHost* host)
{
    constexpr Byte couple[]{0x44, 0x89, 0x4c, 0x24, 0x20, 0x4c, 0x89, 0x44, 0x24, 0x18};
    constexpr Byte detach[]{0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4c, 0x24, 0x08};
    constexpr Byte carry[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0xb8, 0x02, 0, 0, 0x48, 0x8b, 0xc4};
    constexpr Byte length[]{0x48, 0x8b, 0x81, 0x48, 0x17, 0, 0, 0x4c, 0x8b, 0xc1};
    return bytesAt(host, 0x420960, couple) && bytesAt(host, 0x421280, detach) &&
           bytesAt(host, 0x4218b0, carry) && bytesAt(host, 0x68cb80, length);
}

int moveDepotVehicle(const TsmHost* host, void* game, const Building& building, const DepotMove& move)
{
    if (!depotActionsAvailable(host)) return Unavailable;
    const auto source = railCar(host, move.source);
    if (!source.vehicle || read<const void*>(source.vehicle, 0x4f0) != building.object) return Unavailable;
    const auto* parent = read<const void*>(source.vehicle, trainParent);
    if (parent && !railCar(host, parent).vehicle) return Unavailable;
    const auto attached = parent ? span(host, parent, trainCars, sizeof(void*), 4096) : Span{};
    const auto fixed = span(host, source.definition, fixedSections, 0x110, 512);
    if (!fixed.valid || read<int>(source.vehicle, trainSection) > 0) return Unavailable;
    if (parent) {
        const auto last = attached.count ? attached.first + attached.count * sizeof(void*) : nullptr;
        auto* entry = attached.first;
        for (; entry != last && read<const void*>(entry, 0) != source.vehicle; entry += sizeof(void*)) {}
        if (!last || entry == last ||
            (read<int>(source.vehicle, trainSection) == 0 &&
             fixed.count >= static_cast<std::size_t>(last - entry) / sizeof(void*))) return Unavailable;
    }

    const auto detach = reinterpret_cast<void (*)(void*, const void*)>(host->exeBase + 0x421280);
    if (move.action == DepotAction::Detach) {
        if (!parent) return Unavailable;
        detach(game, source.vehicle);
        return Changed;
    }
    const auto target = railCar(host, move.target);
    if (!target.vehicle || source.vehicle == target.vehicle || read<int>(target.definition, 0x2b8) != 4 ||
        read<const void*>(target.vehicle, trainParent) || read<const void*>(target.vehicle, 0x4f0) != building.object ||
        !host->readablePtr(building.definition, depotLength + sizeof(float))) return Unavailable;
    const auto targetCars = span(host, target.vehicle, trainCars, sizeof(void*), 4096);
    if (!targetCars.valid) return Unavailable;
    const float limit = read<float>(building.definition, depotLength);
    if (!std::isfinite(limit) || limit <= 0.f) return Unavailable;

    if (move.action == DepotAction::Carry) {
        auto* drag = host->exeBase + depotDragRva;
        if (parent == target.vehicle || !writable(drag, sizeof(void*)) || read<const void*>(drag, 0))
            return CannotCarry;
        Consist train{target, {}};
        for (std::size_t i = 0; i < targetCars.count; ++i) {
            const auto car = railCar(host, read<const void*>(targetCars.first, i * sizeof(void*)));
            if (!car.vehicle) return Unavailable;
            train.cars.push_back(car);
        }
        if (!mayCarryVehicles(host, train)) return CannotCarry;
        const auto length = reinterpret_cast<float (*)(const void*)>(host->exeBase + 0x68cb80);
        if (!(length(source.vehicle) + length(target.vehicle) <= limit)) return TooLong;
        detach(game, source.vehicle);
        // The shipping routine takes the source from the stock drag slot.
        write<const void*>(drag, 0, source.vehicle);
        reinterpret_cast<void (*)(void*, const void*, unsigned)>(host->exeBase + 0x4218b0)(game, target.vehicle, 0);
        write<const void*>(drag, 0, nullptr);
        return Changed;
    }

    // The coupling path uses unadjusted lengths and requires strict clearance.
    // For a same-train reorder its original length already includes the moving group.
    float length = read<float>(target.definition, railLength);
    for (std::size_t i = 0; i < targetCars.count; ++i) {
        const auto car = railCar(host, read<const void*>(targetCars.first, i * sizeof(void*)));
        if (!car.vehicle) return Unavailable;
        length += read<float>(car.definition, railLength);
    }
    if (parent != target.vehicle) {
        length += read<float>(source.definition, railLength);
        if (read<int>(source.vehicle, trainSection) == 0) {
            for (std::size_t i = 0; i < fixed.count; ++i) {
                const auto* definition = read<const Byte*>(fixed.first, i * 0x110 + 0x100);
                if (!host->readablePtr(definition, railLength + sizeof(float))) return Unavailable;
                length += read<float>(definition, railLength);
            }
        }
    }
    if (!(length < limit)) return TooLong;

    detach(game, source.vehicle);
    int before = -1;
    const auto remaining = span(host, target.vehicle, trainCars, sizeof(void*), 4096);
    for (std::size_t i = 0; i < remaining.count; ++i)
        if (read<const void*>(remaining.first, i * sizeof(void*)) == move.before) before = static_cast<int>(i);
    int error = Unavailable;
    if (reinterpret_cast<bool (*)(void*, const void*, const void*, int, bool, bool, int*)>(
            host->exeBase + 0x420960)(game, target.vehicle, source.vehicle, before, true, false, &error))
        return Changed;
    return error;
}

int couplingNoticeLocale(int result)
{
    switch (result) {
    case 5: return 0x741;
    case 7: return 0x742;
    case 8: case 10: return 0x743;
    case 9: return 0x744;
    default: return 0;
    }
}

std::string depotNotice(const TsmHost* host, int result)
{
    if (const int locale = couplingNoticeLocale(result)) return translate(host, locale);
    switch (result) {
    case TooLong: return translate(host, 0x6ef);
    case 4: return "This vehicle's attached cars prevent coupling it as part of this consist.";
    case CannotCarry: return "This train cannot carry the selected vehicle for transport.";
    case Unavailable: return "This depot action is unavailable.";
    default: return "These vehicles cannot be coupled.";
    }
}

struct DepotPayload { const void* depot; const void* vehicle; };

void depotDropTarget(const Building& building, DepotMove& move, DepotAction action,
                     const void* target = nullptr, const void* before = nullptr)
{
    if (!ImGui::BeginDragDropTarget()) return;
    if (const auto* payload = ImGui::AcceptDragDropPayload(depotPayload)) {
        if (payload->DataSize == sizeof(DepotPayload)) {
            const auto& dragged = *static_cast<const DepotPayload*>(payload->Data);
            if (dragged.depot == building.object && dragged.vehicle != before && dragged.vehicle != target)
                move = {action, dragged.vehicle, target, before};
        }
    }
    ImGui::EndDragDropTarget();
}

void showRailDepot(const TsmHost* host, void* game, const Building& building, const Span& vehicles)
{
    if (!bytesAt(host, vehicleNameRva, vehicleNameGuard)) return;
    const auto name = reinterpret_cast<VehicleName>(host->exeBase + vehicleNameRva);
    const auto labelOf = [&](RailCar car) {
        auto label = utf8(host, name(game, car.vehicle, 256));
        return label.empty() ? std::string("Rail vehicle") : label;
    };
    std::vector<Consist> trains;
    std::vector<RailCar> loose;
    for (std::size_t i = 0; i < vehicles.count; ++i) {
        const auto car = railCar(host, read<const void*>(vehicles.first, i * sizeof(void*)));
        if (!car.vehicle || read<const void*>(car.vehicle, 0x4f0) != building.object ||
            read<const void*>(car.vehicle, trainParent)) continue;
        const int type = read<int>(car.definition, 0x2b8);
        if (type == 3) loose.push_back(car);
        if (type != 4) continue;
        auto& train = trains.emplace_back(Consist{car, {}});
        const auto list = span(host, car.vehicle, trainCars, sizeof(void*), 4096);
        for (std::size_t j = 0; j < list.count; ++j) {
            auto member = railCar(host, read<const void*>(list.first, j * sizeof(void*)));
            if (member.vehicle) train.cars.push_back(member);
        }
    }

    ImGui::SeparatorText("Train consists");
    if (host->readablePtr(building.definition, depotLength + sizeof(float)))
        ImGui::TextDisabled("Depot limit  %.1f m", double(read<float>(building.definition, depotLength)));
    if (trains.empty() && loose.empty()) {
        ImGui::TextDisabled("No rail vehicles parked here");
        return;
    }
    auto* state = ImGui::GetStateStorage();
    const auto selectionId = ImGui::GetID("Depot selection"), moveId = ImGui::GetID("Depot move");
    const auto resultId = ImGui::GetID("Depot result");
    const bool actions = depotActionsAvailable(host);
    auto* selected = state->GetVoidPtr(selectionId);
    if (selected && std::none_of(trains.begin(), trains.end(), [&](const auto& t) { return inConsist(t, selected); }) &&
        std::none_of(loose.begin(), loose.end(), [&](auto car) { return car.vehicle == selected; })) {
        selected = nullptr;
        state->SetVoidPtr(selectionId, nullptr);
        state->SetBool(moveId, false);
    }
    const bool moving = selected && state->GetBool(moveId);
    const auto open = openWindow(host);
    DepotMove move{};
    const float rowHeight = ImGui::GetTextLineHeight() * 2.f;
    const auto drawCar = [&](const Consist* train, RailCar car, int index) {
        const RailCar unit = train ? draggableCar(*train, car, index) : car;
        const auto label = labelOf(car);
        const char* transported = read<int>(car.vehicle, trainMode) == -3 ? "Cargo" : nullptr;
        const void* before = train && index < 0 && !train->cars.empty() ? train->cars.front().vehicle :
            index < 0 ? nullptr : unit.vehicle;
        ImGui::PushID(car.vehicle);
        const int variant = read<int>(car.vehicle, 0x1738);
        auto icon = vehicleListIcon(host, car.definition, variant, true);
        const bool side = icon.image != ImTextureID{};
        if (!side) icon = vehicleListIcon(host, car.definition, variant);
        if (!icon.image && variant) icon = vehicleListIcon(host, car.definition);
        const float width = side ? rowHeight * 1.65f : rowHeight;
        if (ImGui::Selectable("##rail car", selected == unit.vehicle,
                              ImGuiSelectableFlags_AllowDoubleClick, {width, rowHeight})) {
            const bool doubleClick = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
            if (doubleClick && open && (train || read<int>(car.definition, 0x2b8) == 4)) {
                const auto* vehicle = train ? train->lead.vehicle : car.vehicle;
                open(game, 2, vehicle, 1, 0, 0, 0, nullptr, building.window);
            } else if (moving && train && selected != unit.vehicle) {
                move = {DepotAction::Insert, selected, train->lead.vehicle, before};
            } else {
                state->SetVoidPtr(selectionId, const_cast<Byte*>(unit.vehicle));
                state->SetBool(moveId, false);
                state->SetInt(resultId, 0);
            }
        }
        const bool fixedSection = unit.vehicle != car.vehicle;
        if (fixedSection)
            review::nameItem(("Fixed section " + std::to_string(read<int>(car.vehicle, trainSection) + 1) +
                              " · " + label).c_str());
        else
            review::nameItem(label.c_str());
        const auto min = ImGui::GetItemRectMin();
        const auto max = ImGui::GetItemRectMax();
        if (icon.image) drawSpriteOverlay(icon, min, max);
        else ImGui::GetWindowDrawList()->AddText({min.x + 3.f, min.y + 3.f},
                                                 ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
        if (transported) {
            ImGui::GetWindowDrawList()->AddText({min.x + 3.f, max.y - ImGui::GetTextLineHeight()},
                                                 ImGui::GetColorU32(ImGuiCol_Text), transported);
            review::nameHoverRegion(("Transported " + label).c_str());
        }
        if (fixedSection && live_ui::beginItemTooltip()) {
            ImGui::TextUnformatted(label.c_str());
            ImGui::Text("Fixed section of %s%s", labelOf(unit).c_str(), transported ? " (transported)" : "");
            ImGui::EndTooltip();
        } else if (!fixedSection) {
            live_ui::itemTooltip("%s%s", label.c_str(), transported ? " (transported)" : "");
        }
        if (actions && ImGui::BeginDragDropSource()) {
            const DepotPayload payload{building.object, unit.vehicle};
            ImGui::SetDragDropPayload(depotPayload, &payload, sizeof payload);
            ImGui::TextUnformatted(labelOf(unit).c_str());
            ImGui::EndDragDropSource();
        }
        if (train) depotDropTarget(building, move, DepotAction::Insert, train->lead.vehicle, before);
        ImGui::PopID();
    };

    if (selected && actions) {
        ImGui::TextUnformatted(labelOf(railCar(host, selected)).c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(moving ? "Cancel move" : "Move selected")) {
            state->SetBool(moveId, !moving);
            state->SetInt(resultId, 0);
        }
        if (read<const void*>(selected, trainParent)) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Uncouple selected")) move = {DepotAction::Detach, selected};
        }
    } else if (actions) ImGui::TextDisabled("Select or drag a rail vehicle");
    if (moving) ImGui::TextDisabled("Choose a car, an end of train, or a transport slot");
    const int result = state->GetInt(resultId);
    if (result > 0) {
        const auto notice = depotNotice(host, result);
        ImGui::PushTextWrapPos(0.f);
        ImGui::TextColored({0.77f, 0.19f, 0.13f, 1.f}, "%s", notice.c_str());
        ImGui::PopTextWrapPos();
        review::nameHoverRegion(notice.c_str());
    }

    const float scrollRow = rowHeight + ImGui::GetStyle().ScrollbarSize + 2.f * ImGui::GetStyle().FramePadding.y;
    ImGui::TextUnformatted("Loose wagons");
    if (actions) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Uncouple here") && moving && read<const void*>(selected, trainParent))
            move = {DepotAction::Detach, selected};
        depotDropTarget(building, move, DepotAction::Detach);
    }
    if (!loose.empty()) {
        if (ImGui::BeginChild("Wagons", {0.f, scrollRow}, 0, ImGuiWindowFlags_HorizontalScrollbar)) {
            for (std::size_t i = 0; i < loose.size(); ++i) {
                if (i) ImGui::SameLine();
                drawCar(nullptr, loose[i], -1);
            }
        }
        ImGui::EndChild();
    }
    for (const auto& train : trains) {
        ImGui::PushID(train.lead.vehicle);
        const auto label = labelOf(train.lead);
        const auto length = reinterpret_cast<float (*)(const void*)>(host->exeBase + 0x68cb80);
        if (actions) {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%.1f m", double(length(train.lead.vehicle)));
            ImGui::SameLine();
            if (ImGui::SmallButton("Couple at end") && moving && selected != train.lead.vehicle)
                move = {DepotAction::Couple, selected, train.lead.vehicle};
            review::nameItem(("Couple at end · " + label).c_str());
            depotDropTarget(building, move, DepotAction::Couple, train.lead.vehicle);
            if (mayCarryVehicles(host, train)) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Attach for transport") && moving && !inConsist(train, selected))
                    move = {DepotAction::Carry, selected, train.lead.vehicle};
                review::nameItem(("Attach for transport · " + label).c_str());
                depotDropTarget(building, move, DepotAction::Carry, train.lead.vehicle);
                live_ui::itemTooltip("Carry a vehicle as cargo");
            }
        }
        if (ImGui::BeginChild("Consist", {0.f, scrollRow}, 0, ImGuiWindowFlags_HorizontalScrollbar)) {
            drawCar(&train, train.lead, -1);
            for (std::size_t i = 0; i < train.cars.size(); ++i) {
                ImGui::SameLine();
                drawCar(&train, train.cars[i], static_cast<int>(i));
            }
        }
        ImGui::EndChild();
        ImGui::PopID();
    }
    if (move.action != DepotAction::None) {
        int result = moveDepotVehicle(host, game, building, move);
        const int locale = couplingNoticeLocale(result);
        if (move.action == DepotAction::Insert && open && locale &&
            open(game, 1, move.target, 1, 0, 1, locale, nullptr, building.window))
            result = 0;
        state->SetInt(resultId, result);
        state->SetBool(moveId, false);
    }
}

void showCargoFleet(const TsmHost* host, void* game, const Building& building, Span roster)
{
    if (!roster.count || !bytesAt(host, vehicleNameRva, vehicleNameGuard)) return;
    struct Entry {
        const Byte* vehicle;
        const void* definition;
    };
    std::vector<Entry> stored, visitors;
    const bool includeContainers = static_cast<unsigned>(building.subtype) - 0x2eu < 2;
    for (std::size_t i = 0; i < roster.count; ++i) {
        const auto* vehicle = read<const Byte*>(roster.first, i * sizeof(void*));
        if (!vehicle || !host->readablePtr(vehicle, 0x1830)) continue;
        const auto* definition = read<const void*>(vehicle, 0x1748);
        if (!definition || !host->readablePtr(definition, 0x2bc)) continue;
        const auto type = read<unsigned>(definition, 0x2b8);
        if ((type == 9 && !includeContainers) || (type - 3u < 2 && read<const void*>(vehicle, 0x398))) continue;
        if (read<const Byte*>(vehicle, 0x4f8) == building.object) stored.push_back({vehicle, definition});
        // The stock roster admits a visitor only once its active trip occupies this terminal.
        else if (read<const void*>(vehicle, 0x4e8) && read<const Byte*>(vehicle, 0x4f0) == building.object)
            visitors.push_back({vehicle, definition});
    }

    const auto open = openWindow(host);
    const auto nameVehicle = reinterpret_cast<VehicleName>(host->exeBase + vehicleNameRva);
    auto title = translate(host, 0x7f6);
    if (title.empty()) title = "Stored vehicles";
    title += ": " + std::to_string(stored.size());
    const auto heading = title + "###Stored cargo fleet";
    const bool showStored = ImGui::CollapsingHeader(heading.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
    review::nameItem(title.c_str());
    const auto draw = [&](const char* id, const std::vector<Entry>& rows, bool local) {
        if (rows.empty() || !ImGui::BeginTable(id, 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) return;
        ImGui::TableSetupColumn("Vehicle", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(local ? "Condition" : "Status", ImGuiTableColumnFlags_WidthFixed,
                               ImGui::CalcTextSize("At terminal").x);
        ImGui::TableSetupColumn("##Movement", ImGuiTableColumnFlags_WidthFixed,
                               2 * ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemInnerSpacing.x);
        for (const auto& entry : rows) {
            const auto* vehicle = entry.vehicle;
            ImGui::PushID(vehicle);
            ImGui::TableNextColumn();
            auto label = utf8(host, nameVehicle(game, vehicle, 256));
            if (label.empty()) label = "Vehicle";
            const auto icon = vehicleListIcon(host, entry.definition, read<int>(vehicle, 0x1738));
            if (objectListName(icon, label.c_str()) && open)
                open(game, 2, vehicle, 1, 0, 0, 0, nullptr, building.window);
            review::nameItem(label.c_str());
            live_ui::itemTooltip("%s", label.c_str());
            ImGui::TableNextColumn();
            if (local) {
                const bool newVehicle = read<int>(vehicle, trainMode) >= 1;
                auto condition = translate(host, newVehicle ? 0x10c9 : 0x10ca);
                if (condition.empty()) condition = newVehicle ? "New" : "Used";
                ImGui::TextColored(newVehicle ? ImVec4{.28f, .43f, .20f, 1.f} : ImVec4{.55f, .31f, .14f, 1.f},
                                   "%s", condition.c_str());
                review::nameHoverRegion(condition.c_str());
            } else {
                ImGui::TextUnformatted("At terminal");
                review::nameHoverRegion("At terminal");
            }
            ImGui::TableNextColumn();
            drawVehicleMovementIndicators(host, game, vehicle);
            ImGui::PopID();
        }
        ImGui::EndTable();
    };
    if (showStored) draw("Stored cargo fleet", stored, true);
    if (!visitors.empty()) {
        ImGui::SeparatorText("Visiting vehicles");
        draw("Visiting cargo fleet", visitors, false);
    }
}

void showShipBerths(const TsmHost* host, void* game, const Building& building, Span roster)
{
    const auto heading = translate(host, 0x87f0);
    const auto count = (heading.empty() ? std::string("Ships") : heading) + ": " + std::to_string(roster.count);
    const bool expanded = ImGui::CollapsingHeader((count + "###Ship berths").c_str(), ImGuiTreeNodeFlags_DefaultOpen);
    review::nameItem(count.c_str());
    const int capacity = read<int>(building.definition, 0xa30);
    if (!expanded || capacity <= 0 || !bytesAt(host, vehicleNameRva, vehicleNameGuard)) return;

    std::vector<const Byte*> berthed;
    for (std::size_t i = 0; i < roster.count; ++i) {
        const auto* ship = read<const Byte*>(roster.first, i * sizeof(void*));
        if (!ship || !host->readablePtr(ship, 0x1750)) continue;
        const auto* home = read<const void*>(ship, 0x4f8);
        const auto* current = read<const void*>(ship, 0x4f0);
        const auto* target = read<const void*>(ship, 0x4e8);
        if (home == building.object || (target && current == building.object)) berthed.push_back(ship);
    }

    const auto nameVehicle = reinterpret_cast<VehicleName>(host->exeBase + vehicleNameRva);
    const auto open = openWindow(host);
    const void* selected = nullptr;
    if (ImGui::BeginTable("Ship berths", std::min(capacity, 3),
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame)) {
        for (int i = 0; i < capacity; ++i) {
            ImGui::TableNextColumn();
            if (static_cast<std::size_t>(i) >= berthed.size()) {
                ImGui::TextDisabled("Empty berth");
                review::nameHoverRegion(("Empty berth " + std::to_string(i + 1)).c_str());
                continue;
            }
            const auto* ship = berthed[static_cast<std::size_t>(i)];
            const auto* definition = read<const void*>(ship, 0x1748);
            auto name = utf8(host, nameVehicle(game, ship, 256));
            if (name.empty()) name = "Ship " + std::to_string(i + 1);
            ImGui::PushID(ship);
            if (objectListName(vehicleListIcon(host, definition, read<int>(ship, 0x1738)), name.c_str())) selected = ship;
            review::nameItem(name.c_str());
            live_ui::itemTooltip("%s", name.c_str());
            drawVehicleMovementIndicators(host, game, ship);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (selected && open) open(game, 2, selected, 1, 0, 0, 0, nullptr, building.window);
}

constexpr std::size_t aircraftMarkerSize = 0x20, aircraftStandLimit = 32;
constexpr std::size_t aircraftMarkersOffset = 0xa40, reservationOffset = 0xa58, parkedAircraftOffset = 0xa78;

bool aircraftStand(const Span& markers, std::size_t index)
{
    const unsigned kind = read<unsigned>(markers.first, index * aircraftMarkerSize + 0x1c);
    return kind - 0x1f < 5;
}

Span aircraftMarkers(const TsmHost* host, const void* parking)
{
    if (!host->readablePtr(parking, parkedAircraftOffset)) return {};
    const auto markers = span(host, parking, aircraftMarkersOffset, aircraftMarkerSize, aircraftStandLimit);
    if (!markers.valid || !markers.count ||
        !host->readablePtr(parking, parkedAircraftOffset + markers.count * sizeof(void*))) return {};
    for (std::size_t i = 0; i < markers.count; ++i)
        if (aircraftStand(markers, i)) return markers;
    return {};
}

Span aircraftAttachmentMarkers(const TsmHost* host, const void* parent, const void* child)
{
    if (!host->readablePtr(child, 0xea9) || read<const void*>(child, 0x5b0) != parent ||
        !(read<float>(child, 0x604) >= 1.f) || read<Byte>(child, 0xea8)) return {};
    const auto* definition = read<const void*>(child, 0x318);
    return host->readablePtr(definition, 0x36c) && read<int>(definition, 0x368) == AircraftParking ?
        aircraftMarkers(host, child) : Span{};
}

bool hasAttachedAircraftParking(const TsmHost* host, const Building& building)
{
    const auto children = span(host, building.object, 0x5b8, sizeof(void*), 256);
    for (std::size_t i = 0; i < children.count; ++i) {
        const auto* child = read<const void*>(children.first, i * sizeof(void*));
        if (aircraftAttachmentMarkers(host, building.object, child).valid) return true;
    }
    return false;
}

void showAircraftStandTable(const TsmHost* host, void* game, const Building& building,
                            const void* parking, const Span& markers)
{
    if (!ImGui::BeginTable("Aircraft stands", 3, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg)) return;
    ImGui::TableSetupColumn("Stand", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn("Aircraft", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableHeadersRow();
    const bool actionable = native::frontWindow(game) == building.window;
    for (std::size_t i = 0; i < markers.count; ++i) {
        if (!aircraftStand(markers, i)) continue;
        const auto* vehicle = read<const void*>(parking, parkedAircraftOffset + i * sizeof(void*));
        const bool reserved = read<Byte>(parking, reservationOffset + i) != 0;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("%zu", i + 1);
        ImGui::TableNextColumn();
        ImGui::PushID(static_cast<int>(i));
        const bool linked = drawVehicleLink(host, game, building.window, vehicle, actionable);
        ImGui::TableNextColumn();
        const bool parked = linked && read<const void*>(vehicle, 0x4f0) == parking;
        const char* status = parked ? "Parked" : (reserved || linked) ? "Reserved" : "Empty";
        if (linked) ImGui::TextUnformatted(status);
        else ImGui::TextDisabled("%s", status);
        review::nameHoverRegion((std::string(status) + " stand " + std::to_string(i + 1)).c_str());
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void showAircraftParking(const TsmHost* host, void* game, const Building& building)
{
    const auto markers = aircraftMarkers(host, building.object);
    if (!markers.valid) return;
    const auto roster = span(host, building.object, parkedVehiclesOffset, sizeof(void*), 4096);
    const auto stockLabel = translate(host, 0x87f2);
    if (roster.valid) ImGui::Text("%s  %zu", stockLabel.empty() ? "Aircraft" : stockLabel.c_str(), roster.count);
    showAircraftStandTable(host, game, building, building.object, markers);
}

void showAttachedAircraftParking(const TsmHost* host, void* game, const Building& building)
{
    const auto children = span(host, building.object, 0x5b8, sizeof(void*), 256);
    for (std::size_t i = 0; i < children.count; ++i) {
        const auto* child = read<const void*>(children.first, i * sizeof(void*));
        const auto markers = aircraftAttachmentMarkers(host, building.object, child);
        if (!markers.valid) continue;
        const auto caption = buildingName(host, game, child);
        ImGui::PushID(child);
        ImGui::SeparatorText(caption.empty() ? "Aircraft parking" : caption.c_str());
        if (!caption.empty()) review::nameHoverRegion(caption.c_str());
        showAircraftStandTable(host, game, building, child, markers);
        ImGui::PopID();
    }
}

void showVehicles(const TsmHost* host, void* game, const Building& building)
{
    if (building.type == AircraftParking) {
        showAircraftParking(host, game, building);
        return;
    }
    if (!hasVehicles(building.type)) return;
    const auto vehicles = span(host, building.object, parkedVehiclesOffset, sizeof(void*), 4096);
    if (!vehicles.valid) return;
    if (building.type == RailDepot) {
        showRailDepot(host, game, building, vehicles);
        return;
    }
    if (building.type == ShipDock) {
        showShipBerths(host, game, building, vehicles);
        return;
    }
    if (building.type == CargoStation && building.subtype != 0x20) {
        showCargoFleet(host, game, building, vehicles);
        return;
    }
    if (isDistribution(building.type)) {
        const auto capacity = read<int>(building.definition, 0xa30);
        if (capacity > 0) ImGui::Text("Assigned vehicles  %zu / %d", vehicles.count, capacity);
        else ImGui::Text("Assigned vehicles  %zu", vehicles.count);
    } else ImGui::Text("Vehicles  %zu", vehicles.count);
    const auto flags = isDistribution(building.type) ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None;
    if (!vehicles.count || !ImGui::CollapsingHeader("Vehicle list", flags)) return;
    if (!bytesAt(host, vehicleNameRva, vehicleNameGuard)) return;
    const auto name = reinterpret_cast<VehicleName>(host->exeBase + vehicleNameRva);
    const auto open = openWindow(host);
    const bool office = isDistribution(building.type);
    const bool roadDepot = building.type == RoadDepot;
    const bool showLocation = office || roadDepot;
    if (!ImGui::BeginTable("Fleet status", roadDepot ? 4 : showLocation ? 3 : 2,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) return;
    ImGui::TableSetupColumn("Vehicle", ImGuiTableColumnFlags_WidthStretch);
    if (showLocation) {
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed,
                               ImGui::CalcTextSize(roadDepot ? "Heading to depot" : "At destination").x);
    }
    ImGui::TableSetupColumn("##Movement", ImGuiTableColumnFlags_WidthFixed,
                            2 * ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemInnerSpacing.x);
    if (roadDepot) ImGui::TableSetupColumn("##Departure", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableHeadersRow();
    const bool front = roadDepot && native::frontWindow(game) == building.window;
    const void* launchVehicle = nullptr;
    for (std::size_t i = 0; i < vehicles.count; ++i) {
        const auto* vehicle = read<const void*>(vehicles.first, i * sizeof(void*));
        if (!vehicle || !host->readablePtr(vehicle, 0x1750)) continue;
        const auto* definition = read<const void*>(vehicle, 0x1748);
        if (!definition) continue;
        auto label = utf8(host, name(game, vehicle, 256));
        if (label.empty()) label = "Vehicle " + std::to_string(i + 1);
        ImGui::PushID(vehicle);
        ImGui::TableNextColumn();
        if (objectListName(vehicleListIcon(host, definition), label.c_str()) && open)
            open(game, 2, vehicle, 1, 0, 0, 0, nullptr, building.window);
        review::nameItem(label.c_str());
        live_ui::itemTooltip("%s", label.c_str());
        if (showLocation) {
            ImGui::TableNextColumn();
            const auto* parkedAt = read<const void*>(vehicle, 0x4f0);
            const char* status = parkedAt == building.object ? "At office" : parkedAt ? "At destination" : "En route";
            if (roadDepot) {
                status = parkedAt == building.object ? "In depot" : "Away from depot";
                if (parkedAt != building.object && read<Byte>(vehicle, 0x5fd)) {
                    const auto stops = span(host, vehicle, 0x680, sizeof(void*), 4096);
                    if (stops.count && read<const void*>(stops.first, (stops.count - 1) * sizeof(void*)) == building.object)
                        status = "Heading to depot";
                }
            }
            ImGui::TextDisabled("%s", status);
            review::nameHoverRegion(status);
        }
        ImGui::TableNextColumn();
        drawVehicleMovementIndicators(host, game, vehicle);
        if (roadDepot) {
            ImGui::TableNextColumn();
            if (drawParkedRoadVehicleLaunch(host, game, building.window, vehicle, front)) launchVehicle = vehicle;
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
    if (launchVehicle) launchParkedRoadVehicle(host, game, building.window, launchVehicle);
}

void showCargoContainers(const TsmHost* host, void* game, const Building& building)
{
    const auto fleet = span(host, building.object, parkedVehiclesOffset, sizeof(void*), 4096);
    if (!fleet.count || !bytesAt(host, vehicleNameRva, vehicleNameGuard)) return;
    const auto stores = span(host, building.object, storageOffset, storageStride, 128);
    const auto open = openWindow(host);
    const auto nameVehicle = reinterpret_cast<VehicleName>(host->exeBase + vehicleNameRva);
    constexpr std::size_t visibleLimit = 20;
    struct Container {
        const Byte* vehicle;
        const void* definition;
        Span cargo;
    };
    struct Total {
        const Byte* resource;
        double tonnes;
    };
    const auto eachCargo = [&](Span cargo, const auto& consume) {
        for (std::size_t i = 0; i < cargo.count; ++i) {
            const auto* row = cargo.first + i * cargoStride;
            const auto* resource = read<const Byte*>(row, 0);
            const float quantity = read<float>(row, 8);
            if (resource && host->readablePtr(resource, 0x54) && std::isfinite(quantity) && quantity > 0.f)
                consume(resource, quantity);
        }
    };
    for (std::size_t i = 0; i < stores.count; ++i) {
        const auto* store = stores.first + i * storageStride;
        if (read<int>(store, 0x90) != 10 || (!read<Byte>(game, 9) &&
            (i == read<unsigned>(building.definition, 0xa48) || i == read<unsigned>(building.definition, 0xa4c)))) continue;
        ImGui::PushID(store);
        const auto heading = storageName(host, store);
        if (ImGui::CollapsingHeader(heading.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            std::array<Container, visibleLimit> containers{};
            std::size_t count = 0;
            std::vector<Total> totals;
            for (std::size_t j = 0; j < fleet.count; ++j) {
                const auto* vehicle = read<const Byte*>(fleet.first, j * sizeof(void*));
                if (!vehicle || !host->readablePtr(vehicle, 0x1830)) continue;
                const auto* definition = read<const void*>(vehicle, 0x1748);
                if (!definition || !host->readablePtr(definition, 0x2bc) || read<int>(definition, 0x2b8) != 9) continue;
                const int code = read<int>(vehicle, 0x182c);
                const int slot = code >= 2 ? code - 2 : code < -9 ? -10 - code : -1;
                if (slot != static_cast<int>(i)) continue;
                const auto cargo = span(host, vehicle, 0x3b8, cargoStride, 256);
                if (count < containers.size()) containers[count] = {vehicle, definition, cargo};
                ++count;
                eachCargo(cargo, [&](const Byte* resource, float quantity) {
                    const auto total = std::find_if(totals.begin(), totals.end(),
                        [resource](const Total& entry) { return entry.resource == resource; });
                    if (total == totals.end()) totals.push_back({resource, quantity});
                    else total->tonnes += quantity;
                });
            }
            if (!totals.empty()) {
                const auto contents = translate(host, 0x889);
                ImGui::TextUnformatted(contents.empty() ? "Resources in containers" : contents.c_str());
                for (const auto& total : totals) {
                    objectListIcon(managedSprite(host, read<const void*>(total.resource, 0x48)));
                    const auto name = cargoName(host, total.resource);
                    ImGui::Text("%s  %.2f t", name.c_str(), total.tonnes);
                    review::nameHoverRegion(name.c_str());
                }
            }
            const auto visible = std::min(count, visibleLimit);
            const auto columns = std::clamp(int(ImGui::GetContentRegionAvail().x / (10.f * ImGui::GetFontSize())), 1, 4);
            if (visible && ImGui::BeginTable("Stored containers", std::min(columns, static_cast<int>(visible)),
                                             ImGuiTableFlags_SizingStretchSame)) {
                for (std::size_t j = 0; j < visible; ++j) {
                    const auto& item = containers[j];
                    ImGui::TableNextColumn();
                    ImGui::PushID(item.vehicle);
                    auto label = utf8(host, nameVehicle(game, item.vehicle, 256));
                    if (label.empty()) label = "Container " + std::to_string(j + 1);
                    const auto icon = vehicleListIcon(host, item.definition, read<int>(item.vehicle, 0x1738));
                    if (objectListName(icon, label.c_str()) && open)
                        open(game, 2, item.vehicle, 1, 0, 0, 0, nullptr, building.window);
                    review::nameItem(label.c_str());
                    if (beginItemTooltip()) {
                        ImGui::TextUnformatted(label.c_str());
                        eachCargo(item.cargo, [&](const Byte* resource, float quantity) {
                            ImGui::Text("%s  %.2f t", cargoName(host, resource).c_str(), double(quantity));
                        });
                        ImGui::EndTooltip();
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            if (count > visible) ImGui::TextDisabled("%zu other containers", count - visible);
            if (!count) {
                const auto empty = translate(host, 0x88d);
                ImGui::TextDisabled("%s", empty.empty() ? "No containers stored" : empty.c_str());
            }
        }
        ImGui::PopID();
    }
}

const void* logisticsTool(const TsmHost* host, void* game, const char* key)
{
    constexpr Byte lookupGuard[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10};
    if (!bytesAt(host, 0x03d8d0, lookupGuard)) return nullptr;
    const auto lookup = reinterpret_cast<const void* (*)(void*, const char*)>(host->exeBase + 0x03d8d0);
    return lookup(game, key);
}

void selectLogisticsTool(const TsmHost* host, void* game, const Building& building, const char* key, bool toggle)
{
    constexpr Byte resetGuard[]{0x48, 0x83, 0xec, 0x68, 0x48, 0xc7, 0x44, 0x24, 0x20, 0xfe, 0xff, 0xff, 0xff};
    const auto* tool = logisticsTool(host, game, key);
    if (!tool || !bytesAt(host, 0x21c9c0, resetGuard)) return;
    if (const auto* active = read<const void*>(game, 0xd4c8)) {
        if (toggle && active == tool) write<void*>(game, 0xd4c8, nullptr);
        return;
    }
    write(game, 0xd338, building.object);
    write(game, 0xd340, building.window);
    write<Byte>(game, 0xf650, 0);
    write(game, 0xf660, -1.0f);
    write<void*>(game, 0xf658, nullptr);
    reinterpret_cast<void (*)(void*)>(host->exeBase + 0x21c9c0)(static_cast<Byte*>(game) + 0xf668);
    write(game, 0xf690, read<void*>(game, 0xf688));
    write(game, 0xd4c8, tool);
}

bool destinationThreshold(void* settings, std::size_t offset, const char* label, const char* tooltip, int min, int max)
{
    const auto value = read<float>(settings, offset);
    if (!std::isfinite(value) || value < 0.0f || value > 1.0f) return false;
    int percent = static_cast<int>(std::lround(100.0f * value));
    auto* field = static_cast<Byte*>(settings) + offset;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7);
    ImGui::BeginDisabled(!writable(field, sizeof(float)));
    const bool changed = ImGui::SliderInt("##storage percent", &percent, min, max, label, ImGuiSliderFlags_AlwaysClamp);
    if (changed)
        write(settings, offset, static_cast<float>(percent) / 100.0f);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) live_ui::tooltip("%s", tooltip);
    return changed;
}

using Resources = std::vector<const Byte*>;

void addResource(const TsmHost* host, Resources& resources, const Byte* resource)
{
    if (resource && host->readablePtr(resource, 0x54) && read<int>(resource, 0x44) >= 0 &&
        std::find(resources.begin(), resources.end(), resource) == resources.end()) resources.push_back(resource);
}

Resources destinationResources(const TsmHost* host, void* game, const void* destination)
{
    Resources result;
    constexpr Byte collectGuard[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0xe6, 0x01, 0x00, 0x00};
    constexpr Byte freeGuard[]{0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0xca, 0x48, 0x83, 0xc8, 0xff};
    if (!host->readablePtr(destination, 0xa18) || !bytesAt(host, 0x1b5490, collectGuard) ||
        !bytesAt(host, 0x1a90, freeGuard)) return result;
    std::array<std::uintptr_t, 3> buffer{};
    reinterpret_cast<void (*)(void*, const void*, void*)>(host->exeBase + 0x1b5490)(game, destination, buffer.data());
    const auto resources = span(host, buffer.data(), 0, sizeof(void*), 4096);
    for (std::size_t i = 0; i < resources.count; ++i)
        addResource(host, result, read<const Byte*>(resources.first, i * sizeof(void*)));
    if (buffer[0]) reinterpret_cast<void (*)(void*, std::size_t, std::size_t)>(host->exeBase + 0x1a90)
        (reinterpret_cast<void*>(buffer[0]), (buffer[2] - buffer[0]) / sizeof(void*), sizeof(void*));
    return result;
}

Resources readFilter(const TsmHost* host, const void* direction)
{
    Resources selected;
    const auto entries = span(host, direction, 8, cargoStride, 256);
    for (std::size_t i = 0; i < entries.count; ++i)
        addResource(host, selected, read<const Byte*>(entries.first, i * cargoStride));
    return selected;
}

bool writeFilter(const TsmHost* host, void* direction, const Resources& selected)
{
    constexpr Byte reserveGuard[]{0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0x51, 0x10, 0x4c, 0x8b, 0xc9};
    auto* vector = static_cast<Byte*>(direction) + 8;
    const auto current = span(host, direction, 8, cargoStride, 256);
    if (!current.valid || selected.size() > 256 || !writable(vector, 3 * sizeof(void*)) ||
        !bytesAt(host, 0xc9690, reserveGuard)) return false;
    const auto first = read<std::uintptr_t>(vector, 0);
    const auto capacity = read<std::uintptr_t>(vector, 16);
    if (capacity < first || (capacity - first) % cargoStride ||
        (capacity - first) / cargoStride < current.count || (capacity - first) / cargoStride > 4096) return false;
    std::vector<std::uint64_t> metadata(selected.size());
    for (std::size_t i = 0; i < current.count; ++i) {
        const auto* entry = current.first + i * cargoStride;
        const auto it = std::find(selected.begin(), selected.end(), read<const Byte*>(entry, 0));
        if (it != selected.end()) metadata[it - selected.begin()] = read<std::uint64_t>(entry, 8);
    }
    if (selected.size() > current.count)
        reinterpret_cast<void (*)(void*, std::size_t)>(host->exeBase + 0xc9690)(vector, selected.size() - current.count);
    auto* entries = read<Byte*>(vector, 0);
    if (!selected.empty() && !writable(entries, selected.size() * cargoStride)) return false;
    for (std::size_t i = 0; i < selected.size(); ++i) {
        auto* entry = entries + i * cargoStride;
        write(entry, 0, selected[i]);
        write(entry, 8, metadata[i]);
    }
    write(vector, 8, reinterpret_cast<std::uintptr_t>(entries) + selected.size() * cargoStride);
    return true;
}

void cablewayPercent(const TsmHost* host, Byte* direction, bool load, const std::string& action)
{
    auto label = translate(host, load ? 0x6c4 : 0x6c5);
    if (label.empty()) label = load ? "On this station load" : "On this station unload";
    ImGui::TextUnformatted(label.c_str());
    auto* value = direction + 4;
    const float fraction = read<float>(value, 0);
    if (!std::isfinite(fraction) || fraction < 0.f || fraction > 1.f) return;
    auto* state = ImGui::GetStateStorage();
    const auto draft = ImGui::GetID("Cableway percentage draft");
    ImGui::BeginDisabled(!writable(value, sizeof(float)));
    if (ImGui::SmallButton("−")) {
        const double result = fraction - (fraction < 1.f ? .1 : .0999);
        write(value, 0, result < .05 ? 0.f : static_cast<float>(result));
    }
    review::nameItem(("Decrease " + action).c_str());
    ImGui::SameLine();
    const int percent = static_cast<int>(std::lround(100.f * read<float>(value, 0)));
    if (ImGui::SmallButton((std::to_string(percent) + "%").c_str())) {
        state->SetInt(draft, percent);
        ImGui::OpenPopup("Edit percentage");
    }
    review::nameItem((action + " " + std::to_string(percent) + "%").c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("+")) {
        const double result = fraction + .1;
        write(value, 0, result > .95 ? 1.f : static_cast<float>(result));
    }
    review::nameItem(("Increase " + action).c_str());
    if (ImGui::BeginPopup("Edit percentage")) {
        int percentDraft = state->GetInt(draft, percent);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.f);
        if (ImGui::InputInt("Percentage", &percentDraft, 0)) state->SetInt(draft, percentDraft);
        const bool enter = ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter, false);
        if (ImGui::Button("Apply") || enter) {
            write(value, 0, static_cast<float>(std::clamp(percentDraft, 0, 100)) / 100.f);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::EndDisabled();
}

Resources cablewayResources(const TsmHost* host, void* game, const Building& building, bool ordinary, bool waste)
{
    Resources options;
    const auto* passengers = read<const Byte*>(game, 0xc368);
    if (ordinary) {
        const auto stores = span(host, building.object, storageOffset, storageStride, 128);
        for (std::size_t i = 0; i < stores.count; ++i) {
            const auto entries = span(host, stores.first + i * storageStride, 0, cargoStride, 256);
            for (std::size_t j = 0; j < entries.count; ++j) {
                const auto* resource = read<const Byte*>(entries.first, j * cargoStride);
                if (resource != passengers) addResource(host, options, resource);
            }
        }
    }
    if (waste) {
        const auto ports = span(host, building.object, 0xa10, 0x60, 128);
        for (std::size_t i = 0; i < ports.count; ++i) {
            if (read<int>(ports.first, i * 0x60) != 3) continue;
            const auto resources = span(host, game, 0x12118, sizeof(void*), 512);
            for (std::size_t j = 0; j < resources.count; ++j)
                addResource(host, options, read<const Byte*>(resources.first, j * sizeof(void*)));
            break;
        }
    }
    return options;
}

void cablewayCargoFilter(const TsmHost* host, void* game, Byte* direction, const std::string& action, const Resources& available)
{
    const auto selected = readFilter(host, direction);
    if (available.empty() && selected.empty()) return;
    if (ImGui::SmallButton(selected.empty() ? "All resources" : "Resource filter")) ImGui::OpenPopup("Resources");
    review::nameItem(("Filter " + action).c_str());
    if (!ImGui::BeginPopup("Resources")) return;
    auto options = available;
    for (const auto* resource : selected) addResource(host, options, resource);
    if (ImGui::Selectable("All compatible resources", selected.empty())) writeFilter(host, direction, {});
    const auto exclusiveWaste = [&](const Byte* resource) {
        constexpr std::size_t waste[]{0xc458, 0xc468, 0xc470, 0xc478, 0xc480, 0xc488, 0xc490, 0xc4a0};
        return std::any_of(std::begin(waste), std::end(waste), [&](auto offset) {
            return read<const Byte*>(game, offset) == resource;
        });
    };
    for (const auto* resource : options) {
        ImGui::PushID(resource);
        const auto existing = std::find(selected.begin(), selected.end(), resource);
        const auto label = cargoName(host, resource);
        if (ImGui::Selectable(label.c_str(), selected.empty() || existing != selected.end(), ImGuiSelectableFlags_NoAutoClosePopups)) {
            auto next = selected.empty() ? options : selected;
            if (const auto found = std::find(next.begin(), next.end(), resource); found != next.end()) {
                next.erase(found);
            } else {
                if (exclusiveWaste(resource))
                    next.erase(std::remove_if(next.begin(), next.end(), exclusiveWaste), next.end());
                next.push_back(resource);
            }
            if (next.size() == options.size()) next.clear();
            writeFilter(host, direction, next);
        }
        ImGui::PopID();
    }
    ImGui::EndPopup();
}

void cablewayDirection(const TsmHost* host, void* game, Byte* direction, bool load, bool passengers,
                       const Resources& resources, bool editable)
{
    ImGui::PushID(direction);
    ImGui::BeginDisabled(!editable || !writable(direction, 0x29));
    const auto title = translate(host, load ? 0x6c2 : 0x6c3);
    auto action = passengers ? std::string("Passenger ") : std::string("Cargo ");
    action += load ? "load" : "unload";
    bool enabled = direction[0] != 0;
    if (stockCheckbox(host, game, title.empty() ? (load ? "Load" : "Unload") : title.c_str(), &enabled)) direction[0] = enabled;
    review::nameItem(action.c_str());
    if (enabled) {
        cablewayPercent(host, direction, load, action);
        if (!passengers) {
            cablewayCargoFilter(host, game, direction, action, resources);
            const auto waitLabel = translate(host, load ? 0x6fe : 0x6ff);
            bool wait = direction[0x28] != 0;
            if (stockCheckbox(host, game, waitLabel.empty() ? (load ? "Wait until loaded" : "Wait until unloaded") : waitLabel.c_str(), &wait))
                direction[0x28] = wait;
            review::nameItem((action + " wait").c_str());
        }
    }
    ImGui::EndDisabled();
    ImGui::PopID();
}

bool officeDirection(const TsmHost* host, void* game, Byte* direction, const void* destination,
                     const Resources& fleet, bool load)
{
    ImGui::PushID(direction);
    auto selected = readFilter(host, direction);
    const bool editable = writable(direction, 0x29);
    ImGui::BeginDisabled(!editable);
    bool enabled = direction[0] != 0;
    bool changed = stockCheckbox(host, game, load ? "Load" : "Unload", &enabled);
    if (changed) direction[0] = enabled;
    if (enabled) {
        ImGui::SameLine();
        changed |= destinationThreshold(direction, 4, load ? "> %d%%" : "< %d%%",
            load ? "Load when storage is above this level" : "Unload when storage is below this level",
            load ? 0 : 10, load ? 90 : 100);
        ImGui::SameLine();
        if (ImGui::SmallButton(selected.empty() ? "All resources" : "Resource filter")) ImGui::OpenPopup("Resources");
        if (ImGui::BeginPopup("Resources")) {
            auto* state = ImGui::GetStateStorage();
            const auto filterKey = ImGui::GetID("filter_by_fleet");
            bool filterByFleet = !fleet.empty() && state->GetBool(filterKey, true);
            if (!fleet.empty()) {
                if (stockCheckbox(host, game, "Only for available vehicles", &filterByFleet))
                    state->SetBool(filterKey, filterByFleet);
            }
            if (ImGui::SmallButton("All")) changed |= writeFilter(host, direction, {});
            ImGui::SameLine();
            if (ImGui::SmallButton("Done")) ImGui::CloseCurrentPopup();
            ImGui::Separator();
            auto options = destinationResources(host, game, destination);
            if (filterByFleet && !fleet.empty()) {
                options.erase(std::remove_if(options.begin(), options.end(), [&](const auto* resource) {
                    return std::find(fleet.begin(), fleet.end(), resource) == fleet.end();
                }), options.end());
            }
            for (const auto* resource : selected) addResource(host, options, resource);
            const int cols = options.size() > 6 ? 2 : 1;
            const float iconSz = ImGui::GetTextLineHeight() * 1.15f;
            if (options.empty()) {
                ImGui::TextDisabled("No compatible resources");
            } else if (ImGui::BeginTable("ResourceGrid", cols, ImGuiTableFlags_SizingFixedFit)) {
                for (const auto* resource : options) {
                    ImGui::TableNextColumn();
                    ImGui::PushID(resource);
                    const auto where = std::find(selected.begin(), selected.end(), resource);
                    const bool present = where != selected.end();
                    bool checked = selected.empty() || present;
                    const auto label = cargoName(host, resource);
                    const auto icon = live_ui::managedSprite(host, read<const void*>(resource, 0x48));
                    bool toggled = stockCheckbox(host, game, "##pick", &checked);
                    ImGui::SameLine(0.f, 4.f);
                    if (icon.image) {
                        ImGui::Image(icon.image, {iconSz, iconSz}, icon.min, icon.max);
                        ImGui::SameLine(0.f, 4.f);
                    }
                    if (ImGui::Selectable(label.c_str(), present, ImGuiSelectableFlags_NoAutoClosePopups)) {
                        toggled = true;
                        checked = !present;
                    }
                    if (toggled) {
                        Resources next;
                        if (selected.empty()) {
                            // Switching from "All" to an explicit selection: pick just this resource
                            // if clicked on the label, or deselect just this one if unchecked.
                            if (checked) next.push_back(resource);
                            else {
                                for (const auto* item : options)
                                    if (item != resource) next.push_back(item);
                            }
                        } else if (present) {
                            for (const auto* item : selected)
                                if (item != resource) next.push_back(item);
                        } else {
                            next = selected;
                            next.push_back(resource);
                        }
                        if (next.empty()) {
                            if (writeFilter(host, direction, {})) changed = true;
                        } else if (writeFilter(host, direction, next)) {
                            changed = true;
                        }
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::EndPopup();
        }
        if (!selected.empty()) {
            std::string summary;
            for (const auto* resource : selected) {
                if (!summary.empty()) summary += ", ";
                summary += cargoName(host, resource);
            }
            ImGui::TextWrapped("%s", summary.c_str());
        }
        bool wait = direction[0x28] != 0;
        if (stockCheckbox(host, game, load ? "Wait until loaded" : "Wait until unloaded", &wait)) {
            direction[0x28] = wait;
            changed = true;
        }
    }
    ImGui::EndDisabled();
    ImGui::PopID();
    return changed;
}

void refreshOffice(const Building& building)
{
    if (writable(building.object + 0xd50, 1)) building.object[0xd50] = 1;
    if (writable(building.object + 0xfc0, sizeof(float))) write(building.object, 0xfc0, 3.f);
}

std::vector<const void*> officeWagons(const TsmHost* host, const Building& building)
{
    std::vector<const void*> wagons;
    const auto stores = span(host, building.object, storageOffset, storageStride, 128);
    for (std::size_t i = 0; i < stores.count; ++i) {
        const auto* yard = read<const void*>(stores.first + i * storageStride, 0xc0);
        if (!yard || !host->readablePtr(yard, 0x58)) continue;
        const auto placements = span(host, yard, 0x48, 0x28, 4096);
        for (std::size_t j = 0; j < placements.count; ++j) {
            const auto* vehicle = read<const void*>(placements.first, j * 0x28 + 0x20);
            if (!vehicle || !host->readablePtr(vehicle, 0x1750)) continue;
            const auto* def = read<const void*>(vehicle, 0x1748);
            if (def && host->readablePtr(def, 0x2bc) && read<int>(def, 0x2b8) == 3 &&
                std::find(wagons.begin(), wagons.end(), vehicle) == wagons.end()) wagons.push_back(vehicle);
        }
    }
    return wagons;
}

void showWagons(const TsmHost* host, void* game, const Building& building)
{
    if (building.type != RailDistribution) return;
    const auto wagons = officeWagons(host, building);
    const auto heading = "Wagons (" + std::to_string(wagons.size()) + ")###wagons";
    if (ImGui::CollapsingHeader(heading.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto open = openWindow(host);
        constexpr Byte nameGuard[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10};
        using Name = const wchar_t* (*)(const void*, const void*, int);
        const auto name = bytesAt(host, vehicleNameRva, nameGuard)
            ? reinterpret_cast<Name>(host->exeBase + vehicleNameRva) : nullptr;
        bool anyCargo = false;
        for (const auto* wagon : wagons) {
            const auto* def = read<const void*>(wagon, 0x1748);
            const auto label = name ? utf8(host, name(game, wagon, 256)) : "Wagon";
            ImGui::PushID(wagon);
            if (objectListName(vehicleListIcon(host, def), label.empty() ? "Wagon" : label.c_str()) && open)
                open(game, 2, wagon, 1, 0, 0, 0, nullptr, building.window);
            const auto cargo = span(host, wagon, 0x3b8, cargoStride, 256);
            for (std::size_t i = 0; i < cargo.count; ++i) {
                const auto* row = cargo.first + i * cargoStride;
                const auto* resource = read<const Byte*>(row, 0);
                const float quantity = read<float>(row, 8);
                if (quantity > 0 && std::isfinite(quantity) && resource && host->readablePtr(resource, 0x54)) {
                    ImGui::BulletText("%s  %.2f t", cargoName(host, resource).c_str(), double(quantity));
                    if (!read<const void*>(wagon, 0x398)) anyCargo = true;
                }
            }
            ImGui::PopID();
        }
        if (wagons.empty()) ImGui::TextDisabled("No wagons");
        constexpr Byte discardGuard[]{0x40, 0x57, 0x41, 0x57, 0x48, 0x83, 0xec, 0x38};
        const bool canDiscard = anyCargo && bytesAt(host, 0x6f2f30, discardGuard);
        ImGui::BeginDisabled(!canDiscard);
        if (ImGui::Button("Discard cargo from all wagons")) ImGui::OpenPopup("Discard wagon cargo");
        ImGui::EndDisabled();
        if (ImGui::BeginPopup("Discard wagon cargo")) {
            ImGui::TextUnformatted("Discard cargo from all wagons parked here?");
            if (canDiscard && ImGui::Button("Confirm discard all")) {
                const auto discard = reinterpret_cast<void (*)(const void*, bool)>(host->exeBase + 0x6f2f30);
                for (const auto* wagon : wagons) if (!read<const void*>(wagon, 0x398)) discard(wagon, false);
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
    if (!ImGui::CollapsingHeader("Train settings", ImGuiTreeNodeFlags_DefaultOpen)) return;
    auto minimum = read<int>(building.object, 0xd74);
    auto maximum = read<float>(building.object, 0xd70);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5);
    if (ImGui::InputInt("Minimum wagon count", &minimum) && writable(building.object + 0xd74, sizeof(int)))
        write(building.object, 0xd74, std::max(1, minimum));
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5);
    if (ImGui::InputFloat("Maximum train length (m)", &maximum, 20.f, 0, "%.0f") &&
        std::isfinite(maximum) && writable(building.object + 0xd70, sizeof(float)))
        write(building.object, 0xd70, std::max(20.f, maximum));
}

Resources officeFleetResources(const TsmHost* host, void* game, const Building& building, Span vehicles)
{
    Resources result;
    const auto add = [&](const void* vehicle) {
        if (!vehicle || !host->readablePtr(vehicle, 0x1830)) return;
        const auto* def = read<const void*>(vehicle, 0x1748);
        if (def && host->readablePtr(def, 0x8654) && read<int>(def, 0x8650) == 0x11) {
            // Stock mixed-waste vehicles offer the waste categories rather than a fixed cargo manifest.
            for (std::size_t offset = 0xc458; offset <= 0xc4a8; offset += 8)
                addResource(host, result, read<const Byte*>(game, offset));
        } else {
            const auto cargo = span(host, vehicle, 0x3b8, cargoStride, 256);
            for (std::size_t j = 0; j < cargo.count; ++j)
                addResource(host, result, read<const Byte*>(cargo.first, j * cargoStride));
        }
    };
    for (std::size_t i = 0; i < vehicles.count; ++i) {
        const auto* vehicle = read<const void*>(vehicles.first, i * sizeof(void*));
        if (!vehicle || !host->readablePtr(vehicle, 0x1830)) continue;
        add(vehicle);
        const auto consist = span(host, vehicle, 0x3a0, sizeof(void*), 4096);
        for (std::size_t j = 0; j < consist.count; ++j) add(read<const void*>(consist.first, j * sizeof(void*)));
    }
    if (building.type == RailDistribution) for (const auto* wagon : officeWagons(host, building)) add(wagon);
    return result;
}

bool transferUsesPump(const TsmHost* host, void* game, const void* destination, float minimum)
{
    constexpr Byte signature[]{0x48, 0x8b, 0xc4, 0x4c, 0x89, 0x40, 0x18, 0x48, 0x89, 0x50, 0x10};
    const auto* def = read<const void*>(destination, 0x318);
    if (!def || !host->readablePtr(def, 0x36c) || read<int>(def, 0x368) != CargoStation ||
        !bytesAt(host, 0x4485f0, signature)) return false;
    using Query = void (*)(void*, const void*, const void*, float, bool, bool, bool);
    reinterpret_cast<Query>(host->exeBase + 0x4485f0)(game, destination, nullptr, minimum, true, false, false);
    const auto connected = span(host, game, 0x14560, 0x68, 65536);
    for (std::size_t i = 0; i < connected.count; ++i) {
        const auto* building = read<const void*>(connected.first, i * 0x68 + 0x30);
        if (!building || !host->readablePtr(building, 0x320)) continue;
        const auto* definition = read<const void*>(building, 0x318);
        if (definition && host->readablePtr(definition, 0x36c) && read<int>(definition, 0x368) == 0xb) return true;
    }
    return false;
}

int transferWarnings(const TsmHost* host, void* game, const void* destination, const Byte* settings, bool changed)
{
    const auto* state = ImGui::GetStateStorage();
    const auto nextKey = ImGui::GetID("transfer warning refresh");
    const auto warningKey = ImGui::GetID("transfer warnings");
    const float now = float(ImGui::GetTime());
    if (!changed && state->GetFloat(nextKey) > now) return state->GetInt(warningKey);
    int warning = 0;
    if (settings[0] && read<float>(settings, 4) > 0 && transferUsesPump(host, game, destination, 0.f)) warning |= 1;
    if (settings[0xc8] && transferUsesPump(host, game, destination, .01f)) warning |= 2;
    ImGui::GetStateStorage()->SetFloat(nextKey, now + 1.f);
    ImGui::GetStateStorage()->SetInt(warningKey, warning);
    return warning;
}

void showWasteRoutingWarnings(const TsmHost* host, void* game, Span tasks, Span vehicles, ImVec4 warning)
{
    constexpr unsigned flatbed = 1u << 1, dumper = 1u << 2;
    unsigned load = 0, unload = 0, fleet = 0;
    for (std::size_t i = 0; i < tasks.count; ++i) {
        const auto* task = read<const void*>(tasks.first, i * sizeof(void*));
        if (!task || !host->readablePtr(task, 0x18)) continue;
        const auto* building = read<const void*>(task, 8);
        const auto* settings = read<const Byte*>(task, 0x10);
        if (!building || !host->readablePtr(building, 0x980) || !settings || !host->readablePtr(settings, 0xe0)) continue;
        const auto stores = span(host, building, storageOffset, storageStride, 128);
        unsigned transports = 0;
        for (std::size_t j = 0; j < stores.count; ++j) {
            const auto type = read<unsigned>(stores.first + j * storageStride, 0x90);
            if (type == 1 || type == 2) transports |= 1u << type;
        }
        if (!transports) continue;
        const auto wasteModes = [&](const Byte* direction) {
            if (!direction[0]) return 0u;
            const auto filter = readFilter(host, direction);
            if (filter.empty()) return transports;
            unsigned modes = 0;
            for (const auto* resource : filter) {
                if (resource == read<const Byte*>(game, 0xc480)) modes |= flatbed;
                if (resource == read<const Byte*>(game, 0xc468) || resource == read<const Byte*>(game, 0xc470) ||
                    resource == read<const Byte*>(game, 0xc478)) modes |= dumper;
            }
            return modes & transports;
        };
        load |= wasteModes(settings);
        unload |= wasteModes(settings + 0xc8);
    }
    for (std::size_t i = 0; i < vehicles.count; ++i) {
        const auto* vehicle = read<const void*>(vehicles.first, i * sizeof(void*));
        if (!vehicle || !host->readablePtr(vehicle, 0x1750)) continue;
        const auto* def = read<const void*>(vehicle, 0x1748);
        if (!def || !host->readablePtr(def, 0x8654)) continue;
        const auto cargo = read<unsigned>(def, 0x8650);
        if (cargo == 1 || cargo == 2) fleet |= 1u << cargo;
    }
    const unsigned missing = load & unload & ~fleet;
    if (missing & dumper) ImGui::TextColored(warning, "Waste transfer between aggregate stores needs a dumper");
    if (missing & flatbed) ImGui::TextColored(warning, "Waste transfer between open stores needs a flatbed");
}

void showOfficeTasks(const TsmHost* host, void* game, const Building& building)
{
    if (!isDistribution(building.type)) return;
    const std::size_t maxTasks = building.type == ForkliftGarage ? 10 : 49;
    const auto tasks = span(host, building.object, officeTasksOffset, sizeof(void*), maxTasks);
    if (!tasks.valid) return;
    const auto vehicles = span(host, building.object, parkedVehiclesOffset, sizeof(void*), 4096);
    constexpr Byte fuelGuard[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x7c, 0x24, 0x10};
    constexpr Byte powerGuard[]{0x83, 0xb9, 0xd8, 0x05, 0x00, 0x00, 0x00, 0x0f, 0x84};
    constexpr Byte roadGuard[]{0x48, 0x83, 0xec, 0x08, 0x48, 0x8b, 0x8a, 0x18, 0x03, 0x00, 0x00};
    constexpr Byte signalsGuard[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x4c, 0x8b, 0xca, 0x48, 0x85, 0xd2};
    constexpr Byte electrifiedGuard[]{0x48, 0x8b, 0xc4, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56};
    constexpr Byte maintenanceGuard[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10};
    constexpr ImVec4 warning{.66f, .20f, .06f, 1};
    if (!vehicles.count) ImGui::TextDisabled("Assign vehicles to run deliveries.");
    if (!tasks.count) ImGui::TextDisabled("No destinations assigned.");
    for (std::size_t i = 0; i < vehicles.count; ++i) {
        const auto* vehicle = read<const void*>(vehicles.first, i * sizeof(void*));
        if (vehicle && host->readablePtr(vehicle, 0x528) &&
            (read<const void*>(vehicle, 0x518) || read<const void*>(vehicle, 0x520))) {
            ImGui::TextColored(warning, "Some vehicles cannot find a route to their destination");
            break;
        }
    }
    if (officeFlag(host, game, building, 0x1d4fc0, fuelGuard)) ImGui::TextColored(warning, "Some vehicles are without fuel");
    if (officeFlag(host, game, building, 0x1d5130, powerGuard)) ImGui::TextColored(warning, "Building is without power");
    else if (officeFlag(host, game, building, 0x1d4ea0, roadGuard)) ImGui::TextColored(warning, "Emergency vehicles need a road connection");
    wchar_t maintenance[1024]{};
    if (bytesAt(host, 0x7a7e30, maintenanceGuard) &&
        reinterpret_cast<bool (*)(void*, const void*, wchar_t*)>(host->exeBase + 0x7a7e30)(game, building.object, maintenance)) {
        auto text = utf8(host, maintenance);
        if (!text.empty()) ImGui::TextColored(warning, "%s", text.c_str());
    }
    if (building.type == RailDistribution) {
        if (!officeFlag(host, game, building, 0x1f9c80, signalsGuard, true))
            ImGui::TextColored(warning, "Railway needs signals");
        for (std::size_t i = 0; i < vehicles.count; ++i) {
            const auto* vehicle = read<const void*>(vehicles.first, i * sizeof(void*));
            if (!vehicle || !host->readablePtr(vehicle, 0x1750)) continue;
            const auto* def = read<const void*>(vehicle, 0x1748);
            if (def && host->readablePtr(def, 0x86d8) && read<int>(def, 0x2b8) == 4 && read<float>(def, 0x86d4) <= 0) {
                if (officeFlag(host, game, building, 0x4468d0, electrifiedGuard))
                    ImGui::TextColored(warning, "Electric locomotives need electrified rail");
                break;
            }
        }
    } else showWasteRoutingWarnings(host, game, tasks, vehicles, warning);
    ImGui::SeparatorText("Destinations");
    ImGui::Text("%zu / %zu assigned", tasks.count, maxTasks);
    ImGui::SameLine();
    ImGui::BeginDisabled(tasks.count >= maxTasks);
    if (ImGui::SmallButton("Add destination on map")) selectLogisticsTool(host, game, building, "building_addstation_dist");
    ImGui::EndDisabled();

    constexpr Byte clearGuard[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x9f, 0, 0, 0};
    constexpr Byte sendCheckGuard[]{0x40, 0x57, 0x48, 0x83, 0xec, 0x40, 0x48, 0xc7, 0x44, 0x24, 0x20};
    constexpr Byte sendGuard[]{0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x7c, 0x24, 0x20};
    ImGui::BeginDisabled(!tasks.count);
    if (ImGui::SmallButton("Copy tasks on map")) selectLogisticsTool(host, game, building, "building_copy_dist");
    ImGui::SameLine();
    if (ImGui::SmallButton("Remove all")) ImGui::OpenPopup("Remove all destinations");
    ImGui::EndDisabled();
    if (ImGui::BeginPopup("Remove all destinations")) {
        ImGui::Text("Remove all %zu destination assignments?", tasks.count);
        if (ImGui::Button("Confirm remove all") && bytesAt(host, 0x17b380, clearGuard)) {
            reinterpret_cast<void (*)(void*, void*)>(host->exeBase + 0x17b380)(game, building.object);
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    const bool canDispatch = tasks.count && bytesAt(host, 0x204b10, sendCheckGuard) && bytesAt(host, 0x204da0, sendGuard) &&
        reinterpret_cast<bool (*)(void*, const void*)>(host->exeBase + 0x204b10)(game, building.object);
    ImGui::BeginDisabled(!canDispatch);
    if (ImGui::SmallButton("Dispatch vehicles with cargo"))
        reinterpret_cast<void (*)(void*, void*)>(host->exeBase + 0x204da0)(game, building.object);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !canDispatch)
        tooltip("No vehicles have loaded cargo to unload");

    constexpr Byte focusGuard[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x55, 0x56, 0x57, 0x48, 0x8b, 0xec};
    constexpr Byte removeGuard[]{0x48, 0x85, 0xd2, 0x0f, 0x84, 0x86, 0x00, 0x00, 0x00};
    constexpr Byte unlinkGuard[]{0x4d, 0x85, 0xc0, 0x0f, 0x84, 0xc9, 0x00, 0x00, 0x00};
    const auto open = openWindow(host);
    const auto fleet = officeFleetResources(host, game, building, vehicles);
    const bool canReorder = writable(tasks.first, tasks.count * sizeof(void*));
    std::size_t moveFrom = tasks.count, moveTo = tasks.count;
    int remove = -1;
    const void* removedDestination = nullptr;
    for (std::size_t i = 0; i < tasks.count; ++i) {
        const auto* task = read<const Byte*>(tasks.first, i * sizeof(void*));
        if (!task || !host->readablePtr(task, 0x18)) continue;
        const auto* destination = read<const void*>(task, 8);
        auto* settings = read<Byte*>(task, 0x10);
        if (!destination || !host->readablePtr(destination, 0x320) || !settings || !host->readablePtr(settings, 0xf1)) continue;
        auto label = buildingName(host, game, destination);
        if (label.empty()) label = "Assigned building";
        ImGui::PushID(task);
        const auto icon = buildingListIcon(host, game, read<const void*>(destination, 0x318));
        if (icon.image) {
            const float size = ImGui::GetTextLineHeight();
            ImGui::Image(icon.image, {size, size}, icon.min, icon.max);
            ImGui::SameLine();
        }
        const auto flags = i == 0 ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None;
        if (ImGui::CollapsingHeader((std::to_string(i + 1) + ". " + label + "###destination").c_str(), flags)) {
            if (!task[0]) ImGui::TextColored(warning, "No transport connection to the office");
            if (ImGui::SmallButton("Locate") && bytesAt(host, 0x3f67a0, focusGuard))
                reinterpret_cast<void (*)(void*, const void*, int)>(host->exeBase + 0x3f67a0)(game, destination, 0);
            ImGui::SameLine();
            if (ImGui::SmallButton("Open building") && open)
                open(game, 2, destination, 0, 0, 0, 0, nullptr, building.window);
            ImGui::SameLine();
            if (ImGui::SmallButton("Manage")) ImGui::OpenPopup("Manage destination");
            if (ImGui::BeginPopup("Manage destination")) {
                ImGui::BeginDisabled(i == 0 || !canReorder);
                if (ImGui::Selectable("Move up")) { moveFrom = i; moveTo = i - 1; }
                ImGui::EndDisabled();
                ImGui::BeginDisabled(i + 1 == tasks.count || !canReorder);
                if (ImGui::Selectable("Move down")) { moveFrom = i; moveTo = i + 1; }
                ImGui::EndDisabled();
                if (ImGui::Selectable("Remove assignment")) {
                    remove = static_cast<int>(i);
                    removedDestination = destination;
                }
                ImGui::EndPopup();
            }
            bool changed = officeDirection(host, game, settings, destination, fleet, true);
            changed |= officeDirection(host, game, settings + 0xc8, destination, fleet, false);
            if (changed) refreshOffice(building);
            const int transfer = transferWarnings(host, game, destination, settings, changed);
            if (transfer & 1) ImGui::TextColored(warning, "Set Load to 0%% for this conveyor or pump connection");
            if (transfer & 2) ImGui::TextColored(warning, "Unloading through a conveyor engine or pump is unsupported");
        }
        ImGui::PopID();
    }
    if (moveFrom < tasks.count && moveTo < tasks.count) {
        auto* from = tasks.first + moveFrom * sizeof(void*);
        auto* to = tasks.first + moveTo * sizeof(void*);
        const auto* task = read<const void*>(from, 0);
        write(from, 0, read<const void*>(to, 0));
        write(to, 0, task);
        refreshOffice(building);
    }
    if (remove >= 0 && bytesAt(host, 0x17b490, removeGuard) && bytesAt(host, 0x1e2120, unlinkGuard)) {
        reinterpret_cast<void (*)(void*, void*, const void*)>(host->exeBase + 0x1e2120)(game, building.object, removedDestination);
        reinterpret_cast<void (*)(void*, void*, int)>(host->exeBase + 0x17b490)(game, building.object, remove);
    }
}

} // namespace

bool buildingHasInternalWaste(const TsmHost* host, void* game, const void* window)
{
    const auto building = currentBuilding(host, game, window);
    if (!building.object || building.type == WasteStand || building.type == 0x14) return false;
    const auto stores = span(host, building.object, storageOffset, storageStride, 128);
    for (std::size_t i = 0; i < stores.count; ++i) {
        const auto* store = stores.first + i * storageStride;
        if (read<unsigned>(store, 0x88) - 5U < 2 && read<float>(store, 0x8c) > 0 &&
            span(host, store, 0, cargoStride, 256).count) return true;
    }
    return false;
}

void drawBuildingInternalWaste(const TsmHost* host, void* game, const void* window, float scale)
{
    const auto building = currentBuilding(host, game, window);
    if (!building.object || building.type == WasteStand || building.type == 0x14) return;
    const auto stores = span(host, building.object, storageOffset, storageStride, 128);
    auto title = translate(host, 0x10a8);
    if (title.empty()) title = "Internal garbage container stand";
    bool any = false;
    ImGui::PushID(building.object);
    ImGui::PushID("InternalWaste");
    for (std::size_t i = 0; i < stores.count; ++i) {
        auto* nativeStorage = stores.first + i * storageStride;
        const unsigned role = read<unsigned>(nativeStorage, 0x88);
        if (role - 5U >= 2) continue;
        auto storage = readStorage(host, building, nativeStorage, i);
        if (!storage.object || storage.rows.empty()) continue;
        if (any) ImGui::SameLine();
        ImGui::PushID(static_cast<int>(i));
        drawInternalWasteStand(host, game, storage, nativeStorage, title, scale);
        ImGui::PopID();
        any = true;
    }
    for (std::size_t i = 0; i < stores.count; ++i) {
        auto* nativeStorage = stores.first + i * storageStride;
        if (read<unsigned>(nativeStorage, 0x88) - 5U >= 2) continue;
        ImGui::PushID(static_cast<int>(i));
        drawInlineWasteChoices(host, game, building, nativeStorage);
        ImGui::PopID();
    }
    ImGui::PopID();
    ImGui::PopID();
}

bool buildingHasLogistics(const TsmHost* host, void* game, const void* window)
{
    const auto building = currentBuilding(host, game, window);
    // Customs houses (type 0x14) only hold internal trade-buffer storage; stock (0x751860) shows trade prices instead.
    if (building.object && building.type == 0x14) return false;
    return building.object && (hasLogisticsControls(building.type) || hasResourceStorage(host, building) ||
                               hasAttachedAircraftParking(host, building));
}

BuildingPurchases buildingPurchases(const TsmHost* host, void* game, const void* window)
{
    const auto building = currentBuilding(host, game, window);
    if (!building.object) return {};
    if (building.type == RailConstructionOffice && !read<Byte>(game, 0x1450a)) {
        const bool rubles = railOfficeVehiclePurchaseContext(host, game, building.object, 2);
        const bool dollars = railOfficeVehiclePurchaseContext(host, game, building.object, 1);
        return {mayBuyResources(host, game, building), rubles || dollars, rubles ? 0 : -1, dollars ? 0 : -1};
    }
    if (!read<Byte>(game, 0x1450a)) return {mayBuyResources(host, game, building), canBuyVehicles(building)};
    if (building.type != RoadDepot && building.type != RailDepot && building.type != ShipDock && building.type != AircraftParking) return {};
    const auto notice = [&](unsigned currency) {
        const auto access = vehicleImportAccess(host, game, window, building.object, currency);
        return access == VehicleImportAccess::Available ? 0 : access == VehicleImportAccess::NoConnection ? 0x87f4 : -1;
    };
    const int rubles = notice(2), dollars = notice(1);
    return {false, rubles >= 0 || dollars >= 0, rubles, dollars};
}

void openBuildingPurchase(const TsmHost* host, void* game, const void* window, bool vehicles, bool dollars)
{
    const auto building = currentBuilding(host, game, window);
    if (!building.object) return;
    if (vehicles) purchaseVehicles(host, game, building, dollars ? 1 : 2);
    else purchaseResources(host, game, building, dollars ? 3 : 4);
}

bool resourcePurchaseWindow(const TsmHost* host, const void* game, const void* window)
{
    if (!matchesGame(host, game) || !host->readablePtr(window, 0x6d8) ||
        read<Byte>(window, 0) || read<Byte>(window, 1) || read<Byte>(game, 0x1450a) ||
        read<int>(window, 0x34) || read<int>(window, 0x248) ||
        read<unsigned>(window, 0x23c) - 3u > 1u) return false;
    const auto building = currentBuilding(host, game, read<const void*>(window, 0x6c8));
    if (!building.object || building.object != read<const void*>(window, 0x240) ||
        !mayBuyResources(host, game, building)) return false;
    const auto stores = span(host, building.object, storageOffset, storageStride, 256);
    const auto draft = span(host, game, 0x11fe0, storageStride, 256);
    return stores.valid && stores.count && stores.count == draft.count;
}

bool drawResourcePurchase(const TsmHost* host, void* game, void* window)
{
    if (!resourcePurchaseWindow(host, game, window)) return false;
    const auto building = currentBuilding(host, game, read<const void*>(window, 0x6c8));
    const int currency = read<int>(window, 0x23c);
    const auto* unit = currency == 4 ? "₽" : "$";
    bool automatic = read<int>(window, 0x260) == -1;
    if (ImGui::RadioButton("Manual purchase", !automatic)) automatic = false;
    ImGui::SameLine();
    if (ImGui::RadioButton("Auto-purchase", automatic)) automatic = true;
    write(window, 0x260, automatic ? -1 : 0);
    const std::size_t quantityOffset = automatic ? 0xc : 8;
    using Position = std::array<float, 3>;
    const auto getPosition = read<const Position* (*)(const void*, Position*)>(host->exeBase, 0x8b1858);
    if (!getPosition) return false;
    Position position{};
    const auto* location = getPosition(building.object + 0x320, &position);
    constexpr Byte deliveryCode[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8b, 0xd9, 0x41, 0x83, 0xf8, 0x03};
    if (!location || !bytesAt(host, 0x3183a0, deliveryCode)) return false;
    const float delivery = reinterpret_cast<float (*)(const void*, const Position*, int)>(host->exeBase + 0x3183a0)
        (game, location, currency);
    if (!std::isfinite(delivery) || delivery < 0) return false;
    ImGui::Text("Delivery per tonne  %.2f %s", static_cast<double>(delivery), unit);
    if (automatic) ImGui::TextWrapped("Automatically top up each resource to its target amount.");
    const auto draft = span(host, game, 0x11fe0, storageStride, 256);
    const auto stores = span(host, building.object, storageOffset, storageStride, 256);
    double subtotal = 0, tonnes = 0;
    std::vector<Byte*> edited;
    if (ImGui::BeginChild("Purchase resources", {0, -ImGui::GetFrameHeightWithSpacing() * 3.f})) {
        for (std::size_t i = 0; i < stores.count; ++i) {
            auto* store = stores.first + i * storageStride;
            const auto* staged = draft.first + i * storageStride;
            const int transport = read<int>(store, 0x90);
            if (read<Byte>(store, 0x85) || read<float>(store, 0x8c) < .5f ||
                i == read<unsigned>(building.definition, 0xa48) || i == read<unsigned>(building.definition, 0xa4c) ||
                (transport == 0x11 && !read<Byte>(game, 0xb))) continue;
            const auto storage = readStorage(host, building, store, i);
            const auto amounts = span(host, staged, 0, cargoStride, 256);
            if (storage.water || !storage.object || storage.rows.size() != amounts.count ||
                !writable(amounts.first, amounts.count * cargoStride)) continue;
            float requestedFill = automatic ? 0.f : storage.fill;
            for (std::size_t j = 0; j < amounts.count; ++j) {
                const auto& row = storage.rows[j];
                const auto amount = read<float>(amounts.first + j * cargoStride, quantityOffset);
                if (std::isfinite(amount) && row.fullCapacity > 0) requestedFill += amount / row.fullCapacity;
            }
            ImGui::PushID(static_cast<int>(i));
            ImGui::SeparatorText(storageName(host, store).c_str());
            const auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH;
            if (!ImGui::BeginTable("Purchase amounts", 4, flags)) {
                ImGui::PopID();
                continue;
            }
            const float em = ImGui::GetFontSize();
            ImGui::TableSetupColumn("Resource", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("On hand", ImGuiTableColumnFlags_WidthFixed, 6.f * em);
            ImGui::TableSetupColumn(automatic ? "Target amount" : "Buy amount", ImGuiTableColumnFlags_WidthFixed, 9.f * em);
            ImGui::TableSetupColumn("Price per tonne", ImGuiTableColumnFlags_WidthFixed, 7.f * em);
            ImGui::TableHeadersRow();
            for (std::size_t j = 0; j < amounts.count; ++j) {
                auto* amountRow = amounts.first + j * cargoStride;
                const auto& row = storage.rows[j];
                if (read<const void*>(amountRow, 0) != row.resource || !host->readablePtr(row.resource, 0x60) ||
                    row.fullCapacity <= 0) continue;
                const auto cost = read<float>(row.resource, currency == 4 ? 0x5c : 0x58);
                if (!std::isfinite(cost)) continue;
                float amount = read<float>(amountRow, quantityOffset);
                if (!std::isfinite(amount) || amount < 0) continue;
                const float maximum = std::clamp(row.fullCapacity * (1.f - requestedFill) + amount, 0.f, row.fullCapacity);
                ImGui::PushID(static_cast<int>(j));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                const auto sprite = managedSprite(host, row.icon);
                if (sprite.image) {
                    const float size = ImGui::GetTextLineHeight();
                    ImGui::Image(sprite.image, {size, size}, sprite.min, sprite.max);
                    ImGui::SameLine();
                }
                ImGui::TextUnformatted(row.name.c_str());
                review::nameHoverRegion(row.name.c_str());
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::Text("%.2f t", static_cast<double>(row.quantity));
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::InputFloat("##amount", &amount, .1f, 1.f, "%.2f t") && std::isfinite(amount)) {
                    amount = std::clamp(amount, 0.f, maximum);
                    requestedFill += (amount - read<float>(amountRow, quantityOffset)) / row.fullCapacity;
                    write(amountRow, quantityOffset, amount);
                }
                amount = read<float>(amountRow, quantityOffset);
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::Text("%.2f %s", static_cast<double>(cost), unit);
                tonnes += amount;
                subtotal += static_cast<double>(amount) * cost;
                edited.push_back(amountRow);
                ImGui::PopID();
            }
            ImGui::EndTable();
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    const auto total = subtotal + tonnes * delivery;
    ImGui::Text("Resources  %.2f %s   ·   Total with delivery  %.2f %s", subtotal, unit, total, unit);
    if (ImGui::Button("Clear all")) for (auto* row : edited) write(row, quantityOffset, 0.f);
    ImGui::SameLine();
    const auto balance = read<double>(game, currency == 4 ? 0x5b0 : 0x5a8);
    const bool payable = std::isfinite(total) && total > 0 && total <= balance;
    const bool enabled = !edited.empty() && (automatic || payable);
    ImGui::BeginDisabled(!enabled);
    const bool apply = ImGui::Button(automatic ? "Apply auto-purchase plan" : "Purchase selected resources");
    ImGui::EndDisabled();
    return apply;
}

bool applyResourcePurchase(const TsmHost* host, void* game, void* window)
{
    if (!resourcePurchaseWindow(host, game, window)) return false;
    constexpr Byte manualCode[]{0x40, 0x55, 0x56, 0x57, 0x41, 0x55, 0x41, 0x57};
    constexpr Byte autoCode[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10};
    if (!bytesAt(host, 0x18daf0, manualCode) || !bytesAt(host, 0x18d9f0, autoCode)) return false;
    const auto building = currentBuilding(host, game, read<const void*>(window, 0x6c8));
    const int currency = read<int>(window, 0x23c);
    const bool automatic = read<int>(window, 0x260) == -1;
    constexpr Byte stockTutorialReceipt[]{0xc6, 0x86, 0x09, 0x37, 0x01, 0x00, 0x01};
    const bool tutorialPurchase = automatic && read<int>(game, 0x13230) == 554 &&
        std::memcmp(static_cast<const Byte*>(game) + 0x13400, "BuyAllResources", sizeof "BuyAllResources") == 0 &&
        native::frontWindow(game) == window && read<const void*>(game, 0x133f0) == building.object &&
        bytesAt(host, 0x747f65, stockTutorialReceipt);
    const auto draft = span(host, game, 0x11fe0, storageStride, 256);
    const auto stores = span(host, building.object, storageOffset, storageStride, 256);
    bool any = false;
    for (std::size_t i = 0; i < stores.count; ++i) {
        const auto source = span(host, stores.first + i * storageStride, 0, cargoStride, 256);
        const auto staged = span(host, draft.first + i * storageStride, 0, cargoStride, 256);
        if (!source.valid || !staged.valid || source.count != staged.count) return false;
        for (std::size_t j = 0; j < staged.count; ++j) {
            const auto* row = staged.first + j * cargoStride;
            if (read<const void*>(row, 0) != read<const void*>(source.first + j * cargoStride, 0)) return false;
            const float amount = read<float>(row, automatic ? 0xc : 8);
            if (!std::isfinite(amount) || amount < 0) return false;
            any |= amount > 0;
        }
    }
    if (!automatic && !any) return false;
    using Purchase = void (*)(void*, void*, int);
    reinterpret_cast<Purchase>(host->exeBase + (automatic ? 0x18d9f0 : 0x18daf0))
        (game, building.object, (any || tutorialPurchase) ? currency : 0);
    if (!automatic || tutorialPurchase) write(building.object, 0x9ec, 0);
    // Stock acknowledges the accepted auto-purchase plan after committing it for the lesson's office.
    if (tutorialPurchase && read<int>(game, 0x13494) < 4) write<Byte>(game, 0x13709, 1);
    return true;
}

std::string buildingWasteStandWarnings(const TsmHost* host, void* game, const void* window)
{
    const auto building = currentBuilding(host, game, window);
    if (!building.object || building.type != WasteStand) return {};
    const auto& view = wasteStandView(host, game, building);
    auto text = view.fullWarning ? wasteStandWarningText(host, view.fullWarning) : std::string{};
    if (view.separationWarning) {
        if (!text.empty()) text += '\n';
        text += wasteStandWarningText(host, 0x10f8);
    }
    return text;
}

bool drawBuildingLogistics(const TsmHost* host, void* game, const void* window)
{
    const auto building = currentBuilding(host, game, window);
    if (!building.object) return false;
    ImGui::PushID(building.object);
    if (building.type == WasteStand) {
        drawWasteStand(host, game, building);
        ImGui::PopID();
        return true;
    }
    if (building.type == Shop) showShop(host, game, building);
    purchaseControls(host, game, building);
    const bool cargoStation = building.type == CargoStation && building.subtype != 0x20;
    if (cargoStation) showCargoConnections(host, game, building);
    showVehicles(host, game, building);
    showAttachedAircraftParking(host, game, building);
    if (cargoStation) showCargoContainers(host, game, building);
    showWagons(host, game, building);
    showOfficeTasks(host, game, building);
    const auto fuel = building.type == CargoStation ? stationFuelSlot(host, game, building) : SIZE_MAX;
    if (fuel != SIZE_MAX && read<int>(game, 0x5d8) == 2) storageControls(host, game, building, fuel);
    const bool handledBigWaste = drawBigWasteContainers(host, game, building);
    storageControls(host, game, building, SIZE_MAX, fuel, handledBigWaste);
    ImGui::PopID();
    return true;
}

void beginWasteTutorialFrame(const TsmHost* host, void* game)
{
    if (!matchesGame(host, game) || read<int>(game, 0x13230) < 0) return;
    const auto* condition = static_cast<const Byte*>(game) + 0x13400;
    // Stock consumes the callout after rendering. The replacement rebuilds it with the visible controls each frame.
    if (std::memcmp(condition, "BioWaste", sizeof "BioWaste") == 0 ||
        std::memcmp(condition, "SetForBio", sizeof "SetForBio") == 0)
        write(game, 0x13494, 0);
}

void drawWasteCopyFeedback(const TsmHost* host, void* game)
{
    if (!matchesGame(host, game) || ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) ||
        !(read<float>(game, 0xf640) > 0.f)) return;
    const auto text = utf8(host, reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(game) + 0xd640));
    for (const int key : {0x824, 0x1106}) {
        const auto message = translate(host, key);
        if (!message.empty() && text.find(message) != std::string::npos) {
            if (ImGui::BeginTooltip()) {
                ImGui::TextUnformatted(message.c_str());
                review::nameHoverRegion(message.c_str());
                ImGui::EndTooltip();
            }
            break;
        }
    }
}

void drawPassengerStationFuel(const TsmHost* host, void* game, const void* window)
{
    const auto building = currentBuilding(host, game, window);
    if (!building.object || building.type != PassengerStation || read<int>(game, 0x5d8) != 2) return;
    const auto fuel = stationFuelSlot(host, game, building);
    if (fuel == SIZE_MAX) return;
    ImGui::PushID("Passenger station fuel");
    storageControls(host, game, building, fuel);
    ImGui::PopID();
}

void drawCablewayTransferPolicies(const TsmHost* host, void* game, const void* window, bool editable)
{
    const auto building = currentBuilding(host, game, window);
    if (!building.object || building.type > 1 || building.subtype != 0x20) return;
    constexpr Byte signature[]{0x48, 0x8b, 0xc4, 0x56, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57};
    if (!bytesAt(host, 0x1d8100, signature)) return;
    Byte passengers{}, cargo{}, waste{};
    using CabinTypes = void (*)(void*, const void*, Byte*, Byte*, Byte*);
    reinterpret_cast<CabinTypes>(host->exeBase + 0x1d8100)(game, building.object, &passengers, &cargo, &waste);
    const auto draw = [&](std::size_t offset, const char* heading, bool passenger, const Resources& resources) {
        auto* policy = read<Byte*>(building.object, offset);
        if (!policy || !host->readablePtr(policy, 0xc8 + 0x29)) return;
        ImGui::PushID(policy);
        ImGui::SeparatorText(heading);
        if (ImGui::BeginTable("Cableway transfer policies", 2)) {
            ImGui::TableNextColumn();
            cablewayDirection(host, game, policy, true, passenger, resources, editable);
            ImGui::TableNextColumn();
            cablewayDirection(host, game, policy + 0xc8, false, passenger, resources, editable);
            ImGui::EndTable();
        }
        ImGui::PopID();
    };
    if (passengers) {
        const auto title = translate(host, 0xafe);
        draw(0xcf0, title.empty() ? "Passenger description" : title.c_str(), true, {});
    }
    if (cargo || waste) {
        const auto title = translate(host, 0xafd);
        draw(0xce8, title.empty() ? "Cargo description" : title.c_str(), false,
             cablewayResources(host, game, building, cargo, waste));
    }
}

} // namespace live_ui
