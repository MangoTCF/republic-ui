#include "offices_view.h"
#include "native_render.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include <cstdio>

#include <windows.h>

#include "imgui.h"
#include "construction_actions.h"
#include "native_actions.h"
#include "object_list_icons.h"
#include "tesmio_api.h"

namespace live_ui {
namespace {

using Byte = unsigned char;
constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t buildingList = 0x11bb8;
constexpr std::size_t windowList = 0xcb60;
constexpr std::size_t buildingDefinition = 0x318;
constexpr std::size_t definitionType = 0x368;
constexpr int officeType = 0xc;
constexpr std::size_t buildingProgress = 0x604;
constexpr std::size_t scheduledForDemolition = 0xea8;
constexpr std::size_t assignedVehicles = 0xc70;
constexpr std::size_t assignedProjects = 0xf90;
constexpr std::size_t assignedVehicleOffice = 0x4f0;
constexpr std::size_t nameScratch = 0x1185c;
constexpr std::size_t formatNameRva = 0x351600;
constexpr std::size_t focusObjectRva = 0x3f67a0;
constexpr std::size_t openWindowRva = 0x7242f0;
constexpr std::size_t assignCoPanelOffset = 0xd4e8;
constexpr std::size_t assignCoClearRva = 0x610ca0;
constexpr std::size_t assignCoLoadSlotRva = 0x610bb0;
constexpr std::size_t assignCoSaveSlotRva = 0x615730;
constexpr std::size_t visibleBuildingsRva = 0xa30d98;
constexpr std::size_t highlightPresetRva = 0x42fc30;
constexpr std::size_t highlightColorRva = 0x4304b0;

const void* managedOffice = nullptr;

template<class T> T read(const void* ptr, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const Byte*>(ptr) + offset, sizeof value);
    return value;
}

bool readable(const void* ptr, std::size_t size)
{
    auto address = reinterpret_cast<std::uintptr_t>(ptr);
    if (!address || size > UINTPTR_MAX - address) return false;
    const auto end = address + size;
    while (address < end) {
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(reinterpret_cast<const void*>(address), &memory, sizeof memory) ||
            memory.State != MEM_COMMIT || (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
        const auto boundary = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
        if (boundary <= address) return false;
        address = boundary;
    }
    return true;
}

struct Objects {
    const void* const* first = nullptr;
    std::size_t count = 0;
    bool valid = false;
};

Objects objects(const void* owner, std::size_t offset, std::size_t limit)
{
    const auto first = read<std::uintptr_t>(owner, offset);
    const auto last = read<std::uintptr_t>(owner, offset + sizeof(void*));
    if (last < first || (last - first) % sizeof(void*) || (last - first) / sizeof(void*) > limit ||
        (last != first && !readable(reinterpret_cast<const void*>(first), last - first))) return {};
    return {reinterpret_cast<const void* const*>(first), (last - first) / sizeof(void*), true};
}

bool supportedGame(const TsmHost* host, void* game)
{
    constexpr Byte format[]{0x40, 0x55, 0x41, 0x56, 0x41, 0x57, 0xb8, 0x60, 0x10, 0x00, 0x00};
    constexpr Byte focus[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x55, 0x56, 0x57, 0x48, 0x8b, 0xec};
    constexpr Byte open[]{0x48, 0x8b, 0xc4, 0x44, 0x89, 0x48, 0x20, 0x89, 0x50, 0x10};
    return host && host->exeBase && host->exeSize > gameRva && game == host->exeBase + gameRva &&
           std::memcmp(host->exeBase + formatNameRva, format, sizeof format) == 0 &&
           std::memcmp(host->exeBase + focusObjectRva, focus, sizeof focus) == 0 &&
           std::memcmp(host->exeBase + openWindowRva, open, sizeof open) == 0;
}

bool isOffice(const void* object)
{
    if (!readable(object, buildingDefinition + sizeof(void*))) return false;
    const auto* definition = read<const void*>(object, buildingDefinition);
    return readable(definition, definitionType + sizeof(int)) && read<int>(definition, definitionType) == officeType;
}

struct Office {
    const void* object;
    const void* definition;
    char name[768]{};
    float progress = 0;
    std::size_t projects = 0;
    std::size_t vehicles = 0;
};

void readOfficeName(const TsmHost* host, void* game, Office& office)
{
    using Format = void (*)(void*, const void*, int, bool, bool);
    const auto format = reinterpret_cast<Format>(host->exeBase + formatNameRva);
    format(game, office.object, 256, true, false);
    const auto* name = reinterpret_cast<const wchar_t*>(static_cast<Byte*>(game) + nameScratch);
    int count = 0;
    while (count < 255 && name[count]) ++count;
    if (!count || !WideCharToMultiByte(CP_UTF8, 0, name, count, office.name,
                                      static_cast<int>(sizeof office.name - 1), nullptr, nullptr)) {
        std::strcpy(office.name, "Construction office");
    }
}

bool refreshOffices(const TsmHost* host, void* game, std::vector<Office>& offices)
{
    const auto buildings = objects(game, buildingList, 1'000'000);
    if (!buildings.valid) return false;
    offices.clear();
    for (std::size_t i = 0; i < buildings.count; ++i) {
        const auto* building = buildings.first[i];
        if (!isOffice(building) || !readable(building, assignedProjects + 2 * sizeof(void*)) ||
            read<Byte>(building, scheduledForDemolition)) continue;

        Office office{building, read<const void*>(building, buildingDefinition)};
        const float progress = read<float>(building, buildingProgress);
        if (!std::isfinite(progress)) continue;
        office.progress = std::clamp(progress, 0.0f, 1.0f);
        if (office.progress >= 1.0f) {
            office.projects = objects(building, assignedProjects, 65'536).count;
            const auto vehicles = objects(building, assignedVehicles, 65'536);
            for (std::size_t j = 0; j < vehicles.count; ++j) {
                const auto* vehicle = vehicles.first[j];
                if (readable(vehicle, assignedVehicleOffice + sizeof(void*)) &&
                    read<const void*>(vehicle, assignedVehicleOffice) == building) ++office.vehicles;
            }
        }
        readOfficeName(host, game, office);
        offices.push_back(office);
    }
    return true;
}

bool liveOffice(void* game, const void* object)
{
    const auto list = objects(game, buildingList, 1'000'000);
    if (!list.count || std::find(list.first, list.first + list.count, object) == list.first + list.count)
        return false;
    return isOffice(object) && readable(object, scheduledForDemolition + 1) &&
           !read<Byte>(object, scheduledForDemolition);
}

void openStockOffice(const TsmHost* host, void* game, const void* office)
{
    if (!liveOffice(game, office)) return;
    using Open = void (*)(void*, int, const void*, int, int, int, int, double, void*);
    const auto open = reinterpret_cast<Open>(host->exeBase + openWindowRva);
    open(game, 2, office, 0, 0, 0, 0, 0.0, nullptr);
    managedOffice = office;
}

void focusOffice(const TsmHost* host, void* game, const void* office)
{
    if (!liveOffice(game, office)) return;
    using Focus = void (*)(void*, const void*, int);
    const auto focus = reinterpret_cast<Focus>(host->exeBase + focusObjectRva);
    focus(game, office, 0);
}

} // namespace

bool constructionOfficeManagementOpen(const TsmHost* host, void* game)
{
    if (!managedOffice) return false;
    if (supportedGame(host, game) && native::worldInfo(game).valid) {
        const auto windows = objects(game, windowList, 4096);
        for (std::size_t i = 0; i < windows.count; ++i) {
            const auto* window = windows.first[i];
            if (readable(window, 0x24c) && !read<Byte>(window, 0) &&
                read<const void*>(window, 0x240) == managedOffice && read<int>(window, 0x248) == 0)
                return true;
        }
    }
    managedOffice = nullptr;
    return false;
}

bool writableMem(const void* ptr, std::size_t size)
{
    auto address = reinterpret_cast<std::uintptr_t>(ptr);
    if (!address || size > UINTPTR_MAX - address) return false;
    const auto end = address + size;
    while (address < end) {
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(reinterpret_cast<const void*>(address), &memory, sizeof memory) ||
            memory.State != MEM_COMMIT || (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
            !(memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
            return false;
        const auto boundary = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
        if (boundary <= address) return false;
        address = boundary;
    }
    return true;
}

void drawAssignCoTool(const TsmHost* host, void* game, bool mayAct)
{
    auto* panel = read<Byte*>(game, assignCoPanelOffset);
    if (!panel || !readable(panel, 0x1b0)) return;

    ImGui::PushID("AssignCoTool");
    ImGui::BeginDisabled(!mayAct);

    // Quick selection slots 1..9, 0 (panel + 0x180..0x188, stride 0x20)
    const auto slotsFirst = read<std::uintptr_t>(panel, 0x180);
    const auto slotsEnd = read<std::uintptr_t>(panel, 0x188);
    if (slotsFirst && slotsEnd >= slotsFirst && (slotsEnd - slotsFirst) % 0x20 == 0) {
        const std::size_t slotCount = std::min<std::size_t>((slotsEnd - slotsFirst) / 0x20, 10);
        if (slotCount > 0 && readable(reinterpret_cast<const void*>(slotsFirst), slotCount * 0x20)) {
            ImGui::TextUnformatted("Quick selection (LMB: load, RMB: save)");
            const auto activeSlot = read<std::uintptr_t>(panel, 0x178);
            const auto loadSlot = reinterpret_cast<void (*)(void*, void*)>(host->exeBase + assignCoLoadSlotRva);
            const auto saveSlot = reinterpret_cast<void (*)(void*, void*)>(host->exeBase + assignCoSaveSlotRva);
            const auto clearPanel = reinterpret_cast<void (*)(void*)>(host->exeBase + assignCoClearRva);
            for (std::size_t i = 0; i < slotCount; ++i) {
                if (i) ImGui::SameLine();
                const auto slotAddr = slotsFirst + i * 0x20;
                const auto* slotPtr = reinterpret_cast<const Byte*>(slotAddr);
                const auto b0 = read<std::uintptr_t>(slotPtr, 8);
                const auto b1 = read<std::uintptr_t>(slotPtr, 0x10);
                const std::size_t n = (b1 >= b0 && (b1 - b0) % sizeof(void*) == 0) ? (b1 - b0) / sizeof(void*) : 0;
                const bool selected = activeSlot == slotAddr;
                char label[16];
                std::snprintf(label, sizeof label, n ? "%zu*" : "%zu", (i + 1) % 10);
                if (selected) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                if (ImGui::SmallButton(label)) {
                    if (writableMem(panel + 0xd8, sizeof(std::uintptr_t)) &&
                        writableMem(panel + 0x178, sizeof(std::uintptr_t))) {
                        if (activeSlot) saveSlot(panel, reinterpret_cast<void*>(activeSlot));
                        const auto start = read<std::uintptr_t>(panel, 0xd0);
                        std::memcpy(panel + 0xd8, &start, sizeof start);
                        clearPanel(panel);
                        loadSlot(panel, reinterpret_cast<void*>(slotAddr + 8));
                        std::memcpy(panel + 0x178, &slotAddr, sizeof slotAddr);
                    }
                }
                if (selected) ImGui::PopStyleColor();
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                    saveSlot(panel, reinterpret_cast<void*>(slotAddr));
                    if (writableMem(panel + 0x178, sizeof(std::uintptr_t)))
                        std::memcpy(panel + 0x178, &slotAddr, sizeof slotAddr);
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                    live_ui::tooltip("Slot %zu (%zu offices)", (i + 1) % 10, n);
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear")) {
                if (writableMem(panel + 0xd8, sizeof(std::uintptr_t)) && writableMem(panel + 0x178, sizeof(std::uintptr_t))) {
                    const auto start = read<std::uintptr_t>(panel, 0xd0);
                    std::memcpy(panel + 0xd8, &start, sizeof start);
                    std::uintptr_t zero = 0;
                    std::memcpy(panel + 0x178, &zero, sizeof zero);
                    clearPanel(panel);
                }
            }
        }
    }

    // 5 assignment modes (panel + 8)
    if (writableMem(panel + 8, sizeof(int))) {
        int mode = read<int>(panel, 8);
        const bool maintenance = read<int>(game, 0x5e4) > 0;
        const auto modeButton = [&](const char* label, int value) {
            const bool changed = ImGui::RadioButton(label, &mode, value);
            if (changed || ImGui::IsItemClicked()) {
                std::memcpy(panel + 8, &value, sizeof value);
                const auto* tool = read<const char*>(game, 0xd4c8);
                if (!tool || !readable(tool, 10) || std::strcmp(tool, "assign_co") != 0)
                    native::openWorldPanel(game, native::WorldPanel::Offices);
            }
        };
        modeButton("Assign construction office mode", 0);
        modeButton("Assign construction mode", 1);
        if (maintenance) {
            modeButton("Assign reconstruction mode", 2);
            modeButton("Assign machine replacement mode", 3);
        }
        modeButton("Cancel construction mode", 4);
    }

    // Selected construction offices (panel + 0xd0..0xd8) & resource capabilities (panel + 0x118..0x120, 0xc0+i)
    const auto selected = objects(panel, 0xd0, 4096);
    ImGui::Separator();
    ImGui::Text("Selected construction offices (%zu)", selected.valid ? selected.count : 0);
    const auto caps = objects(panel, 0x118, 64);
    if (caps.valid && caps.count > 0) {
        const float iconSide = ImGui::GetTextLineHeight() * 1.15f;
        for (std::size_t i = 0; i < caps.count; ++i) {
            const auto* res = static_cast<const Byte*>(caps.first[i]);
            if (!res || !readable(res, 0x50)) continue;
            const auto icon = managedSprite(host, read<const void*>(res, 0x48));
            if (!icon.image) continue;
            if (i) ImGui::SameLine(0.f, 2.f);
            const bool hasCap = read<Byte>(panel, 0xc0 + i) != 0;
            ImGui::ImageWithBg(icon.image, {iconSide, iconSide}, icon.min, icon.max, {},
                               hasCap ? ImVec4{1, 1, 1, 1} : ImVec4{1, 1, 1, .25f});
        }
    }
    if (selected.valid && selected.count > 0) {
        const float listH = std::min(160.f, ImGui::GetTextLineHeightWithSpacing() * float(std::min<std::size_t>(selected.count, 6)) + 8.f);
        if (ImGui::BeginChild("SelectedOfficesList", {0, listH}, true)) {
            int removeIdx = -1;
            for (std::size_t i = 0; i < selected.count; ++i) {
                const auto* office = selected.first[i];
                if (!office || !readable(office, buildingDefinition + sizeof(void*))) continue;
                ImGui::PushID(office);
                if (ImGui::SmallButton("X")) removeIdx = static_cast<int>(i);
                ImGui::SameLine();
                const auto* def = read<const void*>(office, buildingDefinition);
                objectListIcon(buildingListIcon(host, game, def));
                Office temp{office, def};
                readOfficeName(host, game, temp);
                if (ImGui::Selectable(temp.name[0] ? temp.name : "Construction office", false)) focusOffice(host, game, office);
                ImGui::PopID();
            }
            if (removeIdx >= 0 && writableMem(panel + 0xd0, 2 * sizeof(std::uintptr_t))) {
                const auto first = read<std::uintptr_t>(panel, 0xd0);
                const auto last = read<std::uintptr_t>(panel, 0xd8);
                auto* ptrs = reinterpret_cast<const void**>(first);
                const std::size_t n = (last - first) / sizeof(void*);
                const auto idx = static_cast<std::size_t>(removeIdx);
                if (idx < n && writableMem(ptrs, n * sizeof(void*))) {
                    for (std::size_t j = idx; j + 1 < n; ++j) ptrs[j] = ptrs[j + 1];
                    const auto newLast = last - sizeof(void*);
                    std::memcpy(panel + 0xd8, &newLast, sizeof newLast);
                    reinterpret_cast<void (*)(void*)>(host->exeBase + assignCoClearRva)(panel);
                }
            }
        }
        ImGui::EndChild();
    } else {
        ImGui::TextDisabled("No construction offices selected");
    }

    ImGui::EndDisabled();
    ImGui::PopID();
}

bool drawConstructionOffices(const TsmHost* host, void* game)
{
    const auto* toolPtr = read<const char*>(game, 0xd4c8);
    const bool assignToolOn = toolPtr && readable(toolPtr, 10) && std::strcmp(toolPtr, "assign_co") == 0;
    const auto world = native::worldInfo(game, assignToolOn);
    if (!world.valid || !supportedGame(host, game)) return false;
    static std::vector<Office> offices;
    static double refreshAt = 0;
    static int lastFrame = 0;
    static ImGuiTextFilter filter;
    const auto now = ImGui::GetTime();
    const auto frame = ImGui::GetFrameCount();
    if (lastFrame + 1 < frame || now >= refreshAt) {
        if (!refreshOffices(host, game, offices)) return false;
        refreshAt = now + .75;
    }
    lastFrame = frame;

    const bool mayAct = !world.speedLocked && !world.nativeModalOpen;
    ImGui::PushID("Construction offices");
    if (offices.empty()) {
        ImGui::TextDisabled("No construction offices in this republic.");
        ImGui::PopID();
        return true;
    }

    const auto ready = std::count_if(offices.begin(), offices.end(), [](const Office& office) {
        return office.progress >= 1.0f;
    });
    ImGui::Text("%d completed, %d under construction", static_cast<int>(ready),
                static_cast<int>(offices.size() - ready));
    filter.Draw("Filter offices", 160);
    static std::vector<const Office*> filtered;
    filtered.clear();
    for (const auto& office : offices) {
        if (filter.PassFilter(office.name)) filtered.push_back(&office);
    }
    if (filtered.empty()) ImGui::TextDisabled("No offices match the filter.");
    constexpr auto tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY;
    if (!filtered.empty() && ImGui::BeginTable("Office list", 5, tableFlags)) {
        ImGui::TableSetupColumn("Office", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Vehicles", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Projects", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(filtered.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto& office = *filtered[i];
                ImGui::PushID(office.object);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                objectListIcon(buildingListIcon(host, game, office.definition));
                ImGui::TextUnformatted(office.name);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) live_ui::tooltip("%s", office.name);
                ImGui::TableNextColumn();
                if (office.progress >= 1.0f) ImGui::TextUnformatted("Built");
                else ImGui::Text("%.0f%%", std::floor(office.progress * 100.0f));
                ImGui::TableNextColumn();
                ImGui::Text("%d", static_cast<int>(office.vehicles));
                ImGui::TableNextColumn();
                ImGui::Text("%d", static_cast<int>(office.projects));
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(!mayAct);
                if (ImGui::SmallButton("Focus")) focusOffice(host, game, office.object);
                ImGui::SameLine();
                if (ImGui::SmallButton("Manage")) openStockOffice(host, game, office.object);
                ImGui::EndDisabled();
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }
    ImGui::PopID();
    return true;
}

void drawAssignCoFloating(const TsmHost* host, void* game)
{
    const auto world = native::worldInfo(game, true);
    if (!world.valid || !supportedGame(host, game)) return;
    ImGui::SetNextWindowSize({360.f, 0.f}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Construction offices assign tool", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        drawAssignCoTool(host, game, !world.speedLocked && !world.nativeModalOpen);
        if (ImGui::Button("Close tool (Esc)")) {
            constexpr std::size_t activeSidebarOffset = 0xc6f0;
            const auto* activePanel = read<const char*>(game, activeSidebarOffset);
            if (activePanel && readable(activePanel, 12) && std::strcmp(activePanel + 1, "const_offi") == 0 &&
                writableMem(static_cast<Byte*>(game) + activeSidebarOffset, sizeof(void*))) {
                void* nullPanel = nullptr;
                std::memcpy(static_cast<Byte*>(game) + activeSidebarOffset, &nullPanel, sizeof nullPanel);
            }
            construction::cancelPlacement(game);
        }
    }
    ImGui::End();
}

void renderAssignCoHighlights(const TsmHost* host, void* game)
{
    if (!supportedGame(host, game)) return;
    const auto* panel = read<const Byte*>(game, assignCoPanelOffset);
    if (!panel || !readable(panel, 0x1b0)) return;
    const auto visible = objects(host->exeBase, visibleBuildingsRva, 65536);
    if (!visible.valid || !visible.count) return;
    const auto* hovered = read<const void*>(panel, 0x1a8);
    const auto excluded = objects(panel, 0x90, 4096);
    const auto isVisible = [&](const void* building) {
        if (!building || building == hovered) return false;
        for (std::size_t i = 0; i < visible.count; ++i)
            if (visible.first[i] == building) return true;
        return false;
    };
    const auto isExcluded = [&](const void* building) {
        if (!excluded.valid) return false;
        for (std::size_t i = 0; i < excluded.count; ++i)
            if (excluded.first[i] == building) return true;
        return false;
    };
    using HighlightPreset = void (*)(void*, const void*, int, int, char);
    using HighlightColor = void (*)(void*, const void*, int, const float*, char);
    const auto drawPreset = reinterpret_cast<HighlightPreset>(host->exeBase + highlightPresetRva);
    const auto drawColor = reinterpret_cast<HighlightColor>(host->exeBase + highlightColorRva);
    // Selected construction offices (panel + 0xd0..0xd8): stock sky-blue {0.4, 0.7, 1.0, 0.6}
    const auto selected = objects(panel, 0xd0, 4096);
    if (selected.valid) {
        constexpr float officeColor[4]{0.4f, 0.7f, 1.0f, 0.6f};
        for (std::size_t i = 0; i < selected.count; ++i)
            if (isVisible(selected.first[i])) drawColor(game, selected.first[i], 0, officeColor, 0);
    }
    // Assigned sites (panel + 0xe8..0xf0): stock preset 0 (green)
    const auto assigned = objects(panel, 0xe8, 4096);
    if (assigned.valid) {
        for (std::size_t i = 0; i < assigned.count; ++i)
            if (!isExcluded(assigned.first[i]) && isVisible(assigned.first[i]))
                drawPreset(game, assigned.first[i], 0, 0, 0);
    }
    // Partially-assigned / secondary sites (panel + 0x100..0x108): stock soft green {0.1, 0.8, 0.1, 0.35}
    const auto partial = objects(panel, 0x100, 4096);
    if (partial.valid) {
        constexpr float partialColor[4]{0.1f, 0.8f, 0.1f, 0.35f};
        for (std::size_t i = 0; i < partial.count; ++i)
            if (!isExcluded(partial.first[i]) && isVisible(partial.first[i]))
                drawColor(game, partial.first[i], 0, partialColor, 0);
    }
}

} // namespace live_ui
