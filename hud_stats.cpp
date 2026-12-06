#include "hud_stats.h"

#include "tesmio_api.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace live_ui {
namespace {

using Byte = unsigned char;
using CitizenFormula = float (*)(const void*, const void*);

constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t worldLoadedRva = 0x9dec98;
constexpr std::size_t simulationDayOffset = 0x5b8;
constexpr std::size_t simulationYearOffset = 0x5bc;
constexpr std::size_t radiationEnabledOffset = 0x5d8;
constexpr std::size_t difficultyOffset = 0x5f0;
constexpr std::size_t pollutionEnabledOffset = 0x5fc;
constexpr std::size_t educationModeOffset = 0x604;
constexpr std::size_t healthLossImpactOffset = 0x10aa0;
constexpr std::size_t healthLossCountOffset = 0x10ad0;
constexpr std::size_t happinessLossImpactOffset = 0x10bb8;
constexpr std::size_t happinessLossCountOffset = 0x10c14;
constexpr std::size_t currentHappinessOffset = 0x11624;
constexpr std::size_t currentHealthOffset = 0x1162c;
constexpr std::size_t currentLifespanOffset = 0x11678;
constexpr std::size_t historyBeginOffset = 0x117c8;
constexpr std::size_t historyRecordSize = 0x400;
constexpr std::size_t pollutionSamplesOffset = 0x12160;
constexpr std::size_t pollutionSampleCountOffset = 0x12178;
constexpr std::size_t citizenArrayOffset = 0x12760;
constexpr std::size_t stockScanRva = 0x33993c;
constexpr std::size_t lifespanRva = 0x865af0;

constexpr std::size_t savedLifespanOffset = 0x18;
constexpr std::size_t residenceOffset = 0x20;
constexpr std::size_t unemployedOffset = 0x2d;
constexpr std::size_t smallChildOffset = 0x2e;
constexpr std::size_t currentBuildingOffset = 0x58;
constexpr std::size_t educationOffset = 0xa8;
constexpr std::size_t parentOffset = 0xc8;
constexpr std::size_t ageOffset = 0xd4;
constexpr std::size_t happinessOffset = 0xd8;
constexpr std::size_t satietyOffset = 0xdc;
constexpr std::size_t healthOffset = 0xe0;
constexpr std::size_t loyaltyOffset = 0xe4;
constexpr std::size_t alcoholOffset = 0xe8;
constexpr std::size_t cultureOffset = 0xec;
constexpr std::size_t sportOffset = 0xf0;
constexpr std::size_t religionOffset = 0xf4;
constexpr std::size_t clothingOffset = 0xf8;
constexpr std::size_t electronicsOffset = 0xfc;
constexpr std::size_t pendingNeedCountOffset = 0x498;
constexpr std::size_t pendingNeedsOffset = 0x49c;
constexpr std::size_t citizenTypeOffset = 0x71c;
constexpr std::size_t citizenStatusOffset = 0x748;
constexpr std::size_t residenceDefinitionOffset = 0x318;
constexpr std::size_t residenceTypeOffset = 0x368;
constexpr std::size_t residenceSubtypeOffset = 0x36c;
constexpr std::size_t excludeUnemployedOffset = 0xaf8;
constexpr ULONGLONG refreshIntervalMs = 3000;

template<class T> T read(const void* ptr, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const Byte*>(ptr) + offset, sizeof value);
    return value;
}

bool compatibleWorld(const TsmHost* host, const void* game)
{
    constexpr Byte signature[]{0x4d, 0x8b, 0x9e, 0x68, 0x27, 0x01, 0x00,
                               0x4d, 0x2b, 0x9e, 0x60, 0x27, 0x01, 0x00};
    if (!host || !host->exeBase || !host->readablePtr || host->exeSize != 0xae9000 ||
        game != host->exeBase + gameRva || !read<Byte>(host->exeBase, worldLoadedRva) ||
        read<std::uint16_t>(host->exeBase, 0) != IMAGE_DOS_SIGNATURE) return false;
    const auto pe = read<std::uint32_t>(host->exeBase, 0x3c);
    return pe <= host->exeSize - 0x58 && read<std::uint32_t>(host->exeBase, pe) == IMAGE_NT_SIGNATURE &&
           read<std::uint16_t>(host->exeBase, pe + 4) == IMAGE_FILE_MACHINE_AMD64 &&
           read<std::uint32_t>(host->exeBase, pe + 8) == 0x6b05a574 &&
           read<std::uint32_t>(host->exeBase, pe + 0x50) == host->exeSize &&
           std::memcmp(host->exeBase + stockScanRva, signature, sizeof signature) == 0;
}

// Keep each scan's memory checks local. Consecutive objects commonly share a heap region.
struct ReadableRegion {
    std::uintptr_t first = 0;
    std::uintptr_t last = 0;

    bool contains(const TsmHost* host, const void* object, std::size_t size)
    {
        const auto address = reinterpret_cast<std::uintptr_t>(object);
        if (!address || size > UINTPTR_MAX - address) return false;
        if (address >= first && address + size <= last) return true;
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(object, &memory, sizeof memory) || memory.State != MEM_COMMIT ||
            (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
        first = reinterpret_cast<std::uintptr_t>(memory.BaseAddress);
        last = first + memory.RegionSize;
        return address + size <= last || host->readablePtr(object, size);
    }
};

struct Scan {
    const TsmHost* host;
    const void* game;
    ReadableRegion citizens{}, residences{}, definitions{};

    bool buildingDefinition(const void* building, const void*& definition)
    {
        definition = nullptr;
        if (!building) return true;
        if (!residences.contains(host, building, residenceDefinitionOffset + sizeof(void*))) return false;
        definition = read<const void*>(building, residenceDefinitionOffset);
        return !definition || definitions.contains(host, definition, excludeUnemployedOffset + 1);
    }

    bool snapshot(std::uintptr_t first, std::uintptr_t last, HudStats& result)
    {
        constexpr std::size_t citizenSize = citizenStatusOffset + sizeof(int);
        constexpr Byte lifespanSignature[]{0xf3, 0x0f, 0x10, 0x05, 0xc0, 0xc4, 0x0e, 0x00};
        const bool hasLifespan = host->exeSize >= lifespanRva + sizeof lifespanSignature &&
                                 std::memcmp(host->exeBase + lifespanRva, lifespanSignature, sizeof lifespanSignature) == 0;
        const auto lifespanFor = hasLifespan ? reinterpret_cast<CitizenFormula>(host->exeBase + lifespanRva) : nullptr;
        const int difficulty = read<int>(game, difficultyOffset);
        const float lifespanFactor = difficulty == 1 ? .5f : difficulty == 2 ? .75f : 1.0f;

        float radioCount = 0;
        float tvCount = 0;
        float lifespanSum = 0;

        // Match the native loop and its single-precision sums in reverse citizen order (0x3397f0).
        for (auto position = last; position != first;) {
            position -= sizeof(void*);
            const auto* citizen = read<const void*>(reinterpret_cast<const void*>(position), 0);
            if (!citizens.contains(host, citizen, citizenSize)) return false;

            const auto* parent = read<const void*>(citizen, parentOffset);
            const int citizenType = read<int>(citizen, citizenTypeOffset);
            const int citizenStatus = read<int>(citizen, citizenStatusOffset);
            bool active = true;

            if (citizenType == 0 && citizenStatus == 0) {
                const void* holder = citizen;
                if (parent) {
                    if (!citizens.contains(host, parent, citizenSize)) return false;
                    holder = parent;
                }
                const void* holderDef = nullptr;
                if (!buildingDefinition(read<const void*>(holder, residenceOffset), holderDef)) return false;
                if (holderDef && read<Byte>(holderDef, excludeUnemployedOffset) &&
                    read<Byte>(holder, unemployedOffset)) {
                    active = false;
                }

                ++result.population;
                result.happiness += read<float>(citizen, happinessOffset);
                result.satiety += read<float>(citizen, satietyOffset);
                result.health += read<float>(citizen, healthOffset);
                result.loyalty += read<float>(citizen, loyaltyOffset);
                result.alcohol += read<float>(citizen, alcoholOffset);
                result.culture += read<float>(citizen, cultureOffset);
                result.sport += read<float>(citizen, sportOffset);
                result.religion += read<float>(citizen, religionOffset);
                result.clothing += read<float>(citizen, clothingOffset);

                const float years = read<float>(citizen, ageOffset);
                const float saved = read<float>(citizen, savedLifespanOffset);
                if (saved > 0.0f) lifespanSum += saved;
                else if (lifespanFor) {
                    const float estimated = lifespanFor(game, citizen) * lifespanFactor;
                    lifespanSum += std::max(.1f, estimated <= years ? years + 5.0f : estimated);
                }

                const std::uint32_t needCount = std::min<std::uint32_t>(read<std::uint32_t>(citizen, pendingNeedCountOffset), 32u);
                for (std::uint32_t i = 0; i < needCount; ++i) {
                    if (read<int>(citizen, pendingNeedsOffset + i * sizeof(int)) == 10) {
                        ++result.cantVisitDoctor;
                        break;
                    }
                }

                if (active) ++result.activeCitizens;
                else {
                    ++result.inactiveCitizens;
                    continue;
                }
            }

            if (!active) continue;

            const void* residence = read<const void*>(citizen, residenceOffset);
            const void* definition = nullptr;
            if (!buildingDefinition(residence, definition)) return false;
            const int resType = definition ? read<int>(definition, residenceTypeOffset) : -1;
            const int resSubtype = definition ? read<int>(definition, residenceSubtypeOffset) : -1;
            const bool ordinaryFlat = definition && resType == 2 && resSubtype != 1;
            const bool outOfWork = read<Byte>(citizen, unemployedOffset) != 0;
            const float education = read<float>(citizen, educationOffset);

            const auto countChild = [&]() {
                ++result.totalBreakdown;
                ++result.children;
                const float age = read<float>(citizen, ageOffset);
                if (age < 6.0f) {
                    ++result.children0to6;
                    return;
                }
                if (age < 15.0f) {
                    ++result.children7to15;
                } else {
                    if (age < 21.0f) ++result.children16to21;
                    else ++result.children21PlusAtHome;
                    if (education >= 1.0f) {
                        ++result.childrenEligibleUni;
                        if (outOfWork) ++result.childrenCantStudyUni;
                        return;
                    }
                }
                ++result.childrenEligibleSchool;
                if (outOfWork) ++result.childrenCantStudySchool;
            };

            if (ordinaryFlat && !parent) {
                ++result.totalBreakdown;
                const float electronics = read<float>(citizen, electronicsOffset);
                if (electronics >= 2.0f) {
                    tvCount += 1.0f;
                    radioCount += 1.0f;
                } else if (electronics >= 1.0f) {
                    radioCount += 1.0f;
                }
                ++result.workers;
                const float health = read<float>(citizen, healthOffset);
                const bool smallChild = read<Byte>(citizen, smallChildOffset) != 0;
                if (education < 1.0f) {
                    ++result.workersNoEdu;
                    ++result.unemployed;
                    if (health < 0.3f) ++result.unemployedSickness;
                    else if (smallChild) ++result.unemployedSmallChild;
                    else ++result.unemployedLowEdu;
                    if (outOfWork) ++result.adultsCantStudySchool;
                } else if (education < 2.0f) {
                    ++result.workersLowerEdu;
                } else {
                    ++result.workersHigherEdu;
                }
                if (outOfWork && education >= 1.0f) {
                    ++result.unemployed;
                    if (health < 0.3f) ++result.unemployedSickness;
                    else if (smallChild) ++result.unemployedSmallChild;
                    else ++result.unemployedNoWorkplace;
                }
            } else if (parent || (definition && resType == 0x4a)) {
                countChild();
                continue;
            } else if (definition && resType == 2 && resSubtype == 1) {
                ++result.university21Plus;
                if (outOfWork) ++result.adultsCantStudyUni;
                ++result.totalBreakdown;
                continue;
            } else if (definition && resType == 0x4c) {
                ++result.prisoners;
                ++result.totalBreakdown;
                if (outOfWork) ++result.prisonersNotWorking;
                continue;
            }

            if (citizenType != 0) {
                const void* currentBuilding = read<const void*>(citizen, currentBuildingOffset);
                const void* currentDef = nullptr;
                if (!buildingDefinition(currentBuilding, currentDef)) return false;
                if (!currentDef || read<int>(currentDef, residenceTypeOffset) != 0x14) {
                    ++result.tourists;
                    ++result.totalBreakdown;
                }
            }
        }

        result.other = result.university21Plus + result.prisoners + result.tourists;
        result.educationModeOff = read<int>(game, educationModeOffset) == 0;
        result.pollutionEnabled = read<int>(game, pollutionEnabledOffset) != 0;
        result.radiationEnabled = read<int>(game, radiationEnabledOffset) > 0;

        if (result.population) {
            const float people = static_cast<float>(result.population);
            result.health = result.health / people * 100.0f;
            result.happiness = result.happiness / people * 100.0f;
            result.satiety = result.satiety / people * 100.0f;
            result.loyalty = result.loyalty / people * 100.0f;
            result.alcohol = result.alcohol / people * 100.0f;
            result.culture = result.culture / people * 100.0f;
            result.sport = result.sport / people * 100.0f;
            result.religion = result.religion / people * 100.0f;
            result.clothing = result.clothing / people * 100.0f;
            result.avgLifespan = lifespanSum / people;
        }
        if (result.workers) {
            const float workforce = static_cast<float>(result.workers);
            result.unemployment = static_cast<float>(result.unemployed) / workforce * 100.0f;
            result.radio = radioCount / workforce * 100.0f;
            result.television = tvCount / workforce * 100.0f;
        }

        // Pollution & radioactivity city samples (stock 0x0a43a2).
        if (result.pollutionEnabled || result.radiationEnabled) {
            const int sampleCount = read<int>(game, pollutionSampleCountOffset);
            const auto* samples = read<const Byte*>(game, pollutionSamplesOffset);
            if (sampleCount > 0 && sampleCount <= 1'000'000 && samples &&
                host->readablePtr(samples, static_cast<std::size_t>(sampleCount) * 0x0c)) {
                float pollutionSum = 0.0f;
                float radiationHits = 0.0f;
                for (int i = 0; i < sampleCount; ++i) {
                    const Byte* entry = samples + static_cast<std::size_t>(i) * 0x0c;
                    pollutionSum += read<float>(entry, 4);
                    if (read<float>(entry, 0) != 0.0f) radiationHits += 1.0f;
                }
                result.avgPollution = (pollutionSum / static_cast<float>(sampleCount)) * 1000.0f;
                result.avgRadiation = (radiationHits / static_cast<float>(sampleCount)) * 1000.0f;
            }
        }

        // Day-over-day trends from rolling history (stock 0x0a4160, 0x0a5230).
        const auto histFirst = read<std::uintptr_t>(game, historyBeginOffset);
        const auto histLast = read<std::uintptr_t>(game, historyBeginOffset + sizeof(void*));
        if (histLast > histFirst && (histLast - histFirst) % historyRecordSize == 0) {
            const std::size_t histCount = (histLast - histFirst) / historyRecordSize;
            if (histCount > 1) {
                const auto* prev = reinterpret_cast<const Byte*>(histFirst + (histCount - 2) * historyRecordSize);
                if (host->readablePtr(prev, historyRecordSize)) {
                    result.lifespanDelta = read<float>(game, currentLifespanOffset) - read<float>(prev, 0x2b0);
                    result.healthDelta = read<float>(game, currentHealthOffset) - read<float>(prev, 0x264);
                    result.happinessDelta = read<float>(game, currentHappinessOffset) - read<float>(prev, 0x25c);
                }
            }
        }

        // Health & happiness decrease reasons maintained by simulation (0x10aa0, 0x10bb8).
        const auto collectReasons = [&](std::size_t impactOffset, std::size_t countOffset, int baseLocale,
                                        int total, LossReason* out, int& outCount) {
            outCount = 0;
            for (int i = 0; i < total; ++i) {
                const float impact = read<float>(game, impactOffset + static_cast<std::size_t>(i) * sizeof(float));
                const int count = read<int>(game, countOffset + static_cast<std::size_t>(i) * sizeof(int));
                if (count <= 0) continue;
                const float pct = (impact * 100.0f) / static_cast<float>(count);
                if (std::isfinite(pct) && pct > 0.09f) {
                    out[outCount++] = {baseLocale + i, pct, count};
                }
            }
            std::sort(out, out + outCount, [](const LossReason& a, const LossReason& b) {
                return a.percent > b.percent;
            });
        };
        collectReasons(healthLossImpactOffset, healthLossCountOffset, 0xd2f3, 12,
                       result.healthLosses.data(), result.healthLossCount);
        collectReasons(happinessLossImpactOffset, happinessLossCountOffset, 0xd30f, 23,
                       result.happinessLosses.data(), result.happinessLossCount);

        return std::isfinite(result.health) && std::isfinite(result.happiness);
    }
};

} // namespace

bool readHudStats(const TsmHost* host, const void* game, HudStats& result)
{
    struct Cache {
        const TsmHost* host = nullptr;
        std::uintptr_t citizenArray = 0;
        int year = 0;
        int day = 0;
        ULONGLONG refreshAt = 0;
        HudStats stats{};
    };
    static Cache cache;
    result = {};
    if (!compatibleWorld(host, game)) {
        cache = {};
        return false;
    }
    const auto first = read<std::uintptr_t>(game, citizenArrayOffset);
    const auto last = read<std::uintptr_t>(game, citizenArrayOffset + sizeof(void*));
    const int year = read<int>(game, simulationYearOffset);
    const int day = read<int>(game, simulationDayOffset);
    const auto now = GetTickCount64();
    const bool earlier = year < cache.year || (year == cache.year && day < cache.day);
    if (cache.host != host || cache.citizenArray != first || earlier || now >= cache.refreshAt) {
        if (last < first || (last - first) % sizeof(void*) || (last - first) / sizeof(void*) > 16'000'000 ||
            (last != first && !host->readablePtr(reinterpret_cast<const void*>(first), last - first)) ||
            !Scan{host, game}.snapshot(first, last, result)) {
            cache = {};
            result = {};
            return false;
        }
        cache = {host, first, year, day, now + refreshIntervalMs, result};
    }
    cache.year = year;
    cache.day = day;
    result = cache.stats;
    return true;
}

} // namespace live_ui
