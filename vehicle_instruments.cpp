#include "vehicle_instruments.h"

#include "native_render.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace live_ui {
namespace {

template<class T> T read(const void* ptr, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const unsigned char*>(ptr) + offset, sizeof value);
    return value;
}

template<class Fn, std::size_t N>
Fn stockQuery(const TsmHost* host, std::size_t rva, const unsigned char (&prefix)[N])
{
    if (rva + N > host->exeSize || std::memcmp(host->exeBase + rva, prefix, N)) return nullptr;
    return reinterpret_cast<Fn>(host->exeBase + rva);
}

std::size_t count(const TsmHost* host, const void* owner, std::size_t offset, std::size_t stride)
{
    const auto first = read<std::uintptr_t>(owner, offset);
    const auto last = read<std::uintptr_t>(owner, offset + 8);
    if (!first || last <= first || (last - first) % stride || (last - first) / stride > 4096 ||
        !host->readablePtr(reinterpret_cast<const void*>(first), last - first))
        return 0;
    return (last - first) / stride;
}

float fraction(float value)
{
    return std::isfinite(value) ? std::clamp(value, 0.f, 1.f) : 0.f;
}

struct Consumption {
    float capacity = 0;
    float remaining = 0;
    float power = 0;
};

Consumption consumption(const TsmHost* host, const void* vehicle, const void* definition)
{
    Consumption result;
    const bool fuel = read<float>(definition, 0x86d4) > 0;
    const bool power = read<float>(definition, 0x86dc) > 0;
    const auto add = [&](const void* part, const void* def, bool powered) {
        const float capacity = read<float>(def, 0x86d4);
        if (fuel && capacity > 0 && powered) {
            result.capacity += capacity;
            result.remaining += std::max(0.f, read<float>(part, 0x5f0));
        }
        if (power) result.power += std::max(0.f, read<float>(def, 0x86dc));
    };
    add(vehicle, definition, true);
    const auto size = count(host, vehicle, 0x3a0, sizeof(void*));
    const auto* first = read<const void*>(vehicle, 0x3a0);
    for (std::size_t i = 0; i < size; ++i) {
        const auto* part = read<const void*>(first, i * sizeof(void*));
        if (!part || !host->readablePtr(part, 0x1830)) continue;
        const auto* def = read<const void*>(part, 0x1748);
        if (def && host->readablePtr(def, 0x86e0)) add(part, def, read<int>(part, 0x182c) == 0);
    }
    const auto horses = count(host, vehicle, 0x1a78, sizeof(void*));
    const auto hitchSlots = count(host, definition, 0x7cc8, 0x110);
    if (horses && hitchSlots) result.capacity *= float(horses) / float(hitchSlots);
    return result;
}

struct Gauge {
    std::size_t art = 0;
    const char* name = nullptr;
    float fill = 0;
    char value[48]{};
    char capacity[32]{};
    std::size_t warningArt = 0;
    const char* warning = nullptr;
};

Gauge engineSpeed(const TsmHost* host, const void* vehicle)
{
    Gauge gauge{0xb1d0, "Engine RPM", fraction(read<float>(vehicle, 0x1810))};
    const auto* engine = read<const void*>(vehicle, 0x1808);
    if (!engine || !host->readablePtr(engine, 0x28)) {
        std::snprintf(gauge.value, sizeof gauge.value, "%.0f%%", gauge.fill * 100.0);
        return gauge;
    }
    double rpm = read<float>(engine, 0x18);
    const bool electric = read<unsigned char>(vehicle, 0x1828) != 0;
    const int gears = read<int>(engine, 0x10);
    if (electric) {
        constexpr unsigned char prefix[]{0xf3, 0x0f, 0x10, 0x49, 0x24, 0x0f, 0x57, 0xc0};
        const auto maxRpm = stockQuery<double (*)(const void*)>(host, 0x71c500, prefix);
        const auto* curve = read<const void*>(engine, 8);
        if (maxRpm && curve && host->readablePtr(curve, 3 * sizeof(double))) rpm = maxRpm(engine) * gauge.fill;
    }
    const int gear = read<int>(engine, 0);
    if (gears <= 1) std::snprintf(gauge.value, sizeof gauge.value, "%.0f rpm", rpm);
    else if (electric) std::snprintf(gauge.value, sizeof gauge.value, "%.0f rpm (1)", rpm);
    else if (gear < 1) std::snprintf(gauge.value, sizeof gauge.value, "%.0f rpm (N)", rpm);
    else std::snprintf(gauge.value, sizeof gauge.value, "%.0f rpm (%d)", rpm, gear);
    return gauge;
}

void drawNeedle(Sprite needle, ImVec2 origin, float size, float fill)
{
    if (!needle.image) return;
    const float angle = 4.712389f * fill - 2.3561945f;
    const float sine = std::sin(angle), cosine = std::cos(angle);
    const float half = size * .5f;
    const auto rotate = [&](float x, float y) {
        return ImVec2{origin.x + half + x * cosine - y * sine, origin.y + half + x * sine + y * cosine};
    };
    ImGui::GetWindowDrawList()->AddImageQuad(needle.image,
        rotate(-half, -half), rotate(half, -half), rotate(half, half), rotate(-half, half),
        needle.min, {needle.max.x, needle.min.y}, needle.max, {needle.min.x, needle.max.y});
}

void drawGauge(const TsmHost* host, void* game, Sprite needle, const Gauge& gauge, float width, float side)
{
    const auto pos = ImGui::GetCursorScreenPos();
    const float line = ImGui::GetTextLineHeight();
    ImGui::Dummy({width, side + line + 2});
    const auto face = gameSprite(host, game, gauge.art);
    const ImVec2 origin{pos.x + (width - side) * .5f, pos.y};
    if (face.image) {
        if (gauge.art == 0xb220) {
            // The orbital tank uses a dimmed silhouette with the remaining supply shown in colour.
            drawTextureRegion(face, origin, {side, side}, {0, 0}, {1, 1}, IM_COL32(105, 105, 105, 160));
            const float top = .8f - .7f * gauge.fill;
            drawTextureRegion(face, {origin.x, origin.y + side * top}, {side, side * (1 - top)}, {0, top}, {1, 1});
        } else {
            drawTextureRegion(face, origin, {side, side});
            drawNeedle(needle, origin, side, gauge.fill);
        }
        if (gauge.warningArt) {
            const auto badge = gameSprite(host, game, gauge.warningArt);
            if (badge.image) {
                const float badgeSide = side * .38f;
                drawTextureRegion(badge, {origin.x + side - badgeSide, origin.y + side - badgeSide},
                                  {badgeSide, badgeSide});
            }
        }
    } else {
        const auto label = ImGui::CalcTextSize(gauge.name);
        ImGui::GetWindowDrawList()->AddText({pos.x + std::max(0.f, (width - label.x) * .5f), pos.y + (side - line) * .5f},
                                          ImGui::GetColorU32(ImGuiCol_Text), gauge.name);
    }
    const float valueWidth = ImGui::CalcTextSize(gauge.value).x;
    ImGui::GetWindowDrawList()->AddText({pos.x + std::max(0.f, (width - valueWidth) * .5f), pos.y + side},
                                      ImGui::GetColorU32(ImGuiCol_Text), gauge.value);
    review::nameHoverRegion(gauge.name);
    if (beginItemTooltip()) {
        ImGui::TextUnformatted(gauge.name);
        ImGui::TextUnformatted(gauge.value);
        if (*gauge.capacity) ImGui::Text("Capacity  %s", gauge.capacity);
        if (gauge.warning) ImGui::TextColored({.92f, .35f, .18f, 1.f}, "%s", gauge.warning);
        ImGui::EndTooltip();
    }
}

void drawMass(const TsmHost* host, void* game, float mass, const char* units)
{
    ImGui::BeginGroup();
    const float line = ImGui::GetTextLineHeight();
    const auto weight = gameSprite(host, game, 0xb208);
    if (weight.image) {
        const auto pos = ImGui::GetCursorScreenPos();
        ImGui::Dummy({line * 1.65f, line * 1.65f});
        drawTextureRegion(weight, pos, {line * 1.65f, line * 1.65f});
        ImGui::SameLine();
    }
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%.*f %s", mass > 20.f ? 0 : 2, double(mass), units);
    ImGui::EndGroup();
    review::nameHoverRegion("Vehicle mass");
    itemTooltip("Vehicle mass including cargo and coupled vehicles");
}

void drawOdometer(const TsmHost* host, void* game, unsigned meters, bool imperial, OdometerAnimation& animation)
{
    const double hundredths = (meters / 10.0) / (imperial ? 1.609344 : 1.0);
    const double distance = hundredths / 100;
    const char* units = imperial ? "mi" : "km";
    ImGui::BeginGroup();
    const float line = ImGui::GetTextLineHeight();
    const ImVec2 size{line * 6.f, line * 1.25f};
    const auto pos = ImGui::GetCursorScreenPos();
    using PowerTime = float (*)(const void*, float, bool, bool);
    const auto powerTime = read<PowerTime>(host->exeBase, 0x8b1030);
    const auto* timer = host->exeBase + 0xa1eef0;
    const float seconds = powerTime ? powerTime(timer, .001f, false, false) : ImGui::GetIO().DeltaTime;
    if (distance < 1'000'000 && drawMeterWheels(host, game, pos, size,
            animation.advance(hundredths, imperial, ImGui::GetFrameCount(), seconds), true)) {
        ImGui::Dummy(size);
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(units);
    } else {
        ImGui::Text("%.2f %s", distance, units);
    }
    ImGui::EndGroup();
    review::nameHoverRegion("Odometer");
    itemTooltip("Odometer  %.2f %s", distance, units);
}

} // namespace

std::array<float, 8> OdometerAnimation::advance(double hundredths, bool miles, int currentFrame, float seconds)
{
    const auto reading = static_cast<unsigned>(hundredths);
    const bool consecutive = currentFrame == frame + 1 && imperial == miles && previous <= reading;
    if (!consecutive) offsets.fill(0.f);

    std::array<float, 8> wheels{};
    wheels.back() = float(reading % 10 + hundredths - reading) - .2f;
    unsigned digitReading = reading / 10;
    unsigned priorReading = previous / 10;
    const float advance = fraction(seconds * 2.f);
    for (int i = 6; i >= 0; --i) {
        const unsigned digit = digitReading % 10;
        if (consecutive && digit != priorReading % 10) offsets[i] = 1.f;
        // The higher wheels take half a second to settle after a carry.
        wheels[i] = float(digit) - offsets[i];
        offsets[i] = std::max(0.f, offsets[i] - advance);
        digitReading /= 10;
        priorReading /= 10;
    }
    previous = reading;
    frame = currentFrame;
    imperial = miles;
    return wheels;
}

void drawVehicleInstruments(const TsmHost* host, void* game, const void* vehicle, const void* definition,
                            OdometerAnimation& odometer)
{
    if (!host->readablePtr(definition, 0x86e0)) return;
    using ReadSetting = int (*)(const void*, const char*);
    const auto setting = read<ReadSetting>(host->exeBase, 0x8b10c8);
    const bool imperial = setting && setting(host->exeBase + 0xa07fd0, "UNITS_METRIC_IMPERIAL");
    const double distanceFactor = imperial ? 1 / 1.609344 : 1;
    const char* massUnits = imperial ? "long tons" : "t";
    const int type = read<int>(definition, 0x2b8);
    const bool space = read<unsigned char>(definition, 0x294) != 0;
    const bool inFlight = space && !read<const void*>(vehicle, 0x398) && !read<const void*>(vehicle, 0x4f0);
    const bool horse = read<unsigned char>(definition, 0x86d2) || count(host, definition, 0x7ca8, 0xc) > 0;
    const float ratedSpeed = read<float>(definition, 0x8674);
    const bool hasSpeed = (ratedSpeed >= 1.f || type == 3 || type == 4 || type == 6) && type != 9;
    const bool fuelEnabled = read<int>(game, 0x5d8) > 1;
    std::array<Gauge, 4> gauges{};
    std::size_t used = 0;

    if (type != 7 && type != 9) {
        using Query = float (*)(const void*);
        auto fuel = consumption(host, vehicle, definition);
        bool orbitalSupplies = false;
        if (inFlight && read<float>(vehicle, 0x664) > 60.f && host->readablePtr(definition, 0x9f70)) {
            constexpr unsigned char prefix[]{0x48, 0x83, 0xec, 0x08, 0x4c, 0x8b, 0xd1, 0x48, 0x85, 0xc9};
            const auto primaryModule = stockQuery<const void* (*)(const void*)>(host, 0x692c10, prefix);
            const auto* module = primaryModule ? primaryModule(definition) : nullptr;
            if (module && host->readablePtr(module, 0x86d8) && read<float>(module, 0x86d4) > 0) {
                orbitalSupplies = true;
                fuel.capacity = read<float>(module, 0x86d4);
            }
        }
        if (hasSpeed) {
            float speed = std::max(0.f, read<float>(vehicle, 0x1814));
            const bool hitched = count(host, vehicle, 0x1a78, sizeof(void*)) || read<float>(definition, 0x7cc0) > 0;
            const float maximum = hitched ? 50.f : ratedSpeed;
            auto& gauge = gauges[used++];
            gauge = {0xb1c8, "Current speed", fraction(maximum > 0 ? .75f * speed / maximum : 0.f)};
            if (space) {
                constexpr unsigned char prefix[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x40, 0x83, 0xb9, 0x6c, 0x1a, 0, 0, 1};
                const auto orbitSpeed = stockQuery<Query>(host, 0x6951d0, prefix);
                if (orbitSpeed) speed = std::max(0.f, orbitSpeed(vehicle));
                gauge.fill = fraction(speed / 40000.f);
                std::snprintf(gauge.value, sizeof gauge.value, "%.1f m/s", speed / 3.6);
            } else if (type == 6) {
                std::snprintf(gauge.value, sizeof gauge.value, "%.1f kn", speed * .33);
            } else {
                std::snprintf(gauge.value, sizeof gauge.value, "%.0f %s", speed * distanceFactor,
                              imperial ? "mph" : "km/h");
            }
        }
        if (inFlight) {
            constexpr unsigned char prefix[]{0x48, 0x83, 0xec, 0x48, 0x83, 0xb9, 0x6c, 0x1a, 0, 0, 1};
            const auto vehicleAltitude = stockQuery<Query>(host, 0x695370, prefix);
            if (vehicleAltitude) {
                const float altitude = vehicleAltitude(vehicle);
                auto& gauge = gauges[used++];
                gauge = {0xb1d8, "Altitude", fraction(altitude / 70000.f)};
                std::snprintf(gauge.value, sizeof gauge.value, "%.2f km", double(altitude));
            }
        } else if (!space && horse) {
            auto& gauge = gauges[used++];
            gauge = {0xb210, "Stamina", fraction(read<float>(vehicle, 0x1a68))};
            std::snprintf(gauge.value, sizeof gauge.value, "%.0f%%", gauge.fill * 100.0);
        } else if (!space) {
            gauges[used++] = engineSpeed(host, vehicle);
        }
        if (fuelEnabled || orbitalSupplies) {
            auto& gauge = gauges[used++];
            if (fuel.capacity > 0) {
                const bool coal = read<unsigned char>(definition, 0x86d1) != 0;
                gauge.fill = fraction(fuel.remaining / fuel.capacity);
                if (orbitalSupplies) {
                    gauge.art = 0xb220;
                    gauge.name = "Spaceship supplies";
                    std::snprintf(gauge.value, sizeof gauge.value, "%.0f%%", gauge.fill * 100.0);
                } else {
                    gauge.art = coal ? 0xb1e8 : horse ? 0xb218 : 0xb1e0;
                    gauge.name = coal ? "Coal" : horse ? "Crops" : "Fuel";
                    const bool liquid = !coal && !horse && !space;
                    const double conversion = liquid ? 1000. : imperial ? 1 / 1.0160469 : 1;
                    const char* units = liquid ? "L" : massUnits;
                    std::snprintf(gauge.value, sizeof gauge.value, "%.*f %s", liquid ? 1 : 2,
                                  fuel.remaining * conversion, units);
                    std::snprintf(gauge.capacity, sizeof gauge.capacity, "%.*f %s", liquid ? 1 : 2,
                                  fuel.capacity * conversion, units);
                    if (host->readablePtr(vehicle, 0x5fd) && read<unsigned char>(vehicle, 0x5fc) != 0) {
                        gauge.warningArt = 0xb168;
                        gauge.warning = "Nowhere to refuel";
                    }
                }
            } else {
                const float voltage = read<float>(vehicle, 0x1818);
                gauge = {0xb1f0, "Engine voltage", fraction(voltage)};
                std::snprintf(gauge.value, sizeof gauge.value, "%.0f V", std::max(0.f, voltage) * 500.0);
            }
            if (fuel.capacity == 0 && !orbitalSupplies && fuel.power > 0) {
                const float power = read<float>(vehicle, 0x181c);
                auto& wattage = gauges[used++];
                wattage = {0xb1f8, "Engine wattage", fraction(power / fuel.power)};
                std::snprintf(wattage.value, sizeof wattage.value, "%.0f kW", std::max(0.f, power) * 1000.0);
            }
        }
    }

    if (used) {
        const auto needle = gameSprite(host, game, 0xb200);
        const float line = ImGui::GetTextLineHeight();
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        const float width = ImGui::GetContentRegionAvail().x;
        const auto columns = std::min(int(used), std::max(1, int((width + gap) / (line * 4.5f + gap))));
        const float cellWidth = std::clamp((width - gap * (columns - 1)) / columns, 1.f, line * 6.2f);
        const float side = std::min(cellWidth, line * 4.8f);
        for (std::size_t i = 0; i < used; ++i) {
            if (i % columns) ImGui::SameLine();
            drawGauge(host, game, needle, gauges[i], cellWidth, side);
        }
    }

    constexpr unsigned char massPrefix[]{0x48, 0x89, 0x4c, 0x24, 0x08, 0x53, 0x56, 0x57, 0x48, 0x83, 0xec, 0x30};
    const auto vehicleMass = stockQuery<float (*)(const void*)>(host, 0x6cc5a0, massPrefix);
    if (vehicleMass && (!space || host->readablePtr(definition, 0x9f70))) {
        const float mass = vehicleMass(vehicle);
        if (std::isfinite(mass) && mass >= 0) drawMass(host, game, imperial ? mass / 1.0160469f : mass, massUnits);
    }
    if (ratedSpeed > 0) drawOdometer(host, game, read<unsigned>(vehicle, 0x1bc0), imperial, odometer);
}

} // namespace live_ui
