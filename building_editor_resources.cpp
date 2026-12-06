#include "building_editor_resources.h"

#include "native_render.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace live_ui::building_editor_resources {
namespace {

using Byte = unsigned char;
using Address = std::uintptr_t;
using Lookup = const wchar_t* (*)(const void*, int);
using Reserve = void (*)(void*, std::size_t);

constexpr std::size_t ownerRva = 0x9e0360, languageRva = 0x9e15a0, lookupRva = 0x8b1930;
constexpr std::size_t catalogRva = 0xa2b270, reservePointersRva = 0x054b60, reserveFloatsRva = 0x021220;
constexpr std::size_t storageInitRva = 0x0cad70, storageBuildRva = 0x0fbb60, storageFreeRva = 0x124890;
constexpr std::size_t storageCopyRva = 0x0fa780, storageAppendRva = 0x0e3d60, storageEraseRva = 0x0fce90;
constexpr std::size_t storageLabelRva = 0x2bdae0;
constexpr std::size_t resourceStride = 0x380, resourceName = 0x40, resourceClass = 0x44, resourceTexture = 0x48;
constexpr std::size_t buildingTypes = 0x5e0, selectedBuildingType = 0x610;
constexpr std::size_t storeRows = 0x778, storeStride = 0xe0, storeMemberStride = 0x10;
constexpr std::size_t storeFactor = 0x8c, storeClass = 0x90, storeMode = 0x94;
constexpr std::size_t nativeStoreMode = 0x790, visualAreas = 0x208, areaStoreIndex = 0x1ac;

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

template<std::size_t N> bool bytesAt(const TsmHost* host, std::size_t rva, const Byte (&bytes)[N])
{
    return host->exeSize >= rva + N && std::memcmp(host->exeBase + rva, bytes, N) == 0;
}

struct Range {
    Address begin = 0, end = 0, limit = 0;
    std::size_t stride = 1;
    bool valid = false;

    std::size_t count() const { return (end - begin) / stride; }
    Byte* at(std::size_t index) const { return reinterpret_cast<Byte*>(begin + index * stride); }
    bool contains(const void* ptr) const
    {
        const auto address = reinterpret_cast<Address>(ptr);
        return address >= begin && address < end && (address - begin) % stride == 0;
    }
};

Range nativeRange(const TsmHost* host, const void* owner, std::size_t offset, std::size_t stride)
{
    const auto begin = read<Address>(owner, offset);
    const auto end = read<Address>(owner, offset + sizeof(void*));
    const auto limit = read<Address>(owner, offset + 2 * sizeof(void*));
    if (end < begin || limit < end || (end - begin) % stride || (limit - begin) % stride ||
        (!begin && limit) || (limit - begin) / stride > 65536 ||
        (end != begin && !host->readablePtr(reinterpret_cast<const void*>(begin), end - begin))) return {};
    return {begin, end, limit, stride, true};
}

bool current(const TsmHost* host, const void* editor, int type)
{
    if (!host->readablePtr(editor, 0x808) || read<void*>(host->exeBase, ownerRva) != editor) return false;
    const auto data = nativeRange(host, editor, buildingTypes, sizeof(int));
    const auto index = read<unsigned>(editor, selectedBuildingType);
    return data.valid && index < data.count() && read<int>(data.at(index), 0) == type;
}

std::array<char, 256> caption(const TsmHost* host, int id, const char* fallback)
{
    std::array<char, 256> result{};
    const auto lookup = read<Lookup>(host->exeBase, lookupRva);
    const auto* name = lookup ? lookup(host->exeBase + languageRva, id) : nullptr;
    if (host->readablePtr(name, 128 * sizeof(wchar_t))) {
        const auto* end = std::wmemchr(name, L'\0', 128);
        if (end && end != name && WideCharToMultiByte(CP_UTF8, 0, name, int(end - name), result.data(),
                                                     int(result.size()) - 1, nullptr, nullptr)) return result;
    }
    std::snprintf(result.data(), result.size(), "%s", fallback);
    return result;
}

struct ResourceGroup {
    int title;
    const char* fallback;
    const char* add;
    const char* rate;
    std::size_t pointers, amounts, editable;
};

constexpr ResourceGroup consumption{0x5ea, "Consumption of resources", "Add consumption resource", "Consumption rate",
                                    0x648, 0x660, 0x6a9};
constexpr ResourceGroup production{0x5e8, "Production of resources", "Add production resource", "Production rate",
                                   0x678, 0x690, 0x6a8};

struct ResourceRows {
    Range pointers, amounts;

    bool valid() const { return pointers.valid && amounts.valid && pointers.count() == amounts.count(); }
    bool contains(const void* item) const
    {
        for (std::size_t index = 0; index < pointers.count(); ++index)
            if (read<void*>(pointers.at(index), 0) == item) return true;
        return false;
    }
};

ResourceRows rows(const TsmHost* host, const void* editor, const ResourceGroup& group)
{
    return {nativeRange(host, editor, group.pointers, sizeof(void*)), nativeRange(host, editor, group.amounts, sizeof(float))};
}

bool supportsRates(int type)
{
    return type == 6 || type == 7 || type == 9 || type == 0x11 || type == 0x46;
}

bool canAdd(const void* resource)
{
    const int kind = read<int>(resource, resourceClass);
    return kind >= -5 && kind != -4 && kind != -1;
}

bool canEditRate(const void* resource)
{
    const int kind = read<int>(resource, resourceClass);
    return kind >= 0 || kind == -3;
}

void appendResource(const TsmHost* host, void* editor, int type, const ResourceGroup& group, Byte* resource, float rate)
{
    if (!std::isfinite(rate) || !current(host, editor, type) || !read<Byte>(editor, group.editable)) return;
    auto active = rows(host, editor, group);
    if (!active.valid() || active.contains(resource)) return;

    auto* bytes = static_cast<Byte*>(editor);
    if (active.pointers.end == active.pointers.limit)
        reinterpret_cast<Reserve>(host->exeBase + reservePointersRva)(bytes + group.pointers, 1);
    if (active.amounts.end == active.amounts.limit)
        reinterpret_cast<Reserve>(host->exeBase + reserveFloatsRva)(bytes + group.amounts, 1);

    // Both arrays reserve before either count changes so an allocation failure cannot split the pair.
    active = rows(host, editor, group);
    if (!active.valid() || active.pointers.end >= active.pointers.limit || active.amounts.end >= active.amounts.limit ||
        !host->readablePtr(reinterpret_cast<void*>(active.pointers.end), sizeof(void*)) ||
        !host->readablePtr(reinterpret_cast<void*>(active.amounts.end), sizeof(float))) return;
    write(reinterpret_cast<void*>(active.pointers.end), 0, resource);
    write(reinterpret_cast<void*>(active.amounts.end), 0, rate);
    write(editor, group.pointers + sizeof(void*), active.pointers.end + sizeof(void*));
    write(editor, group.amounts + sizeof(void*), active.amounts.end + sizeof(float));
}

void removeResource(void* editor, const ResourceGroup& group, const ResourceRows& active, std::size_t index)
{
    if (index + 1 < active.pointers.count()) {
        const auto remaining = active.pointers.count() - index - 1;
        std::memmove(active.pointers.at(index), active.pointers.at(index + 1), remaining * sizeof(void*));
        std::memmove(active.amounts.at(index), active.amounts.at(index + 1), remaining * sizeof(float));
    }
    write(editor, group.pointers + sizeof(void*), active.pointers.end - sizeof(void*));
    write(editor, group.amounts + sizeof(void*), active.amounts.end - sizeof(float));
}

void resourceIcon(const TsmHost* host, const void* resource)
{
    const auto art = gameSprite(host, resource, resourceTexture);
    if (!art.image) return;
    const float side = ImGui::GetTextLineHeight();
    ImGui::Image(art.image, {side, side}, art.min, art.max);
    ImGui::SameLine();
}

void drawGroup(const TsmHost* host, void* editor, int type, const Range& catalog, const ResourceGroup& group)
{
    const auto active = rows(host, editor, group);
    if (!active.valid()) return;
    const bool editable = supportsRates(type) && read<Byte>(editor, group.editable);
    if (!editable && !active.pointers.count()) return;

    ImGui::PushID(group.title);
    const auto heading = caption(host, group.title, group.fallback);
    ImGui::SeparatorText(heading.data());
    if (editable) {
        const auto add = caption(host, 0x111bf, "Add resource");
        const bool open = ImGui::BeginCombo(group.add, add.data());
        review::nameItem(group.add);
        if (open) {
            for (std::size_t index = 0; index < catalog.count(); ++index) {
                auto* resource = catalog.at(index);
                if (!canAdd(resource) || active.contains(resource)) continue;
                const auto name = caption(host, read<int>(resource, resourceName), "Resource");
                ImGui::PushID(resource);
                resourceIcon(host, resource);
                const bool choose = ImGui::Selectable(name.data());
                review::nameItem(name.data());
                ImGui::PopID();
                if (!choose) continue;
                appendResource(host, editor, type, group, resource, 10.f);
                ImGui::EndCombo();
                ImGui::PopID();
                return;
            }
            ImGui::EndCombo();
        }
    }

    for (std::size_t index = 0; index < active.pointers.count(); ++index) {
        const auto* resource = read<void*>(active.pointers.at(index), 0);
        if (!catalog.contains(resource)) continue;
        const auto name = caption(host, read<int>(resource, resourceName), "Resource");
        ImGui::PushID(resource);
        resourceIcon(host, resource);
        ImGui::TextUnformatted(name.data());
        float rate = read<float>(active.amounts.at(index), 0);
        if (supportsRates(type) && type != 7 && (group.title != production.title || type != 9) && canEditRate(resource)) {
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.f);
            if (ImGui::InputFloat("##t per worker per day", &rate, 0.f, 0.f, "%.4f", ImGuiInputTextFlags_EnterReturnsTrue) &&
                std::isfinite(rate) && current(host, editor, type)) write(active.amounts.at(index), 0, rate);
            review::nameItem(group.rate);
            ImGui::SameLine();
            ImGui::TextDisabled("t/worker/day");
        } else {
            ImGui::SameLine();
            ImGui::TextDisabled("%.4f t/worker/day", double(rate));
        }
        if (editable) {
            if (ImGui::SmallButton("Remove") && current(host, editor, type)) {
                removeResource(editor, group, active, index);
                ImGui::PopID();
                ImGui::PopID();
                return;
            }
            review::nameItem(group.title == consumption.title ? "Remove consumption resource" : "Remove production resource");
        }
        ImGui::PopID();
    }
    if (editable && active.pointers.count()) {
        const auto clear = caption(host, 0x111a4, "Clear all");
        if (ImGui::SmallButton(clear.data()) && current(host, editor, type)) {
            write(editor, group.pointers + sizeof(void*), active.pointers.begin);
            write(editor, group.amounts + sizeof(void*), active.amounts.begin);
        }
        review::nameItem(group.title == consumption.title ? "Clear consumption resources" : "Clear production resources");
    }
    ImGui::PopID();
}

const char* storeUsage(int mode)
{
    switch (mode) {
    case 0: return "Classic";
    case 1: return "Specific";
    case 6: return "Import";
    case 7: return "Export";
    case 8: return "Import special";
    case 9: return "Export special";
    case 10: return "Hotel";
    case 11: return "Fuel";
    default: return "Storage";
    }
}

bool factoryStorage(int type)
{
    return type == 6 || type == 7 || type == 0x11 || type == 0x46;
}

struct StoreEdit {
    int index = -1;
    int mode = 6;
    int category = -1;
    int resource = -1;
    float factor = 10.f;
};

StoreEdit storeEdit;
const void* editingOwner = nullptr;
int editingType = -1;

const ResourceGroup& stockSide(int mode) { return mode == 6 || mode == 8 ? consumption : production; }
bool specialStorage(int mode) { return mode == 8 || mode == 9; }
bool editableStore(int mode) { return mode >= 6 && mode <= 9; }

std::array<char, 256> storageClassName(const TsmHost* host, int mode, int category)
{
    const int id = reinterpret_cast<int (*)(int, int)>(host->exeBase + storageLabelRva)(category, mode);
    return caption(host, id, "Storage type");
}

bool supportedCategory(const Range& catalog, const ResourceRows& resources, int category, bool special, int resource)
{
    if (category < 0 || category >= 14) return false;
    for (std::size_t row = 0; row < resources.pointers.count(); ++row) {
        const auto* entry = read<void*>(resources.pointers.at(row), 0);
        if (!catalog.contains(entry)) continue;
        if (special && (resource < 0 || std::size_t(resource) >= catalog.count() || catalog.at(resource) != entry)) continue;
        if ((!special || read<int>(entry, resourceClass) >= 0) && read<float>(entry, 0xcc + category * 0x20) > 0.f) return true;
    }
    return false;
}

bool hasVisualAreas(const TsmHost* host, const Range& areas, int index)
{
    if (!areas.valid) return true;
    for (std::size_t i = 0; i < areas.count(); ++i) {
        const auto* area = read<void*>(areas.at(i), 0);
        if (!host->readablePtr(area, areaStoreIndex + sizeof(int)) || read<int>(area, areaStoreIndex) == index) return true;
    }
    return false;
}

bool commitStorage(const TsmHost* host, void* editor, int type, const Range& catalog, const StoreEdit& edit)
{
    if (!factoryStorage(type) || !current(host, editor, type) || !editableStore(edit.mode) ||
        !std::isfinite(edit.factor) || edit.factor <= 0.f) return false;
    const auto resources = rows(host, editor, stockSide(edit.mode));
    const auto stored = nativeRange(host, editor, storeRows, storeStride);
    const auto areas = nativeRange(host, editor, visualAreas, sizeof(void*));
    if (!stored.valid || !resources.valid() || (edit.index >= 0 &&
        (std::size_t(edit.index) >= stored.count() || hasVisualAreas(host, areas, edit.index))) ||
        !supportedCategory(catalog, resources, edit.category, specialStorage(edit.mode), edit.resource)) return false;

    alignas(16) std::array<Byte, storeStride> draft{};
    reinterpret_cast<void* (*)(void*)>(host->exeBase + storageInitRva)(draft.data());
    const int previousMode = read<int>(editor, nativeStoreMode);
    const auto* resource = specialStorage(edit.mode) ? catalog.at(static_cast<std::size_t>(edit.resource)) : nullptr;
    write(editor, nativeStoreMode, edit.mode);
    reinterpret_cast<void (*)(void*, void*, int, float, const void*)>(host->exeBase + storageBuildRva)(
        editor, draft.data(), edit.category, edit.factor, resource);
    write(editor, nativeStoreMode, previousMode);

    const auto goods = nativeRange(host, draft.data(), 0, storeMemberStride);
    bool accepted = goods.valid && goods.count();
    for (std::size_t index = 0; accepted && index < goods.count(); ++index) {
        const float amount = read<float>(goods.at(index), 8);
        accepted = std::isfinite(amount) && amount != 0.f;
    }
    for (std::size_t index = 0; accepted && index < stored.count(); ++index) {
        if (int(index) == edit.index) continue;
        const auto* item = stored.at(index);
        const auto members = nativeRange(host, item, 0, storeMemberStride);
        if (members.valid && members.count() == goods.count() && read<int>(item, storeMode) == edit.mode &&
            read<int>(item, storeClass) == edit.category && read<float>(item, storeFactor) == edit.factor &&
            (!specialStorage(edit.mode) || read<void*>(members.at(0), 0) == resource)) accepted = false;
    }

    if (accepted) {
        if (edit.index >= 0) {
            reinterpret_cast<void* (*)(void*, const void*)>(host->exeBase + storageCopyRva)(stored.at(edit.index), draft.data());
        } else {
            reinterpret_cast<void (*)(void*, const void*)>(host->exeBase + storageAppendRva)(
                static_cast<Byte*>(editor) + storeRows, draft.data());
        }
    }
    reinterpret_cast<void (*)(void*)>(host->exeBase + storageFreeRva)(draft.data());
    return accepted;
}

void removeStorage(const TsmHost* host, void* editor, int type, const Range& stored, std::size_t index)
{
    if (!current(host, editor, type) || index >= stored.count()) return;
    const auto areas = nativeRange(host, editor, visualAreas, sizeof(void*));
    if (hasVisualAreas(host, areas, int(index))) return;
    for (std::size_t row = 0; row < areas.count(); ++row) {
        auto* area = read<void*>(areas.at(row), 0);
        const auto reference = read<unsigned>(area, areaStoreIndex);
        if (reference > index && reference <= stored.count()) write(area, areaStoreIndex, reference - 1);
    }
    Address next = 0;
    reinterpret_cast<void (*)(void*, Address*, void*)>(host->exeBase + storageEraseRva)(
        static_cast<Byte*>(editor) + storeRows, &next, stored.at(index));
}

void drawStoreForm(const TsmHost* host, void* editor, int type, const Range& catalog)
{
    if (!ImGui::BeginPopup("Storage settings")) return;
    if (editingOwner != editor || editingType != type) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    if (ImGui::BeginCombo("Storage usage", storeUsage(storeEdit.mode))) {
        for (int mode = 6; mode <= 9; ++mode) {
            if (ImGui::Selectable(storeUsage(mode), mode == storeEdit.mode) && mode != storeEdit.mode) {
                storeEdit.mode = mode;
                storeEdit.category = -1;
                storeEdit.resource = -1;
            }
            review::nameItem(storeUsage(mode));
        }
        ImGui::EndCombo();
    }
    const auto resources = rows(host, editor, stockSide(storeEdit.mode));
    if (resources.valid() && specialStorage(storeEdit.mode)) {
        const auto* chosen = storeEdit.resource >= 0 && std::size_t(storeEdit.resource) < catalog.count()
            ? catalog.at(static_cast<std::size_t>(storeEdit.resource)) : nullptr;
        const auto preview = chosen ? caption(host, read<int>(chosen, resourceName), "Resource") : std::array<char, 256>{};
        if (ImGui::BeginCombo("Storage resource", chosen ? preview.data() : "Choose a resource")) {
            for (std::size_t index = 0; index < resources.pointers.count(); ++index) {
                const auto* entry = read<void*>(resources.pointers.at(index), 0);
                if (!catalog.contains(entry) || read<int>(entry, resourceClass) < 0) continue;
                const auto globalIndex = static_cast<int>((reinterpret_cast<Address>(entry) - catalog.begin) / resourceStride);
                const auto title = caption(host, read<int>(entry, resourceName), "Resource");
                ImGui::PushID(entry);
                if (ImGui::Selectable(title.data(), storeEdit.resource == globalIndex)) {
                    storeEdit.resource = globalIndex;
                    storeEdit.category = -1;
                }
                review::nameItem(title.data());
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }

    const auto classPreview = storeEdit.category >= 0 ? storageClassName(host, storeEdit.mode, storeEdit.category)
                                                      : std::array<char, 256>{};
    const bool showClasses = ImGui::BeginCombo("Storage type", classPreview.front() ? classPreview.data() : "Choose a type");
    review::nameItem("Storage type");
    if (showClasses) {
        for (int category = 0; category < 14; ++category) {
            if (!resources.valid() || !supportedCategory(catalog, resources, category, specialStorage(storeEdit.mode), storeEdit.resource))
                continue;
            const auto title = storageClassName(host, storeEdit.mode, category);
            ImGui::PushID(category);
            if (ImGui::Selectable(title.data(), category == storeEdit.category)) storeEdit.category = category;
            review::nameItem(title.data());
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::InputFloat("Storage size", &storeEdit.factor, 0.f, 0.f, "%.3f");
    review::nameItem("Storage size");
    const bool valid = resources.valid() && supportedCategory(catalog, resources, storeEdit.category,
        specialStorage(storeEdit.mode), storeEdit.resource) && std::isfinite(storeEdit.factor) && storeEdit.factor > 0.f;
    ImGui::BeginDisabled(!valid);
    if (ImGui::Button("Apply storage")) {
        if (commitStorage(host, editor, type, catalog, storeEdit)) ImGui::CloseCurrentPopup();
        else ImGui::OpenPopup("Storage could not be applied");
    }
    review::nameItem("Apply storage");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    if (ImGui::BeginPopup("Storage could not be applied")) {
        ImGui::TextUnformatted("Check for a duplicate storage or a storage with zero capacity.");
        ImGui::EndPopup();
    }
    ImGui::EndPopup();
}

void drawStorage(const TsmHost* host, void* editor, int type, const Range& catalog)
{
    const auto stores = nativeRange(host, editor, storeRows, storeStride);
    const bool editable = factoryStorage(type);
    if (!stores.valid || (!editable && !stores.count())) return;
    const auto heading = caption(host, 0x111a6, "Storage list");
    ImGui::SeparatorText(heading.data());
    if (editable && ImGui::SmallButton("Add storage")) {
        editingOwner = editor;
        editingType = type;
        storeEdit = {};
        ImGui::OpenPopup("Storage settings");
    }
    const auto areas = nativeRange(host, editor, visualAreas, sizeof(void*));
    bool openEdit = false;
    for (std::size_t index = 0; index < stores.count(); ++index) {
        const auto* item = stores.at(index);
        const auto goods = nativeRange(host, item, 0, storeMemberStride);
        if (!goods.valid) continue;
        ImGui::PushID(static_cast<int>(index));
        const int mode = read<int>(item, storeMode), category = read<int>(item, storeClass);
        const auto className = storageClassName(host, mode, category);
        if (ImGui::TreeNodeEx("store", ImGuiTreeNodeFlags_DefaultOpen, "%s  ·  %s", storeUsage(mode), className.data())) {
            for (std::size_t member = 0; member < goods.count(); ++member) {
                const auto* resource = read<void*>(goods.at(member), 0);
                if (!catalog.contains(resource)) continue;
                const auto name = caption(host, read<int>(resource, resourceName), "Resource");
                resourceIcon(host, resource);
                ImGui::Text("%s  %.2f t", name.data(), double(read<float>(goods.at(member), 8)));
            }
            bool removed = false;
            if (editable && editableStore(mode)) {
                const bool hasAreas = hasVisualAreas(host, areas, int(index));
                ImGui::BeginDisabled(hasAreas);
                if (ImGui::SmallButton("Modify storage")) {
                    editingOwner = editor;
                    editingType = type;
                    const auto* resource = goods.count() ? read<void*>(goods.at(0), 0) : nullptr;
                    const int globalIndex = catalog.contains(resource)
                        ? static_cast<int>((reinterpret_cast<Address>(resource) - catalog.begin) / resourceStride) : -1;
                    storeEdit = {int(index), mode, category, globalIndex, read<float>(item, storeFactor)};
                    openEdit = true;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove storage")) {
                    removeStorage(host, editor, type, stores, index);
                    removed = true;
                }
                ImGui::EndDisabled();
                if (hasAreas) itemTooltip("Use Stock building settings to modify storage with visualization areas.");
            }
            ImGui::TreePop();
            if (removed) {
                ImGui::PopID();
                break;
            }
        }
        ImGui::PopID();
    }
    if (openEdit) ImGui::OpenPopup("Storage settings");
    if (editable) drawStoreForm(host, editor, type, catalog);
}

} // namespace

bool available(const TsmHost* host)
{
    constexpr Byte label[]{0xff,0x15,0x6f,0x4a,0x7c,0x00};
    constexpr Byte reserve[]{0x48,0x83,0xec,0x28,0x4c,0x8b,0x51,0x10,0x4c,0x8b,0xc9};
    constexpr Byte storageInit[]{0x48,0x89,0x4c,0x24,0x08,0x57,0x48,0x83,0xec,0x30};
    constexpr Byte storageBuild[]{0x40,0x55,0x53,0x56,0x57,0x41,0x57};
    constexpr Byte storageFree[]{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57};
    constexpr Byte storageCopy[]{0xe8,0x98,0x0e,0x00,0x00};
    constexpr Byte storageAppend[]{0xe8,0xfb,0xa3,0xfe,0xff};
    constexpr Byte storageErase[]{0xe8,0x00,0xf1,0x00,0x00};
    constexpr Byte storageLabel[]{0x85,0xc9,0x75,0x06,0xb8,0x35,0x08,0x00,0x00,0xc3};
    return host && host->exeBase && host->readablePtr && host->exeSize >= catalogRva + 3 * sizeof(void*) &&
        bytesAt(host, 0xecebb, label) && bytesAt(host, reservePointersRva, reserve) && bytesAt(host, reserveFloatsRva, reserve) &&
        bytesAt(host, storageInitRva, storageInit) && bytesAt(host, storageBuildRva, storageBuild) &&
        bytesAt(host, storageFreeRva, storageFree) && bytesAt(host, 0xf98e3, storageCopy) &&
        bytesAt(host, 0xf9960, storageAppend) && bytesAt(host, 0xedd8b, storageErase) && bytesAt(host, storageLabelRva, storageLabel);
}

void draw(const TsmHost* host, void* editor, int type)
{
    if (!host || !current(host, editor, type)) return;
    const auto catalog = nativeRange(host, host->exeBase, catalogRva, resourceStride);
    if (!catalog.valid || !catalog.count()) return;
    drawGroup(host, editor, type, catalog, consumption);
    drawGroup(host, editor, type, catalog, production);
    drawStorage(host, editor, type, catalog);
}

} // namespace live_ui::building_editor_resources
