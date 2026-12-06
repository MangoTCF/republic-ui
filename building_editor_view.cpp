#include "building_editor_view.h"

#include "building_editor_connections.h"
#include "building_editor_construction.h"
#include "building_editor_effects.h"
#include "building_editor_export.h"
#include "building_editor_misc.h"
#include "building_editor_parts.h"
#include "building_editor_project_delete.h"
#include "building_editor_project_new.h"
#include "building_editor_resources.h"
#include "dialog_view.h"
#include "native_actions.h"
#include "native_render.h"
#include "review_capture.h"
#include "tesmio_api.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <optional>
#include <string>
#include <utility>

namespace live_ui {
namespace {

using Byte = unsigned char;
using EditorGui = void (*)(void*, Byte*, Byte*);
using OpenWindow = void* (*)(void*, unsigned, const void*, int, unsigned, int, int, const wchar_t*, void*);

constexpr std::size_t gameRva = 0xa1ef20, editorGuiRva = 0x0e5b20;
constexpr std::size_t selectedPanelRva = 0xa2b610, systemPageRva = 0xa2b61c, scaleRva = 0x9dc08c;
constexpr std::size_t editorOwnerRva = 0x9e0360, languageRva = 0x9e15a0, languageLookupRva = 0x8b1930;
constexpr std::size_t pickedElement = 0x1c8, usesCustomMesh = 0x1f0, nameForm = 0x580;
constexpr std::size_t projectExported = 0x1f1;
constexpr std::size_t nameDefault = 0x5b0, savedName = 0x5b8, formSelection = 0x7e0;
constexpr std::size_t projectNames = 0x7a0, projectDates = 0x7b8, selectedProject = 0x7e4;
constexpr std::size_t projectPageRva = 0xa29ce8;
constexpr int projectsPerPage = 10;
constexpr std::size_t projectForm = 0x7e8, confirmNew = 0x7ec;
constexpr int imguiProjectModal = 3;
constexpr std::size_t setTextRva = 0x022360, measureTextRva = 0x022f30, refreshProjectsRva = 0x0e16e0;
constexpr std::size_t saveProjectRva = 0x0d2a20, openWindowRva = 0x7242f0;
constexpr std::size_t loadProjectRva = 0x0cde50, copyNameRva = 0x0a8300, releaseNameRva = 0x890c04;
constexpr std::size_t refreshProjectSceneRva = 0x0fc930;
constexpr std::size_t types = 0x5e0, selectedType = 0x610, citizenCapacity = 0x620, qualityOfLiving = 0x624;
constexpr std::size_t workerCount = 0x6ac, mineWorkerMode = 0x618;
constexpr std::size_t typeRefresh = 0x728, firstNumberField = 0x730, secondNumberField = 0x738, storage = 0x778;
constexpr std::size_t nativeNumberRva = 0x116fa0, rebuildPeopleRva = 0x0b2240, clearStorageRva = 0x0c8cf0;
constexpr std::array<std::size_t, 4> resourceVectors{0x648, 0x660, 0x678, 0x690};
constexpr int stationType = 1, residentialType = 2, typeLabelBase = 9000, resetTypeMessage = 0x111bd;
constexpr int workersLabel = 0x1f6b;
constexpr int maxPeopleCount = 99999999; // The native number fields accept at most eight digits.
constexpr int projectStemLimit = 204, projectFolderLimit = 210;

const TsmHost* host = nullptr;
EditorGui stockGui = nullptr;
float (*frameScale)() = nullptr;
void (*applyStyle)() = nullptr;
bool propertiesAvailable = false;
bool workersAvailable = false;
bool resourcesAvailable = false;
bool exportAvailable = false;
bool browserAvailable = false;
bool namingAvailable = false;
bool projectModalsAvailable = false;
bool newProjectAvailable = false;
bool quitProjectAvailable = false;
bool resetTypeAvailable = false;
const char* projectError = nullptr;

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

template<class Function> Function entry(std::size_t rva)
{
    return reinterpret_cast<Function>(host->exeBase + rva);
}

template<std::size_t N> bool bytesAt(std::size_t rva, const Byte (&bytes)[N])
{
    return rva < host->exeSize && N <= host->exeSize - rva && std::memcmp(host->exeBase + rva, bytes, N) == 0;
}

enum class Pane { Other, Project, Properties, Parts, Connections, Construction, Effects, Misc };
enum class Action { None, New, Load, OpenProject, DeleteProject, StockBrowser, Save, SaveAs, CommitName, Back,
                    Export, RemoveExport, Quit, Close, Stock, PreviousType, NextType };
enum class ProjectScreen { Overview, Browser, Name, NativeDelete };
enum class ProjectConfirmation { None, New, Delete, Quit, PreviousType, NextType, ImportNotice };

struct ProjectModal {
    ProjectConfirmation kind = ProjectConfirmation::None;
    void* editor = nullptr;
    const Byte* panel = nullptr;
    std::wstring name;
    std::string body;
};

Pane stockPane = Pane::Other;
Pane popupPane = Pane::Other;
ProjectScreen projectScreen = ProjectScreen::Overview;
std::array<char, 768> projectNameDraft{};
ProjectModal projectModal;
bool resetProjectListScroll = true;

using DrawPane = bool (*)(const TsmHost*, void*);

struct EditorPane {
    Pane pane;
    const char* key;
    const char* title;
    bool (*available)(const TsmHost*);
    DrawPane draw;
};

constexpr std::array editorPanes{
    EditorPane{Pane::Project, "system", "Building editor project", nullptr, nullptr},
    EditorPane{Pane::Properties, "buildingsettings", "Building settings", nullptr, nullptr},
    EditorPane{Pane::Parts, "buildingparts", "Building parts", building_editor_parts::available,
               building_editor_parts::draw},
    EditorPane{Pane::Connections, "buildingconnections", "Building connections", building_editor_connections::available,
               building_editor_connections::draw},
    EditorPane{Pane::Construction, "buildingconstruction", "Building construction", building_editor_construction::available,
               building_editor_construction::draw},
    EditorPane{Pane::Effects, "buildingparticles", "Building particles", building_editor_effects::available,
               building_editor_effects::draw},
    EditorPane{Pane::Misc, "buildingvarious", "Building miscellaneous", building_editor_misc::available,
               building_editor_misc::draw},
};

std::array<bool, editorPanes.size()> availablePanes{};

const EditorPane* selectedEditorPane(const Byte* panel)
{
    if (!panel) return nullptr;
    for (std::size_t index = 0; index < editorPanes.size(); ++index) {
        const auto& candidate = editorPanes[index];
        const auto length = std::strlen(candidate.key) + 1;
        if (availablePanes[index] && host->readablePtr(panel, length + 1) &&
            std::memcmp(panel + 1, candidate.key, length) == 0) return &candidate;
    }
    return nullptr;
}

struct Edit {
    Action action = Action::None;
    std::optional<int> capacity;
    std::optional<float> quality;
    std::optional<int> workers;
    bool captureEscape = false;
};

struct NativeList {
    std::uintptr_t first = 0;
    std::size_t count = 0;
    bool valid = false;
};

NativeList nativeList(const void* owner, std::size_t offset, std::size_t stride)
{
    const auto first = read<std::uintptr_t>(owner, offset);
    const auto end = read<std::uintptr_t>(owner, offset + sizeof(void*));
    const auto limit = read<std::uintptr_t>(owner, offset + 2 * sizeof(void*));
    if (end < first || limit < end || (end - first) % stride || (limit - first) % stride ||
        (limit - first) / stride > 4096 || (limit && !first) ||
        (end != first && !host->readablePtr(reinterpret_cast<const void*>(first), end - first))) return {};
    return {first, (end - first) / stride, true};
}

int catalogType(const NativeList& catalog, int index)
{
    if (!catalog.valid || index < 0 || std::size_t(index) >= catalog.count) return -1;
    return reinterpret_cast<const int*>(catalog.first)[index];
}

std::size_t workersField(const void* editor, int type)
{
    if (!workersAvailable) return 0;
    // The properties branch for mines skips Workers when its mode is zero.
    if (type == 7) return read<int>(editor, mineWorkerMode) ? firstNumberField : 0;

    constexpr std::array<int, 17> firstSlot{
        4, 6, 0xa, 0x11, 0x15, 0x16, 0x18, 0x19, 0x1b, 0x25, 0x27, 0x28, 0x46, 0x5c, 0x61, 0x6c, 0x6d,
    };
    constexpr std::array<int, 7> secondSlot{3, 0x17, 0x1c, 0x29, 0x32, 0x33, 0x34};
    if (std::find(firstSlot.begin(), firstSlot.end(), type) != firstSlot.end()) return firstNumberField;
    if (std::find(secondSlot.begin(), secondSlot.end(), type) != secondSlot.end()) return secondNumberField;
    return 0;
}

const wchar_t* editorText(int id)
{
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Lookup>(host->exeBase, languageLookupRva);
    return lookup ? lookup(host->exeBase + languageRva, id) : nullptr;
}

std::array<char, 768> textUtf8(const wchar_t* name)
{
    std::array<char, 768> result{};
    if (!host->readablePtr(name, 256 * sizeof(wchar_t))) return result;
    const auto* end = std::wmemchr(name, L'\0', 256);
    if (end && end != name)
        WideCharToMultiByte(CP_UTF8, 0, name, int(end - name), result.data(), int(result.size()) - 1, nullptr, nullptr);
    return result;
}

std::array<char, 768> caption(const void* editor)
{
    return textUtf8(read<const wchar_t*>(editor, savedName));
}

bool typeStepClearsResources(int type)
{
    constexpr std::array<int, 8> resetTypes{7, 9, 0x11, 0x28, 0x46, 0x61, 0x62, 0x6c};
    return std::find(resetTypes.begin(), resetTypes.end(), type) != resetTypes.end();
}

void confirmProjectAction(void* editor, ProjectConfirmation kind, const wchar_t* name = nullptr)
{
    const auto* panel = read<const Byte*>(host->exeBase, selectedPanelRva);
    projectModal = {kind, editor, panel, name ? name : L"", {}};
    write(editor, projectForm, imguiProjectModal);
}

bool resetBuildingType(void* editor, int direction)
{
    const auto catalog = nativeList(editor, types, sizeof(int));
    const int current = read<int>(editor, selectedType);
    const int next = current + direction;
    const auto highlights = nativeList(editor, 0x1d8, sizeof(void*));
    const auto visualAreas = nativeList(editor, 0x208, sizeof(void*));
    if (!catalog.valid || current < 0 || std::size_t(current) >= catalog.count ||
        next < 0 || std::size_t(next) >= catalog.count ||
        read<void*>(host->exeBase, editorOwnerRva) != editor || !highlights.valid || !visualAreas.valid) return false;
    for (auto offset : resourceVectors)
        if (!nativeList(editor, offset, sizeof(void*)).valid) return false;
    for (std::size_t i = 0; i < visualAreas.count; ++i) {
        const auto* area = read<const Byte*>(reinterpret_cast<const void*>(visualAreas.first), i * sizeof(void*));
        if (!host->readablePtr(area, 0x1a2)) return false;
        if (!read<Byte>(area, 0x1a1)) continue;
        const auto* vtable = read<const Byte*>(area, 0);
        if (!host->readablePtr(vtable, 0x20) || !read<void*>(vtable, 0x18)) return false;
    }

    write(editor, 0x640, std::uintptr_t{0});
    write(editor, 0x79c, -1);
    entry<void (*)(void*)>(clearStorageRva)(static_cast<Byte*>(editor) + storage);
    for (auto offset : resourceVectors) write(editor, offset + sizeof(void*), read<std::uintptr_t>(editor, offset));
    write(editor, 0x1e0, read<std::uintptr_t>(editor, 0x1d8));
    for (std::size_t i = visualAreas.count; i-- > 0;) {
        const auto begin = read<std::uintptr_t>(editor, 0x208);
        const auto end = read<std::uintptr_t>(editor, 0x210);
        auto** slot = reinterpret_cast<Byte**>(begin) + i;
        auto* area = *slot;
        if (!area || !read<Byte>(area, 0x1a1)) continue;
        const auto* vtable = read<const Byte*>(area, 0);
        const auto destroy = read<void (*)(void*, int)>(vtable, 0x18);
        destroy(area, 1);
        const auto refreshedBegin = read<std::uintptr_t>(editor, 0x208);
        const auto refreshedEnd = read<std::uintptr_t>(editor, 0x210);
        auto** currentSlot = reinterpret_cast<Byte**>(refreshedBegin) + i;
        *currentSlot = nullptr;
        const auto tailBytes = refreshedEnd - reinterpret_cast<std::uintptr_t>(currentSlot + 1);
        if (tailBytes) std::memmove(currentSlot, currentSlot + 1, tailBytes);
        write(editor, 0x210, refreshedEnd - sizeof(void*));
        (void)end;
    }
    write(editor, selectedType, next);
    write<std::uint16_t>(editor, typeRefresh, 0x0101);
    return true;
}

bool stepBuildingType(void* game, void* editor, int direction)
{
    const auto catalog = nativeList(editor, types, sizeof(int));
    const int current = read<int>(editor, selectedType);
    if (!catalog.valid || current < 0 || std::size_t(current) >= catalog.count ||
        read<void*>(host->exeBase, editorOwnerRva) != editor) return false;
    const int next = current + direction;
    if (next < 0 || std::size_t(next) >= catalog.count) return false;

    const auto* choices = reinterpret_cast<const int*>(catalog.first);
    const bool clear = typeStepClearsResources(choices[current]);
    const auto stores = nativeList(editor, storage, 0xe0);
    const auto consumption = nativeList(editor, resourceVectors[0], sizeof(void*));
    const auto production = nativeList(editor, resourceVectors[2], sizeof(void*));
    if (!stores.valid || !consumption.valid || !production.valid) return false;

    if (!clear && (stores.count || consumption.count || production.count)) {
        if (resetTypeAvailable) {
            confirmProjectAction(editor, direction > 0 ? ProjectConfirmation::NextType : ProjectConfirmation::PreviousType);
            return true;
        }
        // The confirmation uses its target as the direction and owns the whole project reset.
        const auto* warning = editorText(resetTypeMessage);
        if (!warning) return false;
        return entry<OpenWindow>(openWindowRva)(game, 1, direction > 0 ? editor : nullptr,
                                               4, 0, 0x11, 0, warning, nullptr) != nullptr;
    }
    if (clear) {
        write(editor, 0x640, std::uintptr_t{0});
        write(editor, 0x79c, -1);
        entry<void (*)(void*)>(clearStorageRva)(static_cast<Byte*>(editor) + storage);
        for (auto offset : resourceVectors) write(editor, offset + sizeof(void*), read<std::uintptr_t>(editor, offset));
    }
    write(editor, selectedType, next);
    write<std::uint16_t>(editor, typeRefresh, 0x0101);
    return true;
}

void applyNumericSettings(void* editor, const Edit& edit)
{
    if (read<void*>(host->exeBase, editorOwnerRva) != editor) return;
    const auto sync = [&](std::size_t offset, float value) {
        auto* field = read<void*>(editor, offset);
        if (!host->readablePtr(field, 0x228) || !host->readablePtr(read<void*>(field, 0x18), 0x70) ||
            !host->readablePtr(read<void*>(field, 0x220), sizeof(void*))) return false;
        entry<void (*)(void*, float)>(nativeNumberRva)(field, value);
        return true;
    };
    if (edit.capacity) {
        // The native text field converts through a float before storing the count.
        const auto capacity = static_cast<int>(static_cast<float>(*edit.capacity));
        if (read<int>(editor, citizenCapacity) != capacity && sync(secondNumberField, float(capacity))) {
            write(editor, citizenCapacity, capacity);
            entry<void (*)(void*)>(rebuildPeopleRva)(editor);
        }
    }
    if (edit.quality && read<float>(editor, qualityOfLiving) != *edit.quality && sync(firstNumberField, *edit.quality))
        write(editor, qualityOfLiving, *edit.quality);
    if (edit.workers) {
        const auto catalog = nativeList(editor, types, sizeof(int));
        const auto field = workersField(editor, catalogType(catalog, read<int>(editor, selectedType)));
        const auto workers = static_cast<int>(static_cast<float>(*edit.workers));
        if (field && read<int>(editor, workerCount) != workers && sync(field, float(workers)))
            write(editor, workerCount, workers);
    }
}

bool openNameForm(void* editor)
{
    const auto* form = read<const Byte*>(editor, nameForm);
    const auto* source = read<const char*>(editor, nameDefault);
    if (!host->readablePtr(form, 0x228) || !host->readablePtr(source, 256) || !std::memchr(source, 0, 256)) return false;
    auto* text = read<void*>(form, 0x18);
    auto* font = read<void*>(form, 0x220);
    const auto width = read<float>(form, 8) - 10.f * read<float>(host->exeBase, scaleRva);
    if (!host->readablePtr(text, 0x70) || !host->readablePtr(font, sizeof(void*)) || !std::isfinite(width) || width <= 0.f)
        return false;
    std::array<wchar_t, 256> name{};
    if (!MultiByteToWideChar(CP_ACP, 0, source, -1, name.data(), int(name.size()))) return false;

    write(editor, projectForm, 2);
    entry<void (*)(void*, const wchar_t*)>(setTextRva)(text, name.data());
    entry<void (*)(void*, void*, float, void*, void*, void*)>(measureTextRva)(text, font, width, nullptr, nullptr, nullptr);
    write<void*>(editor, pickedElement, nullptr);
    entry<void (*)(void*)>(refreshProjectsRva)(editor);
    return true;
}

const wchar_t* projectAt(const NativeList& projects, int index)
{
    if (!projects.valid || index < 0 || std::size_t(index) >= projects.count) return nullptr;
    auto* name = read<const wchar_t*>(reinterpret_cast<const void*>(projects.first), std::size_t(index) * sizeof(void*));
    return host->readablePtr(name, 256 * sizeof(wchar_t)) && std::wmemchr(name, L'\0', 256) ? name : nullptr;
}

std::wstring projectFile(const wchar_t* name)
{
    if (!name || !*name || std::wcspbrk(name, L"\\/:") || std::wcscmp(name, L".") == 0 || std::wcscmp(name, L"..") == 0)
        return {};
    const int bytes = WideCharToMultiByte(CP_ACP, 0, name, -1, nullptr, 0, nullptr, nullptr);
    if (!bytes || bytes > projectFolderLimit + 1) return {};
    return std::wstring(L"media_soviet\\buildingeditor\\userbuildings\\") + name + L"\\element_script.ini";
}

bool projectExists(const wchar_t* name)
{
    const auto path = projectFile(name);
    if (path.empty()) return false;
    const auto attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

void captureImportNotices(void* game, void* editor)
{
    constexpr Byte releaseCode[]{0x48, 0x8b, 0xcb, 0xe8, 0xdc, 0x78, 0xb5, 0xff, 0xba, 0xd8,
                                 0x06, 0x00, 0x00, 0x48, 0x8b, 0xcb, 0xe8, 0x33, 0x0d, 0x17, 0x00};
    constexpr std::size_t windowsOffset = 0xcb60, windowSize = 0x6d8;
    if (!projectModalsAvailable || !bytesAt(0x71febc, releaseCode)) return;
    const auto list = nativeList(game, windowsOffset, sizeof(void*));
    if (!list.valid || !list.count) return;
    std::string combined;
    std::size_t i = 0;
    while (i < list.count) {
        const auto cur = nativeList(game, windowsOffset, sizeof(void*));
        if (!cur.valid || i >= cur.count) break;
        auto* win = read<Byte*>(reinterpret_cast<const void*>(cur.first), i * sizeof(void*));
        if (!win || !host->readablePtr(win, windowSize) || win[0] || win[1] ||
            read<int>(win, 0x34) != 1 || read<int>(win, 0x248) != 4 ||
            read<int>(win, 0x23c) != 0 || read<const void*>(win, 0x240) != nullptr) {
            ++i;
            continue;
        }
        const int locale = read<int>(win, 0x238);
        const auto* inlineBody = reinterpret_cast<const wchar_t*>(win + 0x38);
        std::string message;
        if (std::wmemchr(inlineBody, L'\0', (0x240 - 0x38) / sizeof(wchar_t)) && *inlineBody)
            message = textUtf8(inlineBody).data();
        else if (locale > 0)
            message = textUtf8(editorText(locale)).data();
        if (message.empty()) {
            ++i;
            continue;
        }
        if (!combined.empty()) combined += "\n\n";
        combined += message;
        entry<void (*)(const void*)>(0x2777a0)(win);
        entry<void (*)(const void*, std::size_t)>(0x890c04)(win, windowSize);
        auto* slot = reinterpret_cast<Byte*>(cur.first) + i * sizeof(void*);
        std::memmove(slot, slot + sizeof(void*), (cur.count - i - 1) * sizeof(void*));
        write<std::uintptr_t>(game, windowsOffset + sizeof(void*), cur.first + (cur.count - 1) * sizeof(void*));
    }
    if (!combined.empty()) {
        const auto* panel = read<const Byte*>(host->exeBase, selectedPanelRva);
        projectModal = {ProjectConfirmation::ImportNotice, editor, panel, {}, std::move(combined)};
        write(editor, projectForm, 1);
    }
}

bool loadProject(void* game, void* editor, const wchar_t* name)
{
    const auto path = projectFile(name);
    if (path.empty()) return false;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    // Keep the selected script available while the native loader tears down the old model.
    entry<void (*)(void*, const wchar_t*)>(loadProjectRva)(editor, name);
    CloseHandle(file);
    captureImportNotices(game, editor);
    return true;
}

bool saveNamedProject(void* editor)
{
    const auto* name = read<const wchar_t*>(editor, savedName);
    const auto path = projectFile(name);
    if (path.empty()) return false;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    else {
        const auto error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return false;
    }
    entry<void (*)(void*)>(saveProjectRva)(editor);
    WIN32_FILE_ATTRIBUTE_DATA status{};
    return GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &status) &&
           !(status.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && (status.nFileSizeHigh || status.nFileSizeLow);
}

void prepareBrowser(void* editor)
{
    entry<void (*)(void*)>(refreshProjectsRva)(editor);
    write<void*>(editor, pickedElement, nullptr);
    write<Byte>(editor, formSelection, 0);
    resetProjectListScroll = true;
}

void openProjectName(void* editor)
{
    const auto* name = read<const char*>(editor, nameDefault);
    std::array<wchar_t, 256> wide{};
    if (host->readablePtr(name, 256) && std::memchr(name, 0, 256))
        MultiByteToWideChar(CP_ACP, 0, name, -1, wide.data(), int(wide.size()));
    projectNameDraft.fill(0);
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), -1, projectNameDraft.data(), int(projectNameDraft.size()), nullptr, nullptr);
    write<void*>(editor, pickedElement, nullptr);
    projectScreen = ProjectScreen::Name;
}

bool saveProjectName(void* editor)
{
    std::array<wchar_t, 256> wide{};
    std::array<char, 256> filtered{};
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, projectNameDraft.data(), -1, wide.data(), int(wide.size())) ||
        !WideCharToMultiByte(CP_ACP, 0, wide.data(), -1, filtered.data(), int(filtered.size()), nullptr, nullptr)) return false;
    // The native serializer has 272 bytes for the path, including its generated folder prefix.
    if (std::strlen(filtered.data()) > projectStemLimit) {
        projectError = "The project name is too long.";
        return false;
    }
    constexpr std::uint64_t replaced = 0xd4008404fffffffeULL;
    for (char& byte : filtered) {
        const auto value = static_cast<unsigned char>(byte);
        if ((value < 64 && (replaced >> value & 1)) || value == '\\' || value == '|') byte = '_';
    }
    auto* nextName = entry<char* (*)(const char*)>(copyNameRva)(filtered.data());
    if (!nextName) return false;
    const auto release = entry<void (*)(void*)>(releaseNameRva);
    auto* previousName = read<char*>(editor, nameDefault);
    auto* previousFolder = read<wchar_t*>(editor, savedName);
    const auto previouslyExported = read<Byte>(editor, projectExported);
    write(editor, nameDefault, nextName);
    write<void*>(editor, savedName, nullptr);
    write<Byte>(editor, projectExported, 0);
    entry<void (*)(void*)>(saveProjectRva)(editor);
    auto* result = read<wchar_t*>(editor, savedName);
    if (!projectExists(result)) {
        write(editor, nameDefault, previousName);
        write(editor, savedName, previousFolder);
        write(editor, projectExported, previouslyExported);
        release(nextName);
        if (result) release(result);
        return false;
    }
    if (previousName) release(previousName);
    if (previousFolder) release(previousFolder);
    entry<void (*)(void*)>(refreshProjectSceneRva)(editor);
    return true;
}

void finishProjectName(void* editor)
{
    if (projectScreen == ProjectScreen::Name)
        entry<void (*)(void*)>(refreshProjectSceneRva)(editor);
    projectScreen = ProjectScreen::Overview;
}

void apply(void* game, void* editor, Byte* closePanel, Pane pane, Action action)
{
    if (pane == Pane::Project && action != Action::None) projectError = nullptr;
    switch (action) {
    case Action::None: return;
    case Action::New:
        write<void*>(editor, pickedElement, nullptr);
        write<Byte>(editor, formSelection, 0);
        if (newProjectAvailable) confirmProjectAction(editor, ProjectConfirmation::New);
        else write<Byte>(editor, confirmNew, 1);
        return;
    case Action::Load:
        prepareBrowser(editor);
        if (browserAvailable) projectScreen = ProjectScreen::Browser;
        else write(editor, projectForm, 1);
        return;
    case Action::OpenProject:
    case Action::DeleteProject: {
        const auto projects = nativeList(editor, projectNames, sizeof(void*));
        const auto* name = projectAt(projects, read<int>(editor, selectedProject));
        if (!projectExists(name)) {
            prepareBrowser(editor);
            projectError = "The project file is no longer available.";
        } else if (action == Action::DeleteProject && projectModalsAvailable) {
            confirmProjectAction(editor, ProjectConfirmation::Delete, name);
        } else if (action == Action::DeleteProject) {
            // Let the game confirm deletion and handle the project directory it owns.
            write(editor, projectForm, 1);
            write<Byte>(editor, formSelection, 1);
            projectScreen = ProjectScreen::NativeDelete;
        } else {
            if (loadProject(game, editor, name)) projectScreen = ProjectScreen::Overview;
            else projectError = "The project file could not be opened.";
        }
        return;
    }
    case Action::StockBrowser:
        write(editor, projectForm, 1);
        projectScreen = ProjectScreen::Overview;
        return;
    case Action::Save:
        if (read<const wchar_t*>(editor, savedName)) {
            if (!saveNamedProject(editor)) projectError = "The project could not be saved.";
            return;
        }
        break;
    case Action::SaveAs:
        if (read<Byte>(editor, usesCustomMesh)) return;
        break;
    case Action::CommitName:
        if (saveProjectName(editor)) projectScreen = ProjectScreen::Overview;
        else if (!projectError) projectError = "The project could not be saved with that name.";
        return;
    case Action::Back:
        finishProjectName(editor);
        return;
    case Action::Export:
    case Action::RemoveExport:
        if (exportAvailable && !building_editor_export::setIncluded(host, editor, action == Action::Export))
            projectError = action == Action::Export ? "The building could not be exported." : "The building could not be removed.";
        return;
    case Action::Quit:
        if (quitProjectAvailable) confirmProjectAction(editor, ProjectConfirmation::Quit);
        else entry<OpenWindow>(openWindowRva)(game, 1, nullptr, 4, 0, 4, 0, nullptr, nullptr);
        return;
    case Action::Close:
        if (pane == Pane::Project) finishProjectName(editor);
        *closePanel = 1;
        return;
    case Action::Stock:
        stockPane = pane;
        return;
    case Action::PreviousType:
    case Action::NextType:
        if (!stepBuildingType(game, editor, action == Action::NextType ? 1 : -1)) stockPane = pane;
        return;
    }
    if (namingAvailable) openProjectName(editor);
    else if (!openNameForm(editor)) stockPane = pane;
}

void positionEditorPane(float widthEm = 19.f)
{
    const auto display = ImGui::GetIO().DisplaySize;
    const float em = ImGui::GetFontSize();
    const float width = std::min(em * widthEm, display.x - 2.f * em);
    ImGui::SetNextWindowPos({display.x - width - em, em * 5.f}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({width, 0.f}, ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints({width, 0.f}, {width, std::max(em, display.y - 6.f * em)});
    ImGui::PushStyleColor(ImGuiCol_TitleBg, ImGui::GetStyleColorVec4(ImGuiCol_Header));
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive, ImGui::GetStyleColorVec4(ImGuiCol_HeaderHovered));
}

constexpr auto paneFlags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
                           ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;

Action drawProjectBrowser(void* editor)
{
    const auto projects = nativeList(editor, projectNames, sizeof(void*));
    const auto dates = nativeList(editor, projectDates, sizeof(SYSTEMTIME));
    int current = read<int>(editor, selectedProject);
    Action action = Action::None;
    ImGui::SeparatorText("Saved projects");
    const int count = int(projects.count);
    const int lastPage = std::max(0, count - 1) / projectsPerPage;
    int page = std::clamp(read<int>(host->exeBase, projectPageRva), 0, lastPage);
    if (lastPage > 0) {
        int next = page;
        ImGui::BeginDisabled(page == 0);
        if (ImGui::Button("Previous page")) --next;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::Text("%d / %d", page + 1, lastPage + 1);
        ImGui::SameLine();
        ImGui::BeginDisabled(page == lastPage);
        if (ImGui::Button("Next page")) ++next;
        ImGui::EndDisabled();
        if (next != page) {
            page = next;
            write(host->exeBase, projectPageRva, page);
            current = -1;
            write(editor, selectedProject, current);
            resetProjectListScroll = true;
        }
    }
    if (!projects.count) {
        ImGui::TextDisabled("No saved projects");
        review::nameHoverRegion("No saved projects");
    }
    const int first = page * projectsPerPage;
    const int pageRows = std::min(count - first, projectsPerPage);
    const auto visibleRows = float(std::clamp(pageRows, 1, 10));
    const auto rowHeight = 2.f * ImGui::GetTextLineHeightWithSpacing();
    const auto listBottom = ImGui::GetIO().DisplaySize.y - ImGui::GetFontSize() -
                            ImGui::GetStyle().WindowPadding.y - 2.f * ImGui::GetFrameHeightWithSpacing();
    const auto listHeight = std::max(rowHeight, std::min(visibleRows * rowHeight, listBottom - ImGui::GetCursorScreenPos().y));
    if (projects.count && std::exchange(resetProjectListScroll, false)) ImGui::SetNextWindowScroll({-1.f, 0.f});
    if (projects.count && ImGui::BeginChild("##saved building projects", {0.f, listHeight})) {
        ImGuiListClipper clipper;
        clipper.Begin(pageRows, rowHeight);
        while (clipper.Step()) {
            for (int index = first + clipper.DisplayStart; index < first + clipper.DisplayEnd; ++index) {
                const auto* full = projectAt(projects, index);
                const auto* name = full ? std::wcschr(full, L'_') : nullptr;
                const auto title = textUtf8(name && name[1] ? name + 1 : full);
                const auto folder = textUtf8(full);
                ImGui::PushID(index);
                if (ImGui::Selectable(title.front() ? title.data() : "Unnamed project", index == current,
                                      ImGuiSelectableFlags_AllowDoubleClick, {0.f, ImGui::GetTextLineHeight()})) {
                    current = index;
                    write(editor, selectedProject, index);
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) action = Action::OpenProject;
                }
                review::nameItem(folder.data());
                if (folder.front()) itemTooltip("%s", folder.data());
                if (dates.valid && std::size_t(index) < dates.count) {
                    const auto date = read<SYSTEMTIME>(reinterpret_cast<const void*>(dates.first), std::size_t(index) * sizeof(SYSTEMTIME));
                    ImGui::TextDisabled("%04u-%02u-%02u %02u:%02u  ·  %s", unsigned(date.wYear), unsigned(date.wMonth),
                                        unsigned(date.wDay), unsigned(date.wHour), unsigned(date.wMinute), folder.data());
                } else if (folder.front()) {
                    ImGui::TextDisabled("%s", folder.data());
                } else {
                    ImGui::Dummy({0.f, ImGui::GetTextLineHeight()});
                }
                ImGui::PopID();
            }
        }
    }
    if (projects.count) ImGui::EndChild();
    ImGui::BeginDisabled(!projectAt(projects, current));
    if (ImGui::Button("Open project")) action = Action::OpenProject;
    ImGui::SameLine();
    if (ImGui::Button("Delete project...")) action = Action::DeleteProject;
    ImGui::EndDisabled();
    if (ImGui::Button("Back")) action = Action::Back;
    ImGui::SameLine();
    if (ImGui::Button("Stock project browser")) action = Action::StockBrowser;
    return action;
}

Action drawProjectName()
{
    ImGui::TextUnformatted("Project name");
    ImGui::SetNextItemWidth(-1.f);
    Action action = ImGui::InputText("##project name", projectNameDraft.data(), projectNameDraft.size(),
                                     ImGuiInputTextFlags_EnterReturnsTrue) ? Action::CommitName : Action::None;
    review::nameItem("Project name");
    if (ImGui::Button("Save project copy")) action = Action::CommitName;
    ImGui::SameLine();
    if (ImGui::Button("Back")) action = Action::Back;
    return action;
}

Action drawProjectOverview(const void* editor)
{
    Action action = Action::None;
    const auto name = caption(editor);
    ImGui::TextWrapped("%s", name.front() ? name.data() : "Unsaved project");
    ImGui::Separator();
    if (ImGui::Button("New building", {-1.f, 0.f})) action = Action::New;
    if (ImGui::Button("Load building", {-1.f, 0.f})) action = Action::Load;
    if (ImGui::Button("Save", {-1.f, 0.f})) action = Action::Save;
    ImGui::BeginDisabled(read<Byte>(editor, usesCustomMesh) != 0);
    if (ImGui::Button("Save as", {-1.f, 0.f})) action = Action::SaveAs;
    ImGui::EndDisabled();
    if (exportAvailable) {
        const bool included = building_editor_export::included(editor);
        const char* label = included ? "Remove from game" : "Export to game";
        const auto translated = textUtf8(editorText(included ? 0x111c4 : 0x111c3));
        ImGui::BeginDisabled(!read<const wchar_t*>(editor, savedName));
        if (ImGui::Button(translated.front() ? translated.data() : label, {-1.f, 0.f}))
            action = included ? Action::RemoveExport : Action::Export;
        review::nameItem(label);
        ImGui::EndDisabled();
    }
    ImGui::Spacing();
    if (ImGui::Button("Stock project tools", {-1.f, 0.f})) action = Action::Stock;
    if (ImGui::Button("Quit to menu", {-1.f, 0.f})) action = Action::Quit;
    return action;
}

Edit drawProject(void* editor)
{
    positionEditorPane(projectScreen == ProjectScreen::Browser ? 30.f : 19.f);
    bool visible = true;
    Edit edit;
    const bool composing = ImGui::GetIO().WantTextInput;
    if (ImGui::Begin("Building editor project", &visible, paneFlags)) {
        if (projectError) {
            ImGui::TextWrapped("%s", projectError);
            review::nameHoverRegion(projectError);
        }
        if (projectScreen == ProjectScreen::Browser) edit.action = drawProjectBrowser(editor);
        else if (projectScreen == ProjectScreen::Name) edit.action = drawProjectName();
        else edit.action = drawProjectOverview(editor);
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    if (!visible) edit.action = Action::Close;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        edit.captureEscape = composing;
        if (!composing) edit.action = projectScreen == ProjectScreen::Overview ? Action::Close : Action::Back;
    }
    return edit;
}

std::string projectText(int id, const char* fallback)
{
    const auto text = textUtf8(editorText(id));
    return text.front() ? text.data() : fallback;
}

DialogAction drawProjectModal()
{
    Dialog dialog;
    dialog.kind = DialogKind::BuildingEditorProjectConfirmation;
    dialog.cancel = projectText(0x26a, "Cancel");
    switch (projectModal.kind) {
    case ProjectConfirmation::New:
        dialog.title = projectText(0x11188, "New building");
        dialog.body = projectText(0x11189, "Really start a new project?");
        dialog.accept = "Start new project";
        break;
    case ProjectConfirmation::Delete:
        dialog.title = projectText(0x11180, "Delete building");
        dialog.body = projectText(0x11181, "Really delete this building?") + "\n" + textUtf8(projectModal.name.c_str()).data();
        dialog.accept = "Delete project";
        break;
    case ProjectConfirmation::Quit:
        dialog.title = projectText(0x28c, "Quit to menu");
        dialog.body = projectText(0x28d, "Really quit to menu?");
        dialog.accept = dialog.title;
        break;
    case ProjectConfirmation::PreviousType:
    case ProjectConfirmation::NextType:
        dialog.title = projectText(0x11185, "Building type");
        dialog.body = projectText(resetTypeMessage, "Change building type?\n(all settings will reset)");
        dialog.accept = "Change type";
        break;
    case ProjectConfirmation::ImportNotice:
        dialog.title = projectText(0x11182, "Load building");
        dialog.body = projectModal.body;
        dialog.accept = "OK";
        dialog.cancel.clear();
        break;
    case ProjectConfirmation::None:
        return DialogAction::None;
    }
    return drawDialog(host, dialog, false);
}

void finishProjectModal(void* game, void* editor, DialogAction action)
{
    if (action != DialogAction::Accept && action != DialogAction::Cancel) return;
    const auto modal = std::move(projectModal);
    projectModal = {};
    write(editor, projectForm, 0);
    const bool accept = action == DialogAction::Accept;
    if (modal.kind == ProjectConfirmation::Quit) {
        if (!finishBuildingEditorQuit(host, game, accept)) projectError = "The editor could not return to the menu.";
    } else if (accept && modal.kind == ProjectConfirmation::New) {
        if (!building_editor_project_new::reset(host, editor)) projectError = "The editor could not start a new project.";
    } else if (accept && modal.kind == ProjectConfirmation::Delete) {
        if (!building_editor_project_delete::remove(host, modal.name.c_str()))
            projectError = "The project could not be deleted. Check its files and permissions.";
        prepareBrowser(editor);
    } else if (accept && (modal.kind == ProjectConfirmation::PreviousType || modal.kind == ProjectConfirmation::NextType)) {
        resetBuildingType(editor, modal.kind == ProjectConfirmation::NextType ? 1 : -1);
    }
}

Edit drawProperties(void* editor)
{
    positionEditorPane();
    bool visible = true;
    Edit edit;
    const auto heading = textUtf8(editorText(0x11184));
    const bool composing = ImGui::GetIO().WantTextInput;
    if (ImGui::Begin(heading.front() ? heading.data() : "Building settings", &visible, paneFlags)) {
        const auto catalog = nativeList(editor, types, sizeof(int));
        const int index = read<int>(editor, selectedType);
        const int type = catalogType(catalog, index);
        if (type >= 0 && type <= 0x7f) {
            const auto group = textUtf8(editorText(0x11185));
            ImGui::SeparatorText(group.front() ? group.data() : "Building type");
            const auto name = textUtf8(editorText(typeLabelBase + type));
            ImGui::TextWrapped("%s", name.front() ? name.data() : "Unknown building type");
            review::nameHoverRegion(name.front() ? name.data() : "Unknown building type");

            ImGui::BeginDisabled(index == 0);
            if (ImGui::ArrowButton("##previous type", ImGuiDir_Left)) edit.action = Action::PreviousType;
            review::nameItem("Previous building type");
            itemTooltip("%s", "Previous building type");
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(std::size_t(index + 1) == catalog.count);
            if (ImGui::ArrowButton("##next type", ImGuiDir_Right)) edit.action = Action::NextType;
            review::nameItem("Next building type");
            itemTooltip("%s", "Next building type");
            ImGui::EndDisabled();

            const bool hasWorkers = workersField(editor, type) != 0;
            const bool hasCitizenCapacity = type == stationType || type == residentialType;
            if (hasWorkers) {
                ImGui::Spacing();
                const auto label = textUtf8(editorText(workersLabel));
                ImGui::TextUnformatted(label.front() ? label.data() : "Workers");
                int workers = read<int>(editor, workerCount);
                ImGui::SetNextItemWidth(-1.f);
                if (ImGui::InputInt("##editor workers", &workers, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue))
                    edit.workers = std::clamp(workers, 0, maxPeopleCount);
                review::nameItem("Workers");
            }
            if (hasCitizenCapacity) {
                ImGui::Spacing();
                const auto label = textUtf8(editorText(0x1119d));
                ImGui::TextUnformatted(label.front() ? label.data() : "Citizen Capacity");
                int capacity = read<int>(editor, citizenCapacity);
                ImGui::SetNextItemWidth(-1.f);
                if (ImGui::InputInt("##citizen capacity", &capacity, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue))
                    edit.capacity = std::clamp(capacity, 0, maxPeopleCount);
                review::nameItem("Citizen capacity");
            }
            if (type == residentialType) {
                const auto label = textUtf8(editorText(0x1120b));
                ImGui::TextUnformatted(label.front() ? label.data() : "Quality of living (0-100)");
                float quality = read<float>(editor, qualityOfLiving);
                ImGui::SetNextItemWidth(-1.f);
                if (ImGui::InputFloat("##quality of living", &quality, 0.f, 0.f, "%.1f",
                                      ImGuiInputTextFlags_EnterReturnsTrue) && std::isfinite(quality))
                    edit.quality = std::clamp(quality, 0.f, 100.f);
                review::nameItem("Quality of living");
            }
            if (hasWorkers || hasCitizenCapacity) ImGui::TextDisabled("Press Enter to apply");
            if (resourcesAvailable) building_editor_resources::draw(host, editor, type);
        }
        ImGui::Spacing();
        if (ImGui::Button("Stock building settings", {-1.f, 0.f})) edit.action = Action::Stock;
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    if (!visible || (!composing && ImGui::IsKeyPressed(ImGuiKey_Escape, false))) edit.action = Action::Close;
    return edit;
}

Edit drawAdditionalPane(const EditorPane& pane, void* editor)
{
    positionEditorPane();
    bool visible = true;
    Edit edit;
    const bool composing = ImGui::GetIO().WantTextInput;
    const bool hadPopup = popupPane == pane.pane;
    if (ImGui::Begin(pane.title, &visible, paneFlags) && pane.draw(host, editor)) edit.action = Action::Stock;
    ImGui::End();
    ImGui::PopStyleColor(2);
    const bool popupOpen = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    popupPane = popupOpen ? pane.pane : Pane::Other;
    const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    edit.captureEscape = escape && (composing || hadPopup);
    if (!visible || (escape && !edit.captureEscape)) edit.action = Action::Close;
    return edit;
}

void editorGui(void* editor, Byte* allowScene, Byte* closePanel)
{
    const auto scale = frameScale();
    const bool validEditor = host->readablePtr(editor, confirmNew + 1) && read<void*>(host->exeBase, editorOwnerRva) == editor;
    const auto form = validEditor ? read<int>(editor, projectForm) : 0;
    const bool modal = projectModal.editor == editor && validEditor && form == imguiProjectModal;
    if (!modal && projectModal.editor) projectModal = {};
    const auto* panel = modal ? projectModal.panel : read<const Byte*>(host->exeBase, selectedPanelRva);
    const auto* selected = selectedEditorPane(panel);
    const Pane pane = selected ? selected->pane : Pane::Other;
    if (validEditor && projectScreen == ProjectScreen::NativeDelete && !read<Byte>(editor, formSelection)) {
        if (read<int>(editor, projectForm) == 1) write(editor, projectForm, 0);
        projectScreen = ProjectScreen::Browser;
    }
    if (pane != Pane::Project || !validEditor) {
        projectError = nullptr;
        projectScreen = ProjectScreen::Overview;
    }
    if (pane != stockPane) stockPane = Pane::Other;
    if (pane != popupPane) popupPane = Pane::Other;
    auto* game = host->exeBase + gameRva;
    if (scale <= 0.f || pane == Pane::Other || pane == stockPane ||
        (pane == Pane::Project && read<int>(host->exeBase, systemPageRva) != -1) ||
        !validEditor || !allowScene || !closePanel ||
        (!modal && read<int>(editor, projectForm)) || read<Byte>(editor, confirmNew) || native::frontWindow(game) ||
        (pane == Pane::Properties && read<Byte>(editor, typeRefresh)) ||
        !beginFrame(host, scale)) {
        popupPane = Pane::Other;
        releaseInput();
        stockGui(editor, allowScene, closePanel);
        return;
    }

    // The native empty selection still initializes the two frame outputs and keeps the editor scene intact.
    write<const Byte*>(host->exeBase, selectedPanelRva, nullptr);
    stockGui(editor, allowScene, closePanel);
    write(host->exeBase, selectedPanelRva, panel);
    applyStyle();
    if (modal) {
        const auto action = drawProjectModal();
        endFrame();
        *allowScene = 0;
        discardClick(host);
        finishProjectModal(game, editor, action);
        return;
    }
    const auto edit = pane == Pane::Project ? drawProject(editor) :
                      pane == Pane::Properties ? drawProperties(editor) : drawAdditionalPane(*selected, editor);
    endFrame();
    if (capturesMouse() || capturesTextInput() || edit.action != Action::None || edit.captureEscape ||
        edit.capacity || edit.quality || edit.workers) {
        *allowScene = 0;
        discardClick(host);
    }
    if (edit.action == Action::None && pane == Pane::Properties) applyNumericSettings(editor, edit);
    apply(game, editor, closePanel, pane, edit.action);
}

} // namespace

bool installBuildingEditor(const TsmHost* loader, float (*scale)(), void (*style)())
{
    host = loader;
    frameScale = scale;
    applyStyle = style;
    constexpr Byte gui[]{0x40,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8d,0xac,0x24,0xf0,0xcf,0xff,0xff};
    constexpr Byte guiCall[]{0x4c,0x8d,0x85,0x80,0x00,0x00,0x00,0x48,0x8d,0x55,0xf0,0x49,0x8b,0xcc,0xe8,0x65,0x3c,0x02,0x00};
    constexpr Byte setText[]{0x48,0x89,0x6c,0x24,0x18,0x57,0x48,0x83,0xec,0x20};
    constexpr Byte measureText[]{0x40,0x53,0x55,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x81,0xec,0x70,0x02,0x00,0x00};
    constexpr Byte refresh[]{0x4c,0x8b,0xdc,0x55,0x41,0x54,0x49,0x8d,0xab,0xa8,0xf5,0xff,0xff};
    constexpr Byte save[]{0x40,0x55,0x57,0x41,0x56,0x41,0x57,0x48,0x8d,0xac,0x24,0x48,0xfc,0xff,0xff};
    constexpr Byte open[]{0x48,0x8b,0xc4,0x44,0x89,0x48,0x20,0x89,0x50,0x10};
    constexpr Byte typeStep[]{0xff,0x86,0x10,0x06,0x00,0x00,0x66,0xc7,0x86,0x28,0x07,0x00,0x00,0x01,0x01};
    constexpr Byte typeName[]{0xff,0x15,0xbf,0x65,0x7c,0x00};
    constexpr Byte clearStorage[]{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57};
    constexpr Byte rebuildPeople[]{0x40,0x55,0x56,0x57,0x41,0x56,0x48,0x8d,0x6c,0x24,0xc1};
    constexpr Byte setNumber[]{0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x30,0x0f,0x57,0xdb};
    if (!frameScale || !applyStyle || !bytesAt(0x0c1ea8, guiCall) || !bytesAt(setTextRva, setText) ||
        !bytesAt(measureTextRva, measureText) || !bytesAt(refreshProjectsRva, refresh) ||
        !bytesAt(saveProjectRva, save) || !bytesAt(openWindowRva, open)) return false;
    propertiesAvailable = bytesAt(0x0eafa4, typeStep) && bytesAt(0x0eb36b, typeName) &&
                          bytesAt(clearStorageRva, clearStorage) && bytesAt(rebuildPeopleRva, rebuildPeople) &&
                          bytesAt(nativeNumberRva, setNumber);
    constexpr Byte mineWorkerGuard[]{0x83,0xfa,0x07,0x75,0x0d,0x83,0xbe,0x18,0x06,0x00,0x00,0x00};
    constexpr Byte workerDestination[]{0x48,0x8d,0x86,0xac,0x06,0x00,0x00};
    constexpr Byte workerFirstSlot[]{0x48,0x8b,0x96,0x30,0x07,0x00,0x00,0xe8};
    constexpr Byte workerSecondSlot[]{0x48,0x8b,0x96,0x38,0x07,0x00,0x00,0xe8};
    workersAvailable = propertiesAvailable && bytesAt(0x0ee69b, mineWorkerGuard) &&
                       bytesAt(0x0ec44e, workerDestination) && bytesAt(0x0ec46e, workerFirstSlot) &&
                       bytesAt(0x0efeaf, workerDestination) && bytesAt(0x0efecf, workerSecondSlot);
    exportAvailable = building_editor_export::available(host);
    resourcesAvailable = building_editor_resources::available(host);
    constexpr Byte load[]{0x40,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57};
    constexpr Byte copyName[]{0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0xd9};
    constexpr Byte releaseName[]{0xe9,0x17,0x01,0x00,0x00};
    constexpr Byte refreshScene[]{0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x30};
    browserAvailable = bytesAt(loadProjectRva, load);
    namingAvailable = bytesAt(copyNameRva, copyName) && bytesAt(releaseNameRva, releaseName) &&
                      bytesAt(refreshProjectSceneRva, refreshScene);
    constexpr Byte blockScene[]{0x45,0x39,0xbc,0x24,0xe8,0x07,0x00,0x00,0x0f,0x85,0x36,0x0f,0x00,0x00};
    constexpr Byte formDispatch[]{0x41,0x8b,0x84,0x24,0xe8,0x07,0x00,0x00,0x83,0xf8,0x01,0x75,0x0a};
    constexpr Byte secondForm[]{0x83,0xf8,0x02,0x75,0x08};
    projectModalsAvailable = bytesAt(0x0b5a2c, blockScene) && bytesAt(0x0c1f2c, formDispatch) && bytesAt(0x0c1f43, secondForm);
    newProjectAvailable = projectModalsAvailable && building_editor_project_new::available(host);
    quitProjectAvailable = projectModalsAvailable && buildingEditorQuitAvailable(host);
    constexpr Byte resetType[]{0x40,0x55,0x56,0x48,0x81,0xec,0x88,0x00,0x00,0x00,0x48,0x8b,0xf2,0x48,0x8b,0xe9};
    resetTypeAvailable = propertiesAvailable && projectModalsAvailable && bytesAt(0x83fbe0, resetType);
    for (std::size_t index = 0; index < editorPanes.size(); ++index) {
        const auto& pane = editorPanes[index];
        availablePanes[index] = pane.available ? pane.available(host) : pane.pane != Pane::Properties || propertiesAvailable;
    }
    void* trampoline = nullptr;
    const bool attached = host->installInlineHook(host->exeBase + editorGuiRva, reinterpret_cast<void*>(editorGui),
                                                  &trampoline, gui, sizeof gui, "Republic UI building editor panes");
    stockGui = reinterpret_cast<EditorGui>(trampoline);
    return attached;
}

} // namespace live_ui
