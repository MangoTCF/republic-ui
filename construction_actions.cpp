#include "construction_actions.h"
#include "building_placement.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>

#include <windows.h>

#include "tesmio_api.h"

namespace construction {
namespace {

using Byte = unsigned char;
const TsmHost* host;

constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t worldLoadedRva = 0x9dec98;
constexpr std::size_t languageRva = 0x9e15a0;
constexpr std::size_t languageStringIatRva = 0x8b1930;
constexpr std::size_t textureManagerRva = 0xa34d90;
constexpr std::size_t createTextureIatRva = 0x8b1518;
constexpr std::size_t findToolRva = 0x03d8d0;
constexpr std::size_t researchAllowsToolRva = 0x3a14e0;
constexpr std::size_t requiredMissionRva = 0x314210;
constexpr std::size_t loadMissionImagesRva = 0x409dc0;
constexpr std::size_t buildingRequirementsRva = 0x315c50;
constexpr std::size_t toolRequirementsRva = 0x315ef0;
constexpr std::size_t openWindowRva = 0x7242f0;
constexpr std::size_t workshopCategoryControlRva = 0x3a78b6;
constexpr std::size_t editorCategoryControlRva = 0x3a85d6;
constexpr std::size_t editorPreviewMeshRva = 0x2d61ab;
constexpr std::size_t buildingTypeIatRva = 0x8b1ff8;
constexpr std::size_t engineBuildingTypeRva = 0x3cd80;
constexpr std::size_t resetAreaSourceRva = 0x236fc0;
constexpr std::size_t resetAreaDestinationRva = 0x235ad0;
constexpr std::size_t clearPreviewRva = 0x568ef0;
constexpr std::size_t forestCursorIatRva = 0x8b1130;
constexpr std::size_t terrainRva = 0x9ddc88;

constexpr std::size_t categoriesOffset = 0xc968;
constexpr std::size_t categorySize = 0xb0;
constexpr std::size_t groupsOffset = 0x50;
constexpr std::size_t groupSize = 0x30;
constexpr std::size_t groupToolsOffset = 8;
constexpr std::size_t toolSize = 0x2d0;
constexpr std::size_t activeToolOffset = 0xd4c8;
constexpr std::size_t activeCategoryOffset = 0xc980;
constexpr std::size_t activeGroupOffset = 0xc988;
constexpr std::size_t stockSidebarHoverOffset = 0xfec;
constexpr std::size_t stockShelfHoverOffset = 0xfee;
constexpr std::size_t stockWindowHoverOffset = 0xff3;
constexpr std::size_t rubleFundingOffset = 0xb20;
constexpr std::size_t dollarFundingOffset = 0xb24;
constexpr std::size_t realisticFundingOffset = 0x1450a;
constexpr std::size_t tutorialOffset = 0x13230;
constexpr std::size_t tutorialActionOffset = 0x13400;
constexpr std::size_t tutorialFundingStageOffset = 0x13498;
constexpr std::size_t tutorialActionCompleteOffset = 0x13709;
constexpr std::size_t toolDefinitionOffset = 0x48;
constexpr std::size_t toolIconOffset = 0x58;
constexpr std::size_t toolIconPathOffset = 0xb5;
constexpr std::size_t toolIconPathSize = 512;
constexpr std::size_t researchListOffset = 0x11818;
constexpr std::size_t researchRecordSize = 0x138;
constexpr std::size_t researchScratchOffset = 0x11830;
constexpr std::size_t workshopCatalogueCategoryOffset = 0xc740;
constexpr std::size_t editorCatalogueCategoryOffset = 0xc748;
constexpr std::size_t registryOffset = 0xd320;
constexpr std::size_t definitionsOffset = 0x11bd0;
constexpr std::size_t definitionSize = 0xe98;
constexpr std::size_t terrainEditorOffset = 0x10c0;
constexpr std::size_t terrainBuildingsOffset = 0x1098;
constexpr std::size_t engineBuildingTypesOffset = 0xe718;
constexpr std::size_t engineBuildingTypeSize = 0x2330;
constexpr std::size_t engineModelMeshOffset = 0x40;
constexpr std::size_t definitionModelIndexOffset = 0x418;
constexpr std::size_t definitionModelMeshOffset = 0x420;
constexpr int lastBuildingCategory = 0x100;

template<class T> T read(const void* ptr, std::size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const Byte*>(ptr) + offset, sizeof value);
    return value;
}

template<class T> void write(void* ptr, std::size_t offset, T value)
{
    std::memcpy(static_cast<Byte*>(ptr) + offset, &value, sizeof value);
}

bool accessible(const void* ptr, std::size_t size, bool writable = false)
{
    auto address = reinterpret_cast<std::uintptr_t>(ptr);
    if (!address || size > UINTPTR_MAX - address) return false;
    const auto end = address + size;
    while (address < end) {
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(reinterpret_cast<const void*>(address), &memory, sizeof memory) ||
            memory.State != MEM_COMMIT || memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
        if (writable && !(memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY |
                                           PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
        const auto boundary = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
        if (boundary <= address) return false;
        address = boundary;
    }
    return true;
}

template<std::size_t N> bool bytesAt(const TsmHost* loader, std::size_t rva, const Byte (&expected)[N])
{
    return rva < loader->exeSize && N <= loader->exeSize - rva &&
           std::memcmp(loader->exeBase + rva, expected, N) == 0;
}

template<class Fn> Fn function(std::size_t rva)
{
    return reinterpret_cast<Fn>(host->exeBase + rva);
}

bool world(void* game)
{
    return host && game == host->exeBase + gameRva && read<Byte>(host->exeBase, worldLoadedRva);
}

std::size_t buildingCatalogueCategoryOffset(void* game, CatalogueKind kind)
{
    if (!world(game)) return 0;
    constexpr Byte workshopSelector[]{0x48, 0x8d, 0xbe, 0x40, 0xc7, 0x00, 0x00};
    constexpr Byte editorSelector[]{0x48, 0x8d, 0x86, 0x48, 0xc7, 0x00, 0x00};
    if (kind == CatalogueKind::Workshop && bytesAt(host, workshopCategoryControlRva, workshopSelector))
        return workshopCatalogueCategoryOffset;
    if (kind == CatalogueKind::Editor && read<Byte>(game, terrainEditorOffset) &&
        bytesAt(host, editorCategoryControlRva, editorSelector))
        return editorCatalogueCategoryOffset;
    return 0;
}

struct Span {
    Byte* first = nullptr;
    int count = 0;

    Byte* at(int index, std::size_t stride) const
    {
        return index >= 0 && index < count ? first + index * stride : nullptr;
    }
};

Span span(const void* owner, std::size_t offset, std::size_t stride, int limit)
{
    const auto first = read<std::uintptr_t>(owner, offset);
    const auto end = read<std::uintptr_t>(owner, offset + sizeof(void*));
    if (!first || end <= first) return {};
    const auto size = end - first;
    auto* data = reinterpret_cast<Byte*>(first);
    if (size % stride || size / stride > static_cast<unsigned>(limit) || !accessible(data, size)) return {};
    return {data, static_cast<int>(size / stride)};
}

Span categories(void* game)
{
    if (!world(game)) return {};
    auto list = span(game, categoriesOffset, categorySize, 64);
    // The final stock category is reserved for the terrain editor.
    if (list.count && !read<Byte>(game, 0x10c0)) --list.count;
    return list;
}

Byte* categoryRecord(void* game, int category)
{
    return categories(game).at(category, categorySize);
}

Span groups(const Byte* category)
{
    return category ? span(category, groupsOffset, groupSize, 128) : Span{};
}

Span tools(const Byte* group)
{
    return span(group, groupToolsOffset, sizeof(void*), 1024);
}

const Byte* toolFromSlot(const Byte* slot)
{
    if (!slot) return nullptr;
    const auto* item = read<const Byte*>(slot, 0);
    return accessible(item, toolSize) && std::memchr(item, 0, 64) ? item : nullptr;
}

const Byte* toolRecord(const Byte* group, int tool)
{
    if (!group || tool < -1) return nullptr;
    return toolFromSlot(tool == -1 ? group : tools(group).at(tool, sizeof(void*)));
}

template<std::size_t N> void copyString(char (&destination)[N], const Byte* source, std::size_t length)
{
    const auto* end = static_cast<const Byte*>(std::memchr(source, 0, length));
    if (!end) return;
    std::memcpy(destination, source, static_cast<std::size_t>(end - source) + 1);
}

template<std::size_t N> void label(char (&destination)[N], int id, bool allowCustom = false)
{
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Lookup>(host->exeBase, languageStringIatRva);
    if (!lookup || !id || (id < 0 && !allowCustom)) return;
    const auto* value = lookup(host->exeBase + languageRva, id);
    constexpr int limit = (N - 1) / 3;
    if (!accessible(value, (limit + 1) * sizeof(wchar_t))) return;
    int length = 0;
    while (length < limit && value[length]) ++length;
    if (length) {
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, value, length, destination, N - 1, nullptr, nullptr);
        destination[bytes] = '\0';
    }
}

const Byte* buildingDefinition(const Byte* tool)
{
    return read<const Byte*>(tool, toolDefinitionOffset);
}

const void* loadManagedTexture(const Byte* record, std::size_t textureOffset, std::size_t pathOffset,
                               std::size_t pathSize)
{
    auto* texture = read<void*>(record, textureOffset);
    if (texture) return texture;

    const auto* path = reinterpret_cast<const char*>(record + pathOffset);
    if (!*path || !std::memchr(path, '\0', pathSize) ||
        !accessible(record + textureOffset, sizeof texture, true)) return nullptr;
    using CreateTexture = void* (*)(void*, const char*);
    const auto create = read<CreateTexture>(host->exeBase, createTextureIatRva);
    if (!create) return nullptr;

    // Stock owns the thumbnail and releases it through the same slot.
    texture = create(host->exeBase + textureManagerRva, path);
    if (!texture) return nullptr;
    write(const_cast<Byte*>(record), textureOffset, texture);
    using LoadIcon = int (*)(void*, const char*, int, int, unsigned, int);
    const auto* methods = read<LoadIcon*>(texture, 0);
    methods[2](texture, path, 0, 0, 0, 0);
    return texture;
}

void nameFromKey(char (&name)[384], std::string_view key)
{
    const auto version = key.rfind("_v");
    if (version != std::string_view::npos && version + 2 < key.size() &&
        key.find_first_not_of("0123456789", version + 2) == std::string_view::npos) {
        key = key.substr(0, version);
    }
    *std::replace_copy(key.begin(), key.end(), name, '_', ' ') = '\0';
    if (name[0] >= 'a' && name[0] <= 'z') name[0] += 'A' - 'a';
}

void toolName(char (&name)[384], const Byte* tool, const Byte* definition, std::string_view key)
{
    // $NAME_STR uses a negative language ID in the same field as $NAME.
    const bool hasDefinition = accessible(definition, 0x284);
    if (hasDefinition) label(name, read<int>(definition, 0x200), true);
    if (!name[0] || key == name) {
        name[0] = '\0';
        label(name, read<int>(tool, 0x40));
    }
    if ((!name[0] || key == name) && hasDefinition) {
        name[0] = '\0';
        label(name, read<int>(definition, 0x280));
    }
    if (!name[0] || key == name) nameFromKey(name, key);
}

bool worldAllowsTool(void* game, const Byte* tool)
{
    const auto* definition = buildingDefinition(tool);
    if (definition && !accessible(definition, 0xe10)) return false;
    if (read<Byte>(game, 0x10c0)) return true;

    const int electricity = read<int>(game, 0x5d8);
    const int water = read<int>(game, 0x5dc);
    const int waste = read<int>(game, 0x5e0);
    const int seasons = read<int>(game, 0x5e8);
    if (!definition) {
        const auto* key = reinterpret_cast<const char*>(tool);
        if (!read<Byte>(game, 0x14509) && std::strncmp(key, "road_crossroad", 14) == 0) return false;
        if (!seasons && std::strcmp(key, "road_sign_snow") == 0) return false;
        if (!electricity && (std::strstr(key, "eletric_high") || std::strstr(key, "eletric_low") ||
            std::strstr(key, "eletric_uhigh") || std::strstr(key, "eletric_ulow") ||
            std::strstr(key, "pipe_steam"))) return false;
        if ((!electricity || !seasons) && std::strstr(key, "heating_pipe_")) return false;
        if (!water && (std::strstr(key, "waterpipe_") || std::strstr(key, "sewagepipe_"))) return false;
        const auto styleList = span(tool, 0x98, 0x40, 64);
        if (styleList.count) {
            const auto* terrain = read<const Byte*>(host->exeBase, terrainRva);
            if (!accessible(terrain, 0xf80)) return false;
            const auto* styleConfiguration = read<const Byte*>(terrain, 0xf78);
            if (!accessible(styleConfiguration, 0x8f0)) return false;
            const auto style = read<unsigned>(styleConfiguration, 0x8ec);
            if (style >= 5 || !read<Byte>(tool, 0xb0 + style)) return false;
        }
        return true;
    }

    const auto type = read<unsigned>(definition, 0x368);
    if (electricity < 2 && type >= 0x22 && type <= 0x23) return false;
    if (!electricity && ((type >= 0x11 && type <= 0x13) || type == 0x3c)) return false;
    if (read<int>(game, 0x604) == 1 && (type == 4 || type == 10)) return false;
    if (type == 0x1a && !read<int>(game, 0x5f8)) return false;
    if (type == 0x24 && !read<int>(game, 0x5fc)) return false;
    if ((!electricity || !seasons) && type >= 0x46 && type <= 0x48) return false;
    if (!seasons && !water && !waste && type == 0x31) return false;
    if (!read<int>(game, 0x608) && type >= 0x49 && type <= 0x4c && type != 0x4a) return false;

    const auto stores = span(definition, 0x3a8, 0xe0, 128);
    for (int i = 0; i < stores.count; ++i) {
        const auto transport = read<unsigned>(stores.at(i, 0xe0), 0x90);
        if (!water && type == 0 && (transport == 0xf || transport == 0x10)) return false;
        if (!waste && type != 8 && type != 9 && type != 0x1c && transport == 0x11) return false;
    }
    if (!water && ((type >= 0x5a && type <= 0x5f) || type == 0x61 || type == 0x62)) return false;
    if (!waste && type == 0x69) return false;
    if (waste < 2 && (type == 0x6a || type == 0x6d)) return false;
    if (type == 0x6c && !read<int>(game, 0x5e4)) return false;
    if (!waste) {
        const auto outputs = span(definition, 0x898, 0x10, 128);
        constexpr std::size_t wasteKinds[]{0xc458, 0xc488, 0xc490, 0xc4a0};
        for (int i = 0; i < outputs.count; ++i) {
            const auto* resource = read<const void*>(outputs.at(i, 0x10), 0);
            if (!resource) continue;
            for (const auto offset : wasteKinds) {
                if (resource == read<const void*>(game, offset)) return false;
            }
        }
    }
    return true;
}

const void* missionThumbnail(const Byte* mission)
{
    constexpr std::size_t previewOffset = 0x7880, pathOffset = 0x2670, pathSize = 0x100;
    if (!accessible(mission, previewOffset + sizeof(void*))) return nullptr;
    if (const auto* texture = read<const void*>(mission, previewOffset)) return texture;
    // The engine loads and owns both preview slots together, even when they share one image.
    constexpr std::size_t pairedPreviewOffset = 0x7980, pairedPathOffset = 0x4670;
    const auto pathPresent = [mission](std::size_t offset) {
        return mission[offset] && std::memchr(mission + offset, 0, pathSize);
    };
    const auto type = read<unsigned>(mission, 0x2b8);
    if (!accessible(mission + previewOffset, pairedPreviewOffset - previewOffset + sizeof(void*), true) ||
        !pathPresent(pathOffset) || (type >= 3 && type <= 5 && !pathPresent(pairedPathOffset))) return nullptr;
    using Load = void (*)(void*, const void*, int);
    function<Load>(loadMissionImagesRva)(nullptr, mission, 0);
    return read<const void*>(mission, previewOffset);
}

bool researchAllowsTool(void* game, const Byte* tool, UnlockHint* unlock = nullptr)
{
    if (!function<bool (*)(void*, const void*)>(researchAllowsToolRva)(game, tool)) {
        if (unlock) {
            unlock->required = true;
            const auto requirements = span(game, researchScratchOffset, sizeof(void*), 256);
            if (requirements.count && read<Byte>(game, 0x1450b)) {
                const auto* first = read<const Byte*>(requirements.first, 0);
                if (accessible(first, 0x50)) {
                    unlock->project = first;
                    unlock->research = read<const void*>(first, 0x48);
                }
            }
            if (const auto* definition = buildingDefinition(tool); definition && read<Byte>(definition, 0xe0c)) {
                const auto* mission = function<const Byte* (*)(void*, const void*)>(requiredMissionRva)(game, definition);
                unlock->mission = missionThumbnail(mission);
            }
        }
        return false;
    }
    if (read<Byte>(game, 0x5c9) != 1) return true;

    const auto* definition = buildingDefinition(tool);
    using Requirements = void (*)(void*, const void*);
    if (definition) function<Requirements>(buildingRequirementsRva)(game, definition);
    else function<Requirements>(toolRequirementsRva)(game, tool);
    const auto requirements = span(game, researchScratchOffset, sizeof(void*), 256);
    const int year = read<int>(game, 0x5bc);
    for (int i = 0; i < requirements.count; ++i) {
        const auto* requirement = read<const Byte*>(requirements.at(i, sizeof(void*)), 0);
        if (!accessible(requirement, 0x11c)) return false;
        if (read<int>(requirement, 0x118) > year) return false;
    }
    return true;
}

bool canBuild(void* game, const Byte* tool, UnlockHint* unlock = nullptr)
{
    return tool && worldAllowsTool(game, tool) && researchAllowsTool(game, tool, unlock);
}

void appendLine(std::string& text, std::string_view line)
{
    if (line.empty()) return;
    if (!text.empty()) text += '\n';
    text += line;
}

bool requiresDefinition(const Byte* research, std::size_t offset, const Byte* definition)
{
    const auto list = span(research, offset, sizeof(void*), 65536);
    for (int i = 0; i < list.count; ++i) {
        if (read<const Byte*>(list.at(i, sizeof(void*)), 0) == definition) return true;
    }
    return false;
}

std::string lockDetails(void* game, const Byte* tool)
{
    if (!worldAllowsTool(game, tool)) return "Unavailable with the current game settings";
    const auto* definition = buildingDefinition(tool);
    const bool researchEnabled = read<Byte>(game, 0x1450b);
    char researchCaption[128]{}, missionCaption[128]{};
    label(researchCaption, 0x2b04);
    label(missionCaption, 0x48a7);
    const std::string researchPrefix = std::string(researchCaption[0] ? researchCaption : "Required research") + ": ";
    std::string text;
    if (researchEnabled && !read<Byte>(game, 0x10c0)) {
        if (definition && read<int>(definition, 0x368)) {
            std::string alternatives;
            bool alternativeComplete = false;
            const auto research = span(game, researchListOffset, researchRecordSize, 2048);
            for (int i = 0; i < research.count; ++i) {
                const auto* item = research.at(i, researchRecordSize);
                // Native scratch keeps one unmet alternative. Read both lists from the research records.
                const bool mandatory = requiresDefinition(item, 0x68, definition);
                const bool alternative = requiresDefinition(item, 0x80, definition);
                if (!mandatory && !alternative) continue;
                if (read<float>(item, 0x120) >= 1.f) {
                    alternativeComplete |= alternative;
                    continue;
                }
                char name[384]{};
                label(name, read<int>(item, 0x60));
                if (!name[0]) continue;
                if (mandatory) appendLine(text, researchPrefix + name);
                if (alternative) {
                    if (!alternatives.empty()) alternatives += " or ";
                    alternatives += name;
                }
            }
            if (!alternativeComplete && !alternatives.empty()) appendLine(text, researchPrefix + alternatives);
        } else if (!definition && !researchAllowsTool(game, tool)) {
            const auto requirements = span(game, researchScratchOffset, sizeof(void*), 256);
            for (int i = 0; i < requirements.count; ++i) {
                const auto* item = read<const Byte*>(requirements.at(i, sizeof(void*)), 0);
                char name[384]{};
                if (accessible(item, 0x64)) label(name, read<int>(item, 0x60));
                if (name[0]) appendLine(text, researchPrefix + name);
            }
        }
    }
    if (definition && accessible(definition, definitionSize)) {
        const auto* mission = function<const Byte* (*)(void*, const void*)>(requiredMissionRva)(game, definition);
        if (accessible(mission, 0x284)) {
            char name[384]{};
            label(name, read<int>(mission, 0x280));
            const char* caption = missionCaption[0] ? missionCaption : "Required mission";
            appendLine(text, name[0] ? std::string(caption) + ": " + name : caption);
        }
    }
    if (text.empty() && read<Byte>(game, 0x5c9) == 1) {
        using Requirements = void (*)(void*, const void*);
        if (definition) function<Requirements>(buildingRequirementsRva)(game, definition);
        else function<Requirements>(toolRequirementsRva)(game, tool);
        const auto requirements = span(game, researchScratchOffset, sizeof(void*), 256);
        const int year = read<int>(game, 0x5bc);
        int unlock = year;
        for (int i = 0; i < requirements.count; ++i) {
            const auto* item = read<const Byte*>(requirements.at(i, sizeof(void*)), 0);
            if (accessible(item, 0x11c)) unlock = std::max(unlock, read<int>(item, 0x118));
        }
        if (unlock > year) appendLine(text, "Available from " + std::to_string(unlock));
    }
    return text;
}

bool groupCanBuild(void* game, const Byte* group, Span choices)
{
    if (choices.count <= 1) {
        const auto* only = toolFromSlot(choices.first);
        return canBuild(game, only ? only : toolFromSlot(group));
    }
    for (int i = 0; i < choices.count; ++i) {
        const auto* choice = toolFromSlot(choices.at(i, sizeof(void*)));
        if (canBuild(game, choice)) return true;
    }
    return false;
}

bool describeTool(void* game, const Byte* tool, Tool& result, bool checkAvailability = true)
{
    result = {};
    if (!tool) return false;
    result.record = tool;
    result.texture = loadManagedTexture(tool, toolIconOffset, toolIconPathOffset, toolIconPathSize);
    copyString(result.key, tool, sizeof result.key);
    result.canFavorite = read<const void*>(tool, 0x48) != nullptr && (read<Byte>(tool, 0xb5) != 0 || result.texture != nullptr);
    result.favorite = result.canFavorite && construction::isFavoriteTool(game, result.key);
    const auto* definition = buildingDefinition(tool);
    result.building = definition != nullptr;
    result.badge = buildingBadge(definition);
    if (!result.building) {
        const std::string_view key = result.key;
        // These semaphores, waypoints, buoys, demolish tools and mod map tools (e.g. MoveNode's editpaths)
        // use direct map handlers without a drag-network owner.
        result.simplePlacement = key.rfind("road_sign_", 0) == 0 || key == "road_waypoint" ||
                                 key.rfind("rail_semaphore", 0) == 0 || key.rfind("bojka_", 0) == 0 ||
                                 key == "terrain_demolish" || key == "terrain_demolish_trees" ||
                                 key == "editpaths";
        // These roads dispatch directly to the map update without building placement details.
        constexpr const char* roads[]{"road_mud", "road_gravel", "road_asphalt"};
        for (const auto* road : roads) {
            if (std::strcmp(result.key, road) == 0) {
                result.simplePlacement = true;
                break;
            }
        }
        if (read<Byte>(game, 0x10c0)) {
            result.simplePlacement |= key.substr(0, 8) == "terrain_" || key.substr(0, 6) == "paint_" ||
                                      key.substr(0, 6) == "erase_" || key.substr(0, 7) == "border_";
        }
    }
    toolName(result.name, tool, definition, result.key);
    result.available = !checkAvailability || canBuild(game, tool, &result.unlock);
    return true;
}

const Byte* demolishTool(void* game)
{
    if (!world(game)) return nullptr;
    const auto* tool = function<const Byte* (*)(void*, const char*)>(findToolRva)(game, "terrain_demolish");
    return accessible(tool, toolSize) && std::memcmp(tool, "terrain_demolish", sizeof "terrain_demolish") == 0
        ? tool : nullptr;
}

Span registry(void* game)
{
    return world(game) ? span(game, registryOffset, toolSize, 16384) : Span{};
}

std::string_view registryKey(const Byte* tool)
{
    if (!tool) return {};
    const auto* key = reinterpret_cast<const char*>(tool);
    const auto* end = static_cast<const char*>(std::memchr(tool, 0, 64));
    return end ? std::string_view(key, end - key) : std::string_view{};
}

struct InfrastructureGroup {
    const char* category;
    std::string_view key;
};

const char* infrastructureGroup(std::string_view key)
{
    // These are normal-world tool families from the stock infrastructure palette and compact shelf.
    constexpr InfrastructureGroup families[]{
        {"Road signs", "road_sign_"}, {"Roads", "road_"}, {"Rail", "rail_"}, {"Footpaths", "pedestrian"},
        {"Shipping", "bojka_"}, {"Factory connections", "factoryconnection"},
        {"Conveyors", "conveyor"}, {"Dry bulk", "bulk"}, {"Power", "eletric_"}, {"Heating", "heating_pipe_"},
        {"Oil pipes", "pipe"}, {"Water", "waterpipe_"}, {"Sewage", "sewagepipe_"},
        {"Fences", "fence"}, {"Cableways", "cableway"}, {"Cableways", "create_cableway"},
        {"Cableways", "erase_cableway"}, {"Aircraft", "create_airroad"}, {"Aircraft", "erase_airroad"},
        {"Surface paving", "second_road_"}, {"Terrain", "terrain_raise"}, {"Terrain", "terrain_lower"},
        {"Terrain", "terrain_level"}, {"Terrain", "terrain_demolish"}, {"Terrain", "terrain_restore_topsoil"},
        {"Terrain", "area_copy"}, {"Terrain", "area_paste"}, {"Terrain", "namepoint"}, {"Terrain", "assign_co"},
    };
    for (const auto& family : families) {
        if (key.substr(0, family.key.size()) == family.key) return family.category;
    }
    return nullptr;
}

bool ownsDefinition(const Span& definitions, const Byte* definition)
{
    const auto base = reinterpret_cast<std::uintptr_t>(definitions.first);
    const auto address = reinterpret_cast<std::uintptr_t>(definition);
    return definitions.count && address >= base && (address - base) % definitionSize == 0 &&
           (address - base) / definitionSize < static_cast<unsigned>(definitions.count);
}

bool editorCatalogueBuilding(const Span& definitions, const Byte* tool)
{
    if (!tool || registryKey(tool).find("MIRRORZ_") != std::string_view::npos) return false;
    const auto* definition = buildingDefinition(tool);
    return ownsDefinition(definitions, definition) && read<Byte>(definition, 0xbe5) && read<Byte>(definition, 0xbe6) &&
           !read<int>(definition, 0xbec) && !read<Byte>(definition, 0xbf0);
}

bool editorModelAvailable(const Byte* definition)
{
    const auto key = registryKey(definition);
    if (key.empty()) return false;
    const auto isDigit = [](char first) { return first >= '0' && first <= '9'; };
    // Stock targeted Import only resolves external folders for these prefixes. Other
    // projects are usable when the building engine already has a mesh for their key.
    if (isDigit(key.front()) || key.substr(0, 3) == "CWC" ||
        (key.size() >= 4 && key.substr(0, 3) == "DLC" && isDigit(key[3]))) return true;
    if (read<int>(definition, definitionModelIndexOffset) >= 0 &&
        accessible(read<const Byte*>(definition, definitionModelMeshOffset), 0x48)) return true;

    constexpr Byte previewMesh[]{0x41, 0x0f, 0x10, 0x4e, 0x38, 0x66, 0x0f, 0x73, 0xd9, 0x08};
    constexpr Byte typeLookup[]{0x4c, 0x8b, 0x89, 0x20, 0xe7, 0x00, 0x00, 0x48, 0x8b, 0xfa,
                                 0x4c, 0x2b, 0x89, 0x18, 0xe7, 0x00, 0x00};
    const auto* engine = static_cast<const Byte*>(host->engineModule);
    const auto* lookupAddress = read<const Byte*>(host->exeBase, buildingTypeIatRva);
    if (!engine || !bytesAt(host, editorPreviewMeshRva, previewMesh) || lookupAddress != engine + engineBuildingTypeRva ||
        !accessible(lookupAddress + 0x14, sizeof typeLookup) ||
        std::memcmp(lookupAddress + 0x14, typeLookup, sizeof typeLookup) != 0) return false;

    const auto* terrain = read<const Byte*>(host->exeBase, terrainRva);
    if (!accessible(terrain, terrainBuildingsOffset + sizeof(void*))) return false;
    const auto* buildings = read<const Byte*>(terrain, terrainBuildingsOffset);
    if (!accessible(buildings, engineBuildingTypesOffset + 2 * sizeof(void*)) ||
        !span(buildings, engineBuildingTypesOffset, engineBuildingTypeSize, 16384).count) return false;
    using BuildingType = const Byte* (*)(const Byte*, const char*, bool);
    const auto lookup = reinterpret_cast<BuildingType>(lookupAddress);
    const auto* type = lookup(buildings, key.data(), false);
    return accessible(type, engineModelMeshOffset + sizeof(void*)) &&
           accessible(read<const Byte*>(type, engineModelMeshOffset), 0x48);
}

bool readyToActivate(void* game)
{
    return world(game) && !read<Byte>(game, 0xffe) && !read<void*>(game, 0xc6f0);
}

const Byte* activeTool(void* game)
{
    if (!world(game)) return nullptr;
    const auto* tool = read<const Byte*>(game, activeToolOffset);
    return accessible(tool, toolSize) && std::memchr(tool, 0, 64) ? tool : nullptr;
}

bool activate(void* game, const Byte* tool)
{
    if (!readyToActivate(game) || !canBuild(game, tool)) return false;
    auto* placement = read<Byte*>(game, 0xd4f0);
    if (!accessible(placement, 0x438, true)) return false;

    const auto funding = fundingState(game);
    if (funding.fixed) setFunding(game, funding.mode);

    const auto* active = read<const Byte*>(game, activeToolOffset);
    using OpenWindow = void* (*)(void*, unsigned, const void*, int, unsigned, int, int, const wchar_t*, void*);
    const auto* key = reinterpret_cast<const char*>(tool);
    if (std::strcmp(key, "terrain_demolish") == 0 && read<int>(game, tutorialOffset) != -1) {
        const auto* step = static_cast<const char*>(game) + 0x13400;
        if (std::strcmp(step, "DemolishButton") != 0 && !std::strstr(step, "DemolishBridge")) {
            return function<OpenWindow>(openWindowRva)(game, 1, nullptr, 4, 0, 1, 0x983e, nullptr, nullptr) != nullptr;
        }
    }

    write<Byte>(game, 0x11e68, 0);
    write(game, activeToolOffset, active == tool ? nullptr : tool);
    write(placement, 0x434, 0.1f);
    if (active != tool && std::strcmp(key, "area_copy") == 0) {
        write<std::uint64_t>(game, 0x14014, 0);
        write<std::uint64_t>(game, 0x14020, 0);
        write(game, 0x1401c, 0);
        write(game, 0x14028, 0);
        function<void (*)(void*)>(resetAreaSourceRva)(game);
        function<void (*)(void*)>(resetAreaDestinationRva)(game);
    }
    return true;
}

} // namespace

bool initialize(const TsmHost* loader)
{
    host = nullptr;
    if (!loader || !loader->exeBase || loader->exeSize != 0xae9000 ||
        read<std::uint16_t>(loader->exeBase, 0) != IMAGE_DOS_SIGNATURE) return false;
    const auto pe = read<std::uint32_t>(loader->exeBase, 0x3c);
    if (pe > loader->exeSize - 0x58 || read<std::uint32_t>(loader->exeBase, pe) != IMAGE_NT_SIGNATURE ||
        read<std::uint16_t>(loader->exeBase, pe + 4) != IMAGE_FILE_MACHINE_AMD64 ||
        read<std::uint32_t>(loader->exeBase, pe + 8) != 0x6b05a574 ||
        read<std::uint32_t>(loader->exeBase, pe + 0x50) != loader->exeSize) return false;

    constexpr Byte shelf[]{0xff, 0x15, 0xfd, 0x85, 0x81, 0x00};
    constexpr Byte lazyThumbnail[]{0xff, 0x15, 0xe9, 0xfe, 0x50, 0x00};
    constexpr Byte activation[]{0x88, 0x8f, 0x68, 0x1e, 0x01, 0x00, 0x48, 0x0f, 0x44, 0xc1, 0xc6, 0x45, 0x5f, 0x01, 0x48, 0x89, 0x87, 0xc8, 0xd4, 0x00, 0x00, 0x48, 0x8b, 0x87, 0xf0, 0xd4, 0x00, 0x00};
    constexpr Byte toolLookup[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7c, 0x24, 0x18};
    constexpr Byte research[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xfa, 0x48, 0x8b, 0xd9};
    constexpr Byte mission[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xda, 0x48, 0x8b, 0xf9};
    constexpr Byte missionImages[]{0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xec, 0x30, 0x49, 0x63, 0xf0,
                                   0x48, 0x8b, 0xfa};
    constexpr Byte buildingRequirements[]{0x4c, 0x8b, 0xdc, 0x53, 0x55, 0x41, 0x57, 0x48, 0x83, 0xec, 0x50, 0x48, 0x8d, 0x99, 0x30, 0x18};
    constexpr Byte toolRequirements[]{0x40, 0x53, 0x55, 0x56, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8d, 0x99, 0x30, 0x18, 0x01, 0x00, 0x48};
    constexpr Byte openWindow[]{0x48, 0x8b, 0xc4, 0x44, 0x89, 0x48, 0x20, 0x89, 0x50, 0x10, 0x48, 0x89, 0x48, 0x08, 0x55, 0x56};
    constexpr Byte openCatalogue[]{0xba, 0x02, 0x00, 0x00, 0x00, 0x44, 0x8d, 0x4a, 0x05, 0x49, 0x8b, 0xcf, 0xe8, 0x7c, 0x8f, 0x68, 0x00};
    constexpr Byte resetSource[]{0x41, 0x54, 0x41, 0x55, 0x41, 0x57, 0x48, 0x83, 0xec, 0x30, 0x45, 0x33, 0xed, 0x4c, 0x8b, 0xe1};
    constexpr Byte resetDestination[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x20, 0x55, 0x56, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57, 0x48};
    constexpr Byte rubleFunding[]{0x45, 0x89, 0xaf, 0x20, 0x0b, 0x00, 0x00, 0xeb, 0x10, 0x45, 0x38, 0xaf, 0x0a, 0x45, 0x01, 0x00};
    constexpr Byte dollarFunding[]{0x45, 0x89, 0xaf, 0x24, 0x0b, 0x00, 0x00, 0xeb, 0x10, 0x45, 0x38, 0xaf, 0x0a, 0x45, 0x01, 0x00};
    constexpr Byte clearPreview[]{0x40, 0x56, 0x41, 0x54, 0x41, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0x6c, 0x24, 0x48};
    constexpr Byte cancelTool[]{0x49, 0x89, 0xbe, 0xc8, 0xd4, 0x00, 0x00, 0x49, 0x8b, 0x8e, 0x40, 0xf8, 0x00, 0x00, 0x48, 0x8d, 0x91, 0x08, 0x04, 0x00, 0x00};
    constexpr Byte cancelForest[]{0x48, 0x8b, 0x89, 0x60, 0x10, 0x00, 0x00, 0xff, 0x15, 0xbf, 0x49, 0x58, 0x00};
    constexpr Byte hoverReset[]{0x41, 0xc6, 0x86, 0xec, 0x0f, 0x00, 0x00, 0x00, 0x41, 0xc6, 0x86, 0xee, 0x0f, 0x00, 0x00, 0x00};
    if (!bytesAt(loader, 0x9939d, shelf) || !bytesAt(loader, 0x3a1629, lazyThumbnail) ||
        !bytesAt(loader, 0x3a1f3f, activation) ||
        !bytesAt(loader, findToolRva, toolLookup) || !bytesAt(loader, researchAllowsToolRva, research) ||
        !bytesAt(loader, buildingRequirementsRva, buildingRequirements) || !bytesAt(loader, requiredMissionRva, mission) ||
        !bytesAt(loader, loadMissionImagesRva, missionImages) ||
        !bytesAt(loader, toolRequirementsRva, toolRequirements) || !bytesAt(loader, openWindowRva, openWindow) ||
        !bytesAt(loader, 0x9b363, openCatalogue) || !bytesAt(loader, resetAreaSourceRva, resetSource) ||
        !bytesAt(loader, resetAreaDestinationRva, resetDestination) || !bytesAt(loader, 0x96115, rubleFunding) ||
        !bytesAt(loader, 0x963d5, dollarFunding) || !bytesAt(loader, clearPreviewRva, clearPreview) ||
        !bytesAt(loader, 0x32c771, cancelTool) || !bytesAt(loader, 0x32c764, cancelForest) ||
        !bytesAt(loader, 0x33787d, hoverReset)) return false;
    host = loader;
    return true;
}

BuildingBadge buildingBadge(const void* definition)
{
    if (!accessible(definition, 0xbf1) || read<Byte>(definition, 0xbf0)) return BuildingBadge::None;
    const auto dlc = read<int>(definition, 0xbec);
    if (dlc >= 1 && dlc <= 5) return static_cast<BuildingBadge>(dlc);
    if (!dlc && (read<Byte>(definition, 0xbe5) || read<Byte>(definition, 0xbe6)))
        return read<Byte>(definition, 0xbe8) ? BuildingBadge::Subscribed : BuildingBadge::Workshop;
    return BuildingBadge::None;
}

const void* buildingTexture(const void* definition)
{
    constexpr std::size_t thumbnailOffset = 0x290, pathOffset = 0x80, pathSize = 0x180;
    return host && accessible(definition, thumbnailOffset + sizeof(void*))
        ? loadManagedTexture(static_cast<const Byte*>(definition), thumbnailOffset, pathOffset, pathSize)
        : nullptr;
}

bool buildingTextureNeedsFrame(void* game, const void* definition)
{
    if (!world(game) || !accessible(definition, 0xbe7) || !read<Byte>(definition, 0xbe6)) return false;
    // Workshop definitions start with the registry key. The tool records whether its art includes a frame.
    if (!std::memchr(definition, 0, 64)) return false;
    const auto* key = static_cast<const char*>(definition);
    const auto* tool = function<const Byte* (*)(void*, const char*)>(findToolRva)(game, key);
    return accessible(tool, toolSize) && buildingDefinition(tool) == definition && read<Byte>(tool, 0x2b5);
}

int categoryCount(void* game)
{
    return categories(game).count;
}

bool readCategory(void* game, int category, Category& result)
{
    result = {};
    const auto* record = categoryRecord(game, category);
    if (!record) return false;
    result.texture = read<const void*>(record, 0x40);
    result.groupCount = groups(record).count;
    copyString(result.key, record, sizeof result.key);
    using Section = CategorySection;
    const int id = read<int>(record, 0x48);
    // The five colored strips in the native shelf group these factory categories.
    constexpr struct { Section section; int first, last; } sections[]{
        {Section::Transportation, 0x105bd, 0x105c2},
        {Section::Cargo, 0x105c3, 0x105c6},
        {Section::Networks, 0x105c7, 0x105c8},
        {Section::Citizens, 0x105c9, 0x105cc},
        {Section::Industry, 0x105cd, 0x105d2},
    };
    for (const auto& section : sections) {
        if (id >= section.first && id <= section.last) {
            result.section = section.section;
            break;
        }
    }
    if (id == 0x10a04) result.section = Section::Transportation;
    if (id == 0x10632 || id == 0x100d) result.section = Section::Networks;
    label(result.name, read<int>(record, 0x48));
    if (!result.name[0] || std::strcmp(result.name, result.key) == 0) nameFromKey(result.name, result.key);
    return true;
}

void categorySectionLabel(CategorySection section, char (&result)[128])
{
    result[0] = '\0';
    if (!host) return;
    constexpr int locales[]{0x105b8, 0x105b9, 0x10635, 0x105bb, 0x105bc, 0};
    constexpr const char* names[]{"General Transportation", "Cargo & Storage", "Networks", "For Citizens", "Industry", ""};
    const auto index = static_cast<std::size_t>(section);
    if (index >= std::size(locales)) return;
    label(result, locales[index]);
    if (!result[0]) std::strcpy(result, names[index]);
}

bool categoryHasAvailableTool(void* game, int category)
{
    const auto list = groups(categoryRecord(game, category));
    for (int i = 0; i < list.count; ++i) {
        const auto* group = list.at(i, groupSize);
        if (groupCanBuild(game, group, tools(group))) return true;
    }
    return false;
}

bool readGroupSections(void* game, int category, std::vector<GroupSection>& result)
{
    result.clear();
    const auto* record = categoryRecord(game, category);
    if (!record) return false;
    const int count = groups(record).count;
    const auto names = span(record, 0x68, sizeof(int), 128);
    const auto ends = span(record, 0x80, sizeof(int), 128);
    int first = 0;
    for (int i = 0; i < std::min(names.count, ends.count) && first < count; ++i) {
        const int end = std::clamp(read<int>(ends.at(i, sizeof(int)), 0), first, count);
        if (end == first) continue;
        auto& section = result.emplace_back();
        section.first = first;
        section.count = end - first;
        label(section.name, read<int>(names.at(i, sizeof(int)), 0));
        first = end;
    }
    if (first < count) result.push_back({first, count - first, {}});
    return true;
}

bool readGroup(void* game, int category, int group, Group& result)
{
    result = {};
    const auto* record = categoryRecord(game, category);
    const auto* selected = groups(record).at(group, groupSize);
    if (!selected) return false;
    const auto choices = tools(selected);
    result.toolCount = choices.count;
    result.hasCatalogue = read<int>(selected, 0x28) > 0;
    const auto names = span(record, 0x68, sizeof(int), 128);
    const auto ends = span(record, 0x80, sizeof(int), 128);
    for (int i = 0; i < names.count && i < ends.count; ++i) {
        if (group >= read<int>(ends.at(i, sizeof(int)), 0)) continue;
        label(result.section, read<int>(names.at(i, sizeof(int)), 0));
        break;
    }
    const auto* primary = toolRecord(selected, -1);
    if (result.toolCount == 1) {
        if (const auto* onlyTool = toolRecord(selected, 0)) primary = onlyTool;
        else result.toolCount = 0;
    }
    if (!describeTool(game, primary, result.primary)) return false;
    result.available = result.toolCount <= 1 && result.primary.available;
    result.unlock = result.toolCount <= 1 ? result.primary.unlock : UnlockHint{};
    for (int i = 0; result.toolCount > 1 && i < choices.count; ++i) {
        const auto* choice = toolFromSlot(choices.at(i, sizeof(void*)));
        UnlockHint unlock;
        const bool available = choice == primary ? result.primary.available : canBuild(game, choice, &unlock);
        result.available |= available;
        if (choice == primary) unlock = result.primary.unlock;
        if (unlock.required) result.unlock = unlock;
        if (result.available && result.unlock.required) break;
    }
    return true;
}

bool readTool(void* game, int category, int group, int tool, Tool& result)
{
    const auto* selected = groups(categoryRecord(game, category)).at(group, groupSize);
    return describeTool(game, toolRecord(selected, tool), result);
}

std::string toolTooltip(void* game, const Tool& tool)
{
    std::string text = tool.name;
    if (!world(game) || !accessible(tool.record, toolSize)) return text;
    const auto* record = static_cast<const Byte*>(tool.record);
    const auto* definition = buildingDefinition(record);
    if (accessible(definition, 0xa24)) {
        char type[192]{};
        const auto typeId = read<int>(definition, 0x368);
        if (typeId >= 0 && typeId < 1000) label(type, 9000 + typeId);
        if (type[0] && text != type) appendLine(text, type);
        const auto workers = read<int>(definition, 0xa1c);
        const auto engineers = read<int>(definition, 0xa20);
        if (workers > 0) appendLine(text, "Worker capacity: " + std::to_string(workers));
        if (engineers > 0) appendLine(text, "Engineer capacity: " + std::to_string(engineers));
        if (const auto workdays = buildingWorkdays(host, game, definition); workdays > 0) {
            char textLine[48];
            std::snprintf(textLine, sizeof textLine, "Construction effort: %.0f workdays", double(workdays));
            appendLine(text, textLine);
        }
    }
    if (!tool.available) {
        if (tool.editorModelUnavailable) {
            appendLine(text, "The game cannot load this editor building's model from its project folder.");
            return text;
        }
        const auto details = lockDetails(game, record);
        appendLine(text, details.empty() ? "Unavailable" : details);
    }
    return text;
}

std::string groupTooltip(void* game, int category, int group)
{
    const auto* record = groups(categoryRecord(game, category)).at(group, groupSize);
    if (!record) return {};
    char name[384]{};
    if (const auto* primary = toolRecord(record, -1))
        toolName(name, primary, buildingDefinition(primary), registryKey(primary));
    const auto choices = tools(record);
    int total = 0, available = 0;
    struct Requirement { std::string variant; std::string details; int count; };
    std::vector<Requirement> requirements;
    for (int i = 0; i < choices.count; ++i) {
        const auto* choice = toolFromSlot(choices.at(i, sizeof(void*)));
        if (!choice) continue;
        ++total;
        if (canBuild(game, choice)) {
            ++available;
            continue;
        }
        auto details = lockDetails(game, choice);
        if (details.empty()) continue;
        const auto existing = std::find_if(requirements.begin(), requirements.end(),
                                          [&](const Requirement& item) { return item.details == details; });
        if (existing != requirements.end()) {
            ++existing->count;
            continue;
        }
        char variant[384]{};
        toolName(variant, choice, buildingDefinition(choice), registryKey(choice));
        requirements.push_back({variant, std::move(details), 1});
    }
    std::string text = name;
    appendLine(text, std::to_string(available) + " of " + std::to_string(total) + " variants available");
    constexpr std::size_t visible = 3;
    for (std::size_t i = 0; i < std::min(visible, requirements.size()); ++i) {
        const auto& item = requirements[i];
        if (item.count < total)
            appendLine(text, item.count == 1 ? item.variant : std::to_string(item.count) + " variants");
        appendLine(text, item.details);
    }
    if (requirements.size() > visible) appendLine(text, "See individual variants for more requirements");
    return text;
}

bool readDemolish(void* game, Tool& result)
{
    return describeTool(game, demolishTool(game), result);
}

const void* catalogueRegistry(void* game)
{
    return registry(game).first;
}

bool readCatalogue(void* game, CatalogueKind kind, std::vector<CatalogueEntry>& result)
{
    result.clear();
    if (kind == CatalogueKind::Editor && !buildingCatalogueCategoryOffset(game, kind)) return false;
    const auto stock = registry(game);
    if (!stock.count) return false;
    const auto definitions = span(game, definitionsOffset, definitionSize, 16384);
    if (kind != CatalogueKind::Infrastructure && !definitions.count) return false;
    for (int i = 0; i < stock.count; ++i) {
        const auto* item = stock.at(i, toolSize);
        const auto key = registryKey(item);
        if (key.empty() || key.find("MIRRORZ_") != std::string_view::npos) continue;
        const auto* definition = buildingDefinition(item);
        CatalogueEntry entry;
        if (kind == CatalogueKind::Infrastructure) {
            if (definition) continue;
            const auto* group = infrastructureGroup(key);
            if (!group) continue;
            std::strcpy(entry.category, group);
        } else {
            if (kind == CatalogueKind::Editor) {
                if (!editorCatalogueBuilding(definitions, item)) continue;
            } else if (!ownsDefinition(definitions, definition) || read<Byte>(definition, 0xbe5) ||
                       bool(read<Byte>(definition, 0xbe6)) != (kind == CatalogueKind::Workshop)) continue;
            const auto type = read<int>(definition, 0x368);
            const auto subtype = read<int>(definition, 0x36c);
            if (type >= 0 && type <= lastBuildingCategory) {
                entry.buildingCategory = type == 2 && subtype == 1 ? 0x35 : type;
                catalogueBuildingCategoryLabel(entry.buildingCategory, entry.category);
            }
        }
        entry.index = i;
        entry.texture = read<const void*>(item, toolIconOffset);
        entry.worldAvailable = worldAllowsTool(game, item) &&
                               (kind != CatalogueKind::Editor || editorModelAvailable(definition));
        copyString(entry.key, item, sizeof entry.key);
        toolName(entry.name, item, definition, key);
        const auto blankText = [](const char* s) {
            if (!s) return true;
            while (*s) {
                if (static_cast<unsigned char>(*s) > ' ') return false;
                ++s;
            }
            return true;
        };
        if (blankText(entry.name)) continue;
        const int zoneLimit = key == "road_sign_zone0" ? 30 : key == "road_sign_zone1" ? 40
                            : key == "road_sign_zone2" ? 50 : 0;
        if (zoneLimit) {
            const auto used = std::strlen(entry.name);
            std::snprintf(entry.name + used, sizeof entry.name - used, " (%d km/h)", zoneLimit);
        }
        if (blankText(entry.category)) std::strcpy(entry.category, "Other buildings");
        result.push_back(entry);
    }
    return true;
}

int buildingCatalogueCategory(void* game, CatalogueKind kind)
{
    const auto offset = buildingCatalogueCategoryOffset(game, kind);
    if (!offset) return -1;
    const int category = read<int>(game, offset);
    return category >= 0 && category <= lastBuildingCategory ? category : -1;
}

bool setBuildingCatalogueCategory(void* game, CatalogueKind kind, int category)
{
    const auto offset = buildingCatalogueCategoryOffset(game, kind);
    if (!offset || category < -1 || category > lastBuildingCategory ||
        !accessible(static_cast<Byte*>(game) + offset, sizeof category, true)) return false;
    write(game, offset, category);
    return true;
}

void catalogueBuildingCategoryLabel(int category, char (&result)[192])
{
    result[0] = '\0';
    if (host && category >= -1 && category <= lastBuildingCategory) label(result, category < 0 ? 0x787 : 9000 + category);
}

bool readCatalogueTool(void* game, CatalogueKind kind, int index, std::string_view key, Tool& result)
{
    const auto* tool = registry(game).at(index, toolSize);
    if (!tool || key.empty() || registryKey(tool) != key) return false;
    if (kind == CatalogueKind::Editor) {
        if (!buildingCatalogueCategoryOffset(game, kind) ||
            !editorCatalogueBuilding(span(game, definitionsOffset, definitionSize, 16384), tool)) return false;
    }
    if (!describeTool(game, tool, result)) return false;
    if (kind == CatalogueKind::Editor && !editorModelAvailable(buildingDefinition(tool))) {
        result.editorModelUnavailable = true;
        result.available = false;
    }
    return true;
}

bool activateCatalogueTool(void* game, int index, std::string_view key)
{
    const auto* tool = registry(game).at(index, toolSize);
    return tool && !key.empty() && registryKey(tool) == key && activate(game, tool);
}

bool activateEditorCatalogueTool(void* game, int index, std::string_view key)
{
    if (!buildingCatalogueCategoryOffset(game, CatalogueKind::Editor)) return false;
    const auto* tool = registry(game).at(index, toolSize);
    if (key.empty() || registryKey(tool) != key ||
        !editorCatalogueBuilding(span(game, definitionsOffset, definitionSize, 16384), tool) ||
        !editorModelAvailable(buildingDefinition(tool))) return false;
    const auto* previous = activeTool(game);
    if (!activate(game, tool)) return false;
    if (previous != activeTool(game)) write(game, 0xae1c, 0.25f);
    return true;
}

bool activateTool(void* game, int category, int group, int tool)
{
    auto* selected = groups(categoryRecord(game, category)).at(group, groupSize);
    const auto* item = toolRecord(selected, tool);
    if (!activate(game, item)) return false;
    if (tool >= 0 && accessible(selected, sizeof(void*), true)) write(selected, 0, item);
    return true;
}

bool activateDemolish(void* game)
{
    return activate(game, demolishTool(game));
}

const void* constructionGuide(void* game, int category, int group)
{
    const auto* selected = groups(categoryRecord(game, category)).at(group, groupSize);
    if (!selected) return nullptr;
    // The group stores the article's localization ID, used as the key in the stock Help table.
    const int topic = read<int>(selected, 0x28);
    if (topic <= 0) return nullptr;
    const auto articles = span(game, 0xcd98, 0x20, 1024);
    for (int i = 0; i < articles.count; ++i) {
        const auto* article = articles.at(i, 0x20);
        if (read<int>(article, 0) == topic) return article;
    }
    return nullptr;
}

bool readGuideTool(void* game, std::string_view key, Tool& result, GuideLink& link)
{
    link = {};
    if (!world(game) || key.empty() || key.size() >= sizeof result.key) return false;
    const std::string name(key);
    const auto* record = function<const Byte* (*)(void*, const char*)>(findToolRva)(game, name.c_str());
    if (!accessible(record, toolSize) || !describeTool(game, record, result, false)) return false;
    const auto palette = categories(game);
    for (int category = 0; category < palette.count; ++category) {
        const auto sections = groups(palette.at(category, categorySize));
        for (int group = 0; group < sections.count; ++group) {
            const auto* entry = sections.at(group, groupSize);
            const auto choices = tools(entry);
            for (int tool = 0; tool < choices.count; ++tool) {
                if (read<const Byte*>(choices.at(tool, sizeof(void*)), 0) != record) continue;
                link = {category, group, tool};
                return true;
            }
            if (read<const Byte*>(entry, 0) == record) {
                link = {category, group, -1};
                return true;
            }
        }
    }
    return true;
}

bool placementActive(void* game)
{
    return world(game) && read<const void*>(game, activeToolOffset);
}

bool readActiveTool(void* game, Tool& result)
{
    return describeTool(game, activeTool(game), result, false);
}

bool cancelPlacement(void* game)
{
    const auto* tool = activeTool(game);
    if (!tool || !readyToActivate(game)) return false;

    // The native cancel branch unlinks temporary previews from all network systems.
    constexpr std::size_t offsets[]{0xf840, 0xf9a8, 0xfa60, 0xfa08, 0xf8a0, 0xf8f8, 0xfb90, 0xf950, 0xfac0, 0xfab8, 0xfb38};
    Byte* systems[sizeof offsets / sizeof offsets[0]]{};
    for (std::size_t i = 0; i < sizeof offsets / sizeof offsets[0]; ++i) {
        systems[i] = read<Byte*>(game, offsets[i]);
        if (!accessible(systems[i], 0xa98, true)) return false;
    }

    if (std::strcmp(reinterpret_cast<const char*>(tool), "paint_trees") == 0) {
        const auto* terrain = read<const Byte*>(host->exeBase, terrainRva);
        using ClearForestCursor = void (*)(void*, int, float, void*);
        const auto clear = read<ClearForestCursor>(host->exeBase, forestCursorIatRva);
        if (!clear || !accessible(terrain, 0x1068)) return false;
        auto* forest = read<void*>(terrain, 0x1060);
        if (!accessible(forest, 1, true)) return false;
        write<Byte>(game, 0x10fc, 0);
        clear(forest, 0, 0.0f, nullptr);
    }

    write<const void*>(game, activeToolOffset, nullptr);
    const auto clearPreview = function<void (*)(void*, void*)>(clearPreviewRva);
    for (std::size_t i = 0; i < sizeof offsets / sizeof offsets[0]; ++i) {
        // Stock passes the pipeline preview into the alternate network context.
        auto* owner = offsets[i] == 0xfb90 ? systems[i - 1] : systems[i];
        clearPreview(systems[i], owner + 0x408);
    }
    // The map update observes the changed tool and clears its remaining cursor state.
    return true;
}

void setUiPointerCaptured(void* game, bool captured)
{
    if (!world(game)) return;
    write(game, 0xff1, read<Byte>(game, stockSidebarHoverOffset));
    write(game, 0xff2, read<Byte>(game, stockShelfHoverOffset));
    write(game, 0xff4, read<Byte>(game, stockWindowHoverOffset));
    write<Byte>(game, stockSidebarHoverOffset, 0);
    write<Byte>(game, stockShelfHoverOffset, captured);
    write<Byte>(game, stockWindowHoverOffset, 0);
}

FundingState fundingState(void* game)
{
    FundingState result;
    if (!world(game) || read<Byte>(game, 0x10c0)) return result;
    result.valid = true;
    result.realistic = read<Byte>(game, realisticFundingOffset) != 0;
    if (result.realistic) {
        result.fixed = true;
    } else if (read<int>(game, tutorialOffset) >= 0 && read<int>(game, tutorialFundingStageOffset) == 0) {
        result.fixed = true;
        result.mode = FundingMode::Rubles;
    } else if (read<int>(game, rubleFundingOffset)) {
        result.mode = FundingMode::Rubles;
    } else if (read<int>(game, dollarFundingOffset)) {
        result.mode = FundingMode::Dollars;
    }
    return result;
}

bool setFunding(void* game, FundingMode mode)
{
    if (!readyToActivate(game)) return false;
    const auto state = fundingState(game);
    if (!state.valid) return false;
    if (state.fixed && mode != state.mode) return false;
    if (mode != FundingMode::Planning && mode != FundingMode::Rubles && mode != FundingMode::Dollars) return false;
    write(game, rubleFundingOffset, mode == FundingMode::Rubles ? 1 : 0);
    write(game, dollarFundingOffset, mode == FundingMode::Dollars ? 1 : 0);
    return true;
}

bool startPlannedInfrastructure(void* game, int category)
{
    const auto funding = fundingState(game);
    if (!funding.valid || !readyToActivate(game)) return false;
    const int tutorial = read<int>(game, tutorialOffset);
    const auto* action = static_cast<const Byte*>(game) + tutorialActionOffset;
    const bool tutorialStart = (tutorial == 553 || tutorial == 1345) &&
                               std::memcmp(action, "COStartRoadBuild", sizeof "COStartRoadBuild") == 0;
    if (tutorial >= 0 && !tutorialStart) return false;
    constexpr Byte collectCode[]{0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x6c, 0x24, 0x20, 0x56};
    constexpr Byte startCode[]{0xe8, 0x20, 0x54, 0x4b, 0x00};
    constexpr Byte alternateCode[]{0xe8, 0x96, 0x57, 0x4b, 0x00};
    if (std::memcmp(host->exeBase + 0x09e7e0, collectCode, sizeof collectCode) ||
        std::memcmp(host->exeBase + 0x096aeb, startCode, sizeof startCode) ||
        std::memcmp(host->exeBase + 0x096ac5, alternateCode, sizeof alternateCode)) return false;
    auto* selected = categoryRecord(game, category);
    Byte* lessonNetwork = nullptr;
    if (tutorialStart) {
        constexpr Byte stockReceipt[]{0x41, 0xc6, 0x85, 0x09, 0x37, 0x01, 0x00, 0x01};
        if (!bytesAt(host, 0x09ffa4, stockReceipt)) return false;
        lessonNetwork = read<Byte*>(game, 0xf9a8);
        if (!accessible(lessonNetwork, 0x2c0)) return false;
        const auto segments = span(lessonNetwork, 0x2b0, sizeof(void*), 1'000'000);
        bool planned = false;
        for (int i = 0; i < segments.count && !planned; ++i) {
            const auto* segment = read<const Byte*>(segments.at(i, sizeof(void*)), 0);
            planned = accessible(segment, 0x141) && read<Byte>(segment, 0x140) == 1;
        }
        if (!planned) return false;
        // Both lessons commit the rail network even when the replacement shelf has closed its category.
        selected = nullptr;
        const auto palette = categories(game);
        for (int i = 0; i < palette.count && !selected; ++i) {
            auto* entry = palette.at(i, categorySize);
            if (std::memcmp(entry, "railways", sizeof "railways") == 0) selected = entry;
        }
        if (!selected) return false;
    }
    struct Networks { Byte** first{}; Byte** end{}; Byte** capacity{}; } networks;
    struct Filters { int* first{}; int* end{}; int* capacity{}; } filters;
    bool alternate = false;
    // The collector reads the stock selected category. The ImGui shelf owns that selection.
    const auto* previous = read<const void*>(game, activeCategoryOffset);
    write<const void*>(game, activeCategoryOffset, selected);
    const bool found = function<bool (*)(void*, Networks*, Filters*, bool*)>(0x09e7e0)
        (game, &networks, &filters, &alternate);
    write<const void*>(game, activeCategoryOffset, previous);

    const auto count = networks.first ? networks.end - networks.first : 0;
    const auto filterCount = filters.first ? filters.end - filters.first : 0;
    const bool start = found && count > 0 && (!filterCount || filterCount == count) &&
                       (!tutorialStart || (count == 1 && networks.first[0] == lessonNetwork && !filterCount && !alternate));
    if (start) {
        const bool dollars = !tutorialStart && funding.mode == FundingMode::Dollars;
        const bool rubles = !tutorialStart && funding.mode == FundingMode::Rubles;
        const auto* sound = dollars ? "construction_fundusd" : rubles ? "construction_fundrub" : "infra_construction_start";
        if (read<void*>(game, 0xfda8)) function<void (*)(void*, const char*, bool)>(0x422e60)(game, sound, true);
        for (auto i = count; i-- > 0;) {
            auto* network = networks.first[i];
            const int filter = filterCount ? filters.first[i] : -1;
            if (alternate) function<void (*)(void*, bool, bool, int, int)>(0x54c260)(network, dollars, rubles, -1, filter);
            else function<void (*)(void*, bool, bool, int, int)>(0x54bf10)(network, dollars, rubles, -1, filter);
            if (!dollars && !rubles && read<int>(network, 600) == 0xd)
                function<void (*)(void*, int)>(0x5b8f50)(read<void*>(game, 0xfad8), 0);
        }
        if (tutorialStart) write<Byte>(game, tutorialActionCompleteOffset, 1);
    }
    const auto release = function<void (*)(void*, std::size_t, std::size_t)>(0x001a90);
    if (networks.first) release(networks.first, networks.capacity - networks.first, sizeof(void*));
    if (filters.first) release(filters.first, filters.capacity - filters.first, sizeof(int));
    return start;
}

PlacementOptions placementOptions(void* game)
{
    const auto* tool = activeTool(game);
    if (!tool || read<Byte>(game, 0x10c0)) return {};
    const auto* definition = buildingDefinition(tool);
    if (!accessible(definition, 0x3c4)) return {};
    const unsigned type = read<unsigned>(definition, 0x368);
    PlacementOptions options;
    options.tool = tool;
    options.autoSearchAvailable = type == 0xc || type == 0x1c || type == 0x6a;
    options.autoSearch = options.autoSearchAvailable && read<Byte>(game, 0xb30);
    if (type == 2 && read<int>(definition, 0x36c) != 1) options.source = PlacementSource::Citizens;
    else if (type == 3 || type == 0x17) options.source = PlacementSource::Goods;
    else if (type == 0x22 || (type >= 0x32 && type - 0x32 < 0x31 &&
             ((0x1800005000001ULL >> (type - 0x32)) & 1)) ||
             (read<int>(definition, 0x3c0) >= 0 && read<int>(game, 0x5d8) == 2))
        options.source = PlacementSource::Resources;
    if (options.source == PlacementSource::None) return options;
    const bool citizens = options.source == PlacementSource::Citizens;
    const int value = std::clamp(read<int>(game, citizens ? 0xb28 : 0xb2c), -299, 299);
    options.locked = citizens ? read<int>(game, tutorialOffset) >= 0 && !read<Byte>(game, 0x13400)
                              : read<Byte>(game, realisticFundingOffset) != 0;
    options.enabled = value > 0 && (citizens || !options.locked);
    options.minimum = std::clamp(std::abs(value) % 100, 10, 99);
    options.sourceMask = citizens ? 4u | (read<Byte>(game, 0x13748) ? 1u : 0u) |
                                       (read<Byte>(game, 0x13750) ? 2u : 0u) : 3u;
    options.sourceIndex = std::abs(value) / 100;
    if (options.sourceIndex > 2 || !(options.sourceMask & (1u << options.sourceIndex)))
        options.sourceIndex = options.sourceMask & 1 ? 0 : options.sourceMask & 2 ? 1 : 2;
    return options;
}

bool setPlacementOptions(void* game, const PlacementOptions& options)
{
    const auto current = placementOptions(game);
    if (!current.tool || current.tool != options.tool || current.source != options.source) return false;
    if (current.autoSearchAvailable) write<Byte>(game, 0xb30, options.autoSearch);
    if (current.source != PlacementSource::None && !current.locked &&
        options.sourceIndex >= 0 && options.sourceIndex < 3 && (current.sourceMask & (1u << options.sourceIndex))) {
        const auto value = options.sourceIndex * 100 + std::clamp(options.minimum, 10, 99);
        write(game, options.source == PlacementSource::Citizens ? 0xb28 : 0xb2c, options.enabled ? value : -value);
    }
    return true;
}

static Byte* viewOptionFlag(void* game, ViewOption option)
{
    if (!world(game)) return nullptr;
    if (option == ViewOption::Snap) return static_cast<Byte*>(game) + 0xf6a0;
    auto* terrain = read<Byte*>(host->exeBase, terrainRva);
    if (!terrain || !accessible(terrain, 0x20, true)) return nullptr;
    const unsigned offset = option == ViewOption::Wireframe ? 0x1c : option == ViewOption::Contours ? 0x1d : 0x1f;
    return terrain + offset;
}

bool viewOption(void* game, ViewOption option)
{
    const auto* flag = viewOptionFlag(game, option);
    return flag && *flag != 0;
}

bool toggleViewOption(void* game, ViewOption option)
{
    auto* flag = viewOptionFlag(game, option);
    if (!flag) return false;
    if (option == ViewOption::Wireframe) {
        auto* mode = static_cast<Byte*>(game) + 0xf738;
        if (!*flag) *flag = 1;
        else if (!*mode && read<int>(game, tutorialOffset) < 0) *mode = 1;
        else *flag = *mode = 0;
    } else *flag = !*flag;
    return true;
}

static void* borderTarget(void* game, int slot)
{
    constexpr std::size_t offsets[]{0x11b98, 0x11ba0, 0x11bb0};
    if (!world(game) || slot < 0 || slot >= static_cast<int>(std::size(offsets)) || read<Byte>(game, 0x10c0))
        return nullptr;
    auto* target = read<void*>(game, offsets[slot]);
    return accessible(target, 0x324) ? target : nullptr;
}

bool borderShortcutAvailable(void* game, int slot) { return borderTarget(game, slot) != nullptr; }

bool openBorderShortcut(void* game, int slot)
{
    auto* target = borderTarget(game, slot);
    if (!target || !readyToActivate(game)) return false;
    using OpenWindow = void* (*)(void*, unsigned, void*, int, unsigned, int, int, const wchar_t*, void*);
    reinterpret_cast<OpenWindow>(host->exeBase + openWindowRva)(game, 2, target, 0, 0, 0, 0, nullptr, nullptr);
    return true;
}

bool isFavoriteTool(void* game, const char* key)
{
    if (!world(game) || !key || !key[0] || !accessible(static_cast<const Byte*>(game) + 0x14e18, 0x18)) return false;
    const auto first = read<std::uintptr_t>(game, 0x14e18);
    const auto last = read<std::uintptr_t>(game, 0x14e20);
    constexpr std::size_t stride = 0x104;
    if (!first || last < first || (last - first) % stride) return false;
    const std::size_t count = std::min<std::size_t>((last - first) / stride, 4096);
    for (std::size_t i = 0; i < count; ++i) {
        const auto* entry = reinterpret_cast<const char*>(first + i * stride);
        if (!accessible(entry, stride)) break;
        if (std::strncmp(entry + 4, key, stride - 4) == 0) return true;
    }
    return false;
}

bool toggleFavoriteTool(void* game, const char* key)
{
    if (!world(game) || !key || !key[0]) return false;
    constexpr Byte addFavSig[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x56, 0x57, 0x41, 0x56, 0x48, 0x81};
    constexpr Byte remFavSig[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x20, 0x4c};
    const bool fav = isFavoriteTool(game, key);
    if (fav ? !bytesAt(host, 0x4e3220, remFavSig) : !bytesAt(host, 0x4e3060, addFavSig)) return false;
    if (const auto* active = read<const char*>(game, activeToolOffset);
        active && accessible(active, 64) && std::strncmp(active, key, 64) == 0 &&
        accessible(static_cast<Byte*>(game) + activeToolOffset, sizeof(void*), true)) {
        write<const void*>(game, activeToolOffset, nullptr);
    }
    using FavOp = void (*)(void*, const char*, int);
    function<FavOp>(fav ? 0x4e3220 : 0x4e3060)(game, key, 0);
    return true;
}

} // namespace construction
