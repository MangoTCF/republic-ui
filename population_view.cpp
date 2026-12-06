#include "population_view.h"
#include "compact_widgets.h"
#include "hud_stats.h"

#include "native_actions.h"
#include "native_render.h"
#include "review_capture.h"
#include "imgui.h"
#include "tesmio_api.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace live_ui {
namespace {

constexpr int daysPerYear = 365;
constexpr int monthLengths[]{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
constexpr const char* months[]{"January", "February", "March", "April", "May", "June", "July",
                               "August", "September", "October", "November", "December"};
constexpr std::size_t historyBeginOffset = 0x117c8;
constexpr std::size_t currentRecordOffset = 0x113c8;
constexpr std::size_t citizenBeginOffset = 0x12760;
constexpr std::size_t productivityRva = 0x8659a0;
constexpr std::size_t lifespanRva = 0x865af0;
constexpr std::size_t recordSize = 0x400;

enum class Range { Month, LastMonth, Year, LastYear, Custom, All };

struct Metric {
    const char* label;
    std::size_t field;
    bool floating = false;
    bool percentage = false;
};

enum Series : std::size_t {
    population, adults, youngChildren, children, adultsAtHome,
    happiness, satiety, health, loyalty, alcohol, culture, sport, religion, clothing,
    unemployment, productivity, age, lifespan,
    noEducation, basicEducation, higherEducation, radio, television, computer, cars,
    births, deaths, immigration, escapes, seriesCount,
};

constexpr Metric metrics[seriesCount]{
    {"Actual population", 0}, {"Adults", 0xb1}, {"Young children", 0xae},
    {"School-age children", 0xaf}, {"Adults at home", 0xb0},
    {"Happiness", 0x97, true, true}, {"Satiety", 0x98, true, true}, {"Health", 0x99, true, true},
    {"Government loyalty", 0x9a, true, true}, {"Alcohol addiction", 0x9b, true, true},
    {"Culture", 0x9c, true, true}, {"Sport", 0x9d, true, true}, {"Religion", 0x9e, true, true},
    {"Clothing", 0x9f, true, true},
    {"Unemployed workers", 0xb2}, {"Average productivity", 0xab, true, true},
    {"Average age", 0xad, true}, {"Average lifespan", 0xac, true},
    {"No education", 0xb3}, {"Basic education", 0xb4}, {"Higher education", 0xb5},
    {"Radio", 0xb7}, {"TV", 0xb8}, {"Computer", 0xb9}, {"Car owners", 0xba},
    {"Births", 0x92}, {"Deaths", 0x93}, {"Immigrants", 0x95}, {"Escapes", 0x94},
};

constexpr Art metricIcons[seriesCount]{
    Art::population, Art::workers, Art::youngCitizen, Art::schoolCitizen, Art::housing,
    Art::happiness, Art::satiety, Art::health, Art::loyalty, Art::alcohol, Art::culture, Art::sport, Art::religion,
    Art::citizenClothes, Art::unemployed, Art::productivity, Art::citizenAge, Art::lifespan,
    Art::educationNone, Art::educationBasic, Art::educationHigher, Art::radio, Art::television, Art::computer, Art::cars,
    Art::youngCitizen, Art::lifespan, Art::play, Art::roads,
};

template<class T> T read(const void* ptr, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const unsigned char*>(ptr) + offset, sizeof value);
    return value;
}

bool readable(std::uintptr_t start, std::size_t size)
{
    if (!start || size > UINTPTR_MAX - start) return false;
    const auto end = start + size;
    while (start < end) {
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(reinterpret_cast<const void*>(start), &memory, sizeof memory) ||
            memory.State != MEM_COMMIT || memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
        const auto boundary = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
        if (boundary <= start) return false;
        start = boundary;
    }
    return true;
}

int makeDate(int year, int month, int day)
{
    int result = year * daysPerYear + day - 1;
    for (int i = 1; i < month; ++i) result += monthLengths[i - 1];
    return result;
}

struct CalendarDate {
    int year;
    int month;
    int day;
};

CalendarDate unpackDate(int date)
{
    CalendarDate result{date / daysPerYear, 1, date % daysPerYear + 1};
    while (result.day > monthLengths[result.month - 1])
        result.day -= monthLengths[result.month++ - 1];
    return result;
}

void dateLabel(char* text, std::size_t size, int date, bool shortFormat = false)
{
    const auto d = unpackDate(date);
    if (shortFormat) std::snprintf(text, size, "%d.%d.%d", d.day, d.month, d.year);
    else std::snprintf(text, size, "%d. %s %d", d.day, months[d.month - 1], d.year);
}

struct History {
    const unsigned char* records{};
    const unsigned char* current{};
    std::size_t count{};

    const unsigned char* record(std::size_t index) const
    {
        return index == count ? current : records + index * recordSize;
    }

    int date(std::size_t index) const
    {
        const auto* sample = record(index);
        const int day = read<int>(sample, 0);
        const int year = read<int>(sample, sizeof(int));
        if (day < 0 || day >= daysPerYear || year <= 0 || year > 9999) return 0;
        return year * daysPerYear + day;
    }

    std::size_t lowerBound(int day) const
    {
        std::size_t low = 0;
        std::size_t high = count;
        while (low < high) {
            const std::size_t mid = low + (high - low) / 2;
            if (date(mid) < day) low = mid + 1;
            else high = mid;
        }
        return low;
    }
};

History readHistory(const void* game)
{
    const auto first = read<std::uintptr_t>(game, historyBeginOffset);
    const auto last = read<std::uintptr_t>(game, historyBeginOffset + sizeof(void*));
    const auto* current = static_cast<const unsigned char*>(game) + currentRecordOffset;
    if (last < first || (last - first) % recordSize || last - first > 256u * 1024 * 1024 ||
        (last != first && !readable(first, last - first))) return {nullptr, current, 0};
    return {reinterpret_cast<const unsigned char*>(first), current, (last - first) / recordSize};
}

float metricValue(const unsigned char* sample, Series series)
{
    const auto integer = [sample](std::size_t field) { return read<int>(sample, field * sizeof(int)); };
    if (series == population) {
        return static_cast<float>(integer(0xae)) + integer(0xaf) + integer(0xb0) + integer(0xb1);
    }
    if (series == immigration) return static_cast<float>(integer(0x95)) + integer(0x96);
    const Metric& metric = metrics[series];
    if (!metric.floating) return static_cast<float>(integer(metric.field));
    const float value = read<float>(sample, metric.field * sizeof(float));
    return metric.percentage ? value * 100.0f : value;
}

using Summary = std::array<float, seriesCount>;
using CitizenFormula = float (*)(const void*, const void*);

bool readSummary(const TsmHost* host, const void* game, Summary& summary)
{
    const auto first = read<std::uintptr_t>(game, citizenBeginOffset);
    const auto last = read<std::uintptr_t>(game, citizenBeginOffset + sizeof(void*));
    if (last < first || (last - first) % sizeof(void*) || last - first > 128u * 1024 * 1024 ||
        (last != first && !readable(first, last - first))) return false;
    const auto productivityFor = reinterpret_cast<CitizenFormula>(host->exeBase + productivityRva);
    const auto lifespanFor = reinterpret_cast<CitizenFormula>(host->exeBase + lifespanRva);
    const auto difficulty = read<int>(game, 0x5f0);
    Summary values{};
    for (auto position = first; position != last; position += sizeof(void*)) {
        const auto* citizen = read<const void*>(reinterpret_cast<const void*>(position), 0);
        const auto* home = citizen ? read<const void*>(citizen, 0x20) : nullptr;
        if (!home || read<int>(citizen, 0x71c) != 0) continue;

        ++values[population];
        for (auto i = happiness; i <= clothing; i = static_cast<Series>(i + 1)) {
            values[i] += read<float>(citizen, 0xd8 + (i - happiness) * sizeof(float));
        }
        const float years = read<float>(citizen, 0xd4);
        const float savedLifespan = read<float>(citizen, 0x18);
        values[age] += years;
        if (savedLifespan > 0) values[lifespan] += savedLifespan;
        else {
            // The stock aggregate initializes this value on the citizen. Evaluate the same
            // formula locally so drawing the panel never changes the simulation.
            const float factor = difficulty == 1 ? .5f : difficulty == 2 ? .75f : 1.0f;
            const float estimated = lifespanFor(game, citizen) * factor;
            values[lifespan] += std::max(.1f, estimated <= years ? years + 5.0f : estimated);
        }

        if (years < 6.0f) ++values[youngChildren];
        else if (years < 21.0f) ++values[children];
        else if (read<const void*>(citizen, 0xc8)) ++values[adultsAtHome];
        else {
            ++values[adults];
            values[productivity] += productivityFor(game, citizen);
            if (read<unsigned char>(citizen, 0x2d)) {
                const auto* definition = read<const void*>(home, 0x318);
                if (definition && read<int>(definition, 0x368) == 2 && read<int>(definition, 0x36c) != 1)
                    ++values[unemployment];
            }
            const auto electronics = read<float>(citizen, 0xfc);
            if (electronics >= 1.0f) ++values[radio];
            if (electronics >= 2.0f) ++values[television];
            if (electronics >= 3.0f) ++values[computer];
        }
        const auto education = read<float>(citizen, 0xa8);
        ++values[education >= 2.0f ? higherEducation : education >= 1.0f ? basicEducation : noEducation];
        if (read<const void*>(citizen, 0x688)) ++values[cars];
    }

    if (values[population] > 0) {
        const float count = values[population];
        for (auto i = happiness; i <= clothing; i = static_cast<Series>(i + 1)) values[i] /= count;
        values[age] /= count;
        values[lifespan] /= count;
    }
    if (values[adults] > 0) values[productivity] = 100.0f * values[productivity] / values[adults];
    summary = values;
    return true;
}

struct State {
    Summary summary{};
    double refresh = 0;
    int frame = -2;
    int lastDate = 0;
    Range range = Range::Month;
    Series series = population;
    int start = 0;
    int end = 0;
    bool throughToday = true;
    ImVector<ImVec2> points;
};

void stat(State& state, Series series, float number, const char* label = nullptr)
{
    const auto& metric = metrics[series];
    char numberText[48];
    if (std::isfinite(number)) {
        const char* format = metric.percentage ? "%.0f%%" : metric.floating ? "%.2f" : "%.0f";
        std::snprintf(numberText, sizeof numberText, format, number);
    } else {
        std::snprintf(numberText, sizeof numberText, "—");
    }
    const auto icon = sprite(metricIcons[series]);
    ImGui::PushID(static_cast<int>(series));
    if (icon.image) {
        const auto textHeight = ImGui::GetTextLineHeight();
        const auto side = textHeight * 1.16f;
        const auto start = ImGui::GetCursorScreenPos();
        if (ImGui::Selectable("##metric", state.series == series, 0, {0, side}))
            state.series = series;
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddImage(icon.image, start, {start.x + side, start.y + side}, icon.min, icon.max);
        draw->AddText({start.x + side + 5, start.y + (side - textHeight) * .5f},
                      ImGui::GetColorU32(ImGuiCol_Text), numberText);
    } else {
        char item[144];
        std::snprintf(item, sizeof item, "%s  %s###metric", label ? label : metric.label, numberText);
        if (ImGui::Selectable(item, state.series == series)) state.series = series;
    }
    review::nameItem(metric.label);
    if (label) live_ui::itemTooltip("%s (%s)", metric.label, label);
    else live_ui::itemTooltip("%s", metric.label);
    ImGui::PopID();
}

void drawSummary(State& state)
{
    stat(state, population, state.summary[population]);
    ImGui::TextUnformatted("Demographic structure");
    if (ImGui::BeginTable("Demographic structure", 4, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn(); stat(state, adults, state.summary[adults]);
        ImGui::TableNextColumn(); stat(state, youngChildren, state.summary[youngChildren], "0–5");
        ImGui::TableNextColumn(); stat(state, children, state.summary[children], "6–20");
        ImGui::TableNextColumn(); stat(state, adultsAtHome, state.summary[adultsAtHome], "At home");
        ImGui::EndTable();
    }

    if (ImGui::BeginTable("Citizen needs", 2, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Need", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
        for (auto i = happiness; i <= clothing; i = static_cast<Series>(i + 1)) {
            const float need = state.summary[i];
            ImGui::TableNextColumn();
            if (ImGui::Selectable(metrics[i].label, state.series == i, ImGuiSelectableFlags_SpanAllColumns)) state.series = i;
            ImGui::TableNextColumn();
            if (std::isfinite(need)) ImGui::ProgressBar(std::clamp(need, 0.0f, 1.0f), {-FLT_MIN, 0});
            else ImGui::TextUnformatted("—");
        }
        ImGui::EndTable();
    }

    if (ImGui::BeginTable("Population averages", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn(); stat(state, unemployment, state.summary[unemployment]);
        ImGui::TableNextColumn(); stat(state, productivity, state.summary[productivity]);
        ImGui::TableNextColumn(); stat(state, age, state.summary[age]);
        ImGui::TableNextColumn(); stat(state, lifespan, state.summary[lifespan]);
        ImGui::EndTable();
    }
    if (ImGui::BeginTable("Population ownership", 4, ImGuiTableFlags_SizingStretchSame)) {
        const float headingWidth = std::max(ImGui::CalcTextSize("Education").x, ImGui::CalcTextSize("Electronics").x);
        ImGui::TableSetupColumn("Category", ImGuiTableColumnFlags_WidthFixed, headingWidth);
        ImGui::TableSetupColumn("First count", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Second count", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Third count", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextColumn(); ImGui::TextUnformatted("Education");
        ImGui::TableNextColumn(); stat(state, noEducation, state.summary[noEducation], "None");
        ImGui::TableNextColumn(); stat(state, basicEducation, state.summary[basicEducation], "Basic");
        ImGui::TableNextColumn(); stat(state, higherEducation, state.summary[higherEducation], "Higher");
        ImGui::TableNextColumn(); ImGui::TextUnformatted("Electronics");
        ImGui::TableNextColumn(); stat(state, radio, state.summary[radio]);
        ImGui::TableNextColumn(); stat(state, television, state.summary[television]);
        ImGui::TableNextColumn(); stat(state, computer, state.summary[computer]);
        ImGui::EndTable();
    }
    stat(state, cars, state.summary[cars]);
}

bool dateButton(const char* label, int& date, int earliest, int latest, bool useToday)
{
    static CalendarDate editing{};
    ImGui::PushID(label);
    char text[64];
    if (useToday) std::snprintf(text, sizeof text, "Today###openDate");
    else {
        dateLabel(text, sizeof text, date);
        std::strcat(text, "###openDate");
    }
    ImGui::TextUnformatted(label);
    if (ImGui::SmallButton(text)) {
        editing = unpackDate(date);
        ImGui::OpenPopup("Date");
    }
    bool changed = false;
    if (ImGui::BeginPopup("Date")) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10);
        ImGui::InputInt("Day", &editing.day, 1, 5);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10);
        int month = editing.month - 1;
        if (live_ui::combo("Month", &month, months, IM_ARRAYSIZE(months))) editing.month = month + 1;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10);
        ImGui::InputInt("Year", &editing.year, 1, 10);
        if (ImGui::SmallButton("Apply")) {
            const int day = std::clamp(editing.day, 1, monthLengths[month]);
            const int year = std::clamp(editing.year, 1, 9999);
            date = std::clamp(makeDate(year, month + 1, day), earliest, latest);
            ImGui::CloseCurrentPopup();
            changed = true;
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

void drawRange(State& state, int earliest, int today)
{
    constexpr const char* presets[]{"This month", "Last month", "This year", "Last year", "Custom", "All"};
    ImGui::TextUnformatted("Demographic trends over time");
    const auto now = unpackDate(today);
    const int monthStart = makeDate(now.year, now.month, 1);
    const int yearStart = makeDate(now.year, 1, 1);
    const int starts[]{monthStart, now.month == 1 ? makeDate(now.year - 1, 12, 1) :
                                                 makeDate(now.year, now.month - 1, 1),
                       yearStart, makeDate(now.year - 1, 1, 1), state.start, earliest};
    const int ends[]{today, monthStart - 1, today, yearStart - 1, state.end, today};
    for (int i = 0; i < IM_ARRAYSIZE(presets); ++i) {
        if (i) ImGui::SameLine(0, 3);
        const bool active = state.range == static_cast<Range>(i);
        ImGui::BeginDisabled(ends[i] < earliest);
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::SmallButton(presets[i])) {
            state.range = static_cast<Range>(i);
            if (state.range != Range::Custom) state.throughToday = ends[i] == today;
        }
        if (active) ImGui::PopStyleColor();
        ImGui::EndDisabled();
    }
    if (state.range != Range::Custom) {
        const auto selected = static_cast<int>(state.range);
        state.start = std::clamp(starts[selected], earliest, today);
        state.end = std::clamp(ends[selected], state.start, today);
    }
    if (state.throughToday) state.end = today;
    if (ImGui::BeginTable("dates", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        if (dateButton("Start date", state.start, earliest, state.end, false)) state.range = Range::Custom;
        ImGui::TableNextColumn();
        if (dateButton("End date", state.end, state.start, today, state.throughToday)) {
            state.range = Range::Custom;
            state.throughToday = state.end == today;
        }
        ImGui::SameLine();
        if (live_ui::checkbox("##ThroughToday", &state.throughToday)) state.range = Range::Custom;
        live_ui::itemTooltip("Keep the end date at today");
        ImGui::EndTable();
    }
}

void drawHistory(const History& history, State& state, int today)
{
    const auto first = history.lowerBound(state.start);
    const auto baseline = first && history.date(first - 1) > 0 ? first - 1 : first;
    const auto pastLast = history.lowerBound(state.end + 1);
    // Stock fills the rolling record's date during its own draw. Its events already belong to today.
    const bool includeCurrent = state.end == today;
    const auto end = includeCurrent ? history.count + 1 : pastLast;
    const auto valueAt = [&](std::size_t i) {
        if (i != history.count || state.series >= births) return metricValue(history.record(i), state.series);
        const float value = state.summary[state.series];
        return state.series >= happiness && state.series <= clothing ? value * 100.0f : value;
    };
    std::array<float, 4> totals{};
    for (auto i = first; i < end; ++i) {
        const auto* sample = history.record(i);
        for (auto series = births; series <= escapes; series = static_cast<Series>(series + 1))
            totals[series - births] += metricValue(sample, series);
    }
    if (ImGui::BeginTable("Population events", 2, ImGuiTableFlags_SizingStretchSame)) {
        for (const Series series : {births, deaths, immigration, escapes}) {
            ImGui::TableNextColumn();
            stat(state, series, totals[series - births]);
        }
        ImGui::EndTable();
    }

    const auto& seriesInfo = metrics[state.series];
    ImGui::TextUnformatted(seriesInfo.label);
    if (baseline >= end) {
        ImGui::TextDisabled("No samples in this date range.");
        return;
    }

    const float font = ImGui::GetFontSize();
    const ImVec2 size{ImGui::GetContentRegionAvail().x, font * 10.5f};
    if (size.x <= font * 5) return;
    ImGui::InvisibleButton("History graph", size);
    const auto topLeft = ImGui::GetItemRectMin();
    const auto bottomRight = ImGui::GetItemRectMax();
    const ImVec2 chartEnd{bottomRight.x - font * 5.7f, bottomRight.y - font * 1.2f};
    auto* draw = ImGui::GetWindowDrawList();
    const auto grid = ImGui::GetColorU32(ImGuiCol_Text, .19f);
    const auto axisText = ImGui::GetColorU32(ImGuiCol_Text);
    const auto trace = ImGui::GetColorU32(ImGuiCol_PlotHistogram);
    float least = INFINITY;
    float most = -INFINITY;
    for (auto i = baseline; i < end; ++i) {
        const float sample = valueAt(i);
        if (!std::isfinite(sample)) continue;
        least = std::min(least, sample);
        most = std::max(most, sample);
    }
    if (!std::isfinite(least)) {
        draw->AddText(topLeft, axisText, "No values for this series.");
        return;
    }
    const bool whole = !seriesInfo.floating;
    if (whole) {
        least = std::floor(least);
        most = least + std::max(1.f, std::ceil((most - least) / 4)) * 4;
    } else if (least == most) {
        const float padding = std::max(.5f, std::abs(least) * .00001f);
        least -= padding;
        most += padding;
    }
    const float tickStep = (most - least) / 4;
    const int decimals = whole ? 0 : std::max(0, int(std::ceil(-std::log10(std::max(tickStep, .00001f)))));
    for (int i = 0; i <= 4; ++i) {
        const float y = topLeft.y + (chartEnd.y - topLeft.y) * i * .25f;
        draw->AddLine({topLeft.x, y}, {chartEnd.x, y}, grid);
        char label[32];
        std::snprintf(label, sizeof label, "%.*f%s", decimals, most - tickStep * i,
                      seriesInfo.percentage ? "%" : "");
        draw->AddText({chartEnd.x + 3, y - (i == 4 ? font * .7f : 0)}, axisText, label);
    }
    float previousLabelEnd = topLeft.x - font;
    for (int i = 0; i <= 4; ++i) {
        const float x = topLeft.x + (chartEnd.x - topLeft.x) * i * .25f;
        draw->AddLine({x, topLeft.y}, {x, chartEnd.y}, grid);
        char label[32];
        dateLabel(label, sizeof label, state.start + (state.end - state.start) * i / 4, true);
        const float labelWidth = ImGui::CalcTextSize(label).x;
        if (labelWidth > size.x) continue;
        const float left = std::clamp(x - labelWidth / 2, topLeft.x, bottomRight.x - labelWidth);
        if (left < previousLabelEnd + font * .4f ||
            (i < 4 && left + labelWidth + font * .4f > chartEnd.x - labelWidth / 2)) continue;
        draw->AddText({left, chartEnd.y + 1}, axisText, label);
        previousLabelEnd = left + labelWidth;
    }
    const float dateSpan = static_cast<float>(std::max(1, state.end - state.start));
    const auto position = [&](int date, float value) {
        return ImVec2{topLeft.x + (chartEnd.x - topLeft.x) * (date - state.start) / dateSpan,
                      chartEnd.y - (chartEnd.y - topLeft.y) * (value - least) / (most - least)};
    };
    state.points.clear();
    int hoveredDate = 0;
    float hoveredValue = 0;
    float closest = INFINITY;
    const bool hovering = ImGui::IsItemHovered();
    draw->PushClipRect(topLeft, chartEnd, true);
    for (auto i = baseline; i < end; ++i) {
        const int date = i == history.count ? today : std::max(state.start, history.date(i));
        const float sample = valueAt(i);
        if (!std::isfinite(sample)) continue;
        const auto point = position(date, sample);
        state.points.push_back(point);
        const float distance = std::abs(point.x - ImGui::GetIO().MousePos.x);
        if (hovering && distance < closest) {
            closest = distance;
            hoveredDate = date;
            hoveredValue = sample;
        }
    }
    if (state.points.Size == 1) draw->AddCircleFilled(state.points.front(), 2, trace);
    if (state.points.Size >= 2) draw->AddPolyline(state.points.Data, state.points.Size, trace, 0, 1.4f);
    draw->PopClipRect();
    if (hoveredDate) {
        char label[32];
        dateLabel(label, sizeof label, hoveredDate);
        const auto point = position(hoveredDate, hoveredValue);
        draw->AddCircleFilled(point, 3, trace);
        live_ui::tooltip("%s\n%s  %.*f%s", label, seriesInfo.label, whole ? 0 : 2, hoveredValue,
                          seriesInfo.percentage ? "%" : "");
    }
}

std::string localizedLabel(const TsmHost* host, int key, const char* fallback)
{
    using Lookup = const wchar_t* (*)(const void*, int);
    if (!host || !host->exeBase || key <= 0) return fallback ? fallback : "";
    const auto lookup = read<Lookup>(host->exeBase, 0x8b1930);
    const auto* wide = lookup ? lookup(host->exeBase + 0x9e15a0, key) : nullptr;
    if (!wide || !host->readablePtr(wide, sizeof(wchar_t)) || !*wide) return fallback ? fallback : "";
    char utf8[256]{};
    const int written = WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8, static_cast<int>(sizeof utf8), nullptr, nullptr);
    return written > 1 ? std::string(utf8) : (fallback ? fallback : "");
}

void drawBreakdownCountRow(const char* label, int count, int denominator, bool heading = false)
{
    ImGui::TableNextColumn();
    if (heading) ImGui::TextColored({.85f, .35f, .28f, 1.f}, "%s", label);
    else ImGui::Text("  %s", label);
    ImGui::TableNextColumn();
    if (count >= 0) ImGui::Text("%d", count);
    ImGui::TableNextColumn();
    if (count >= 0 && denominator > 0) ImGui::Text("%.0f%%", double(count) * 100.0 / double(denominator));
}

void drawLossReasons(const TsmHost* host, const LossReason* reasons, int count)
{
    if (!count) return;
    ImGui::Spacing();
    const auto heading = localizedLabel(host, 0xd2f1, "Reasons for decrease");
    ImGui::TextColored({.85f, .35f, .28f, 1.f}, "%s:", heading.c_str());
    if (ImGui::BeginTable("LossReasons", 3, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Reason", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Impact", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Count", ImGuiTableColumnFlags_WidthFixed);
        for (int i = 0; i < count; ++i) {
            const auto& item = reasons[i];
            const auto text = localizedLabel(host, item.localeId, "Factor");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(text.c_str());
            ImGui::TableNextColumn();
            ImGui::TextColored({.85f, .35f, .28f, 1.f}, "%.1f%%", double(item.percent));
            ImGui::TableNextColumn();
            ImGui::TextDisabled("(%dx)", item.count);
        }
        ImGui::EndTable();
    }
}

void drawTrendRow(const char* label, float delta, const char* fmt)
{
    ImGui::TextUnformatted(label);
    ImGui::SameLine();
    const ImVec4 color = delta < 0.0f ? ImVec4{.85f, .32f, .26f, 1.f} : ImVec4{.30f, .78f, .38f, 1.f};
    ImGui::TextColored(color, fmt, delta > 0.0f ? "+" : "", double(delta));
}

void drawPopulationBreakdown(const TsmHost* host, const HudStats& stats, int index)
{
    const auto lbl = [&](int id, const char* fallback) { return localizedLabel(host, id, fallback); };
    if (index == 0) {
        if (ImGui::BeginTable("PopBreakdown", 3, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Group", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Count", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("Share", ImGuiTableColumnFlags_WidthFixed);
            if (stats.inactiveCitizens > 0) {
                drawBreakdownCountRow(lbl(0xd337, "Inactive workers").c_str(), stats.inactiveCitizens, stats.population, true);
                drawBreakdownCountRow(lbl(0xd336, "Active workers").c_str(), stats.activeCitizens, stats.population, true);
            }
            drawBreakdownCountRow(lbl(0x604, "Workers").c_str(), stats.workers, stats.totalBreakdown, true);
            drawBreakdownCountRow(lbl(0xe68c, "Uneducated workers").c_str(), stats.workersNoEdu, stats.workers);
            drawBreakdownCountRow(lbl(0xe68d, "Workers with lower education").c_str(), stats.workersLowerEdu, stats.workers);
            drawBreakdownCountRow(lbl(0xe68e, "Workers with higher education").c_str(), stats.workersHigherEdu, stats.workers);
            drawBreakdownCountRow(lbl(0x105f8, "Children").c_str(), stats.children, stats.totalBreakdown, true);
            drawBreakdownCountRow(lbl(0x10620, "0-6 years").c_str(), stats.children0to6, stats.children);
            drawBreakdownCountRow(lbl(0x10621, "7-15 years").c_str(), stats.children7to15, stats.children);
            drawBreakdownCountRow(lbl(0x10622, "16-21 years").c_str(), stats.children16to21, stats.children);
            drawBreakdownCountRow(lbl(0x10623, "21+ without own flat").c_str(), stats.children21PlusAtHome, stats.children);
            drawBreakdownCountRow(lbl(0x10624, "Other").c_str(), stats.other, stats.totalBreakdown, true);
            drawBreakdownCountRow(lbl(0x10625, "21+ studying at university").c_str(), stats.university21Plus, stats.other);
            drawBreakdownCountRow(lbl(0x93dd, "Prisoners").c_str(), stats.prisoners, stats.other);
            drawBreakdownCountRow(lbl(0x927c, "Tourists").c_str(), stats.tourists, stats.other);
            ImGui::EndTable();
        }
    } else if (index == 1) {
        if (ImGui::BeginTable("UnempBreakdown", 3, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Reason", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Count", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("Share", ImGuiTableColumnFlags_WidthFixed);
            drawBreakdownCountRow(lbl(0x4b7, "Unemployed workers").c_str(), stats.unemployed, stats.workers, true);
            drawBreakdownCountRow(lbl(0x10626, "Due to low education").c_str(), stats.unemployedLowEdu, stats.workers);
            if (stats.educationModeOff)
                drawBreakdownCountRow(lbl(0x10627, "Due to small child").c_str(), stats.unemployedSmallChild, stats.workers);
            drawBreakdownCountRow(lbl(0x10628, "Due to no workplace").c_str(), stats.unemployedNoWorkplace, stats.workers);
            drawBreakdownCountRow(lbl(0x10629, "Due to sickness").c_str(), stats.unemployedSickness, stats.workers);

            drawBreakdownCountRow(lbl(0x1062a, "Adults who cannot study").c_str(),
                                  stats.adultsCantStudySchool + stats.adultsCantStudyUni, -1, true);
            if (stats.educationModeOff)
                drawBreakdownCountRow(lbl(0x1062c, "Elementary school").c_str(), stats.adultsCantStudySchool, stats.unemployedLowEdu);
            drawBreakdownCountRow(lbl(0x2343, "University").c_str(), stats.adultsCantStudyUni, stats.university21Plus);

            drawBreakdownCountRow(lbl(0x1062b, "Children who cannot study").c_str(),
                                  stats.childrenCantStudySchool + stats.childrenCantStudyUni, -1, true);
            if (stats.educationModeOff)
                drawBreakdownCountRow(lbl(0x1062c, "Elementary school").c_str(), stats.childrenCantStudySchool, stats.childrenEligibleSchool);
            drawBreakdownCountRow(lbl(0x2343, "University").c_str(), stats.childrenCantStudyUni, stats.childrenEligibleUni);

            drawBreakdownCountRow(lbl(0x10624, "Other").c_str(), -1, -1, true);
            drawBreakdownCountRow(lbl(0x1062d, "Prisoners not working").c_str(), stats.prisonersNotWorking, stats.prisoners);
            ImGui::EndTable();
        }
    } else if (index == 2) {
        if (ImGui::BeginTable("HealthFactors", 2, ImGuiTableFlags_SizingStretchSame)) {
            const auto factor = [](const std::string& label, float pct) {
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(label.c_str());
                ImGui::SameLine();
                ImGui::Text("%.0f%%", double(pct));
            };
            factor(lbl(0x993, "Satiated"), stats.satiety);
            factor(lbl(0x996, "Alcohol addiction"), stats.alcohol);
            factor(lbl(0x998, "Sports enjoyment"), stats.sport);
            if (stats.pollutionEnabled) factor(lbl(0x2b4, "Pollution"), stats.avgPollution);
            if (stats.radiationEnabled) factor(lbl(0x1062e, "Radioactivity"), stats.avgRadiation);
            ImGui::TableNextColumn();
            ImGui::Text("%s  %.1f", lbl(0x4b9, "Average lifespan").c_str(), double(stats.avgLifespan));
            ImGui::TableNextColumn();
            ImGui::Text("%s  %d", lbl(0x1062f, "Can't visit doctor").c_str(), stats.cantVisitDoctor);
            ImGui::EndTable();
        }
        ImGui::Spacing();
        drawTrendRow(lbl(0xd358, "Lifespan change").c_str(), stats.lifespanDelta, "%s%.1f");
        drawTrendRow(lbl(0xd2f0, "Health change:").c_str(), stats.healthDelta, "%s%.2f%%");
        drawLossReasons(host, stats.healthLosses.data(), stats.healthLossCount);
    } else if (index == 3) {
        if (ImGui::BeginTable("HappinessFactors", 2, ImGuiTableFlags_SizingStretchSame)) {
            const auto factor = [](const std::string& label, float pct) {
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(label.c_str());
                ImGui::SameLine();
                ImGui::Text("%.0f%%", double(pct));
            };
            factor(lbl(0x99a, "Clothing quality"), stats.clothing);
            factor(lbl(0x995, "Government loyalty"), stats.loyalty);
            factor(lbl(0x998, "Sports enjoyment"), stats.sport);
            factor(lbl(0x996, "Alcohol addiction"), stats.alcohol);
            factor(lbl(0x997, "Culture enjoyment"), stats.culture);
            factor(lbl(0x999, "Religion sympathy"), stats.religion);
            factor(lbl(0x906, "Have a radio"), stats.radio);
            factor(lbl(0x907, "Have a television"), stats.television);
            ImGui::EndTable();
        }
        ImGui::Spacing();
        drawTrendRow(lbl(0xd30e, "Happiness change:").c_str(), stats.happinessDelta, "%s%.2f%%");
        drawLossReasons(host, stats.happinessLosses.data(), stats.happinessLossCount);
    }
}

} // namespace

void drawHudPopulationTooltip(const TsmHost* host, const HudStats& stats, int index)
{
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
    drawPopulationBreakdown(host, stats, index);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

bool drawPopulation(const TsmHost* host, void* game)
{
    const auto world = native::worldInfo(game);
    constexpr unsigned char productivitySignature[]{0x48, 0x83, 0xec, 0x38, 0x48, 0x8b, 0x42, 0x20};
    constexpr unsigned char lifespanSignature[]{0xf3, 0x0f, 0x10, 0x05, 0xc0, 0xc4, 0x0e, 0x00};
    if (!world.valid || world.day < 1 || world.month < 1 || world.year <= 0 || world.year > 9999 ||
        !host || !host->exeBase || host->exeSize < lifespanRva + sizeof lifespanSignature ||
        std::memcmp(host->exeBase + productivityRva, productivitySignature, sizeof productivitySignature) != 0 ||
        std::memcmp(host->exeBase + lifespanRva, lifespanSignature, sizeof lifespanSignature) != 0) return false;

    static State state;
    const auto now = ImGui::GetTime();
    const int today = makeDate(world.year, world.month, world.day);
    const int frame = ImGui::GetFrameCount();
    if (state.frame < frame - 1 || state.lastDate > today) {
        state = {};
        state.start = state.end = today;
        state.refresh = now;
    }
    if (now >= state.refresh) {
        if (!readSummary(host, game, state.summary)) return false;
        state.refresh = now + 3;
    }
    state.frame = frame;
    state.lastDate = today;
    const auto history = readHistory(game);
    const int earliest = history.count && history.date(0) ? std::min(history.date(0), today) : today;
    state.start = std::clamp(state.start, earliest, today);
    state.end = std::clamp(state.end, state.start, today);

    ImGui::PushID("Population statistics");
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {4, 1});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {3, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {3, 0});
    drawSummary(state);
    HudStats detail;
    if (readHudStats(host, game, detail) && ImGui::CollapsingHeader("Population & welfare breakdown")) {
        ImGui::PushID("DetailBreakdown");
        if (detail.inactiveCitizens > 0) drawPopulationBreakdown(host, detail, 0);
        ImGui::SeparatorText("Unemployment & study");
        drawPopulationBreakdown(host, detail, 1);
        ImGui::SeparatorText("Health factors");
        drawPopulationBreakdown(host, detail, 2);
        ImGui::SeparatorText("Happiness factors");
        drawPopulationBreakdown(host, detail, 3);
        ImGui::PopID();
    }
    ImGui::Spacing();
    drawRange(state, earliest, today);
    drawHistory(history, state, today);
    ImGui::PopStyleVar(3);
    ImGui::PopID();
    return true;
}

} // namespace live_ui
