#include "building_editor_parts.h"

#include "imgui.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>

namespace live_ui::building_editor_parts {
namespace {

using Byte = unsigned char;
constexpr std::size_t ownerRva = 0x9e0360;
constexpr std::size_t scene = 0, catalog = 0x18, parts = 0x30, activeSet = 0x48, activePart = 0x4c;
constexpr std::size_t activeElement = 0x1c8, highlights = 0x1d8, customMesh = 0x1f0, elementMode = 0x80c;
constexpr std::size_t partFloor = 0x18, partName = 0x20, floorOwner = 0x18, floorHeight = 0x20;
constexpr std::size_t position = 0x88, yaw = 0x98, asset = 0xe0, elementFloor = 0x130;
constexpr std::size_t partNameField = 0x588, heightField = 0x590;
constexpr std::size_t pushPointerRva = 0x020c00, setTextRva = 0x116f50, setDecimalRva = 0x117020;
constexpr std::size_t copyNameRva = 0x0a8300, releaseNameRva = 0x890c04, restackPartRva = 0x0a8ee0;
constexpr std::size_t allocateRva = 0x890c14, constructFloorRva = 0x0a8ac0, constructPartRva = 0x0a8ae0;
constexpr std::size_t trimFloorsRva = 0x0a8e00, releaseFloorRva = 0x0a8d10, releasePartRva = 0x0b1980;
constexpr std::size_t placeRva = 0x0b2870, resizeBoundsRva = 0x0b45b0, erasePointerRva = 0x03bf40;
constexpr std::size_t elementVtableRva = 0x950ae0, destroyElementRva = 0x0a8730;
constexpr std::size_t languageRva = 0x9e15a0, languageLookupRva = 0x8b1930;
constexpr std::size_t maxRecords = 65536, maxName = 128;
constexpr std::size_t maxPartName = 64;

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

template<class F> F entry(const TsmHost* host, std::size_t rva)
{
    return reinterpret_cast<F>(host->exeBase + rva);
}

template<std::size_t N> bool bytesAt(const TsmHost* host, std::size_t rva, const Byte (&expected)[N])
{
    return rva < host->exeSize && N <= host->exeSize - rva &&
           std::memcmp(host->exeBase + rva, expected, N) == 0;
}

bool writable(void* owner, std::size_t offset, std::size_t size)
{
    auto* address = static_cast<Byte*>(owner) + offset;
    MEMORY_BASIC_INFORMATION memory{};
    if (!VirtualQuery(address, &memory, sizeof memory) || memory.State != MEM_COMMIT || memory.Protect & PAGE_GUARD ||
        !(memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
    const auto position = reinterpret_cast<std::uintptr_t>(address) - reinterpret_cast<std::uintptr_t>(memory.BaseAddress);
    return position < memory.RegionSize && size <= memory.RegionSize - position;
}

bool current(const TsmHost* host, const void* editor)
{
    return host->readablePtr(editor, elementMode + sizeof(int)) &&
           read<const void*>(host->exeBase, ownerRva) == editor && !read<Byte>(editor, customMesh);
}

struct Pointers {
    Byte** first = nullptr;
    std::size_t count = 0;
    bool valid = false;

    Byte* at(std::size_t index) const { return index < count ? first[index] : nullptr; }
};

Pointers list(const TsmHost* host, const void* owner, std::size_t offset)
{
    const auto first = read<std::uintptr_t>(owner, offset);
    const auto end = read<std::uintptr_t>(owner, offset + 8);
    const auto limit = read<std::uintptr_t>(owner, offset + 16);
    if (end < first || limit < end || (end - first) % 8 || (limit - first) % 8 ||
        (limit - first) / 8 > maxRecords || (!first && limit) ||
        (end != first && !host->readablePtr(reinterpret_cast<const void*>(first), end - first))) return {};
    return {reinterpret_cast<Byte**>(first), (end - first) / 8, true};
}

std::string nativeName(const TsmHost* host, const void* object, std::size_t offset)
{
    if (!host->readablePtr(object, offset + sizeof(void*))) return {};
    const auto* name = read<const char*>(object, offset);
    if (!name) return {};
    if (host->readablePtr(name, maxName)) {
        const auto* end = static_cast<const char*>(std::memchr(name, 0, maxName));
        return end ? std::string(name, end) : std::string{};
    }
    for (std::size_t i = 0; i < maxName && host->readablePtr(name + i, 1); ++i) {
        if (!name[i]) return std::string(name, i);
    }
    return {};
}

std::wstring wideName(const std::string& value, unsigned page)
{
    std::wstring result(value.size(), L'\0');
    const int count = MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, value.data(), int(value.size()),
                                         result.data(), int(result.size()));
    result.resize(count);
    return result;
}

std::string utf8Text(const wchar_t* wide, int length, const char* fallback)
{
    std::string result(length * 4, '\0');
    const int count = WideCharToMultiByte(CP_UTF8, 0, wide, length,
                                         result.data(), int(result.size()), nullptr, nullptr);
    result.resize(count);
    return result.empty() ? fallback : result;
}

std::string utf8Name(const std::string& value, const char* fallback)
{
    const auto wide = wideName(value, CP_ACP);
    return utf8Text(wide.data(), int(wide.size()), fallback);
}

std::string localized(const TsmHost* host, int id, const char* fallback)
{
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Lookup>(host->exeBase, languageLookupRva);
    const auto* label = lookup ? lookup(host->exeBase + languageRva, id) : nullptr;
    for (int i = 0; i < int(maxName) && host->readablePtr(label, (i + 1) * sizeof(wchar_t)); ++i) {
        if (!label[i]) return utf8Text(label, i, fallback);
    }
    return fallback;
}

Byte* formField(const TsmHost* host, void* editor, std::size_t offset)
{
    auto* field = read<Byte*>(editor, offset);
    if (!host->readablePtr(field, 0x228) || !writable(field, 0, 0x228) ||
        !host->readablePtr(read<const void*>(field, 0x18), 0x70) ||
        !host->readablePtr(read<const void*>(field, 0x220), sizeof(void*))) return nullptr;
    return field;
}

void chooseSet(const TsmHost* host, void* editor, std::uint32_t index)
{
    if (current(host, editor) && writable(editor, activeSet, sizeof index)) write(editor, activeSet, index);
}

void chooseElement(const TsmHost* host, void* editor, Byte* element)
{
    const auto selected = list(host, editor, highlights);
    if (!selected.valid || !current(host, editor) || !writable(editor, activeElement, 0x20) ||
        !writable(editor, elementMode, sizeof(int))) return;
    write(editor, activeElement, element);
    write(editor, highlights + 8, selected.first);
    write(editor, elementMode, 0);
}

void drawElements(const TsmHost* host, void* editor)
{
    const auto sets = list(host, editor, catalog);
    const auto selected = read<std::uint32_t>(editor, activeSet);
    auto* active = sets.at(selected);
    const auto caption = utf8Name(nativeName(host, active, 8), "Select an element set");
    ImGui::SetNextItemWidth(-1.f);
    const bool open = ImGui::BeginCombo("##element set", caption.c_str());
    review::nameItem("Element set");
    if (open) {
        if (ImGui::Selectable("All element sets", !active)) chooseSet(host, editor, UINT32_MAX);
        for (std::size_t i = 0; i < sets.count; ++i) {
            auto* set = sets.at(i);
            if (!host->readablePtr(set, 0x38) || nativeName(host, set, 0) == "connections") continue;
            const auto label = utf8Name(nativeName(host, set, 8), "Element set");
            ImGui::PushID(int(i));
            if (ImGui::Selectable(label.c_str(), i == selected)) chooseSet(host, editor, std::uint32_t(i));
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    if (!host->readablePtr(active, 0x38) || nativeName(host, active, 0) == "connections") return;
    const auto elements = list(host, active, 0x20);
    const auto* picked = read<const Byte*>(editor, activeElement);
    const auto label = utf8Name(nativeName(host, picked, 8), "Select an element to place");
    ImGui::SetNextItemWidth(-1.f);
    const bool listOpen = ImGui::BeginCombo("##catalog element", label.c_str(), ImGuiComboFlags_HeightLarge);
    review::nameItem("Catalog element");
    if (!listOpen) return;
    for (std::size_t i = 0; i < elements.count; ++i) {
        auto* element = elements.at(i);
        if (!host->readablePtr(element, 0x24)) continue;
        const auto name = utf8Name(nativeName(host, element, 8), "Element");
        ImGui::PushID(int(i));
        if (ImGui::Selectable(name.c_str(), element == picked)) chooseElement(host, editor, element);
        ImGui::PopID();
    }
    ImGui::EndCombo();
}

Byte* validFloor(const TsmHost* host, const Pointers& floors, std::size_t index)
{
    auto* floor = floors.at(index);
    return host->readablePtr(floor, floorHeight + sizeof(float)) ? floor : nullptr;
}

bool selectPart(const TsmHost* host, void* editor, std::size_t index, bool highlightPart = true)
{
    if (!current(host, editor)) return false;
    auto* part = list(host, editor, parts).at(index);
    auto* name = formField(host, editor, partNameField);
    auto* number = formField(host, editor, heightField);
    if (!host->readablePtr(part, 0x28) || !name || !number || !writable(editor, activePart, 4)) return false;
    const auto floors = list(host, part, 0);
    auto* selected = validFloor(host, floors, read<std::uint32_t>(part, partFloor));
    if (!selected || !std::isfinite(read<float>(selected, floorHeight))) return false;

    // Stock part selection rebuilds its scene highlight from every floor of the chosen part.
    std::vector<Byte*> members;
    if (highlightPart) {
        if (!writable(editor, highlights, 24) || !list(host, editor, highlights).valid) return false;
        for (std::size_t i = 0; i < floors.count; ++i) {
            const auto* floor = validFloor(host, floors, i);
            if (!floor) return false;
            const auto elements = list(host, floor, 0);
            if (!elements.valid || elements.count > maxRecords - members.size()) return false;
            for (std::size_t j = 0; j < elements.count; ++j) {
                auto* element = elements.at(j);
                if (!host->readablePtr(element, 0xc4)) return false;
                members.push_back(element);
            }
        }
        auto* group = static_cast<Byte*>(editor) + highlights;
        write(group, 8, read<Byte**>(group, 0));
        const auto push = entry<void (*)(void*, Byte* const*)>(host, pushPointerRva);
        for (auto* element : members) push(group, &element);
    }
    write(editor, activePart, std::uint32_t(index));
    const auto title = wideName(nativeName(host, part, partName), CP_ACP);
    entry<void (*)(void*, const wchar_t*)>(host, setTextRva)(name, title.c_str());
    entry<void (*)(void*, float)>(host, setDecimalRva)(number, read<float>(selected, floorHeight));
    return true;
}

bool selectFloor(const TsmHost* host, void* editor, Byte* part, std::size_t index, bool respectArmed = true)
{
    if (!current(host, editor) || !writable(part, partFloor, 4)) return false;
    auto* next = validFloor(host, list(host, part, 0), index);
    auto* field = formField(host, editor, heightField);
    if (!next || !field || !std::isfinite(read<float>(next, floorHeight))) return false;
    const auto* picked = read<const Byte*>(editor, activeElement);
    if (respectArmed && index > read<std::uint32_t>(part, partFloor) && picked &&
        (!host->readablePtr(picked, 0x24) || read<int>(picked, 0x20) >= 0)) return false;
    write(part, partFloor, std::uint32_t(index));
    entry<void (*)(void*, float)>(host, setDecimalRva)(field, read<float>(next, floorHeight));
    return true;
}

bool renamePart(const TsmHost* host, void* editor, Byte* part, const Pointers& rows, const char* title)
{
    if (!current(host, editor) || !writable(part, partName, 8)) return false;
    auto* field = formField(host, editor, partNameField);
    auto wide = wideName(title, CP_UTF8);
    if (!field || wide.empty() || wide.size() > maxPartName ||
        std::any_of(wide.begin(), wide.end(), [](wchar_t c) { return c < L' ' || c == L'"'; }))
        return false;
    std::replace(wide.begin(), wide.end(), L' ', L'_');
    std::array<char, maxName> encoded{};
    BOOL lossy = FALSE;
    const auto cp = GetACP();
    const int count = WideCharToMultiByte(cp, cp == CP_UTF8 ? 0 : WC_NO_BEST_FIT_CHARS, wide.c_str(), -1,
                                         encoded.data(), int(encoded.size()), nullptr, cp == CP_UTF8 ? nullptr : &lossy);
    if (!count || lossy) return false;
    const std::string normalized(encoded.data());
    const auto originalName = nativeName(host, part, partName);
    if (originalName == normalized) return true;
    for (std::size_t i = 0; i < rows.count; ++i) {
        const auto* other = rows.at(i);
        if (other != part && nativeName(host, other, partName) == normalized) return false;
    }
    auto* original = read<char*>(part, partName);
    if (original && !host->readablePtr(original, 1)) return false;
    auto* replacement = entry<char* (*)(const char*)>(host, copyNameRva)(encoded.data());
    if (!replacement) return false;
    write(part, partName, replacement);
    if (original) entry<void (*)(void*)>(host, releaseNameRva)(original);
    entry<void (*)(void*, const wchar_t*)>(host, setTextRva)(field, wide.c_str());
    return true;
}

bool editHeight(const TsmHost* host, void* editor, Byte* part, Byte* floor, float height)
{
    if (!current(host, editor) || !std::isfinite(height) || !writable(floor, floorHeight, sizeof(height))) return false;
    auto* field = formField(host, editor, heightField);
    const auto floors = list(host, part, 0);
    if (!field || !floors.valid) return false;
    if (read<float>(floor, floorHeight) == height) return true;

    // The native callback traverses every floor, setting each placed node's cumulative Y.
    float sum = 0.f;
    for (std::size_t i = 0; i < floors.count; ++i) {
        auto* story = validFloor(host, floors, i);
        if (!story) return false;
        sum += story == floor ? height : read<float>(story, floorHeight);
        const auto members = list(host, story, 0);
        if (!members.valid || !std::isfinite(sum)) return false;
        for (std::size_t j = 0; j < members.count; ++j) {
            auto* element = members.at(j);
            if (!host->readablePtr(element, 0xc4) || !writable(element, 8, 0xbc)) return false;
        }
    }
    write(floor, floorHeight, height);
    entry<void (*)(void*)>(host, restackPartRva)(part);
    entry<void (*)(void*, float)>(host, setDecimalRva)(field, height);
    return true;
}

bool writableList(void* owner, std::size_t offset, const Pointers& pointers)
{
    return pointers.valid && writable(owner, offset, 24) &&
           (!pointers.count || writable(pointers.first, 0, pointers.count * sizeof(Byte*)));
}

bool ownedFloor(const TsmHost* host, const Byte* part, const Byte* floor)
{
    return host->readablePtr(floor, 0x28) && read<const Byte*>(floor, floorOwner) == part &&
           std::isfinite(read<float>(floor, floorHeight));
}

using Append = void (*)(void*, Byte* const*);
using Allocate = void* (*)(std::size_t);
using DeleteElement = void* (*)(Byte*, unsigned);

bool addPart(const TsmHost* host, void* editor, const Pointers& rows)
{
    if (!writableList(editor, parts, rows) || !writable(editor, activePart, 4) ||
        !formField(host, editor, partNameField) || !formField(host, editor, heightField)) return false;
    if (rows.count) {
        const auto* last = rows.at(rows.count - 1);
        if (!host->readablePtr(last, 0x28)) return false;
        const auto floors = list(host, last, 0);
        const auto* first = floors.at(0);
        if (!ownedFloor(host, last, first)) return false;
        const auto members = list(host, first, 0);
        if (!members.valid) return false;
        if (floors.count == 1 && !members.count) return selectPart(host, editor, rows.count - 1, false);
    }
    if (rows.count >= maxRecords) return false;
    std::unordered_set<std::string> names;
    for (std::size_t i = 0; i < rows.count; ++i) names.insert(nativeName(host, rows.at(i), partName));
    std::string name = "Model_Part";
    for (int suffix = 1; names.count(name); ++suffix) name = "Model_Part_" + std::to_string(suffix);
    auto* storage = entry<Allocate>(host, allocateRva)(0x28);
    auto* part = entry<Byte* (*)(void*, const char*)>(host, constructPartRva)(storage, name.c_str());
    entry<Append>(host, pushPointerRva)(static_cast<Byte*>(editor) + parts, &part);
    return selectPart(host, editor, rows.count, false);
}

Byte* newFloor(const TsmHost* host, Byte* part)
{
    auto* storage = entry<Allocate>(host, allocateRva)(0x28);
    return entry<Byte* (*)(void*, Byte*)>(host, constructFloorRva)(storage, part);
}

bool addFloor(const TsmHost* host, void* editor, Byte* part, const Pointers& floors)
{
    if (!floors.count || !writableList(part, 0, floors) || !writable(part, partFloor, 4) ||
        !formField(host, editor, heightField)) return false;
    auto* last = floors.at(floors.count - 1);
    if (!ownedFloor(host, part, last)) return false;
    const auto members = list(host, last, 0);
    if (!members.valid) return false;
    if (!members.count) return selectFloor(host, editor, part, floors.count - 1, false);
    if (floors.count >= maxRecords) return false;
    auto* floor = newFloor(host, part);
    entry<Append>(host, pushPointerRva)(part, &floor);
    return selectFloor(host, editor, part, floors.count, false);
}

bool copyFloor(const TsmHost* host, void* editor, Byte* part, const Pointers& floors)
{
    auto* field = formField(host, editor, heightField);
    if (!field || !floors.count || !writableList(part, 0, floors) || !writable(part, partFloor, 4)) return false;
    std::size_t remaining = floors.count;
    Byte* source;
    Pointers members;
    do {
        source = floors.at(remaining - 1);
        if (!ownedFloor(host, part, source) || !writable(source, 0, 0x28)) return false;
        members = list(host, source, 0);
        if (!members.valid) return false;
        if (members.count || remaining == 1) break;
        --remaining;
    } while (true);

    const auto objects = list(host, editor, scene);
    if (!objects.valid || members.count > maxRecords - objects.count ||
        (members.count && remaining >= maxRecords)) return false;

    struct Placement {
        Byte* descriptor;
        std::array<float, 3> point;
        float heading;
    };
    std::vector<Placement> copies;
    copies.reserve(members.count);
    for (std::size_t i = 0; i < members.count; ++i) {
        const auto* member = members.at(i);
        if (!host->readablePtr(member, 0x148) || read<const Byte*>(member, elementFloor) != source) return false;
        auto* descriptor = read<Byte*>(member, asset);
        if (!host->readablePtr(descriptor, 0x78) || read<int>(descriptor, 0x20) >= 0) return false;
        auto point = read<std::array<float, 3>>(member, position);
        point[1] += read<float>(source, floorHeight);
        const auto heading = read<float>(member, yaw);
        if (!std::isfinite(heading) || !std::all_of(point.begin(), point.end(), [](float v) { return std::isfinite(v); }))
            return false;
        copies.push_back({descriptor, point, heading});
    }

    auto* floor = copies.empty() ? nullptr : newFloor(host, part);
    entry<void (*)(void*)>(host, trimFloorsRva)(part);
    if (!floor) return selectFloor(host, editor, part, read<std::uint32_t>(part, partFloor), false);
    entry<Append>(host, pushPointerRva)(part, &floor);
    write(part, partFloor, std::uint32_t(remaining));
    entry<void (*)(void*, float)>(host, setDecimalRva)(field, read<float>(floor, floorHeight));

    // Stock places these through its normal catalog, collision, and vertex-budget path.
    const auto place = entry<void (*)(void*, Byte*, float*, float, Byte*)>(host, placeRva);
    for (auto& copy : copies) place(editor, copy.descriptor, copy.point.data(), copy.heading, nullptr);
    return true;
}

void erasePointer(const TsmHost* host, void* owner, Byte** slot)
{
    Byte** next;
    entry<Byte*** (*)(void*, Byte***, Byte**)>(host, erasePointerRva)(owner, &next, slot);
}

bool removeStructure(const TsmHost* host, void* editor, const Pointers& rows, std::uint32_t partIndex,
                     Byte* part, const Pointers& floors, std::uint32_t floorIndex, bool wholePart)
{
    const auto count = wholePart ? rows.count : floors.count;
    if (count < 2 || floorIndex >= floors.count || !writableList(part, 0, floors) ||
        !writable(part, partFloor, 4) || !formField(host, editor, heightField)) return false;
    if (wholePart && (!writableList(editor, parts, rows) || !writable(editor, activePart, 4) ||
                      !formField(host, editor, partNameField))) return false;
    const auto objects = list(host, editor, scene);
    const auto selected = list(host, editor, highlights);
    if (!writableList(editor, scene, objects) || !writableList(editor, highlights, selected)) return false;

    std::unordered_set<Byte*> registry;
    for (std::size_t i = 0; i < objects.count; ++i) {
        if (!registry.insert(objects.at(i)).second) return false;
    }
    std::unordered_set<Byte*> removed;
    std::vector<Byte**> memberSlots;
    for (std::size_t i = floors.count; i-- > 0;) {
        auto* floor = floors.at(i);
        if (!ownedFloor(host, part, floor)) return false;
        const auto members = list(host, floor, 0);
        if (!members.valid) return false;
        const bool remove = wholePart || i == floorIndex;
        if (remove && (!writable(floor, 0, 0x28) || !writableList(floor, 0, members))) return false;
        for (std::size_t j = members.count; j-- > 0;) {
            auto* element = members.at(j);
            if (!host->readablePtr(element, 0x148) || read<const Byte*>(element, elementFloor) != floor) return false;
            if (remove) {
                if (read<const Byte*>(element, 0) != host->exeBase + elementVtableRva ||
                    !registry.count(element) || !removed.insert(element).second) return false;
                memberSlots.push_back(members.first + j);
            } else if (!writable(element, 8, 0xbc)) return false;
        }
    }

    // Avoid leaving a selected scene node referring to an element about to be destroyed.
    if (selected.count) {
        auto* end = std::remove_if(selected.first, selected.first + selected.count,
                                   [&](Byte* element) { return removed.count(element); });
        write(editor, highlights + 8, end);
    }
    const auto destroy = read<DeleteElement>(host->exeBase + elementVtableRva, 0x18);
    auto* end = objects.count ? objects.first + objects.count : objects.first;
    for (auto* slot : memberSlots) {
        auto* element = *slot;
        auto* object = std::find(objects.first, end, element);
        erasePointer(host, editor, object);
        --end;
        destroy(element, 1);
        *slot = nullptr;
    }

    if (wholePart) {
        entry<void* (*)(void*)>(host, releasePartRva)(part);
        auto* partsOwner = static_cast<Byte*>(editor) + parts;
        erasePointer(host, partsOwner, rows.first + partIndex);
        selectPart(host, editor, std::min<std::size_t>(partIndex, rows.count - 2), false);
    } else {
        entry<void* (*)(void*)>(host, releaseFloorRva)(floors.at(floorIndex));
        erasePointer(host, part, floors.first + floorIndex);
        selectFloor(host, editor, part, std::min<std::size_t>(floorIndex, floors.count - 2), false);
        entry<void (*)(void*)>(host, restackPartRva)(part);
    }
    entry<void (*)(void*)>(host, resizeBoundsRva)(editor);
    return true;
}

bool structureAvailable(const TsmHost* host)
{
    constexpr Byte allocate[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9, 0xeb, 0x21};
    constexpr Byte floor[]{0x33, 0xc0, 0x48, 0x89, 0x01, 0x48, 0x89, 0x41, 0x08};
    constexpr Byte part[]{0x48, 0x89, 0x4c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x30};
    constexpr Byte trim[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0x41, 0x08};
    constexpr Byte freeFloor[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0x01, 0x48, 0x8b, 0xd9};
    constexpr Byte freePart[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9, 0xe8, 0x72, 0x72, 0xff, 0xff};
    constexpr Byte place[]{0x48, 0x8b, 0xc4, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54};
    constexpr Byte bounds[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x70, 0x18};
    constexpr Byte erase[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x4c, 0x89, 0x44, 0x24, 0x18};
    constexpr Byte vtable[]{0x48, 0x8d, 0x05, 0x93, 0x84, 0x8a, 0x00, 0x48, 0x89, 0x01};
    constexpr Byte destroy[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20, 0x8b, 0xda};
    constexpr Byte language[]{0xff, 0x15, 0xf6, 0x71, 0x7c, 0x00};
    return bytesAt(host, allocateRva, allocate) && bytesAt(host, constructFloorRva, floor) &&
           bytesAt(host, constructPartRva, part) && bytesAt(host, trimFloorsRva, trim) &&
           bytesAt(host, releaseFloorRva, freeFloor) && bytesAt(host, releasePartRva, freePart) &&
           bytesAt(host, placeRva, place) && bytesAt(host, resizeBoundsRva, bounds) &&
           bytesAt(host, erasePointerRva, erase) && bytesAt(host, 0x0a8646, vtable) &&
           bytesAt(host, destroyElementRva, destroy) &&
           read<DeleteElement>(host->exeBase + elementVtableRva, 0x18) == entry<DeleteElement>(host, destroyElementRva) &&
           bytesAt(host, 0x0ea734, language);
}

bool structureButton(const TsmHost* host, int languageId, const char* name, bool enabled)
{
    const auto label = localized(host, languageId, name) + "###" + name;
    ImGui::BeginDisabled(!enabled);
    const bool clicked = ImGui::Button(label.c_str());
    review::nameItem(name);
    ImGui::EndDisabled();
    return clicked;
}

void structureFailure(bool failed)
{
    if (failed) ImGui::OpenPopup("##model operation unavailable");
    if (ImGui::BeginPopup("##model operation unavailable")) {
        ImGui::TextUnformatted("The model operation could not be applied.");
        ImGui::EndPopup();
    }
}

void drawParts(const TsmHost* host, void* editor)
{
    const auto rows = list(host, editor, parts);
    auto selected = read<std::uint32_t>(editor, activePart);
    auto* part = rows.at(selected);
    const auto caption = utf8Name(nativeName(host, part, partName), "Select a building part");
    ImGui::SetNextItemWidth(-1.f);
    const bool open = ImGui::BeginCombo("##building part", caption.c_str());
    review::nameItem("Building part");
    if (open) {
        for (std::size_t i = 0; i < rows.count; ++i) {
            auto* entry = rows.at(i);
            if (!host->readablePtr(entry, 0x28)) continue;
            const auto label = utf8Name(nativeName(host, entry, partName), "Unnamed part");
            ImGui::PushID(int(i));
            if (ImGui::Selectable(label.c_str(), i == selected) && i != selected && selectPart(host, editor, i)) {
                selected = std::uint32_t(i);
                part = entry;
            }
            review::nameItem(label.c_str());
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    const bool ready = host->readablePtr(part, 0x28);
    const bool showStructure = structureAvailable(host);
    bool newPartClicked = false, removePartClicked = false;
    if (showStructure) {
        newPartClicked = structureButton(host, 0x11177, "New part", rows.valid);
        ImGui::SameLine();
        removePartClicked = structureButton(host, 0x11178, "Remove part", ready && rows.count > 1);
    }
    if (!ready) {
        ImGui::TextDisabled("No part selected");
        structureFailure(newPartClicked && !addPart(host, editor, rows));
        return;
    }

    ImGui::PushID(part);
    std::array<char, maxName * 4> draft{};
    const auto name = utf8Name(nativeName(host, part, partName), "");
    std::memcpy(draft.data(), name.data(), std::min(name.size(), draft.size() - 1));
    ImGui::TextUnformatted("Part name");
    ImGui::SetNextItemWidth(-1.f);
    if (ImGui::InputText("##part name", draft.data(), draft.size(), ImGuiInputTextFlags_EnterReturnsTrue) &&
        !renamePart(host, editor, part, rows, draft.data())) ImGui::OpenPopup("##part name rejected");
    review::nameItem("Part name");
    if (ImGui::BeginPopup("##part name rejected")) {
        ImGui::TextUnformatted("Use a unique part name of up to 64 characters without quotes.");
        ImGui::EndPopup();
    }

    const auto floors = list(host, part, 0);
    auto index = read<std::uint32_t>(part, partFloor);
    const auto* picked = read<const Byte*>(editor, activeElement);
    const bool canRaise = !picked || (host->readablePtr(picked, 0x24) && read<int>(picked, 0x20) < 0);
    const bool scroll = floors.count > 8;
    const auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp |
                       (scroll ? ImGuiTableFlags_ScrollY : ImGuiTableFlags_None);
    const float rowHeight = ImGui::GetTextLineHeight() + 2.f * ImGui::GetStyle().CellPadding.y;
    if (ImGui::BeginTable("Part floors", 3, flags, {0.f, scroll ? 9.f * rowHeight : 0.f})) {
        ImGui::TableSetupColumn("Floor");
        ImGui::TableSetupColumn("Height");
        ImGui::TableSetupColumn("Elements");
        if (scroll) ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(int(floors.count), rowHeight);
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                ImGui::TableNextRow(0, rowHeight);
                auto* floor = validFloor(host, floors, i);
                if (!floor) continue;
                ImGui::TableNextColumn();
                char label[32]{};
                std::snprintf(label, sizeof label, "Floor %d", i);
                const auto floorIndex = std::uint32_t(i);
                ImGui::BeginDisabled(floorIndex > index && !canRaise);
                if (ImGui::Selectable(label, floorIndex == index, ImGuiSelectableFlags_SpanAllColumns) &&
                    floorIndex != index && selectFloor(host, editor, part, floorIndex)) index = floorIndex;
                review::nameItem(label);
                ImGui::EndDisabled();
                ImGui::TableNextColumn();
                ImGui::Text("%.2f m", double(read<float>(floor, floorHeight)));
                ImGui::TableNextColumn();
                ImGui::Text("%zu", list(host, floor, 0).count);
            }
        }
        ImGui::EndTable();
    }
    if (auto* floor = validFloor(host, floors, index)) {
        ImGui::PushID(floor);
        auto height = read<float>(floor, floorHeight);
        ImGui::TextUnformatted("Floor height");
        ImGui::SetNextItemWidth(-1.f);
        if (ImGui::InputFloat("##floor height", &height, 0.f, 0.f, "%.2f", ImGuiInputTextFlags_EnterReturnsTrue) &&
            !editHeight(host, editor, part, floor, height)) ImGui::OpenPopup("##floor height rejected");
        review::nameItem("Floor height");
        if (ImGui::BeginPopup("##floor height rejected")) {
            ImGui::TextUnformatted("The floor height could not be applied.");
            ImGui::EndPopup();
        }
        if (const auto placed = list(host, floor, 0); placed.count && ImGui::TreeNode("Placed elements")) {
            for (std::size_t i = 0; i < placed.count; ++i) {
                auto* item = placed.at(i);
                if (!host->readablePtr(item, 0xe8)) continue;
                const auto label = utf8Name(nativeName(host, read<const void*>(item, 0xe0), 8), "Element");
                ImGui::BulletText("%s", label.c_str());
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    bool newFloorClicked = false, copyFloorClicked = false, removeFloorClicked = false;
    if (showStructure) {
        newFloorClicked = structureButton(host, 0x11179, "New floor", floors.count > 0);
        ImGui::SameLine();
        copyFloorClicked = structureButton(host, 0x1117a, "Copy floor", floors.count > 0);
        ImGui::SameLine();
        removeFloorClicked = structureButton(host, 0x1117b, "Remove floor", floors.count > 1 && index < floors.count);
    }
    ImGui::PopID();

    // Applying a change can free or reallocate the rows rendered above.
    bool failed = false;
    if (newPartClicked) failed = !addPart(host, editor, rows);
    else if (removePartClicked) failed = !removeStructure(host, editor, rows, selected, part, floors, index, true);
    else if (newFloorClicked) failed = !addFloor(host, editor, part, floors);
    else if (copyFloorClicked) failed = !copyFloor(host, editor, part, floors);
    else if (removeFloorClicked) failed = !removeStructure(host, editor, rows, selected, part, floors, index, false);
    structureFailure(failed);
}

} // namespace

bool available(const TsmHost* host)
{
    if (!host || !host->exeBase || !host->readablePtr || host->exeSize != 0xae9000) return false;
    constexpr Byte model[]{0x48, 0x8d, 0x15, 0xdf, 0x43, 0x7e, 0x00, 0x48, 0x8b, 0xcb};
    constexpr Byte select[]{0x44, 0x89, 0x6e, 0x4c, 0x48, 0x8b, 0x86, 0xd8, 0x01, 0, 0};
    constexpr Byte height[]{0xf3, 0x0f, 0x11, 0x40, 0x20, 0x8b, 0x46, 0x4c};
    constexpr Byte push[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec};
    constexpr Byte text[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8b, 0xd9};
    constexpr Byte decimal[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x30};
    constexpr Byte copy[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9};
    constexpr Byte release[]{0xe9, 0x17, 0x01, 0, 0};
    constexpr Byte restack[]{0x4c, 0x8b, 0xdc, 0x49, 0x89, 0x6b, 0x20, 0x57};
    return bytesAt(host, 0x0e7d62, model) && bytesAt(host, 0x0e9821, select) && bytesAt(host, 0x0ea56c, height) &&
           bytesAt(host, pushPointerRva, push) && bytesAt(host, setTextRva, text) &&
           bytesAt(host, setDecimalRva, decimal) && bytesAt(host, copyNameRva, copy) &&
           bytesAt(host, releaseNameRva, release) && bytesAt(host, restackPartRva, restack);
}

bool draw(const TsmHost* host, void* editor)
{
    if (!current(host, editor)) {
        if (host->readablePtr(editor, customMesh + 1) && read<Byte>(editor, customMesh))
            ImGui::TextUnformatted("Custom NMF mesh");
        else ImGui::TextDisabled("Model data is unavailable");
    } else {
        ImGui::SeparatorText("Elements");
        drawElements(host, editor);
        ImGui::SeparatorText("Building parts");
        drawParts(host, editor);
    }
    return ImGui::Button("Stock model tools", {-1.f, 0.f});
}

} // namespace live_ui::building_editor_parts
