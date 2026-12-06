#include "building_editor_construction.h"

#include "native_render.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <limits>
#include <string>

namespace live_ui::building_editor_construction {
namespace {

constexpr std::size_t editorOwnerRva = 0x9e0360, languageRva = 0x9e15a0, languageLookupRva = 0x8b1930;
constexpr std::size_t addPhaseRva = 0x0cd480, removePhaseRva = 0x0cd5d0, setCoefficientRva = 0x117020;
constexpr std::size_t workLabelRva = 0x1242e0;
constexpr std::size_t gameRva = 0xa1ef20, currencyLanguageRva = 0x9e0398;
constexpr std::size_t refreshEstimatesRva = 0x0cba30, rubleCostRva = 0x2c6660, dollarCostRva = 0x2c6720;
constexpr std::size_t priceTextRva = 0x355080, convertMassRva = 0x336380, massTextRva = 0x7a2bf0;
constexpr std::size_t volumeTextRva = 0x7a3360, energyTextRva = 0x7a3230;
constexpr std::size_t connectPartRva = 0x0cd6c0, removePartRva = 0x0cd770;
constexpr std::size_t addPositionRva = 0x0cd810, removePositionRva = 0x0cdd70;
constexpr std::size_t sceneRayOriginRva = 0xa33dd0, sceneRayDirectionRva = 0xa33e00;
constexpr std::size_t phasesOffset = 0x330, workTypesOffset = 0x348, costsOffset = 0x360;
constexpr std::size_t coefficientFieldOffset = 0x378, estimateOffset = 0x380, selectedPhaseOffset = 0x3a4;
constexpr std::size_t selectedPositionOffset = 0x3a0, objectSelectionOffset = 0x1d8;
constexpr std::size_t customMeshOffset = 0x1f0, elementMeshOffset = 0xc8, elementCollisionOffset = 0x130;
constexpr std::size_t selectedPartOffset = 0x4c, partSelectedOffset = 0x140, previewMeshOffset = 0x7d8;
constexpr std::size_t meshPartCount = 0x44, meshPartData = 0x58, meshPartSize = 0xf8, meshPartNameOffset = 8;
constexpr std::size_t meshPartBoundsOffset = 0xcc, meshPartBoundsCount = 6;
constexpr std::size_t phaseSize = 0x58, phaseTypeOffset = 0, phaseCostOffset = 4, phaseCoefficientOffset = 8;
constexpr std::size_t phasePartsOffset = 0x10, cranePositionsOffset = 0x28, craneHeadingsOffset = 0x40;
constexpr std::size_t resourceCatalogOffset = 0xc350, resourceSize = 0x380, estimateRowSize = 0x10;
constexpr std::size_t estimateAmountOffset = 8;
constexpr std::size_t resourceLabelOffset = 0x40, resourceCategoryOffset = 0x44, resourceTextureOffset = 0x48;
constexpr std::size_t resourcePriceUsdOffset = 0x58, resourcePriceRubOffset = 0x5c;
constexpr std::size_t maximumPhases = 4096;
constexpr std::size_t maximumPositions = 8, positionSize = 3 * sizeof(float);
constexpr float headingStep = 0.17453292f, headingSnap = 0.08726646f, fullTurn = 6.2831855f;
constexpr float radiansToDegrees = 57.29578f;
constexpr int coefficientLength = 8;

template<class T> T read(const void* ptr, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const unsigned char*>(ptr) + offset, sizeof value);
    return value;
}

template<class T> void write(void* ptr, std::size_t offset, const T& value)
{
    std::memcpy(static_cast<unsigned char*>(ptr) + offset, &value, sizeof value);
}

template<class Function> Function entry(const TsmHost* host, std::size_t rva)
{
    return reinterpret_cast<Function>(host->exeBase + rva);
}

template<std::size_t Size> bool bytesAt(const TsmHost* host, std::size_t rva, const unsigned char (&bytes)[Size])
{
    return rva < host->exeSize && Size <= host->exeSize - rva && std::memcmp(host->exeBase + rva, bytes, Size) == 0;
}

struct NativeList {
    const void* first = nullptr;
    std::size_t count = 0;
    bool valid = false;
};

NativeList list(const TsmHost* host, const void* owner, std::size_t offset, std::size_t stride)
{
    const auto first = read<std::uintptr_t>(owner, offset);
    const auto end = read<std::uintptr_t>(owner, offset + sizeof(void*));
    const auto limit = read<std::uintptr_t>(owner, offset + 2 * sizeof(void*));
    if (end < first || limit < end || (end - first) % stride || (limit - first) % stride ||
        (end - first) / stride > maximumPhases || (limit && !first) ||
        (end != first && !host->readablePtr(reinterpret_cast<const void*>(first), end - first))) return {};
    return {reinterpret_cast<const void*>(first), (end - first) / stride, true};
}

std::string utf8(const TsmHost* host, const wchar_t* label, const char* fallback)
{
    constexpr int maxLength = 128;
    if (!host->readablePtr(label, maxLength * sizeof(wchar_t))) return fallback;
    const auto* end = std::wmemchr(label, L'\0', maxLength);
    if (!end || end == label) return fallback;
    std::array<char, maxLength * 4> utf8{};
    const int size = WideCharToMultiByte(CP_UTF8, 0, label, int(end - label), utf8.data(), int(utf8.size()), nullptr, nullptr);
    return size > 0 ? std::string(utf8.data(), size) : fallback;
}

std::string localized(const TsmHost* host, int id, const char* fallback)
{
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Lookup>(host->exeBase, languageLookupRva);
    return lookup && id ? utf8(host, lookup(host->exeBase + languageRva, id), fallback) : fallback;
}

std::string workLabel(const TsmHost* host, const NativeList& workTypes, unsigned index)
{
    if (index >= workTypes.count) return "Unknown phase type";
    const auto type = read<int>(workTypes.first, index * sizeof(int));
    const auto id = entry<int (*)(int)>(host, workLabelRva)(type);
    return localized(host, id, "Unknown phase type");
}

const char* costToken(const TsmHost* host, const NativeList& costs, unsigned index)
{
    if (index >= costs.count) return nullptr;
    const auto* label = read<const char*>(costs.first, index * sizeof(const char*));
    constexpr int maxLength = 32;
    return host->readablePtr(label, maxLength) && *label && std::memchr(label, '\0', maxLength) ? label : nullptr;
}

void* phaseAt(const NativeList& phases, std::size_t index)
{
    return index < phases.count ? read<void*>(phases.first, index * sizeof(void*)) : nullptr;
}

NativeList previewParts(const TsmHost* host, const void* editor)
{
    const auto* mesh = read<const void*>(editor, previewMeshOffset);
    if (!mesh) return {nullptr, 0, true};
    if (!host->readablePtr(mesh, meshPartData + sizeof(void*))) return {};
    const auto count = read<unsigned>(mesh, meshPartCount);
    const auto* parts = read<const void*>(mesh, meshPartData);
    if (count > maximumPhases || (count && !host->readablePtr(parts, count * meshPartSize))) return {};
    return {parts, count, true};
}

std::string partLabel(const TsmHost* host, const NativeList& mesh, unsigned id)
{
    const auto fallback = "Part " + std::to_string(id + 1);
    if (id >= mesh.count) return fallback;
    const auto* name = static_cast<const char*>(mesh.first) + id * meshPartSize + meshPartNameOffset;
    constexpr int maxLength = int(meshPartBoundsOffset - meshPartNameOffset);
    const auto* end = static_cast<const char*>(std::memchr(name, '\0', maxLength));
    if (!end || end == name) return fallback;
    std::array<wchar_t, maxLength + 1> wide{};
    const int converted = MultiByteToWideChar(CP_ACP, 0, name, int(end - name), wide.data(), int(wide.size()) - 1);
    return converted > 0 ? utf8(host, wide.data(), fallback.c_str()) : fallback;
}

void* coefficientField(const TsmHost* host, const void* editor)
{
    auto* field = read<void*>(editor, coefficientFieldOffset);
    if (!host->readablePtr(field, 0x228) || !host->readablePtr(read<void*>(field, 0x18), 0x70) ||
        !host->readablePtr(read<void*>(field, 0x220), sizeof(void*))) return nullptr;
    return field;
}

bool estimateHandlers(const TsmHost* host)
{
    constexpr unsigned char rebuild[]{0x48,0x8b,0xc4,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57};
    constexpr unsigned char rebuildCall[]{0x48,0x8b,0xce,0xe8,0x63,0x82,0xfd,0xff,0x4c,0x8d,0xb6,0x80,0x03,0x00,0x00};
    constexpr unsigned char price[]{0x4c,0x8b,0x0a,0x45,0x33,0xd2,0x4c,0x8b,0x5a,0x08,0x0f,0x57,0xe4};
    constexpr unsigned char priceText[]{0x40,0x53,0x41,0x55,0x48,0x81,0xec,0x98,0x00,0x00,0x00,0x48};
    constexpr unsigned char mass[]{0x48,0x83,0xec,0x38,0x0f,0x29,0x74,0x24,0x20,0x48,0x8d,0x15};
    constexpr unsigned char massText[]{0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x40,0x33,0xc0};
    constexpr unsigned char volumeText[]{0x48,0x83,0xec,0x48,0x33,0xc0,0x0f,0x29,0x74,0x24,0x30,0x0f};
    constexpr unsigned char energyText[]{0x48,0x83,0xec,0x48,0x0f,0x29,0x74,0x24,0x30,0x33,0xc0,0x0f};
    return bytesAt(host, 0x0f37c5, rebuildCall) && bytesAt(host, refreshEstimatesRva, rebuild) &&
           bytesAt(host, rubleCostRva, price) && bytesAt(host, dollarCostRva, price) && bytesAt(host, priceTextRva, priceText) &&
           bytesAt(host, convertMassRva, mass) && bytesAt(host, massTextRva, massText) &&
           bytesAt(host, volumeTextRva, volumeText) && bytesAt(host, energyTextRva, energyText);
}

bool partHandlers(const TsmHost* host)
{
    constexpr unsigned char select[]{0xc6,0x86,0x40,0x01,0x00,0x00,0x01,0x89,0x56,0x4c};
    constexpr unsigned char connect[]{0x89,0x54,0x24,0x10,0x48,0x83,0xec,0x28,0x48,0x8b,0x81,0xd8,0x07};
    constexpr unsigned char remove[]{0x48,0x83,0xec,0x28,0x48,0x8b,0x81,0xd8,0x07,0x00,0x00,0x48,0x85};
    return bytesAt(host, 0x0f52c6, select) && bytesAt(host, connectPartRva, connect) && bytesAt(host, removePartRva, remove);
}

bool positionHandlers(const TsmHost* host)
{
    constexpr unsigned char add[]{0x48,0x8b,0xc4,0x55,0x57,0x48,0x8d,0xa8,0x28,0xff,0xff,0xff};
    constexpr unsigned char remove[]{0x40,0x57,0x48,0x83,0xec,0x20,0x8b,0x91,0xa4,0x03,0x00,0x00,0x48,0x8b,0xf9};
    constexpr unsigned char addCall[]{0x48,0x8b,0xce,0xe8,0x5b,0x81,0xfd,0xff};
    constexpr unsigned char removeCall[]{0xe8,0xf1,0x82,0x01,0x00};
    constexpr unsigned char select[]{0x41,0x89,0x9c,0x24,0xa0,0x03,0x00,0x00};
    constexpr unsigned char snap[]{0xf3,0x41,0x0f,0x59,0xc7,0xf3,0x0f,0x5e,0x05,0xa8,0xf2,0x88,0x00,0xf3,0x0f,0x2c,0xc0};
    constexpr unsigned char stepValue[]{0xc2,0xb8,0x32,0x3e};
    constexpr unsigned char snapValue[]{0xc2,0xb8,0xb2,0x3d};
    constexpr unsigned char turnValue[]{0xdb,0x0f,0xc9,0x40};
    constexpr unsigned char degreesValue[]{0xe1,0x2e,0x65,0x42};
    return host->exeSize >= sceneRayDirectionRva + positionSize && bytesAt(host, addPositionRva, add) &&
           bytesAt(host, removePositionRva, remove) && bytesAt(host, 0x0f56ad, addCall) &&
           bytesAt(host, 0x0b5a7a, removeCall) && bytesAt(host, 0x0bb25a, select) && bytesAt(host, 0x0c29bb, snap) &&
           bytesAt(host, 0x951250, stepValue) && bytesAt(host, 0x9511e4, snapValue) &&
           bytesAt(host, 0x951d40, turnValue) && bytesAt(host, 0x952050, degreesValue);
}

bool estimateInputsReady(const TsmHost* host, const void* editor, const NativeList& phases,
                         const NativeList& costs, const NativeList& mesh)
{
    if (!mesh.valid || !list(host, editor, estimateOffset, estimateRowSize).valid) return false;
    const auto* game = host->exeBase + gameRva;
    if (!list(host, game, resourceCatalogOffset, resourceSize).count) return false;
    for (std::size_t i = 0; i < phases.count; ++i) {
        const auto* phase = phaseAt(phases, i);
        if (!host->readablePtr(phase, phaseSize) || !costToken(host, costs, read<unsigned>(phase, phaseCostOffset)) ||
            !std::isfinite(read<float>(phase, phaseCoefficientOffset))) return false;
        const auto connected = list(host, phase, phasePartsOffset, sizeof(unsigned));
        if (!connected.valid || (connected.count && !read<const void*>(editor, previewMeshOffset))) return false;
        for (std::size_t j = 0; j < connected.count; ++j) {
            const auto part = read<unsigned>(connected.first, j * sizeof(unsigned));
            if (part >= mesh.count) continue; // Stock ignores part indices absent from the mesh.
            const auto* record = static_cast<const unsigned char*>(mesh.first) + part * meshPartSize;
            for (std::size_t k = 0; k < meshPartBoundsCount; ++k)
                if (!std::isfinite(read<float>(record, meshPartBoundsOffset + k * sizeof(float)))) return false;
        }
    }
    return true;
}

int displayInteger(float value)
{
    return double(value) < std::numeric_limits<int>::min() || double(value) > std::numeric_limits<int>::max() ?
        std::numeric_limits<int>::min() : int(value);
}

std::string estimateAmount(const TsmHost* host, const void* game, const void* resource, float amount)
{
    const auto category = read<int>(resource, resourceCategoryOffset);
    if (category == -1) return std::to_string(displayInteger(amount));
    using Format = const wchar_t* (*)(const void*, float);
    if (category == -2) return utf8(host, entry<Format>(host, volumeTextRva)(game, amount), "");
    if (category == -5) return utf8(host, entry<Format>(host, energyTextRva)(game, amount), "");
    using MassFormat = const wchar_t* (*)(const void*, float, bool, bool);
    const bool special = resource == read<const void*>(game, 0xc428) || resource == read<const void*>(game, 0xc430);
    if (!special) amount = entry<float (*)(const void*, float)>(host, convertMassRva)(game, amount);
    return utf8(host, entry<MassFormat>(host, massTextRva)(game, amount, special, false), "");
}

void drawEstimates(const TsmHost* host, void* editor, const NativeList& phases, const NativeList& costs, const NativeList& mesh)
{
    if (!estimateHandlers(host)) return;
    ImGui::SeparatorText(localized(host, 0x1118c, "Total cost").c_str());
    if (!estimateInputsReady(host, editor, phases, costs, mesh)) {
        ImGui::TextDisabled("Estimate unavailable");
        return;
    }

    entry<void (*)(void*)>(host, refreshEstimatesRva)(editor);
    const auto quantities = list(host, editor, estimateOffset, estimateRowSize);
    if (!quantities.valid) return;
    for (std::size_t i = 0; i < quantities.count; ++i) {
        const auto* row = static_cast<const unsigned char*>(quantities.first) + i * estimateRowSize;
        const auto* resource = read<const void*>(row, 0);
        if (!host->readablePtr(resource, resourcePriceRubOffset + sizeof(float)) || !std::isfinite(read<float>(row, estimateAmountOffset)) ||
            !std::isfinite(read<float>(resource, resourcePriceUsdOffset)) || !std::isfinite(read<float>(resource, resourcePriceRubOffset))) return;
    }

    auto* game = host->exeBase + gameRva;
    const auto* nativeQuantities = static_cast<const unsigned char*>(editor) + estimateOffset;
    using EstimateCost = float (*)(const void*, const void*, bool, float);
    const float rubles = entry<EstimateCost>(host, rubleCostRva)(game, nativeQuantities, false, 0.f);
    const float dollars = entry<EstimateCost>(host, dollarCostRva)(game, nativeQuantities, false, 0.f);
    if (!std::isfinite(rubles) || !std::isfinite(dollars)) return;

    const auto currencyLocale = read<unsigned>(host->exeBase, currencyLanguageRva);
    const auto rubleTitle = localized(host, 0x57c, "Price if funded with rubles");
    ImGui::TextWrapped("%s: %d%s", rubleTitle.c_str(), displayInteger(rubles), currencyLocale - 1 < 2 ? "R" : "\xe2\x82\xbd");
    review::nameHoverRegion("Construction ruble estimate");
    using PriceText = const wchar_t* (*)(void*, double, bool, bool);
    const auto dollarValue = utf8(host, entry<PriceText>(host, priceTextRva)(game, double(dollars), false, false), "");
    const auto dollarTitle = localized(host, 0x57d, "Price if funded with dollars");
    ImGui::TextWrapped("%s: $%s", dollarTitle.c_str(), dollarValue.c_str());
    review::nameHoverRegion("Construction dollar estimate");

    if (!quantities.count || !ImGui::BeginTable("##construction quantities", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) return;
    ImGui::TableSetupColumn("Resource", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Quantity", ImGuiTableColumnFlags_WidthFixed);
    for (std::size_t i = 0; i < quantities.count; ++i) {
        const auto* row = static_cast<const unsigned char*>(quantities.first) + i * estimateRowSize;
        const auto* resource = read<const void*>(row, 0);
        const auto category = read<int>(resource, resourceCategoryOffset);
        if (category == -3 || category == -4) continue;
        const auto label = localized(host, category == -1 ? 0x209 : read<int>(resource, resourceLabelOffset), "Resource");
        const auto amount = estimateAmount(host, game, resource, read<float>(row, estimateAmountOffset));
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        const auto icon = managedSprite(host, read<const void*>(resource, resourceTextureOffset));
        if (icon.image) {
            const float size = ImGui::GetTextLineHeight();
            ImGui::Image(icon.image, {size, size}, icon.min, icon.max);
            ImGui::SameLine();
        }
        ImGui::TextWrapped("%s", label.c_str());
        ImGui::TableSetColumnIndex(1);
        ImGui::TextUnformatted(amount.c_str());
        review::nameHoverRegion(("Construction estimate resource " + label).c_str());
    }
    ImGui::EndTable();
}

int choice(const char* id, const char* value, bool previous, bool next, const char* previousReview, const char* nextReview)
{
    int step = 0;
    ImGui::PushID(id);
    ImGui::BeginDisabled(!previous);
    if (ImGui::ArrowButton("##previous", ImGuiDir_Left)) step = -1;
    review::nameItem(previousReview);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!next);
    if (ImGui::ArrowButton("##next", ImGuiDir_Right)) step = 1;
    review::nameItem(nextReview);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextWrapped("%s", value);
    ImGui::PopID();
    return step;
}

void drawCoefficient(const TsmHost* host, void* phase, void* field)
{
    const auto label = localized(host, 0x11198, "Cost coefficient");
    ImGui::TextUnformatted(label.c_str());
    const float current = read<float>(phase, phaseCoefficientOffset);
    std::array<char, 48> buffer{};
    if (std::isfinite(current)) std::snprintf(buffer.data(), buffer.size(), "%.2f", double(current));
    ImGui::SetNextItemWidth(-1.f);
    const bool submitted = ImGui::InputText("##phase coefficient", buffer.data(), buffer.size(),
                                            ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_EnterReturnsTrue |
                                            ImGuiInputTextFlags_AutoSelectAll);
    review::nameItem("Cost coefficient");
    ImGui::SetItemTooltip("Press Enter to apply");
    if (!submitted) return;
    auto* end = buffer.data() + std::strlen(buffer.data());
    if (end - buffer.data() > coefficientLength) return;
    std::replace(buffer.data(), end, ',', '.');
    float value = 0.f;
    const auto parsed = std::from_chars(buffer.data(), end, value, std::chars_format::fixed);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(value) || value < 0.f || value == current) return;
    entry<void (*)(void*, float)>(host, setCoefficientRva)(field, value);
    write(phase, phaseCoefficientOffset, value);
}

void selectMeshPart(void* editor, unsigned part)
{
    write<std::uint8_t>(editor, partSelectedOffset, 1);
    write(editor, selectedPartOffset, part);
}

void drawParts(const TsmHost* host, void* editor, unsigned phaseIndex, const void* phase, const NativeList& mesh)
{
    const auto parts = list(host, phase, phasePartsOffset, sizeof(unsigned));
    if (!parts.valid) return;
    ImGui::SeparatorText(localized(host, 0x11191, "Connected parts").c_str());
    if (!mesh.valid || !mesh.count || !partHandlers(host)) {
        ImGui::TextDisabled("%zu", parts.count);
        return;
    }

    auto selected = read<unsigned>(editor, selectedPartOffset);
    if (parts.count) {
        const auto visible = float(std::min<std::size_t>(parts.count, 4));
        const float height = ImGui::GetTextLineHeightWithSpacing() * visible + ImGui::GetStyle().WindowPadding.y * 2.f;
        if (ImGui::BeginChild("##connected phase parts", {0.f, height}, ImGuiChildFlags_Borders)) {
            for (std::size_t i = 0; i < parts.count; ++i) {
                const auto part = read<unsigned>(parts.first, i * sizeof(unsigned));
                ImGui::PushID(int(i));
                const auto label = partLabel(host, mesh, part);
                if (ImGui::Selectable(label.c_str(), part == selected && read<std::uint8_t>(editor, partSelectedOffset),
                                      part < mesh.count ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled)) {
                    selected = part;
                    selectMeshPart(editor, part);
                }
                review::nameItem(("Connected construction part " + std::to_string(i + 1)).c_str());
                ImGui::SetItemTooltip("%s", label.c_str());
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    } else {
        ImGui::TextDisabled("No connected parts");
    }

    const auto current = selected < mesh.count ? partLabel(host, mesh, selected) : "Select a mesh part";
    ImGui::SetNextItemWidth(-1.f);
    const bool choosing = ImGui::BeginCombo("##construction mesh part", current.c_str());
    review::nameItem("Construction mesh part");
    if (choosing) {
        ImGuiListClipper clipper;
        clipper.Begin(int(mesh.count));
        if (selected < mesh.count) clipper.IncludeItemByIndex(int(selected));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto part = unsigned(i);
                const auto name = partLabel(host, mesh, part);
                ImGui::PushID(i);
                if (ImGui::Selectable(name.c_str(), part == selected)) {
                    selected = part;
                    selectMeshPart(editor, part);
                }
                review::nameItem(("Construction mesh part " + std::to_string(i + 1)).c_str());
                if (part == selected) ImGui::SetItemDefaultFocus();
                ImGui::PopID();
            }
        }
        ImGui::EndCombo();
    }

    bool connected = false;
    for (std::size_t i = 0; i < parts.count; ++i)
        if (read<unsigned>(parts.first, i * sizeof(unsigned)) == selected) connected = true;
    const bool canEdit = read<unsigned>(editor, selectedPhaseOffset) == phaseIndex && selected < mesh.count;
    const auto connect = localized(host, 0x11193, "Connect part") + "###connect construction part";
    ImGui::BeginDisabled(!canEdit || connected || parts.count >= (phaseIndex ? 32u : 8u));
    if (ImGui::Button(connect.c_str())) entry<void (*)(void*, unsigned)>(host, connectPartRva)(editor, selected);
    review::nameItem("Connect part");
    ImGui::EndDisabled();
    ImGui::SameLine();
    const auto remove = localized(host, 0x11192, "Remove part") + "###remove construction part";
    ImGui::BeginDisabled(!canEdit || !connected);
    if (ImGui::Button(remove.c_str())) entry<void (*)(void*, unsigned)>(host, removePartRva)(editor, selected);
    review::nameItem("Remove part");
    ImGui::EndDisabled();
}

bool positionRayReady(const TsmHost* host, const void* editor)
{
    for (std::size_t offset = 0; offset < positionSize; offset += sizeof(float)) {
        if (!std::isfinite(read<float>(host->exeBase, sceneRayOriginRva + offset)) ||
            !std::isfinite(read<float>(host->exeBase, sceneRayDirectionRva + offset))) return false;
    }
    if (read<std::uint8_t>(editor, customMeshOffset)) {
        const auto* mesh = read<const void*>(editor, previewMeshOffset);
        if (mesh) return host->readablePtr(mesh, meshPartData + sizeof(void*));
    }
    const auto elements = list(host, editor, 0, sizeof(void*));
    if (!elements.valid) return false;
    for (std::size_t i = 0; i < elements.count; ++i) {
        const auto* element = read<const void*>(elements.first, i * sizeof(void*));
        if (!host->readablePtr(element, elementCollisionOffset + sizeof(void*))) return false;
        const auto* mesh = read<const void*>(element, elementMeshOffset);
        if (mesh && read<const void*>(element, elementCollisionOffset) &&
            !host->readablePtr(mesh, meshPartData + sizeof(void*))) return false;
    }
    return true;
}

void selectPosition(void* editor, unsigned index)
{
    // The preview picker clears the other scene selection before highlighting the position.
    write(editor, selectedPositionOffset, index);
    write(editor, objectSelectionOffset + sizeof(void*), read<void*>(editor, objectSelectionOffset));
}

float steppedHeading(float heading, int direction)
{
    // The native rotate axis adds or subtracts ten degrees, then truncates to a five-degree increment.
    const float stepped = heading + (direction > 0 ? headingStep : -headingStep);
    const int snapped = displayInteger(stepped * radiansToDegrees / 5.f);
    const float wrapped = std::fmod(float(snapped) * headingSnap, fullTurn);
    return wrapped < 0.f ? wrapped + fullTurn : wrapped;
}

void drawPositions(const TsmHost* host, void* editor, unsigned phaseIndex, const void* phase)
{
    const auto positions = list(host, phase, cranePositionsOffset, positionSize);
    if (!positions.valid) return;
    const auto headings = list(host, phase, craneHeadingsOffset, sizeof(float));
    const auto title = localized(host, 0x11194, "Cranes and fire truck positions") + " (" + std::to_string(positions.count) + ")";
    ImGui::SeparatorText(title.c_str());
    if (!positionHandlers(host) || !headings.valid || headings.count != positions.count ||
        read<unsigned>(editor, selectedPhaseOffset) != phaseIndex) return;

    const auto add = localized(host, 0x11195, "Add position") + "###add construction position";
    ImGui::BeginDisabled(positions.count >= maximumPositions || !positionRayReady(host, editor));
    const bool adding = ImGui::Button(add.c_str());
    review::nameItem("Add position");
    ImGui::EndDisabled();

    unsigned removing = unsigned(positions.count);
    if (positions.count) {
        const auto visible = float(std::min<std::size_t>(positions.count, 3));
        const float height = ImGui::GetFrameHeightWithSpacing() * visible + ImGui::GetStyle().WindowPadding.y * 2.f;
        if (ImGui::BeginChild("##construction position list", {0.f, height}, ImGuiChildFlags_Borders) &&
            ImGui::BeginTable("##position rows", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Position", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed);
            for (std::size_t i = 0; i < positions.count; ++i) {
                ImGui::PushID(int(i));
                const auto ordinal = std::to_string(i + 1);
                const auto reviewName = "construction position " + ordinal;
                const auto angleOffset = i * sizeof(float);
                const float heading = read<float>(headings.first, angleOffset);
                const float degrees = std::isfinite(heading) ? std::fmod(std::round(heading * radiansToDegrees), 360.f) : 0.f;
                std::array<char, 48> label{};
                std::snprintf(label.data(), label.size(), "%zu.   %.0f\xc2\xb0", i + 1, double(degrees));
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                if (ImGui::Selectable(label.data(), i == read<unsigned>(editor, selectedPositionOffset))) selectPosition(editor, unsigned(i));
                review::nameItem(("Construction position " + ordinal).c_str());
                ImGui::SetItemTooltip("X %.1f  Y %.1f  Z %.1f",
                                      double(read<float>(positions.first, i * positionSize)),
                                      double(read<float>(positions.first, i * positionSize + sizeof(float))),
                                      double(read<float>(positions.first, i * positionSize + 2 * sizeof(float))));
                ImGui::TableSetColumnIndex(1);
                int rotation = 0;
                ImGui::BeginDisabled(!std::isfinite(heading));
                if (ImGui::ArrowButton("##turn left", ImGuiDir_Left)) rotation = -1;
                review::nameItem(("Rotate " + reviewName + " left").c_str());
                ImGui::SameLine();
                if (ImGui::ArrowButton("##turn right", ImGuiDir_Right)) rotation = 1;
                review::nameItem(("Rotate " + reviewName + " right").c_str());
                ImGui::EndDisabled();
                if (rotation) {
                    selectPosition(editor, unsigned(i));
                    write(const_cast<void*>(headings.first), angleOffset, steppedHeading(heading, rotation));
                }
                ImGui::SameLine();
                if (ImGui::Button("Remove")) removing = unsigned(i);
                review::nameItem(("Remove " + reviewName).c_str());
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::EndChild();
    }

    if (removing < positions.count) {
        selectPosition(editor, removing);
        entry<void (*)(void*)>(host, removePositionRva)(editor);
    } else if (adding) {
        entry<void (*)(void*)>(host, addPositionRva)(editor);
    }
}

void drawPhase(const TsmHost* host, void* editor, const NativeList& workTypes, const NativeList& costs,
               unsigned selected, void* phase, void* field, const NativeList& mesh)
{
    ImGui::SeparatorText(localized(host, 0x11190, "Current phase").c_str());
    const auto type = read<unsigned>(phase, phaseTypeOffset);
    const auto cost = read<unsigned>(phase, phaseCostOffset);
    // Stock reserves index zero for groundworks, keeps costs 0 and 1 there, and excludes the final option from forward stepping.
    const int changeType = choice("phase type", workLabel(host, workTypes, type).c_str(),
                                  type < workTypes.count && type > (selected ? 1u : 0u),
                                  selected && type < workTypes.count - 2,
                                  "Previous phase type", "Next phase type");
    if (changeType) write(phase, phaseTypeOffset, unsigned(int(type) + changeType));
    ImGui::TextUnformatted(localized(host, 0x11197, "Cost").c_str());
    const auto* token = costToken(host, costs, cost);
    const int changeCost = choice("phase cost", token ? token : "Unknown phase cost",
                                  cost < costs.count && cost > (selected ? 2u : 0u),
                                  selected ? cost < costs.count - 2 : cost == 0,
                                  "Previous phase cost", "Next phase cost");
    if (changeCost) write(phase, phaseCostOffset, unsigned(int(cost) + changeCost));
    drawCoefficient(host, phase, field);

    drawParts(host, editor, selected, phase, mesh);
    if (selected) drawPositions(host, editor, selected, phase);
}

bool stockButton()
{
    const bool stock = ImGui::Button("Stock construction controls", {-1.f, 0.f});
    review::nameItem("Stock construction controls");
    return stock;
}

} // namespace

bool available(const TsmHost* host)
{
    if (!host || !host->exeBase || !host->readablePtr ||
        host->exeSize < gameRva + resourceCatalogOffset + 3 * sizeof(void*)) return false;
    constexpr unsigned char selectAndSync[]{0x44,0x89,0xb6,0xa4,0x03,0x00,0x00,0x48,0x8b,0x86,0x30,0x03,0x00,0x00,
        0x4a,0x8b,0x0c,0xe0,0xf3,0x0f,0x10,0x49,0x08,0x48,0x8b,0x8e,0x78,0x03,0x00,0x00,0xe8,0xf9,0x2e,0x02,0x00};
    constexpr unsigned char coefficientWrite[]{0x48,0x8b,0x04,0xfb,0xf3,0x0f,0x11,0x40,0x08};
    constexpr unsigned char addPhase[]{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18,0x48,0x89,0x74,0x24,0x20};
    constexpr unsigned char removePhase[]{0x48,0x89,0x5c,0x24,0x10,0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0x81,0x38,0x03,0x00,0x00};
    constexpr unsigned char setCoefficient[]{0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x30,0x0f,0x57,0xdb};
    constexpr unsigned char workLabel[]{0x85,0xc9,0x75,0x06,0xb8,0xa0,0x05,0x00,0x00,0xc3};
    constexpr unsigned char languageLookup[]{0xff,0x15,0xbf,0x65,0x7c,0x00};
    return bytesAt(host, 0x0f4104, selectAndSync) && bytesAt(host, 0x0f4e50, coefficientWrite) &&
           bytesAt(host, addPhaseRva, addPhase) && bytesAt(host, removePhaseRva, removePhase) &&
           bytesAt(host, setCoefficientRva, setCoefficient) && bytesAt(host, workLabelRva, workLabel) &&
           bytesAt(host, 0x0eb36b, languageLookup);
}

bool draw(const TsmHost* host, void* editor)
{
    if (!host->readablePtr(editor, previewMeshOffset + sizeof(void*)) ||
        read<void*>(host->exeBase, editorOwnerRva) != editor) return true;

    const auto phases = list(host, editor, phasesOffset, sizeof(void*));
    const auto workTypes = list(host, editor, workTypesOffset, sizeof(int));
    const auto costs = list(host, editor, costsOffset, sizeof(const char*));
    const auto mesh = previewParts(host, editor);
    auto* field = coefficientField(host, editor);
    if (!phases.valid || workTypes.count < 3 || costs.count < 3 || !field) return true;

    auto selected = read<unsigned>(editor, selectedPhaseOffset);
    if (selected >= phases.count) selected = 0;
    drawEstimates(host, editor, phases, costs, mesh);
    ImGui::SeparatorText(localized(host, 0x1118d, "List of phases").c_str());
    if (phases.count) {
        const auto visibleRows = float(std::min<std::size_t>(phases.count, 6));
        const float listHeight = ImGui::GetTextLineHeightWithSpacing() * visibleRows + ImGui::GetStyle().WindowPadding.y * 2.f;
        if (ImGui::BeginChild("##phase list", {0.f, listHeight}, ImGuiChildFlags_Borders)) {
            for (std::size_t i = 0; i < phases.count; ++i) {
                auto* phase = phaseAt(phases, i);
                if (!host->readablePtr(phase, phaseSize)) continue;
                const auto work = workLabel(host, workTypes, read<unsigned>(phase, phaseTypeOffset));
                const auto* cost = costToken(host, costs, read<unsigned>(phase, phaseCostOffset));
                const auto name = std::to_string(i + 1) + ". " + work + " - " + (cost ? cost : "Unknown phase cost");
                ImGui::PushID(int(i));
                if (ImGui::Selectable(name.c_str(), i == selected) && i != read<unsigned>(editor, selectedPhaseOffset)) {
                    selected = unsigned(i);
                    write(editor, selectedPhaseOffset, selected);
                    entry<void (*)(void*, float)>(host, setCoefficientRva)(field, read<float>(phase, phaseCoefficientOffset));
                }
                const auto reviewName = "Construction phase " + std::to_string(i + 1);
                review::nameItem(reviewName.c_str());
                ImGui::SetItemTooltip("%s", name.c_str());
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    } else {
        ImGui::TextDisabled("No phases yet");
    }

    auto* phase = phaseAt(phases, selected);
    const bool phaseReadable = host->readablePtr(phase, phaseSize);
    const auto add = localized(host, 0x1118f, "Add phase") + "###add construction phase";
    ImGui::BeginDisabled(phases.count == maximumPhases);
    const bool adding = ImGui::Button(add.c_str());
    review::nameItem("Add phase");
    ImGui::EndDisabled();
    ImGui::SameLine();
    const auto remove = localized(host, 0x1118e, "Remove phase") + "###remove construction phase";
    ImGui::BeginDisabled(!selected || !phaseReadable);
    const bool removing = ImGui::Button(remove.c_str());
    review::nameItem("Remove phase");
    ImGui::EndDisabled();

    if (adding) {
        entry<void (*)(void*)>(host, addPhaseRva)(editor);
    } else if (removing) {
        const auto nextIndex = selected + 1 < phases.count ? selected + 1 : 0;
        if (host->readablePtr(phaseAt(phases, nextIndex), phaseSize))
            entry<void (*)(void*, unsigned)>(host, removePhaseRva)(editor, selected);
    } else if (phaseReadable) {
        ImGui::PushID(phase);
        drawPhase(host, editor, workTypes, costs, selected, phase, field, mesh);
        ImGui::PopID();
    }

    ImGui::Spacing();
    return stockButton();
}

} // namespace live_ui::building_editor_construction
