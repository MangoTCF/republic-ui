#include "building_instruments.h"

#include "building_services.h"
#include "native_actions.h"
#include "native_render.h"
#include "review_capture.h"
#include "vehicle_instruments.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <unordered_map>

namespace live_ui {
namespace {

struct Meter {
    std::size_t body, bezel, needle;
    ImVec2 min, max;
    ImVec2 needleMin, needleMax;
    ImVec2 pivot;
    float aspect, length, tail, width, sweep;
};

constexpr Meter electrical{0xb900, 0xb908, 0xb910,
    {0, 73.f / 512}, {504.f / 512, 452.f / 512}, {250.f / 512, 73.f / 512}, {279.f / 512, 264.f / 512},
    {.51f, .72f}, .752f, .40f, .01f, .06f, 1.10f};
constexpr Meter thermal{0xb920, 0, 0xb918,
    {73.f / 512, 70.f / 512}, {456.f / 512, 452.f / 512}, {235.f / 512, 151.f / 512}, {289.f / 512, 321.f / 512},
    {.50f, .50f}, 1.f, .34f, .15f, .15f, 2.20f};
constexpr Meter pressure{0xbdb8, 0, 0xb918,
    {5.f / 250, 3.f / 350}, {245.f / 250, 346.f / 350}, thermal.needleMin, thermal.needleMax,
    {.50f, .36f}, 1.43f, .33f, .14f, .14f, 2.36f};

constexpr ImU32 ink = IM_COL32(46, 37, 28, 255);
constexpr ImU32 red = IM_COL32(140, 38, 21, 255);

void centeredText(ImVec2 center, float font, const char* text, ImU32 color)
{
    const auto size = ImGui::GetFont()->CalcTextSizeA(font, FLT_MAX, 0, text);
    ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), font, {center.x - size.x / 2, center.y - size.y / 2}, color, text);
}

void fitNextMeter(float width)
{
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    if (ImGui::GetItemRectMax().x + gap + width <= ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x)
        ImGui::SameLine();
}

void drawNeedle(Sprite sprite, const Meter& meter, ImVec2 pivot, float width, float fraction)
{
    if (!sprite.image) return;
    const float angle = (2 * fraction - 1) * meter.sweep;
    const float cosine = std::cos(angle), sine = std::sin(angle);
    const auto point = [=](float x, float y) {
        return ImVec2{pivot.x + width * (x * cosine - y * sine), pivot.y + width * (x * sine + y * cosine)};
    };
    const float half = meter.width * .5f;
    const auto a = meter.needleMin, b = meter.needleMax;
    ImGui::GetWindowDrawList()->AddImageQuad(sprite.image,
        point(-half, -meter.length), point(half, -meter.length), point(half, meter.tail), point(-half, meter.tail),
        a, {b.x, a.y}, b, {a.x, b.y}, red);
}

void meterDial(const TsmHost* host, void* game, const Meter& meter, const char* label, float width,
               float value, float minimum, float maximum, const char* units, int precision, const char* detail = nullptr)
{
    const float height = width * meter.aspect;
    const auto origin = ImGui::GetCursorScreenPos();
    ImGui::Dummy({width, height});
    review::nameHoverRegion(label);
    if (!ImGui::IsItemVisible()) return;

    char reading[48], low[20], high[20];
    std::snprintf(reading, sizeof reading, "%.*f %s", precision, double(value), units);
    std::snprintf(low, sizeof low, "%g", double(minimum));
    std::snprintf(high, sizeof high, "%.3g", double(maximum));
    const auto point = [=](float x, float y) { return ImVec2{origin.x + width * x, origin.y + height * y}; };
    const bool pipe = meter.body == pressure.body;
    const float font = std::min(ImGui::GetFontSize() * (pipe ? .91f : .79f), width * (pipe ? .15f : .13f));
    const auto face = gameSprite(host, game, meter.body);
    if (face.image) {
        drawTextureRegion(face, origin, {width, height}, meter.min, meter.max);
        const auto fraction = maximum > minimum ? std::clamp((value - minimum) / (maximum - minimum), 0.f, 1.f) : 0.f;
        drawNeedle(gameSprite(host, game, meter.needle), meter, point(meter.pivot.x, meter.pivot.y), width, fraction);
        if (meter.bezel) drawTextureRegion(gameSprite(host, game, meter.bezel), origin, {width, height}, meter.min, meter.max);
    }

    const bool rectangular = meter.bezel != 0;
    const bool hasNumberPlate = pipe || rectangular;
    const float scaleLeft = pipe ? .34f : .25f;
    const float scaleHeight = pipe ? .535f : rectangular ? .65f : .67f;
    centeredText(point(.5f, pipe ? .285f : rectangular ? .37f : .22f), font, label, ink);
    centeredText(point(scaleLeft, scaleHeight), font * .84f, low, ink);
    centeredText(point(1.f - scaleLeft, scaleHeight), font * .84f, high, ink);
    centeredText(point(.5f, pipe ? .862f : hasNumberPlate ? .885f : .76f), font, reading, red);
    if (detail) itemTooltip("%s\n%s\n%s", label, reading, detail);
    else itemTooltip("%s\n%s", label, reading);
}

void instrumentLine(const char* text, float width, ImU32 color = ink, float fontScale = 1.f)
{
    const auto pos = ImGui::GetCursorScreenPos();
    const float font = ImGui::GetFontSize() * fontScale;
    const auto required = ImGui::GetFont()->CalcTextSizeA(font, FLT_MAX, 0, text).x;
    ImGui::Dummy({width, font});
    centeredText({pos.x + width / 2, pos.y + font / 2}, font * std::min(1.f, width / std::max(1.f, required)), text, color);
}

ImVec2 centerInstrument(float columnWidth, ImVec2 size)
{
    const auto pos = ImGui::GetCursorScreenPos();
    return {pos.x + (columnWidth - size.x) * .5f, pos.y};
}

void waterMeterDigits(const TsmHost* host, void* game, ImVec2 pos, ImVec2 size, float amount,
                      const void* building)
{
    // Same drum-roll animation as vehicle odometers; one persistent state per building.
    static std::unordered_map<const void*, OdometerAnimation> animations;
    if (animations.size() > 256) animations.clear();
    auto& animation = animations[building];
    const double hundredths = std::max(0.0, double(amount)) * 100.0;
    if (std::isfinite(hundredths) && hundredths < 100'000'000.0 &&
        drawMeterWheels(host, game, pos, size,
                        animation.advance(hundredths, false, ImGui::GetFrameCount(), ImGui::GetIO().DeltaTime), false))
        return;
    char buffer[24];
    std::snprintf(buffer, sizeof buffer, "%.2f", double(amount));
    centeredText({pos.x + size.x / 2, pos.y + size.y / 2},
                 std::min(size.y * .83f, size.x * .11f), buffer, IM_COL32_WHITE);
}

bool waterMeter(const TsmHost* host, void* game, const native::BuildingWater& water, float scale, float width,
                const void* building)
{
    const char* units = water.imperial ? "gal" : "m³";
    const float conversion = water.imperial ? 264.17206f : 1.f;
    const auto meter = gameSprite(host, game, 0xbdb0);
    const float meterWidth = std::min(width, 86.f * scale);
    const ImVec2 size{meterWidth, 64.f * scale};
    const auto pos = centerInstrument(width, size);
    const float font = ImGui::GetFontSize();
    const bool reset = ImGui::InvisibleButton("Reset water meter", {width, size.y}, ImGuiButtonFlags_EnableNav);
    review::nameItem("Reset water meter");
    if (meter.image) {
        drawTextureRegion(meter, pos, size, {8.f / 256, 36.f / 256}, {248.f / 256, 220.f / 256});
        waterMeterDigits(host, game, {pos.x + size.x * 55.f / 240, pos.y + size.y * 86.f / 184},
                         {size.x * 130.f / 240, size.y * 23.f / 184}, water.total * conversion, building);
        centeredText({pos.x + size.x * .5f, pos.y + size.y * .70f}, font * .70f, units, ink);
    } else {
        char total[40];
        std::snprintf(total, sizeof total, "%.2f %s", double(water.total * conversion), units);
        centeredText({pos.x + size.x / 2, pos.y + size.y / 2}, font, total, ink);
    }
    if (beginItemTooltip()) {
        ImGui::Text("Total water metered: %.2f %s", double(water.total * conversion), units);
        if (water.daily >= 0) ImGui::Text("Water flow: %.2f %s/day", double(water.daily * conversion), units);
        ImGui::TextUnformatted("Click to reset the meter");
        ImGui::EndTooltip();
    }
    return reset;
}

void volumeTooltip(float volume, float capacity, float conversion, const char* units)
{
    if (volume >= 0 && capacity >= 0)
        ImGui::Text("Volume: %.2f / %.2f %s", double(volume * conversion), double(capacity * conversion), units);
}

ImVec4 waterColor(float quality)
{
    struct Stop { float quality; ImVec4 color; }; // w carries cleanliness for the sediment gradient
    static constexpr Stop stops[] = {
        {1.00f, {.78f, .94f, 1.00f, 1.0f}},  // crystal clear
        {.95f, {.28f, .58f, .86f, .85f}},    // river blue
        {.90f, {.32f, .50f, .34f, .55f}},    // not very good (murky greenish-teal)
        {.70f, {.36f, .34f, .12f, .20f}},    // filthy (brown-green sludge)
        {.50f, {.18f, .13f, .05f, 0.0f}}};   // 50% or lower: absolute worst toxic brown sewage
    if (quality <= stops[4].quality) return stops[4].color;
    for (int i = 0; i + 1 < 5; ++i) {
        if (quality <= stops[i].quality && quality >= stops[i + 1].quality) {
            const float t = (stops[i].quality - quality) / (stops[i].quality - stops[i + 1].quality);
            const auto& a = stops[i].color; const auto& b = stops[i + 1].color;
            return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
        }
    }
    return stops[0].color;
}

void waterVessel(const TsmHost* host, void* game, const native::BuildingWater& water, float scale, float width)
{
    const ImVec2 size{std::min(width, 40.f * scale), 64.f * scale};
    const auto pos = centerInstrument(width, size);
    ImGui::Dummy({width, size.y});
    review::nameHoverRegion("Water tank");
    drawTextureRegion(gameSprite(host, game, 0xbdf8), pos, size, {56.f / 256, 8.f / 256}, {199.f / 256, 247.f / 256});
    const float fill = water.capacity > 0 ? std::clamp(water.stored / water.capacity, 0.f, 1.f) : 0.f;
    const float line = 1.f - .506f * fill;
    const float uv = (8.f + line * 239.f) / 256.f;
    const auto color = waterColor(water.quality >= 0 ? std::clamp(water.quality, 0.f, 1.f) : .5f);
    const float topY = pos.y + size.y * line;
    const float height = size.y * (1.f - line);
    const auto liquid = gameSprite(host, game, 0xbdf0);
    // Double-pass the curved 0xbdf0 mask sprite so the liquid reads prominently without square-rect artifacts.
    drawTextureRegion(liquid, {pos.x, topY}, {size.x, height},
                      {56.f / 256, uv}, {199.f / 256, 247.f / 256},
                      ImGui::GetColorU32({color.x, color.y, color.z, 1.f}));
    drawTextureRegion(liquid, {pos.x, topY}, {size.x, height},
                      {56.f / 256, uv}, {199.f / 256, 247.f / 256},
                      ImGui::GetColorU32({color.x, color.y, color.z, .65f + .35f * (1.f - color.w)}));
    if (beginItemTooltip()) {
        ImGui::TextUnformatted("Stored water");
        volumeTooltip(water.stored, water.capacity, water.imperial ? 264.17206f : 1.f, water.imperial ? "gal" : "m³");
        if (water.quality >= 0) ImGui::Text("Water quality: %.1f%%", double(water.quality * 100));
        else if (water.stored == 0) ImGui::TextUnformatted("Tank is empty");
        ImGui::EndTooltip();
    }
}

void sewageVessel(const TsmHost* host, void* game, const native::BuildingWater& water, float scale, float width)
{
    const ImVec2 size{std::min(width, 52.f * scale), 64.f * scale};
    const auto pos = centerInstrument(width, size);
    ImGui::Dummy({width, size.y});
    review::nameHoverRegion("Sewage tank");
    const bool hovered = ImGui::IsItemHovered();
    const auto port = gameSprite(host, game, 0xbdd8);
    const float side = std::min(size.x, size.y);
    const ImVec2 dial{pos.x + (size.x - side) / 2, pos.y + (size.y - side) / 2};
    const float fill = std::clamp(water.sewageFill, 0.f, 1.f);
    const auto base = gameSprite(host, game, 0xbdd0);
    drawTextureRegion(base, {dial.x + side * .28f, pos.y}, {side * .44f, size.y},
                      {84.f / 256, 18.f / 256}, {173.f / 256, 238.f / 256});
    const float pollution = std::clamp(water.sewagePollution, 0.f, 1.f);
    const float liquid = side * .60f * fill;
    drawTextureRegion(gameSprite(host, game, 0xbde8), {dial.x + side * .22f, dial.y + side * .80f - liquid},
                      {side * .56f, liquid}, {0, 0}, {1, 1},
                      ImGui::GetColorU32({.26f + pollution * .24f, .43f - pollution * .19f, .16f, .91f}));
    drawTextureRegion(port, dial, {side, side}, {48.f / 256, 52.f / 256}, {208.f / 256, 211.f / 256});
    const auto lid = gameSprite(host, game, 0xbde0);
    if (lid.image) {
        auto* storage = ImGui::GetStateStorage();
        const auto key = ImGui::GetID("Sewage lid");
        const float delta = ImGui::GetIO().DeltaTime * 10.f;
        const float slide = std::clamp(storage->GetFloat(key, 0.f) + (hovered ? delta : -delta), 0.f, 1.f);
        storage->SetFloat(key, slide);
        const auto eased = slide * slide * (3.f - 2.f * slide);
        const float travel = side * .58f;
        const ImVec2 lidPos{dial.x - travel * eased, dial.y + side * .17f * eased};
        drawTextureRegion(lid, lidPos, {side, side},
                          {52.f / 256, 55.f / 256}, {204.f / 256, 208.f / 256});
    }
    if (beginItemTooltip()) {
        const char* units = water.imperial ? "gal" : "m³";
        const float conversion = water.imperial ? 264.17206f : 1.f;
        ImGui::TextUnformatted("Sewage");
        volumeTooltip(water.sewage, water.sewageCapacity, conversion, units);
        if (water.sewageFill >= 0) ImGui::Text("Tank fill: %.1f%%", double(water.sewageFill * 100));
        if (water.sewagePollution >= 0) ImGui::Text("Sewage pollution: %.1f%%", double(water.sewagePollution * 100));
        else ImGui::TextUnformatted(water.sewageFill == 0 ? "Sewage pollution: tank is empty" : "Sewage pollution: unavailable");
        if (water.sewageDischarge >= 0) ImGui::Text("Discharged: %.2f %s/day", double(water.sewageDischarge * conversion), units);
        ImGui::EndTooltip();
    }
}

} // namespace

void drawBuildingInstruments(const TsmHost* host, void* game, const native::BuildingUtilities& utilities, float scale)
{
    const auto temperature = [&utilities](float celsius) {
        return utilities.fahrenheit ? celsius * 1.8f + 32.f : celsius;
    };
    const auto* temperatureUnits = utilities.fahrenheit ? "°F" : "°C";
    const float width = std::min(ImGui::GetContentRegionAvail().x, 96.f * scale);
    bool hasGauge = false;
    const auto gauge = [&](const Meter& meter, const char* label, float value, float minimum, float maximum,
                           const char* units, int precision) {
        const float side = width * electrical.aspect / meter.aspect;
        if (hasGauge) fitNextMeter(side);
        meterDial(host, game, meter, label, side, value, minimum, maximum, units, precision);
        hasGauge = true;
    };
    if (utilities.voltage >= 0) {
        const float divisor = utilities.nominalVoltage >= 1000.f ? 1000.f : 1.f;
        gauge(electrical, "Voltage", utilities.voltage / divisor, 0.f, utilities.nominalVoltage / divisor,
              divisor == 1.f ? "V" : "kV", 0);
    }
    if (utilities.wattage >= 0 && utilities.maximumWattage >= 0)
        gauge(electrical, "Wattage", utilities.wattage, 0.f, utilities.maximumWattage, "MW", 3);
    if (utilities.heatWaterTemperature)
        gauge(thermal, "Heat water", temperature(*utilities.heatWaterTemperature),
              temperature(0.f), temperature(90.f), temperatureUnits, 0);
    if (utilities.roomTemperature) {
        if (hasGauge) fitNextMeter(18.f * scale);
        const auto thermometer = gameSprite(host, game, utilities.fahrenheit ? 0xb938 : 0xb930);
        if (thermometer.image) {
            const auto pos = ImGui::GetCursorScreenPos();
            const ImVec2 size{18.f * scale, 64.f * scale};
            ImGui::Dummy(size);
            review::nameHoverRegion("Interior temperature");
            drawTextureRegion(thermometer, pos, size, {0, 7.f / 512}, {1, 450.f / 512});
            const float fill = std::clamp((*utilities.roomTemperature + 20.f) / 60.f, 0.f, 1.f);
            const float top = .86f - .65f * fill;
            drawTextureRegion(gameSprite(host, game, 0xb928), {pos.x + size.x * .50f, pos.y + size.y * top},
                              {size.x * .12f, size.y * .65f * fill},
                              {65.f / 128, 95.f / 512}, {85.f / 128, 386.f / 512});
            itemTooltip("Interior temperature: %.0f %s", double(temperature(*utilities.roomTemperature)), temperatureUnits);
        } else {
            ImGui::Text("Interior   %.0f %s", double(temperature(*utilities.roomTemperature)), temperatureUnits);
        }
    }
}

native::BuildingControl drawBuildingWater(const TsmHost* host, void* game, const native::BuildingInfo& building,
                                         const native::BuildingWater& water, float scale, int& value)
{
    using native::BuildingControl;
    auto action = BuildingControl::None;
    if (water.valve.available) {
        bool enabled = water.valve.checked;
        if (stockCheckbox(host, game, water.pump ? "Enable pumping" : "Allow water to flow", &enabled)) {
            value = int(enabled);
            action = BuildingControl::WaterValve;
        }
    }
    if (water.sewageDischarge >= 0) {
        const char* units = water.imperial ? "gal" : "m³";
        const float conversion = water.imperial ? 264.17206f : 1.f;
        ImGui::Text("Sewage discharged per day: %.2f %s", double(water.sewageDischarge * conversion), units);
    }
    const bool meter = water.total >= 0;
    const bool tank = water.capacity >= 0 || water.canDrain;
    const bool sewer = water.sewageCapacity >= 0 || water.sewageFill >= 0;
    if (meter || tank || sewer) {
        const float available = ImGui::GetContentRegionAvail().x;
        bool previous = false;
        if (meter) {
            const float width = std::min(available, 94.f * scale);
            ImGui::BeginGroup();
            instrumentLine("Water meter", width, red);
            if (waterMeter(host, game, water, scale, width, building.object)) action = BuildingControl::ResetWaterMeter;
            ImGui::EndGroup();
            previous = true;
        }
        if (tank) {
            const float width = std::min(available, 68.f * scale);
            if (previous) fitNextMeter(width);
            ImGui::BeginGroup();
            instrumentLine("Stored water", width, red);
            waterVessel(host, game, water, scale, width);
            if (water.canDrain) {
                const float side = ImGui::GetTextLineHeight() * 1.24f;
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, (width - side) / 2));
                const bool disabled = water.stored <= 0.f || water.drainFull;
                ImGui::BeginDisabled(disabled);
                const auto icon = framedButtonFace(gameSprite(host, game, 0xb798));
                framedIconButton(disabled ? (water.drainFull ? "Sewage tank is full" : "No water to drain")
                                          : "Drain to sewage (hold)", icon, side);
                review::nameItem("Drain to sewage (hold)");
                if (!disabled && ImGui::IsItemActive()) action = BuildingControl::DrainWater;
                ImGui::EndDisabled();
            }
            ImGui::EndGroup();
            previous = true;
        }
        if (sewer) {
            const float width = std::min(available, 76.f * scale);
            if (previous) fitNextMeter(width);
            ImGui::BeginGroup();
            instrumentLine("Sewage", width, red);
            sewageVessel(host, game, water, scale, width);
            ImGui::EndGroup();
        }
    }
    if (!water.connections.empty()) {
        ImGui::SeparatorText("Water pressure");
        const float available = ImGui::GetContentRegionAvail().x;
        const float width = std::min(available, 64.f * scale);
        const float slotWidth = std::min(available, 80.f * scale);
        bool previous = false;
        for (const auto& port : water.connections) {
            if (previous) fitNextMeter(slotWidth);
            ImGui::BeginGroup();
            const float slotStart = ImGui::GetCursorPosX();
            char label[32];
            if (port.index < 0) std::snprintf(label, sizeof label, "Local supply");
            else std::snprintf(label, sizeof label, "%s #%d", port.outlet ? "Outlet" : "Inlet", port.number);
            ImGui::SetCursorPosX(slotStart + (slotWidth - width) / 2);
            const char* status = port.index < 0 ? "Local distribution inlet" : port.connected ? "Connected pipe" : "No active pipe";
            meterDial(host, game, pressure, label, width, port.pressure, 0.f, 6.f, "bar", 2, status);
            if (port.index >= 0 && ImGui::IsItemHovered()) previewWaterConnection(host, game, building, port.index);
            ImGui::SetCursorPosX(slotStart);
            ImGui::Dummy({slotWidth, 0});
            ImGui::EndGroup();
            previous = true;
        }
    }
    return action;
}

} // namespace live_ui
