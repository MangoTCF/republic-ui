#include "economy_view.h"
#include "compact_widgets.h"

#include "imgui.h"
#include "native_actions.h"
#include "native_render.h"
#include "object_list_icons.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace live_ui {
namespace {

using Bytes = const unsigned char*;
using LanguageString = const wchar_t* (*)(const void*, int);
constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t historyStride = 0x400;
constexpr std::size_t loanStride = 0x28;
constexpr std::size_t loansOffset = 0x10c70;
constexpr std::size_t selectedLoanOffset = 0x10c88;
constexpr std::size_t loanAmountSlider = 0x10c98;
constexpr std::size_t resourceStride = 0x380;
constexpr std::size_t cargoStride = 0x10;
constexpr std::size_t buildingDefinitionStride = 0xe98;
constexpr std::size_t resourceBrowserSelection = 0x264;
constexpr std::size_t languageRva = 0x9e15a0;
constexpr std::size_t languageIatRva = 0x8b1930;
constexpr std::size_t focusRva = 0x3f67a0;
constexpr std::size_t buildingList = 0x11bb8;
constexpr std::size_t vehicleList = 0x128c8;
constexpr int daysPerYear = 365;
constexpr int startOfMonth[]{0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 365};

template<class T> T read(Bytes bytes, std::size_t offset)
{
    T result;
    std::memcpy(&result, bytes + offset, sizeof result);
    return result;
}

template<class T> void write(Bytes bytes, std::size_t offset, T value)
{
    std::memcpy(const_cast<unsigned char*>(bytes) + offset, &value, sizeof value);
}

bool readable(Bytes first, std::size_t size, bool writeAccess = false)
{
    auto address = reinterpret_cast<std::uintptr_t>(first);
    if (!address || size > UINTPTR_MAX - address) return false;
    const auto end = address + size;
    while (address < end) {
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(reinterpret_cast<const void*>(address), &memory, sizeof memory) ||
            memory.State != MEM_COMMIT || memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
        if (writeAccess && !(memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY |
                                               PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
        const auto boundary = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
        if (boundary <= address) return false;
        address = boundary;
    }
    return true;
}

struct Span {
    Bytes first{};
    std::size_t count{};
};

Span span(Bytes owner, std::size_t offset, std::size_t stride, std::size_t limit)
{
    const auto start = read<std::uintptr_t>(owner, offset);
    const auto end = read<std::uintptr_t>(owner, offset + sizeof(void*));
    if (!start || end < start || (end - start) % stride || (end - start) / stride > limit) return {};
    return {reinterpret_cast<Bytes>(start), (end - start) / stride};
}

Span checkedSpan(Bytes owner, std::size_t offset, std::size_t stride, std::size_t limit)
{
    const auto data = span(owner, offset, stride, limit);
    if (data.count && !readable(data.first, data.count * stride)) return {};
    return data;
}

std::string utf8(const wchar_t* text)
{
    constexpr auto maxLength = 255;
    if (!text || !readable(reinterpret_cast<Bytes>(text), maxLength * sizeof(wchar_t))) return {};
    int length = 0;
    while (length < maxLength && text[length]) ++length;
    char result[maxLength * 4 + 1]{};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, length, result, sizeof result - 1, nullptr, nullptr);
    return {result, static_cast<std::size_t>(std::max(0, size))};
}

struct Economy {
    const TsmHost* host;
    Bytes game;
    LanguageString lookup;
    Span resources;

    std::string translate(int id) const
    {
        if (id <= 0 || !lookup) return {};
        return utf8(lookup(host->exeBase + languageRva, id));
    }

    std::string label(int id, const char* fallback) const
    {
        auto value = translate(id);
        return value.empty() ? std::string(fallback) : value;
    }

    bool containsResource(Bytes resource) const
    {
        const auto address = reinterpret_cast<std::uintptr_t>(resource);
        const auto start = reinterpret_cast<std::uintptr_t>(resources.first);
        return address >= start && address - start < resources.count * resourceStride &&
               (address - start) % resourceStride == 0;
    }

    std::string name(Bytes resource) const
    {
        auto lookupName = translate(read<int>(resource, 0x40));
        if (!lookupName.empty()) return lookupName;
        const auto* key = reinterpret_cast<const char*>(resource);
        return std::string(key, std::find(key, key + 32, '\0'));
    }
};

bool matchingGame(const TsmHost* host, void* game)
{
    if (!host || !host->exeBase || host->exeSize != 0xae9000 ||
        game != host->exeBase + gameRva || !native::worldInfo(game).valid) return false;
    const auto pe = read<std::uint32_t>(host->exeBase, 0x3c);
    return pe <= host->exeSize - 0x58 && read<std::uint32_t>(host->exeBase, pe) == IMAGE_NT_SIGNATURE &&
           read<std::uint32_t>(host->exeBase, pe + 8) == 0x6b05a574;
}

Economy model(const TsmHost* host, void* game)
{
    const auto* bytes = static_cast<Bytes>(game);
    return {host, bytes, read<LanguageString>(host->exeBase, languageIatRva),
            checkedSpan(bytes, 0xc350, resourceStride, 4096)};
}

float finite(float value)
{
    return std::isfinite(value) ? value : 0.0f;
}

struct CalendarDate {
    int year;
    int month;
    int day;
};

CalendarDate unpackDate(int date)
{
    const int day = date % daysPerYear;
    const int month = static_cast<int>(std::upper_bound(std::begin(startOfMonth), std::end(startOfMonth), day) -
                                       std::begin(startOfMonth));
    return {date / daysPerYear, month, day - startOfMonth[month - 1] + 1};
}

struct History {
    Span saved;
    Bytes rolling;
    int today;

    Bytes record(int index) const
    {
        return index == static_cast<int>(saved.count) ? rolling : saved.first + index * historyStride;
    }

    int date(int index) const
    {
        const auto* sample = record(index);
        const auto year = read<int>(sample, 4);
        const auto day = read<int>(sample, 0);
        if (year < 1 || year > 9999 || day < 0 || day >= daysPerYear) return today;
        return year * daysPerYear + day;
    }

    int lowerBound(int day) const
    {
        int begin = 0;
        auto end = static_cast<int>(saved.count);
        while (begin < end) {
            const int mid = begin + (end - begin) / 2;
            if (date(mid) < day) begin = mid + 1;
            else end = mid;
        }
        return begin;
    }
};

constexpr const char* periods[]{"This month", "Last month", "This year", "Last year", "Custom", "All"};

struct PeriodState {
    int period = 0;
    int first = 0;
    int end = 0;
};

struct TradeState {
    int mode = 0;
    int category = 0;
    PeriodState period;
    bool plotValue = true;
    bool usd = false;
    Bytes selected{};
    int previousDate = 0;
    int frame = -2;
};

struct DateRange {
    int first;
    int end;
};

void sampleSlider(const char* label, int& selection, int minimum, int maximum, const History& history)
{
    const auto date = unpackDate(history.date(selection));
    char displayed[48];
    std::snprintf(displayed, sizeof displayed, "%02d.%02d.%d", date.day, date.month, date.year);
    ImGui::SliderInt(label, &selection, minimum, maximum, displayed, ImGuiSliderFlags_AlwaysClamp);
}

DateRange historyRange(const History& history, PeriodState& state)
{
    const int last = static_cast<int>(history.saved.count);
    const auto now = unpackDate(history.today);
    const int thisYear = now.year * daysPerYear;
    const int thisMonth = thisYear + startOfMonth[now.month - 1];
    const int lastMonth = now.month == 1 ? thisYear - 31 : thisYear + startOfMonth[now.month - 2];
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10);
    if (live_ui::combo("Period", &state.period, periods, IM_ARRAYSIZE(periods)) && state.period == 4) {
        state.first = history.lowerBound(thisMonth);
        state.end = last;
    }
    switch (state.period) {
    case 0: return {history.lowerBound(thisMonth), last};
    case 1: return {history.lowerBound(lastMonth), history.lowerBound(thisMonth) - 1};
    case 2: return {history.lowerBound(thisYear), last};
    case 3: return {history.lowerBound(thisYear - daysPerYear), history.lowerBound(thisYear) - 1};
    case 4:
        state.first = std::clamp(state.first, 0, last);
        state.end = std::clamp(state.end, state.first, last);
        sampleSlider("Start date", state.first, 0, state.end, history);
        sampleSlider("End date", state.end, state.first, last, history);
        return {state.first, state.end};
    default: return {0, last};
    }
}

// The values come from the corresponding two-currency ledgers in the stock graph reader.
struct TradeGroup {
    const char* label;
    std::size_t ledger[2];
    std::size_t additional[2];
};

constexpr TradeGroup foreign[]{
    {"Exports", {0x50, 0x20}, {0xb0, 0x80}},
    {"Imports", {0x38, 0x08}, {0x98, 0x68}},
    {"Foreign manpower", {0x38, 0x08}, {0x98, 0x68}},
    {"Vehicle imports", {0, 0}, {0, 0}},
    {"Vehicle exports", {0, 0}, {0, 0}},
    {"Immigrant invitations", {0, 0}, {0, 0}},
};

constexpr TradeGroup domestic[]{
    {"Production", {0x128, 0x128}, {0, 0}},
    {"Industry consumption", {0xe0, 0xe0}, {0, 0}},
    {"Citizen facility consumption", {0xf8, 0xf8}, {0, 0}},
    {"Construction consumption", {0xc8, 0xc8}, {0, 0}},
    {"Vehicle fuel", {0x110, 0x110}, {0, 0}},
    {"Industrial waste", {0x140, 0x140}, {0, 0}},
    {"Household waste", {0x158, 0x158}, {0, 0}},
    {"Demolition waste", {0x170, 0x170}, {0, 0}},
    {"Industry workdays", {0xe0, 0xe0}, {0, 0}},
    {"Citizen facility workdays", {0xf8, 0xf8}, {0, 0}},
    {"Construction workdays", {0xc8, 0xc8}, {0, 0}},
};

constexpr std::size_t sellPrice[]{0x1e0, 0x1c8};
constexpr std::size_t buyPrice[]{0x1b0, 0x198};
constexpr std::size_t currentSellPrice[]{0x64, 0x60};
constexpr std::size_t currentBuyPrice[]{0x5c, 0x58};

struct Amount {
    double quantity{};
    double value{};
};

using Amounts = std::unordered_map<Bytes, Amount>;

const char* units(Bytes resource, int mode, int category)
{
    if ((mode == 0 && category == 2) || (mode == 1 && category >= 8)) return "workdays";
    if (mode == 0 && category == 5) return "invitations";
    if (resource && read<int>(resource, 0x44) < 0) return "";
    return "t";
}

template<class Visit>
void readAmounts(const Economy& econ, Bytes owner, std::size_t offset, Visit&& visit)
{
    const auto amounts = span(owner, offset, cargoStride, 4096);
    for (std::size_t i = 0; i < amounts.count; ++i) {
        const auto* item = amounts.first + i * cargoStride;
        const auto* resource = read<Bytes>(item, 0);
        if (!econ.containsResource(resource)) continue;
        visit(resource, finite(read<float>(item, 8)), finite(read<float>(item, 12)));
    }
}

float samplePrice(const Economy& econ, Bytes record, Bytes resource, std::size_t offset)
{
    float price = 0;
    readAmounts(econ, record, offset, [&](Bytes item, float amount, float) {
        if (resource == item) price = amount;
    });
    return price;
}

void tradeSample(const Economy& econ, Bytes record, const TradeState& state, Amounts& amounts,
                 bool selectedOnly = false)
{
    const int currency = state.usd;
    if (state.mode == 0 && state.category >= 3) {
        constexpr std::size_t cost[][2]{{0x188, 0x18c}, {0x190, 0x194}};
        if (state.category < 5) {
            amounts[nullptr].value += finite(read<float>(record, cost[state.category - 3][currency]));
        } else {
            const double quantity = read<int>(record, currency ? 0x258 : 0x254);
            amounts[nullptr].quantity += quantity;
            amounts[nullptr].value += quantity * finite(read<float>(record, currency ? 0x238 : 0x23c));
        }
        return;
    }
    const auto& group = state.mode == 0 ? foreign[state.category] : domestic[state.category];
    const bool manpower = (state.mode == 0 && state.category == 2) || (state.mode == 1 && state.category >= 8);
    const auto priceVector = state.mode == 0 && state.category == 1 ? buyPrice[currency] : sellPrice[currency];
    std::unordered_map<Bytes, float> prices;
    if (!manpower && !selectedOnly) {
        readAmounts(econ, record, priceVector, [&](Bytes resource, float price, float) {
            prices.emplace(resource, price);
        });
    }
    const auto collect = [&](Bytes resource, float quantity, float recordedValue, bool primary) {
        if (selectedOnly && state.selected != resource) return;
        const int type = read<int>(resource, 0x44);
        if (manpower != (type == -1) || (quantity == 0 && recordedValue == 0)) return;
        if (state.mode == 0 && !manpower && (type == -3 || type == -4)) return;

        double value = 0;
        if (manpower) {
            if (state.mode == 0) value = quantity * finite(read<float>(record, currency ? 0x230 : 0x234));
        } else {
            const bool special = resource == read<Bytes>(econ.game, 0xc458) ||
                                 resource == read<Bytes>(econ.game, 0xc4a0) ||
                                 resource == read<Bytes>(econ.game, 0xc488);
            if (state.mode == 0 && primary && special) value = recordedValue;
            else {
                const auto found = prices.find(resource);
                const auto price = selectedOnly ? samplePrice(econ, record, resource, priceVector) :
                                   found == prices.end() ? 0.0f : found->second;
                value = static_cast<double>(quantity) * price;
            }
        }
        auto& row = amounts[resource];
        row.quantity += quantity;
        row.value += value;
    };
    readAmounts(econ, record, group.ledger[currency], [&](Bytes resource, float quantity, float value) {
        collect(resource, quantity, value, true);
    });
    if (group.additional[currency]) {
        readAmounts(econ, record, group.additional[currency], [&](Bytes resource, float quantity, float value) {
            collect(resource, quantity, value, false);
        });
    }
}

void currencyButton(bool& usd)
{
    constexpr const char* currencies[]{"Rubles", "Dollars"};
    int which = usd;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7);
    if (live_ui::combo("Currency", &which, currencies, IM_ARRAYSIZE(currencies))) usd = which == 1;
}

void economyModes(int& selected)
{
    struct Mode {
        const char* text;
        Art icon;
    };
    constexpr Mode modes[]{
        {"Trade", Art::tradeImports}, {"Domestic", Art::tradeDomestic}, {"World market", Art::tradeMarket},
        {"Loans", Art::tradeLoans}, {"Tourism", Art::tradeTourism}, {"Crime", Art::tradeCrime},
    };
    const auto& style = ImGui::GetStyle();
    const float side = ImGui::GetFrameHeight() * .8f;
    const float padding = style.FramePadding.x * .55f;
    const float gap = style.ItemInnerSpacing.x * .65f;
    const float spacing = style.ItemSpacing.x;
    const float available = ImGui::GetContentRegionAvail().x;
    float rowWidth = spacing * (std::size(modes) - 1);
    for (const auto& mode : modes) rowWidth += side + gap + padding * 2 + ImGui::CalcTextSize(mode.text).x;
    const bool showText = rowWidth * .66f <= available;
    float used = 0;
    for (int i = 0; i < int(std::size(modes)); ++i) {
        const auto& mode = modes[i];
        const auto icon = sprite(mode.icon);
        const bool label = showText || !icon.image;
        const float width = padding * 2 + (icon.image ? side : 0) +
            (label ? ImGui::CalcTextSize(mode.text).x + (icon.image ? gap : 0) : 0);
        if (used && used + spacing + width <= available) {
            ImGui::SameLine();
            used += spacing;
        } else used = 0;
        used += width;
        ImGui::PushID(i);
        const bool active = selected == i;
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button("##mode", {width, ImGui::GetFrameHeight()})) selected = i;
        if (active) ImGui::PopStyleColor();
        review::nameItem(mode.text);
        auto* draw = ImGui::GetWindowDrawList();
        const auto start = ImGui::GetItemRectMin();
        const float iconTop = start.y + (ImGui::GetFrameHeight() - side) / 2;
        if (icon.image) draw->AddImage(icon.image, {start.x + padding, iconTop},
                                       {start.x + padding + side, iconTop + side}, icon.min, icon.max);
        if (label) {
            const float x = start.x + padding + (icon.image ? side + gap : 0);
            draw->AddText({x, start.y + style.FramePadding.y}, ImGui::GetColorU32(ImGuiCol_Text), mode.text);
        }
        live_ui::itemTooltip("%s", mode.text);
        ImGui::PopID();
    }
}

struct PlotPoint {
    int date;
    float value;
};

void plot(const char* label, const std::vector<PlotPoint>& points, const char* unit, bool whole = false)
{
    if (points.empty()) return;
    ImGui::TextUnformatted(label);
    const float font = ImGui::GetFontSize();
    const float width = ImGui::GetContentRegionAvail().x;
    if (width <= font * 9) return;
    ImGui::InvisibleButton("History graph", {width, font * 8});
    const auto origin = ImGui::GetItemRectMin();
    const auto limit = ImGui::GetItemRectMax();
    const ImVec2 chartEnd{limit.x - font * 6, limit.y - font * 1.3f};
    auto* draw = ImGui::GetWindowDrawList();
    const auto grid = ImGui::GetColorU32(ImGuiCol_Text, .23f);
    const auto ink = ImGui::GetColorU32(ImGuiCol_Text);
    const auto trace = ImGui::GetColorU32(ImGuiCol_PlotHistogram);
    auto [minimum, maximum] = std::minmax_element(points.begin(), points.end(), [](const auto& a, const auto& b) {
        return a.value < b.value;
    });
    float least = minimum->value;
    float most = maximum->value;
    if (whole) {
        least = std::floor(least);
        most = least + std::max(1.f, std::ceil((most - least) / 4)) * 4;
    } else if (least == most) {
        least -= .5f;
        most += .5f;
    }
    const int first = points.front().date;
    const int last = std::max(first, points.back().date);
    for (int i = 0; i <= 4; ++i) {
        const float fraction = i * .25f;
        const float y = origin.y + (chartEnd.y - origin.y) * fraction;
        draw->AddLine({origin.x, y}, {chartEnd.x, y}, grid);
        char axis[40];
        std::snprintf(axis, sizeof axis, "%.*f", whole ? 0 : 2, most - (most - least) * fraction);
        draw->AddText({chartEnd.x + 3, y - (i == 4 ? font * .7f : 0)}, ink, axis);
    }
    for (int i = 0; i <= 2; ++i) {
        const float x = origin.x + (chartEnd.x - origin.x) * i * .5f;
        draw->AddLine({x, origin.y}, {x, chartEnd.y}, grid);
        const auto date = unpackDate(first + (last - first) * i / 2);
        char axis[32];
        std::snprintf(axis, sizeof axis, "%d.%d.%d", date.day, date.month, date.year);
        draw->AddText({std::max(origin.x, x - (i ? ImGui::CalcTextSize(axis).x / 2 : 0)), chartEnd.y + 1},
                      ink, axis);
        if (last == first) break;
    }
    std::vector<ImVec2> vertices;
    vertices.reserve(points.size());
    const bool hover = ImGui::IsItemHovered();
    const float mouseX = ImGui::GetIO().MousePos.x;
    float closest = width;
    std::size_t hovered = 0;
    for (const auto& point : points) {
        const float x = origin.x + (chartEnd.x - origin.x) * (point.date - first) / std::max(1, last - first);
        const float y = chartEnd.y - (chartEnd.y - origin.y) * (point.value - least) / (most - least);
        const float distance = std::abs(x - mouseX);
        if (hover && distance < closest) {
            hovered = vertices.size();
            closest = distance;
        }
        vertices.emplace_back(x, y);
    }
    if (vertices.size() < 2) draw->AddCircleFilled(vertices.front(), 2.5f, trace);
    else draw->AddPolyline(vertices.data(), static_cast<int>(vertices.size()), trace, 0, 1.5f);
    if (hover) {
        const auto& point = points[hovered];
        const auto date = unpackDate(point.date);
        draw->AddCircleFilled(vertices[hovered], 3, trace);
        live_ui::tooltip("%d.%d.%d\n%.*f %s", date.day, date.month, date.year, whole ? 0 : 2, point.value, unit);
    }
}

// Stock loan list at 0x4d33c0 and details at 0x4d5f00 read the same active loan records.
struct Loan {
    int remainingDays;
    int contractDays;
    double interest;
    double penalty;
    double principal;
    double overdue;
    double borrowed;
    double paid;

    double owed() const { return principal + overdue; }
    double dueTomorrow() const
    {
        if (remainingDays > 0) return overdue + principal / remainingDays;
        return owed() + (principal * interest + overdue * penalty) / (100 * daysPerYear);
    }
    double dueThisMonth() const
    {
        return remainingDays > 0 ? dueTomorrow() * std::min(30, remainingDays) : 0;
    }
};

Loan readLoan(Bytes entry)
{
    return {read<int>(entry, 0x10), read<int>(entry, 0x20), finite(read<float>(entry, 0)),
            finite(read<float>(entry, 4)), finite(read<float>(entry, 0x14)),
            finite(read<float>(entry, 0x18)), finite(read<float>(entry, 0x1c)),
            finite(read<float>(entry, 0x24))};
}

bool loanActionsAvailable(const Economy& econ)
{
    constexpr unsigned char borrow[]{0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57};
    constexpr unsigned char credit[]{0x4c, 0x8b, 0x81, 0x68, 0x27, 0x01, 0x00, 0x45, 0x33, 0xc9};
    constexpr unsigned char rate[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57};
    return std::memcmp(econ.host->exeBase + 0x4df5b0, borrow, sizeof borrow) == 0 &&
           std::memcmp(econ.host->exeBase + 0x4df7f0, credit, sizeof credit) == 0 &&
           std::memcmp(econ.host->exeBase + 0x4dfef0, rate, sizeof rate) == 0;
}

void drawBorrow(const Economy& econ, int currency, const char* unit)
{
    auto* slider = read<Bytes>(econ.game, loanAmountSlider);
    if (!readable(slider, 0x18, true) || !loanActionsAvailable(econ)) return;
    using Credit = float (*)(const void*, int);
    using Rate = float (*)(const void*, int, int);
    const auto available = reinterpret_cast<Credit>(econ.host->exeBase + 0x4df7f0)(econ.game, currency);
    static int amountUnits = 1;
    static int halfYears = 1;
    const int limit = std::isfinite(available) ? int(std::clamp(available / 10000.f, 0.f, 200.f)) : 0;
    ImGui::SeparatorText(econ.label(0x6a1, "Borrow").c_str());
    ImGui::Text("Available credit  %.0f %s", std::max(0.f, finite(available)), unit);
    if (!limit) return;
    amountUnits = std::clamp(amountUnits, 1, limit);
    int amount = amountUnits * 10000;
    const int step = 10000;
    ImGui::SetNextItemWidth(125.f);
    if (ImGui::InputInt("Loan amount", &amount, step, step * 5))
        amountUnits = std::clamp(amount / step, 1, limit);
    ImGui::SetNextItemWidth(125.f);
    if (ImGui::InputInt("Half-year periods", &halfYears))
        halfYears = std::clamp(halfYears, 1, 10);
    const int days = halfYears * daysPerYear / 2;
    const auto rate = reinterpret_cast<Rate>(econ.host->exeBase + 0x4dfef0)(econ.game, currency, days);
    ImGui::Text("Loan  %d %s   ·   %d days   ·   %.1f%% annual interest", amountUnits * step, unit, days, rate);
    if (ImGui::Button("Take out loan")) ImGui::OpenPopup("Confirm borrowing");
    if (ImGui::BeginPopup("Confirm borrowing")) {
        ImGui::Text("Borrow %d %s for %d days?", amountUnits * step, unit, days);
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::SameLine();
        if (ImGui::Button("Borrow")) {
            const auto prior = read<double>(slider, 0x10);
            // The native action reads the same quantized amount as the stock slider.
            const double sliderValue = amountUnits == 200 ? 1.0 : (amountUnits - .5) / 199.0;
            write(slider, 0x10, sliderValue);
            using Borrow = void (*)(const void*, int, int);
            reinterpret_cast<Borrow>(econ.host->exeBase + 0x4df5b0)(econ.game, currency, days);
            write(slider, 0x10, prior);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

bool repayLoan(const Economy& econ, Bytes entry, std::size_t index, int currency, double amount)
{
    const auto records = checkedSpan(econ.game, loansOffset, loanStride, 4096);
    if (index >= records.count || records.first + index * loanStride != entry ||
        read<int>(entry, 8) != currency || !readable(entry, (records.count - index) * loanStride, true)) return false;
    const auto loan = readLoan(entry);
    const auto balanceOffset = currency == 1 ? 0x5a8 : 0x5b0;
    const auto statsOffset = currency == 1 ? 0x117b8 : 0x117c0;
    const double balance = read<double>(econ.game, balanceOffset);
    const auto paid = static_cast<float>(std::min(amount, loan.principal));
    if (!(paid > 0) || !std::isfinite(balance) || balance <= paid) return false;
    // Stock settlement applies manual payments to principal. Scheduled payments cover arrears.
    const float interest = static_cast<float>(loan.owed() * loan.interest / (100 * daysPerYear));
    const float remaining = static_cast<float>(loan.principal) - paid;
    write(econ.game, balanceOffset, balance - paid);
    write(econ.game, statsOffset, read<float>(econ.game, statsOffset) - (paid - interest));
    write(econ.game, statsOffset + sizeof(float), read<float>(econ.game, statsOffset + sizeof(float)) - interest);
    write(entry, 0x14, remaining);
    write(entry, 0x24, static_cast<float>(loan.paid) + paid);
    if (remaining < .01f && loan.overdue < .01f) {
        const auto following = records.count - index - 1;
        std::memmove(const_cast<unsigned char*>(entry), entry + loanStride, following * loanStride);
        write(econ.game, loansOffset + sizeof(void*), records.first + (records.count - 1) * loanStride);
        const int selected = read<int>(econ.game, selectedLoanOffset);
        if (selected == static_cast<int>(index)) write(econ.game, selectedLoanOffset, -1);
        else if (selected > static_cast<int>(index)) write(econ.game, selectedLoanOffset, selected - 1);
    }
    return true;
}

bool drawRepayment(const Economy& econ, const Loan& loan, Bytes entry, std::size_t index, int currency,
                   const char* unit)
{
    if (!loanActionsAvailable(econ) || loan.principal <= 0) return false;
    if (ImGui::Button("Repay principal…")) ImGui::OpenPopup("Repay loan");
    if (!ImGui::BeginPopup("Repay loan")) return false;
    static double amount = 0;
    if (ImGui::IsWindowAppearing()) amount = loan.principal;
    const auto balance = read<double>(econ.game, currency == 1 ? 0x5a8 : 0x5b0);
    ImGui::Text("Remaining principal  %.2f %s", loan.principal, unit);
    ImGui::Text("Available cash  %.2f %s", balance, unit);
    ImGui::InputDouble("Payment", &amount, 0, 0, "%.2f");
    if (ImGui::SmallButton("Full principal")) amount = loan.principal;
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    ImGui::SameLine();
    const bool validAmount = std::isfinite(amount) && amount > 0 && amount <= loan.principal && amount < balance;
    ImGui::BeginDisabled(!validAmount);
    const bool repaid = ImGui::Button("Repay") && repayLoan(econ, entry, index, currency, amount);
    ImGui::EndDisabled();
    if (repaid) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return repaid;
}

bool drawLoans(const Economy& econ, bool& usd)
{
    const auto records = checkedSpan(econ.game, loansOffset, loanStride, 4096);
    if (!records.count && read<Bytes>(econ.game, loansOffset) != read<Bytes>(econ.game, loansOffset + 8))
        return false;
    currencyButton(usd);
    const auto* unit = usd ? "$" : "₽";
    const int currencyId = usd ? 1 : 2;
    double owed = 0, overdue = 0, tomorrow = 0, month = 0;
    int count = 0;
    for (std::size_t i = 0; i < records.count; ++i) {
        const auto* entry = records.first + i * loanStride;
        if (read<int>(entry, 8) != currencyId) continue;
        const auto loan = readLoan(entry);
        ++count;
        owed += loan.owed();
        overdue += loan.overdue;
        tomorrow += loan.dueTomorrow();
        month += loan.dueThisMonth();
    }

    ImGui::SeparatorText(econ.label(usd ? 0x696 : 0x695, "Current loans").c_str());
    ImGui::Text("%s %.0f %s", econ.label(0xdf0d, "Total amount owed").c_str(), owed, unit);
    ImGui::Text("%s %.0f %s", econ.label(0xdf0f, "Amount overdue").c_str(), overdue, unit);
    ImGui::Text("%s %.0f %s", econ.label(0xdf0e, "Amount due tomorrow").c_str(), tomorrow, unit);
    ImGui::Text("%s %.0f %s", econ.label(0xdf10, "Amount due in 30 days").c_str(), month, unit);
    if (!count) {
        ImGui::TextDisabled("No current loans in this currency.");
        drawBorrow(econ, currencyId, unit);
        return true;
    }

    const auto owedLabel = econ.label(0x698, "Owed");
    const auto borrowedLabel = econ.label(0x69f, "Borrowed");
    const auto paidLabel = econ.label(0x6a0, "Paid");
    const auto daysLabel = econ.label(0x170, "days");
    const auto durationLabel = econ.label(0xdeaf, "Contract duration");
    const auto overdueLabel = econ.label(0xdeab, "Overdue payments");
    const auto rateLabel = econ.label(0xdea8, "Interest rate");
    const auto penaltyLabel = econ.label(0xdeb0, "Penalty interest rate");
    int number = 0;
    for (std::size_t i = 0; i < records.count; ++i) {
        const auto* entry = records.first + i * loanStride;
        if (read<int>(entry, 8) != currencyId) continue;
        const auto loan = readLoan(entry);
        bool repaid = false;
        ImGui::PushID(static_cast<int>(i));
        ++number;
        if (ImGui::TreeNode("Loan", "#%d   %.0f %s   ·   %d %s", number, loan.owed(), unit,
                            loan.remainingDays, daysLabel.c_str())) {
            ImGui::Text("%s  %.0f %s", owedLabel.c_str(), loan.owed(), unit);
            ImGui::Text("%s  %.0f %s", overdueLabel.c_str(), loan.overdue, unit);
            ImGui::Text("%s  %.0f %s", borrowedLabel.c_str(), loan.borrowed, unit);
            ImGui::Text("%s  %.0f %s", paidLabel.c_str(), loan.paid, unit);
            ImGui::Text("%s  %d %s", durationLabel.c_str(), loan.contractDays, daysLabel.c_str());
            ImGui::Text("%s  %.2f%%", rateLabel.c_str(), loan.interest);
            ImGui::Text("%s  %.2f%%", penaltyLabel.c_str(), loan.penalty);
            repaid = drawRepayment(econ, loan, entry, i, currencyId, unit);
            ImGui::TreePop();
        }
        ImGui::PopID();
        if (repaid) break;
    }
    drawBorrow(econ, currencyId, unit);
    return true;
}

struct HistoryLabel {
    int id;
    const char* label;
};

constexpr HistoryLabel tourismMetrics[]{
    {0x92c8, "Tourists intending to enter"}, {0x92c9, "Tourists entered"},
    {0x92ca, "Trips ended early"}, {0x92cb, "Tourists returned"},
    {0x92cc, "Tourists died"}, {0x92d0, "Average trip score"},
};
constexpr HistoryLabel crimeMetrics[]{
    {0xdb24, "Reported crimes"}, {0x93c6, "Minor crime"}, {0x93cb, "Medium crime"},
    {0x93d0, "Serious crime"}, {0xdb25, "Police did not come to crime scene"},
    {0xdb26, "Police did not investigate crime"}, {0xdb27, "Court did not issue a verdict"},
};

struct TourismSample {
    std::array<std::int64_t, 5> counts{};
    double score{};
    std::int64_t scoreWeight{};

    double mean() const { return scoreWeight > 0 ? score / scoreWeight : 0; }
};

TourismSample tourismSample(Bytes record, int origin)
{
    // Stock history stores Western first and Soviet second, interleaved by statistic.
    TourismSample sample;
    for (std::size_t i = 0; i < sample.counts.size(); ++i)
        sample.counts[i] = read<int>(record, 0x2ec + sizeof(int) * (i * 2 + origin));
    sample.scoreWeight = sample.counts[2] + sample.counts[3] + 10 * sample.counts[4];
    if (sample.scoreWeight > 0) sample.score = finite(read<float>(record, 0x314 + sizeof(float) * origin));
    return sample;
}

struct TourismState {
    PeriodState period;
    int metric = 1;
    int chartOrigin = 0;
};

void drawTourism(const Economy& econ, const History& history, TourismState& state)
{
    const auto range = historyRange(history, state.period);
    if (range.first > range.end) {
        ImGui::TextDisabled("No tourism history in this period.");
        return;
    }
    const std::string origins[]{econ.label(0x92cf, "Western tourists"), econ.label(0x92ce, "Soviet tourists")};
    TourismSample totals[2];
    for (int i = range.first; i <= range.end; ++i) {
        for (int origin = 0; origin < 2; ++origin) {
            const auto sample = tourismSample(history.record(i), origin);
            auto& total = totals[origin];
            for (std::size_t j = 0; j < total.counts.size(); ++j) total.counts[j] += sample.counts[j];
            total.score += sample.score;
            total.scoreWeight += sample.scoreWeight;
        }
    }
    constexpr auto tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH;
    if (ImGui::BeginTable("Tourism summary", 3, tableFlags)) {
        ImGui::TableSetupColumn("Tourism", ImGuiTableColumnFlags_WidthStretch, 2);
        ImGui::TableSetupColumn(origins[1].c_str(), ImGuiTableColumnFlags_WidthStretch, 1);
        ImGui::TableSetupColumn(origins[0].c_str(), ImGuiTableColumnFlags_WidthStretch, 1);
        ImGui::TableHeadersRow();
        for (int i = 0; i < IM_ARRAYSIZE(tourismMetrics); ++i) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(i);
            const auto& metric = tourismMetrics[i];
            if (ImGui::Selectable(econ.label(metric.id, metric.label).c_str(), state.metric == i,
                                  ImGuiSelectableFlags_SpanAllColumns)) state.metric = i;
            ImGui::PopID();
            for (int origin = 1; origin >= 0; --origin) {
                ImGui::TableNextColumn();
                if (i < 5) ImGui::Text("%lld", static_cast<long long>(totals[origin].counts[i]));
                else ImGui::Text("%.1f", totals[origin].mean());
            }
        }
        ImGui::EndTable();
    }

    live_ui::radioButton(origins[1].c_str(), &state.chartOrigin, 1);
    ImGui::SameLine();
    live_ui::radioButton(origins[0].c_str(), &state.chartOrigin, 0);
    const bool score = state.metric == 5;
    std::vector<PlotPoint> points;
    points.reserve(range.end - range.first + 1);
    for (int i = range.first; i <= range.end; ++i) {
        const auto sample = tourismSample(history.record(i), state.chartOrigin);
        const auto value = static_cast<float>(score ? sample.mean() : sample.counts[state.metric]);
        points.push_back({history.date(i), value});
    }
    const auto& metric = tourismMetrics[state.metric];
    plot(econ.label(metric.id, metric.label).c_str(), points, score ? "" : "tourists", !score);
}

using CrimeSample = std::array<std::int64_t, std::size(crimeMetrics)>;

CrimeSample crimeSample(Bytes record)
{
    constexpr std::size_t fields[]{0x31c, 0x320, 0x324, 0x330, 0x334, 0x338};
    CrimeSample sample{};
    for (std::size_t i = 0; i < std::size(fields); ++i) sample[i + 1] = read<int>(record, fields[i]);
    sample[0] = sample[1] + sample[2] + sample[3];
    return sample;
}

struct CrimeState {
    PeriodState period;
    int metric = 0;
};

void drawCrime(const Economy& econ, const History& history, CrimeState& state)
{
    const auto range = historyRange(history, state.period);
    if (range.first > range.end) {
        ImGui::TextDisabled("No crime history in this period.");
        return;
    }
    CrimeSample totals{};
    for (int i = range.first; i <= range.end; ++i) {
        const auto sample = crimeSample(history.record(i));
        for (std::size_t j = 0; j < totals.size(); ++j) totals[j] += sample[j];
    }
    constexpr auto tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH;
    if (ImGui::BeginTable("Crime summary", 2, tableFlags)) {
        ImGui::TableSetupColumn("Crime and outcomes", ImGuiTableColumnFlags_WidthStretch, 3);
        ImGui::TableSetupColumn("Cases", ImGuiTableColumnFlags_WidthStretch, 1);
        ImGui::TableHeadersRow();
        for (int i = 0; i < IM_ARRAYSIZE(crimeMetrics); ++i) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(i);
            const auto& metric = crimeMetrics[i];
            if (ImGui::Selectable(econ.label(metric.id, metric.label).c_str(), state.metric == i,
                                  ImGuiSelectableFlags_SpanAllColumns)) state.metric = i;
            ImGui::PopID();
            ImGui::TableNextColumn();
            const auto count = static_cast<long long>(totals[i]);
            if (i < 4) ImGui::Text("%lld", count);
            else ImGui::Text("%lld (%.0f%%)", count, totals[0] ? 100.0 * count / totals[0] : 0.0);
        }
        ImGui::EndTable();
    }
    std::vector<PlotPoint> points;
    points.reserve(range.end - range.first + 1);
    for (int i = range.first; i <= range.end; ++i) {
        const auto sample = crimeSample(history.record(i));
        points.push_back({history.date(i), static_cast<float>(sample[state.metric])});
    }
    const auto& metric = crimeMetrics[state.metric];
    plot(econ.label(metric.id, metric.label).c_str(), points, "cases", true);
}

struct TradeRow {
    Bytes resource{};
    std::string name;
    Amount amount;
};

std::vector<TradeRow> tradeRows(const Economy& econ, const History& history, DateRange range, const TradeState& state)
{
    Amounts sums;
    for (int i = range.first; i <= range.end; ++i) tradeSample(econ, history.record(i), state, sums);
    std::vector<TradeRow> result;
    result.reserve(sums.size());
    const auto& group = state.mode == 0 ? foreign[state.category] : domestic[state.category];
    for (const auto& [resource, amounts] : sums)
        result.push_back({resource, resource ? econ.name(resource) : group.label, amounts});
    return result;
}

void showTradeRows(TradeState& state, std::vector<TradeRow>& rows)
{
    constexpr auto tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_Resizable |
                                ImGuiTableFlags_Sortable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    const auto* currency = state.usd ? "Value ($)" : "Value (₽)";
    const bool unit = state.mode == 1 || (state.category != 3 && state.category != 4);
    const bool money = state.mode == 0 || state.category < 8;
    if (!ImGui::BeginTable("Recorded transactions", 1 + unit + money, tableFlags,
                           {0, ImGui::GetTextLineHeightWithSpacing() * 10})) return;
    ImGui::TableSetupColumn("Resource", ImGuiTableColumnFlags_WidthStretch, 2, 0);
    if (unit) ImGui::TableSetupColumn("Amount", ImGuiTableColumnFlags_WidthStretch, 1, 1);
    if (money) {
        ImGui::TableSetupColumn(currency, ImGuiTableColumnFlags_DefaultSort |
                               ImGuiTableColumnFlags_PreferSortDescending, 1, 2);
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();

    const auto* specs = ImGui::TableGetSortSpecs();
    const int column = specs && specs->SpecsCount ? specs->Specs[0].ColumnUserID : money ? 2 : 1;
    const bool ascending = specs && specs->SpecsCount && specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
    std::sort(rows.begin(), rows.end(), [&](const TradeRow& a, const TradeRow& b) {
        if (column == 0) return ascending ? a.name < b.name : b.name < a.name;
        const double left = column == 1 ? a.amount.quantity : a.amount.value;
        const double right = column == 1 ? b.amount.quantity : b.amount.value;
        return left == right ? a.name < b.name : ascending ? left < right : right < left;
    });
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const auto& row = rows[i];
            ImGui::PushID(row.resource);
            ImGui::TableNextColumn();
            if (ImGui::Selectable(row.name.c_str(), state.selected == row.resource,
                                  ImGuiSelectableFlags_SpanAllColumns)) {
                state.selected = row.resource;
            }
            if (unit) {
                ImGui::TableNextColumn();
                const bool invitations = state.mode == 0 && state.category == 5;
                ImGui::Text("%.*f %s", invitations ? 0 : 2, row.amount.quantity,
                            units(row.resource, state.mode, state.category));
            }
            if (money) {
                ImGui::TableNextColumn();
                ImGui::Text("%.2f", row.amount.value);
            }
            ImGui::PopID();
        }
    }
    ImGui::EndTable();
}

void priceView(const Economy& econ, const History& history, DateRange range, TradeState& state)
{
    struct Price {
        Bytes resource;
        std::string name;
        float buy;
        float sell;
    };
    const int currency = state.usd;
    std::vector<Price> prices;
    for (std::size_t i = 0; i < econ.resources.count; ++i) {
        const auto* resource = econ.resources.first + i * resourceStride;
        if (read<int>(resource, 0x44) == -1) continue;
        const float buy = finite(read<float>(resource, currentBuyPrice[currency]));
        const float sell = finite(read<float>(resource, currentSellPrice[currency]));
        if (buy > 0 || sell > 0) prices.push_back({resource, econ.name(resource), buy, sell});
    }
    std::sort(prices.begin(), prices.end(), [](const Price& a, const Price& b) { return a.name < b.name; });
    if (prices.empty()) {
        ImGui::TextDisabled("No market price entries.");
        return;
    }
    if (!std::any_of(prices.begin(), prices.end(), [&](const Price& p) { return p.resource == state.selected; }))
        state.selected = prices.front().resource;

    constexpr auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY |
                            ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("Current global market prices", 3, flags, {0, ImGui::GetTextLineHeightWithSpacing() * 11})) {
        ImGui::TableSetupColumn("Resource", ImGuiTableColumnFlags_WidthStretch, 2);
        ImGui::TableSetupColumn("Buy");
        ImGui::TableSetupColumn("Sell");
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        for (const auto& price : prices) {
            ImGui::PushID(price.resource);
            ImGui::TableNextColumn();
            if (ImGui::Selectable(price.name.c_str(), state.selected == price.resource, ImGuiSelectableFlags_SpanAllColumns))
                state.selected = price.resource;
            ImGui::TableNextColumn();
            ImGui::Text("%.2f", price.buy);
            ImGui::TableNextColumn();
            ImGui::Text("%.2f", price.sell);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    if (live_ui::radioButton("Buy price", state.plotValue)) state.plotValue = true;
    ImGui::SameLine();
    if (live_ui::radioButton("Sell price", !state.plotValue)) state.plotValue = false;
    std::vector<PlotPoint> samples;
    for (int i = range.first; i <= range.end; ++i) {
        const auto price = samplePrice(econ, history.record(i), state.selected,
                                       state.plotValue ? buyPrice[currency] : sellPrice[currency]);
        if (price > 0) samples.push_back({history.date(i), price});
    }
    if (samples.empty()) ImGui::TextDisabled("No price records for this period.");
    else plot(econ.name(state.selected).c_str(), samples, state.usd ? "$" : "₽");
}

struct StorageCargo {
    double inBuildings{};
    double inVehicles{};
};

struct StorageLocation {
    Bytes object{};
    Bytes definition{};
    int type{};
    double tonnes{};
    std::string name;
    std::string description;
};

struct StorageState {
    bool buildings = true;
    bool roadAndOther = true;
    bool trains = true;
    int radius = 3;
    int frame = -2;
    double expires = 0;
    Bytes selected{};
    std::unordered_map<Bytes, StorageCargo> cargo;
    std::vector<StorageLocation> locations;
};

struct Position {
    float x, y, z;
};

bool inRadius(const Economy& econ, const StorageState& state, Bytes node)
{
    if (state.radius == 3) return true;
    using GetPosition = const Position* (*)(Bytes, Position*);
    const auto getPosition = read<GetPosition>(econ.host->exeBase, 0x8b1858);
    if (!getPosition) return false;
    const auto camera = read<Position>(econ.host->exeBase, 0xa33dd0);
    Position location{};
    const auto* position = getPosition(node, &location);
    if (!position) return false;
    const float x = camera.x - position->x;
    const float z = camera.z - position->z;
    const float radius = 1000.0f * (state.radius + 1);
    return x * x + z * z <= radius * radius;
}

double storageAt(const Economy& econ, StorageState& state, Bytes owner, std::size_t offset,
                 int transport, bool vehicle)
{
    const auto* cargo = span(owner, offset, cargoStride, 4096).first;
    Bytes grouped{};
    if (transport == 0x11) {
        using WasteType = Bytes (*)(Bytes, Bytes, float);
        const auto wasteType = reinterpret_cast<WasteType>(econ.host->exeBase + 0x1b5a30);
        grouped = wasteType(econ.game, owner + offset, 0.0f);
        if (!econ.containsResource(grouped)) return 0;
    } else if (transport == 0xf || transport == 0x10) {
        if (!vehicle && (span(owner, offset, cargoStride, 4096).count != 2 ||
                         read<Bytes>(cargo, 0) != read<Bytes>(econ.game, 0xc428) ||
                         read<Bytes>(cargo, cargoStride) != read<Bytes>(econ.game, 0xc430))) return 0;
        grouped = read<Bytes>(econ.game, transport == 0xf ? 0xc428 : 0xc430);
        if (!econ.containsResource(grouped)) return 0;
    }

    double selectedAmount = 0;
    readAmounts(econ, owner, offset, [&](Bytes item, float amount, float) {
        if (amount <= 0 || read<int>(item, 0x44) < 0) return;
        const auto* resource = grouped ? grouped : item;
        if (transport == 0x11 && vehicle) {
            const float factor = read<float>(item, 0xcc + 0x11 * 0x20);
            if (factor <= 0) return;
            amount /= factor;
        }
        if (vehicle) state.cargo[resource].inVehicles += amount;
        else state.cargo[resource].inBuildings += amount;
        if (state.selected == resource) selectedAmount += amount;
    });
    return selectedAmount;
}

std::string buildingName(const Economy& econ, Bytes building, Bytes definition, const std::string& fallback)
{
    auto name = utf8(reinterpret_cast<const wchar_t*>(building + 0x114));
    if (!name.empty() && name.compare(0, 9, "Building ") != 0) return name;
    name = econ.translate(read<int>(definition, 0x200));
    if (name.empty()) name = fallback;
    const auto* area = read<Bytes>(building, 0x108);
    if (area) {
        const auto areaName = utf8(reinterpret_cast<const wchar_t*>(area + 0x10));
        if (!areaName.empty()) name = areaName + " " + name;
    }
    const int index = read<int>(building, 0x110);
    if (index > 0) name += " " + std::to_string(index + 1);
    return name;
}

void refreshStorage(const Economy& econ, StorageState& state)
{
    state.cargo.clear();
    state.locations.clear();

    if (state.buildings) {
        const auto buildings = checkedSpan(econ.game, buildingList, sizeof(void*), 1'000'000);
        for (std::size_t i = 0; i < buildings.count; ++i) {
            const auto* building = read<Bytes>(buildings.first, i * sizeof(void*));
            const auto* definition = building ? read<Bytes>(building, 0x318) : nullptr;
            if (!definition) continue;
            const int type = read<int>(definition, 0x368);
            if (type == 0x14 || type == 0xb || !inRadius(econ, state, building + 0x320)) continue;
            const auto storage = span(building, 0x970, 0xe0, 4096);
            double selectedAmount = 0;
            for (std::size_t j = 0; j < storage.count; ++j) {
                const auto* entry = storage.first + j * 0xe0;
                const auto transport = read<int>(entry, 0x90);
                if (transport == 7 || transport == 8 || transport == 9 || transport == 0xe ||
                    (transport == 0x11 && type == 8)) continue;
                selectedAmount += storageAt(econ, state, entry, 0, transport, false);
            }
            if (selectedAmount <= 0) continue;
            auto description = econ.translate(9000 + type);
            auto caption = buildingName(econ, building, definition, description);
            if (caption.empty()) caption = "Building";
            state.locations.push_back({building, definition, 0, selectedAmount, std::move(caption), std::move(description)});
        }
    }
    if (state.roadAndOther || state.trains) {
        const auto vehicles = checkedSpan(econ.game, vehicleList, sizeof(void*), 1'000'000);
        for (std::size_t i = 0; i < vehicles.count; ++i) {
            const auto* vehicle = read<Bytes>(vehicles.first, i * sizeof(void*));
            const auto* definition = vehicle ? read<Bytes>(vehicle, 0x1748) : nullptr;
            if (!definition || read<Bytes>(vehicle, 0x398) || read<int>(definition, 0x8650) == 7) continue;
            const bool train = read<int>(definition, 0x2b8) == 1;
            if ((train ? !state.trains : !state.roadAndOther) || !inRadius(econ, state, vehicle + 0xd98)) continue;
            const auto* parkedIn = read<Bytes>(vehicle, 0x4f8);
            const auto* depot = parkedIn ? read<Bytes>(parkedIn, 0x318) : nullptr;
            if (depot && read<int>(depot, 0x368) == 0x6c) continue;

            double selectedAmount = storageAt(econ, state, vehicle, 0x3b8, read<int>(definition, 0x8650), true);
            const auto children = span(vehicle, 0x3a0, sizeof(void*), 4096);
            for (std::size_t j = 0; j < children.count; ++j) {
                const auto* wagon = read<Bytes>(children.first, j * sizeof(void*));
                if (!wagon) continue;
                const auto* wagonType = read<Bytes>(wagon, 0x1748);
                const int transport = wagonType ? read<int>(wagonType, 0x8650) : 0;
                selectedAmount += storageAt(econ, state, wagon, 0x3b8, transport, true);
            }
            if (selectedAmount <= 0) continue;
            auto caption = read<unsigned char>(vehicle, 0x108)
                ? utf8(reinterpret_cast<const wchar_t*>(vehicle + 0x10a))
                : econ.translate(read<int>(definition, 0x280));
            if (caption.empty()) caption = train ? "Train" : "Vehicle";
            state.locations.push_back({vehicle, definition, 1, selectedAmount, std::move(caption), train ? "Train" : "Vehicle"});
        }
    }
    std::sort(state.locations.begin(), state.locations.end(), [](const auto& a, const auto& b) {
        return a.tonnes > b.tonnes;
    });
    state.expires = ImGui::GetTime() + 1;
}

void focusLocation(const Economy& econ, const StorageLocation& selected)
{
    const auto objects = checkedSpan(econ.game, selected.type ? vehicleList : buildingList, sizeof(void*), 1'000'000);
    for (std::size_t i = 0; i < objects.count; ++i) {
        if (read<Bytes>(objects.first, i * sizeof(void*)) == selected.object) {
            reinterpret_cast<void (*)(Bytes, Bytes, int)>(econ.host->exeBase + focusRva)(econ.game, selected.object,
                                                                                       selected.type);
            return;
        }
    }
}

void showLocations(const Economy& econ, const StorageState& state)
{
    ImGui::TextWrapped("Where %s is stored", econ.name(state.selected).c_str());
    if (state.locations.empty()) {
        ImGui::TextDisabled("No matching storage locations.");
        return;
    }
    constexpr auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY |
                            ImGuiTableFlags_SizingStretchProp;
    if (!ImGui::BeginTable("Locations", 3, flags, {0, ImGui::GetTextLineHeightWithSpacing() * 15})) return;
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 3);
    ImGui::TableSetupColumn("Type");
    ImGui::TableSetupColumn("Amount");
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(state.locations.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const auto& location = state.locations[i];
            ImGui::PushID(location.object);
            ImGui::TableNextColumn();
            const auto icon = location.type ? vehicleListIcon(econ.host, location.definition) :
                                              buildingListIcon(econ.host, econ.game, location.definition);
            if (objectListName(icon, location.name.c_str(), false, ImGuiSelectableFlags_SpanAllColumns))
                focusLocation(econ, location);
            review::nameItem(location.name.c_str());
            live_ui::itemTooltip("Center the camera here");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(location.description.c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%.2f t", location.tonnes);
            ImGui::PopID();
        }
    }
    ImGui::EndTable();
}

bool showStock(const Economy& econ, StorageState& state, const ImGuiTextFilter& filter)
{
    struct Row {
        Bytes resource;
        std::string name;
        std::array<double, 5> values;
    };
    std::vector<Row> rows;
    rows.reserve(state.cargo.size());
    for (const auto& [resource, amount] : state.cargo) {
        auto name = econ.name(resource);
        if (!filter.PassFilter(name.c_str())) continue;
        const double total = amount.inBuildings + amount.inVehicles;
        rows.push_back({resource, std::move(name),
                        {total, amount.inVehicles, amount.inBuildings, total * read<float>(resource, 0x64),
                         total * read<float>(resource, 0x60)}});
    }
    if (rows.empty()) {
        ImGui::TextDisabled("No matching stock.");
        return false;
    }

    constexpr auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY |
                            ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Sortable;
    if (!ImGui::BeginTable("Resource stock", 6, flags, {0, ImGui::GetTextLineHeightWithSpacing() * 17})) return false;
    ImGui::TableSetupColumn("Resource", ImGuiTableColumnFlags_WidthStretch, 2, 0);
    ImGui::TableSetupColumn("Total (t)", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending,
                           1, 1);
    ImGui::TableSetupColumn("Vehicles", ImGuiTableColumnFlags_WidthStretch, 1, 2);
    ImGui::TableSetupColumn("Buildings", ImGuiTableColumnFlags_WidthStretch, 1, 3);
    ImGui::TableSetupColumn("Value (₽)", ImGuiTableColumnFlags_WidthStretch, 1, 4);
    ImGui::TableSetupColumn("Value ($)", ImGuiTableColumnFlags_WidthStretch, 1, 5);
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    const auto* specs = ImGui::TableGetSortSpecs();
    const int column = specs && specs->SpecsCount ? specs->Specs[0].ColumnUserID : 1;
    const bool ascending = specs && specs->SpecsCount && specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
    std::sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) {
        if (column == 0) return ascending ? a.name < b.name : b.name < a.name;
        const double left = a.values[column - 1];
        const double right = b.values[column - 1];
        return left == right ? a.name < b.name : ascending ? left < right : right < left;
    });

    bool opened = false;
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const auto& row = rows[i];
            ImGui::PushID(row.resource);
            ImGui::TableNextColumn();
            if (ImGui::Selectable(row.name.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                state.selected = row.resource;
                opened = true;
            }
            live_ui::itemTooltip("Show storage locations");
            for (const double value : row.values) {
                ImGui::TableNextColumn();
                ImGui::Text("%.2f", value);
            }
            ImGui::PopID();
        }
    }
    ImGui::EndTable();
    return opened;
}

bool resourceBrowserWindow(const Economy& econ, Bytes window)
{
    const auto windows = checkedSpan(econ.game, 0xcb60, sizeof(void*), 4096);
    return windows.count && read<Bytes>(windows.first, 0) == window &&
           readable(window, resourceBrowserSelection + sizeof(int)) && !window[0] && !window[1] &&
           read<int>(window, 0x34) == 0x24 && read<int>(window, 0x38) == 0 &&
           read<int>(window, 0x23c) == 0 && !read<Bytes>(window, 0x240) &&
           read<int>(window, 0x248) == 4 && read<int>(window, 0x24c) == 4;
}

struct BrowserResources {
    const Economy& economy;
    Bytes mixedWaste;
    Bytes ash;
    Bytes water;
    Bytes sewage;

    int ordinal(Bytes resource) const
    {
        if (economy.containsResource(resource))
            return static_cast<int>((resource - economy.resources.first) / resourceStride);
        return resource && resource == mixedWaste ? static_cast<int>(economy.resources.count) : -1;
    }

    Bytes at(int index) const
    {
        if (index < 0 || static_cast<std::size_t>(index) > economy.resources.count) return nullptr;
        if (static_cast<std::size_t>(index) == economy.resources.count) return mixedWaste;
        return economy.resources.first + index * resourceStride;
    }
};

bool waterStorage(Span stores, bool output, int transport, int nativeSubtype)
{
    constexpr std::size_t stride = 0xe0;
    for (std::size_t i = 0; i < stores.count; ++i) {
        const auto* store = stores.first + i * stride;
        if (store[output ? 0x85 : 0x84] && read<int>(store, 0x90) == transport &&
            read<int>(store, 0x88) != nativeSubtype) return true;
    }
    return false;
}

bool recipeContains(Span recipe, Bytes resource)
{
    for (std::size_t i = 0; i < recipe.count; ++i) {
        if (read<Bytes>(recipe.first, i * cargoStride) == resource) return true;
    }
    return false;
}

struct BrowserRecipe {
    Bytes definition;
    std::vector<Bytes> inputs;
    std::vector<Bytes> outputs;
};

struct BrowserGraph {
    std::vector<BrowserRecipe> producers;
    std::vector<BrowserRecipe> consumers;
};

BrowserRecipe browserRecipe(const BrowserResources& resources, Bytes definition, Bytes selected,
                            Span stores, Span inputs, Span outputs, bool producer)
{
    BrowserRecipe recipe{definition, {}, {}};
    const bool showSewageInputAsWater = waterStorage(stores, false, 0xf, 0x14);
    for (std::size_t i = 0; i < inputs.count; ++i) {
        const auto* entry = inputs.first + i * cargoStride;
        const auto* resource = read<Bytes>(entry, 0);
        if (resources.ordinal(resource) < 0 || read<int>(resource, 0x44) < 0) continue;
        if (producer ? !(read<float>(entry, 0xc) >= 0.0f) : resource == selected) continue;
        recipe.inputs.push_back(resource == resources.sewage && showSewageInputAsWater && resources.water
                                    ? resources.water : resource);
    }
    if (producer) return recipe;

    const bool showWaterOutputAsSewage = waterStorage(stores, true, 0x10, 0x15);
    for (std::size_t i = 0; i < outputs.count; ++i) {
        const auto* resource = read<Bytes>(outputs.first, i * cargoStride);
        if (resources.ordinal(resource) < 0) continue;
        const int id = read<int>(resource, 0x44);
        if ((id == -4 || id == -3) && read<int>(definition, 0x368) != 0x28) continue;
        recipe.outputs.push_back(resource == resources.water && showWaterOutputAsSewage && resources.sewage
                                     ? resources.sewage : resource);
    }
    return recipe;
}

BrowserGraph resourceGraph(const BrowserResources& resources, Span definitions, Bytes selected)
{
    BrowserGraph result;
    for (std::size_t i = definitions.count; i > 0; --i) {
        const auto* definition = definitions.first + (i - 1) * buildingDefinitionStride;
        const auto* key = reinterpret_cast<const char*>(definition);
        const std::string_view name(key, std::find(key, key + 0x80, '\0') - key);
        if (name.find("MIRRORZ_") != std::string_view::npos || definition[0x84c] ||
            ((definition[0xbe5] || definition[0xbe6]) && !read<int>(definition, 0xbec) && !definition[0xbf0])) continue;
        const auto inputs = checkedSpan(definition, 0x898, cargoStride, 4096);
        const auto outputs = checkedSpan(definition, 0x8c8, cargoStride, 4096);
        const bool consumed = recipeContains(inputs, selected);
        const bool produced = recipeContains(outputs, selected);
        if (!consumed && !produced) continue;
        const auto stores = checkedSpan(definition, 0x3a8, 0xe0, 4096);
        const auto acceptsWater = [&](bool output) {
            if (selected == resources.water) return !waterStorage(stores, output, 0x10, 0x15);
            if (selected == resources.sewage) return !waterStorage(stores, output, 0xf, 0x14);
            return true;
        };
        if (consumed && acceptsWater(false))
            result.consumers.push_back(browserRecipe(resources, definition, selected, stores, inputs, outputs, false));
        if (produced && acceptsWater(true))
            result.producers.push_back(browserRecipe(resources, definition, selected, stores, inputs, outputs, true));
    }
    return result;
}

bool browserRow(Sprite icon, const std::string& name, const std::string& capture, bool linked,
                bool reserveIconSpace = false)
{
    const auto origin = ImGui::GetCursorScreenPos();
    const auto side = ImGui::GetTextLineHeight();
    const auto textOffset = icon.image || reserveIconSpace ? side + ImGui::GetStyle().ItemInnerSpacing.x : 0.f;
    const auto width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    const auto wrap = std::max(1.f, width - textOffset);
    const auto height = std::max(side, ImGui::CalcTextSize(name.c_str(), nullptr, false, wrap).y);
    bool clicked = false;
    if (linked) {
        clicked = ImGui::Selectable("##Resource link", false, ImGuiSelectableFlags_None, {width, height});
        review::nameItem(capture.c_str());
    } else {
        ImGui::Dummy({width, height});
        review::nameHoverRegion(capture.c_str());
    }
    if (ImGui::IsItemVisible()) {
        drawSpriteOverlay(icon, origin, {origin.x + side, origin.y + side});
        ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {origin.x + textOffset, origin.y},
                                           ImGui::GetColorU32(ImGuiCol_Text), name.c_str(), nullptr, wrap);
    }
    return clicked;
}

void browserBuilding(const Economy& econ, Bytes definition, const std::string& section, int& previewBudget)
{
    const auto* key = reinterpret_cast<const char*>(definition);
    const std::string_view boundedKey(key, std::find(key, key + 0x80, '\0') - key);
    auto name = econ.translate(read<int>(definition, 0x200));
    if (name.empty()) name = boundedKey;
    Sprite icon;
    const auto side = ImGui::GetTextLineHeight();
    if (ImGui::IsRectVisible({side, side})) {
        icon = gameSprite(econ.host, definition, 0x290);
        if (!icon.image && previewBudget > 0 && !read<Bytes>(definition, 0x290) && definition[0x80]) {
            --previewBudget;
            icon = managedSprite(econ.host, construction::buildingTexture(definition));
        }
        if (!icon.image) icon = buildingListIcon(econ.host, econ.game, definition);
    }
    browserRow(icon, name, section + " " + name, false, true);
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) return;
    construction::Tool tool;
    construction::GuideLink link;
    auto* game = const_cast<unsigned char*>(econ.game);
    const auto description = construction::readGuideTool(game, boundedKey, tool, link)
        ? construction::toolTooltip(game, tool) : name;
    tooltip("%s", description.c_str());
}

void browserChips(const BrowserResources& resources, const std::vector<Bytes>& chips, const std::string& section,
                  Bytes definition, int& selection)
{
    const auto& econ = resources.economy;
    for (std::size_t i = 0; i < chips.size(); ++i) {
        const auto* resource = chips[i];
        ImGui::PushID(static_cast<int>(i));
        const int id = read<int>(resource, 0x44);
        if (definition && read<int>(definition, 0x368) == 0x28 && (id == -4 || id == -3)) {
            struct Category { int subtype, first, second; std::size_t icon; const char* english; };
            constexpr Category categories[]{
                {0x19, 0x6a4, 0xaf9, 0xb9a8, "Road vehicle / Cableway"},
                {0x1a, 0x6a5, 0x6a6, 0xb9b0, "Locomotive / Wagon"},
                {0x13, 0x6a7, 0,     0xb9b8, "Ship"},
                {0x21, 0x6a8, 0x6e8, 0xb9c0, "Airplane / Helicopter"},
            };
            for (const auto& category : categories) {
                if (read<int>(definition, 0x36c) != category.subtype) continue;
                auto name = econ.translate(category.first);
                if (category.second && !name.empty()) {
                    const auto second = econ.translate(category.second);
                    if (second.empty()) name.clear();
                    else name += " / " + second;
                }
                if (name.empty()) name = category.english;
                browserRow(gameSprite(econ.host, econ.game, category.icon), name, section + " " + name, false);
                break;
            }
        } else {
            const auto name = econ.name(resource);
            const auto icon = gameSprite(econ.host, resource, 0x48);
            if (browserRow(icon, name, section + " " + name, true)) selection = resources.ordinal(resource);
        }
        ImGui::PopID();
    }
}

void drawBrowserGraph(const BrowserResources& resources, const BrowserGraph& graph, int& selection)
{
    const auto& econ = resources.economy;
    const std::array sections{econ.label(0x3617, "Produced from:"), econ.label(0x3618, "Produced in:"),
                              econ.label(0x3619, "Used in:"), econ.label(0x361a, "To produce:")};
    constexpr auto tableFlags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame;
    if (!ImGui::BeginTable("Resource relationships", static_cast<int>(sections.size()), tableFlags)) return;
    for (const auto& section : sections) ImGui::TableSetupColumn(section.c_str());
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    for (std::size_t column = 0; column < sections.size(); ++column) {
        if (!ImGui::TableSetColumnIndex(static_cast<int>(column))) continue;
        ImGui::TableHeader(sections[column].c_str());
        review::nameHoverRegion(sections[column].c_str());
    }
    int previewBudget = 6;
    const auto rows = std::max(graph.producers.size(), graph.consumers.size());
    for (std::size_t i = 0; i < rows; ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();
        if (i < graph.producers.size()) {
            const auto& recipe = graph.producers[i];
            if (ImGui::TableSetColumnIndex(0)) {
                ImGui::PushID(0);
                browserChips(resources, recipe.inputs, sections[0], nullptr, selection);
                ImGui::PopID();
            }
            if (ImGui::TableSetColumnIndex(1)) browserBuilding(econ, recipe.definition, sections[1], previewBudget);
        }
        if (i < graph.consumers.size()) {
            const auto& recipe = graph.consumers[i];
            if (ImGui::TableSetColumnIndex(2)) {
                browserBuilding(econ, recipe.definition, sections[2], previewBudget);
                ImGui::PushID(2);
                browserChips(resources, recipe.inputs, sections[2], nullptr, selection);
                ImGui::PopID();
            }
            if (ImGui::TableSetColumnIndex(3)) {
                ImGui::PushID(3);
                browserChips(resources, recipe.outputs, sections[3], recipe.definition, selection);
                ImGui::PopID();
            }
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

} // namespace

bool drawTrade(const TsmHost* host, void* game)
{
    if (!matchingGame(host, game)) return false;
    const auto econ = model(host, game);
    const auto world = native::worldInfo(game);
    if (world.year < 1 || world.year > 9999 || world.month < 1 || world.month > 12 || world.day < 1 ||
        world.day > startOfMonth[world.month] - startOfMonth[world.month - 1]) return false;
    const int today = world.year * daysPerYear + startOfMonth[world.month - 1] + world.day - 1;
    const History history{checkedSpan(econ.game, 0x117c8, historyStride, 100'000), econ.game + 0x113c8, today};

    static TradeState state;
    static bool loanUsd = false;
    static TourismState tourism;
    static CrimeState crime;
    const int frame = ImGui::GetFrameCount();
    if (state.frame < frame - 1 || state.previousDate > today) {
        state = {};
        loanUsd = false;
        tourism = {};
        crime = {};
    }
    state.frame = frame;
    state.previousDate = today;

    ImGui::PushID("Economy and trade");
    const int previousMode = state.mode;
    economyModes(state.mode);
    if (state.mode >= 3) {
        bool available = true;
        if (state.mode == 3) available = drawLoans(econ, loanUsd);
        else if (state.mode == 4) drawTourism(econ, history, tourism);
        else drawCrime(econ, history, crime);
        ImGui::PopID();
        return available;
    }
    if (!econ.resources.count) {
        ImGui::PopID();
        return false;
    }
    if (previousMode != state.mode) {
        state.category = 0;
        state.selected = nullptr;
    }
    const auto range = historyRange(history, state.period);
    ImGui::SameLine();
    currencyButton(state.usd);
    if (state.mode == 2) {
        priceView(econ, history, range, state);
        ImGui::PopID();
        return true;
    }

    const auto* groups = state.mode == 0 ? foreign : domestic;
    const std::size_t count = state.mode == 0 ? std::size(foreign) : std::size(domestic);
    if (live_ui::beginCombo("Category", groups[state.category].label)) {
        for (std::size_t i = 0; i < count; ++i) {
            if (ImGui::Selectable(groups[i].label, state.category == static_cast<int>(i))) {
                state.category = static_cast<int>(i);
                state.selected = nullptr;
                state.plotValue = true;
            }
        }
        ImGui::EndCombo();
    }

    static std::vector<TradeRow> rows;
    static TradeState cached;
    static DateRange cachedRange{-1, -1};
    static double refreshAt = 0;
    static std::vector<PlotPoint> points;
    static Bytes lastPlotted{};
    static bool lastValueMode = false;
    const double now = ImGui::GetTime();
    if (now >= refreshAt || cached.frame != frame - 1 || cached.previousDate != today ||
        cached.mode != state.mode || cached.category != state.category || cached.usd != state.usd ||
        range.first != cachedRange.first || range.end != cachedRange.end) {
        rows = tradeRows(econ, history, range, state);
        refreshAt = now + 1;
        cachedRange = range;
        cached = state;
        points.clear();
    }
    cached.frame = frame;
    if (rows.empty()) {
        ImGui::TextDisabled("No transactions in this period.");
        ImGui::PopID();
        return true;
    }
    if (!std::any_of(rows.begin(), rows.end(), [&](const TradeRow& row) { return state.selected == row.resource; })) {
        const auto largest = std::max_element(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
            return std::abs(a.amount.value) < std::abs(b.amount.value);
        });
        state.selected = largest->resource;
    }
    showTradeRows(state, rows);

    const bool moneyOnly = state.mode == 0 && (state.category == 3 || state.category == 4);
    const bool amountOnly = state.mode == 1 && state.category >= 8;
    if (!moneyOnly && !amountOnly) {
        ImGui::TextDisabled("Resource values use historical market prices.");
        if (live_ui::radioButton("Value", state.plotValue)) state.plotValue = true;
        ImGui::SameLine();
        if (live_ui::radioButton("Amount", !state.plotValue)) state.plotValue = false;
    }

    const bool valueMode = (state.plotValue && !amountOnly) || moneyOnly;
    if (points.empty() || lastPlotted != state.selected || lastValueMode != valueMode) {
        lastPlotted = state.selected;
        lastValueMode = valueMode;
        points.clear();
        Amounts sample;
        for (int i = range.first; i <= range.end; ++i) {
            sample.clear();
            tradeSample(econ, history.record(i), state, sample, true);
            const auto metric = sample.find(state.selected);
            const auto value = metric == sample.end() ? Amount{} : metric->second;
            points.push_back({history.date(i), static_cast<float>(valueMode ? value.value : value.quantity)});
        }
    }
    const auto label = state.selected ? econ.name(state.selected) : groups[state.category].label;
    const auto* unit = valueMode ? (state.usd ? "$" : "₽") :
                       units(state.selected, state.mode, state.category);
    plot(label.c_str(), points, unit, !valueMode && state.mode == 0 && state.category == 5);
    ImGui::PopID();
    return true;
}

bool drawStorage(const TsmHost* host, void* game)
{
    if (!matchingGame(host, game)) return false;
    const auto econ = model(host, game);
    if (!econ.resources.count) return false;

    static StorageState state;
    static ImGuiTextFilter filter;
    const int frame = ImGui::GetFrameCount();
    if (state.frame < frame - 1) {
        state = {};
        filter.Clear();
    }
    state.frame = frame;
    if (state.selected && !econ.containsResource(state.selected)) state.selected = nullptr;

    ImGui::PushID("Republic stock");
    constexpr const char* radii[]{"< 1 km", "< 2 km", "< 3 km", "Entire map"};
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
    bool changed = live_ui::combo("Distance from camera", &state.radius, radii, IM_ARRAYSIZE(radii));
    changed |= live_ui::checkbox("Buildings", &state.buildings);
    ImGui::SameLine();
    changed |= live_ui::checkbox("Vehicles", &state.roadAndOther);
    ImGui::SameLine();
    changed |= live_ui::checkbox("Trains", &state.trains);
    if (state.selected && ImGui::SmallButton("Back to resources")) {
        state.selected = nullptr;
        changed = true;
    }
    if (changed || ImGui::GetTime() >= state.expires) refreshStorage(econ, state);
    if (state.selected) {
        showLocations(econ, state);
    } else {
        filter.Draw("Filter resources", ImGui::GetFontSize() * 15);
        if (showStock(econ, state, filter)) refreshStorage(econ, state);
    }
    ImGui::PopID();
    return true;
}

bool drawResourceBrowser(const TsmHost* host, void* game, const void* nativeWindow)
{
    if (!matchingGame(host, game) || !host->readablePtr) return false;
    const auto econ = model(host, game);
    const auto* window = static_cast<Bytes>(nativeWindow);
    if (!resourceBrowserWindow(econ, window)) return false;

    const auto* mixed = read<Bytes>(econ.game, 0xc458);
    const auto* water = read<Bytes>(econ.game, 0xc428);
    const auto* sewage = read<Bytes>(econ.game, 0xc430);
    const BrowserResources resources{econ, readable(mixed, resourceStride) ? mixed : nullptr,
                                     read<Bytes>(econ.game, 0xc4b0), econ.containsResource(water) ? water : nullptr,
                                     econ.containsResource(sewage) ? sewage : nullptr};
    const int selected = read<int>(window, resourceBrowserSelection);
    int selection = selected;
    if (ImGui::BeginChild("Resources browser", {0, 0})) {
        const auto side = ImGui::GetFrameHeight() * 1.15f;
        const int columns = std::clamp(static_cast<int>(ImGui::GetContentRegionAvail().x /
                                       (side + ImGui::GetStyle().ItemSpacing.x)), 1, 15);
        int tile = 0;
        for (std::size_t index = 0; index <= econ.resources.count; ++index) {
            const auto* resource = resources.at(static_cast<int>(index));
            if (!resource || resource == resources.ash) continue;
            const int id = read<int>(resource, 0x44);
            if (id == -4 || id == -3 || id == -1) continue;
            if (tile++ % columns) ImGui::SameLine();
            ImGui::PushID(static_cast<int>(index));
            const auto name = econ.name(resource);
            const auto icon = gameSprite(host, resource, 0x48);
            if (framedIconButton(name.c_str(), icon, side, static_cast<int>(index) == selected))
                selection = static_cast<int>(index);
            review::nameItem(("Select resource: " + name).c_str());
            ImGui::PopID();
        }

        struct GraphCache {
            ImGuiContext* context{};
            Bytes window{}, resource{}, registry{}, definitions{};
            std::size_t resourceCount{}, definitionCount{};
            std::array<Bytes, 3> aliases{};
            int frame = -1;
            BrowserGraph graph;
        };
        static GraphCache cache;
        const auto* resource = resources.at(selected);
        if (resource) {
            const auto definitions = checkedSpan(econ.game, 0x11bd0, buildingDefinitionStride, 16384);
            const std::array aliases{resources.mixedWaste, resources.water, resources.sewage};
            const int frame = ImGui::GetFrameCount();
            auto* context = ImGui::GetCurrentContext();
            if (cache.context != context || cache.window != window || cache.resource != resource ||
                cache.registry != econ.resources.first || cache.resourceCount != econ.resources.count ||
                cache.definitions != definitions.first || cache.definitionCount != definitions.count ||
                cache.aliases != aliases || cache.frame < frame - 1) {
                cache = {context, window, resource, econ.resources.first, definitions.first, econ.resources.count,
                         definitions.count, aliases, frame, resourceGraph(resources, definitions, resource)};
            }
            cache.frame = frame;

            ImGui::Spacing();
            const auto name = econ.name(resource);
            const auto icon = gameSprite(host, resource, 0x48);
            ImGui::BeginGroup();
            if (icon.image) {
                const auto imageSide = ImGui::GetTextLineHeight() * 1.65f;
                ImGui::Image(icon.image, {imageSide, imageSide}, icon.min, icon.max);
                ImGui::SameLine();
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (imageSide - ImGui::GetTextLineHeight()) * .5f);
            }
            ImGui::TextUnformatted(name.c_str());
            ImGui::EndGroup();
            review::nameHoverRegion(("Selected resource: " + name).c_str());
            drawBrowserGraph(resources, cache.graph, selection);
        }

        if (selection != selected && resources.at(selection) && resourceBrowserWindow(econ, window) &&
            readable(window + resourceBrowserSelection, sizeof(selection), true)) {
            write(window, resourceBrowserSelection, selection);
            ImGui::SetScrollY(0.f);
        }
    }
    ImGui::EndChild();
    return true;
}

} // namespace live_ui
