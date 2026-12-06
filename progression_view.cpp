#include "progression_view.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <optional>
#include <string_view>
#include <utility>

#include <windows.h>

#include "imgui.h"
#include "native_render.h"
#include "review_capture.h"
#include "tesmio_api.h"
#include "workshop_metadata.h"

namespace live_ui {
namespace {

using Byte = unsigned char;
using BuildMenu = void (*)(void*);

constexpr std::size_t gameRva = 0xa1ef20;
constexpr std::size_t worldLoaded = 0x9dec98;
constexpr std::size_t pendingLoad = 0x9dec9a;
constexpr std::size_t selectorOffset = 0x5074;
constexpr std::size_t pressedOffset = 0x5068;
constexpr std::size_t selectedOffset = 0x506c;
constexpr std::size_t headingOffset = 0x4e5c;
constexpr std::size_t rowCountOffset = 0x11e0;
constexpr std::size_t rowsOffset = 0x11e4;
constexpr std::size_t rowStride = 0x204;
constexpr std::size_t textCapacity = 0x200 / sizeof(wchar_t);
constexpr std::size_t maxRows = (headingOffset - rowsOffset) / rowStride;
constexpr int workshopSelector = 0x14;
constexpr int workshopItemsSelector = 0x15;
constexpr int workshopUploadSelector = 0x16;
constexpr int creditsSelector = 0x0a;

struct MenuSite {
    int selector;
    std::size_t rva;
    int heading;
};

constexpr MenuSite sites[]{
    {0x13, 0x27f3f0, 0x2f7},
    {0x1e, 0x27d8a0, 0x9b6d},
    {0x1f, 0x27e320, 0x9b6e},
    {0x20, 0x27eec0, 0x9b6f},
    {0x62, 0x29dda0, 0x25f},
    {workshopSelector, 0x27fe70, 0x9c40},
    {creditsSelector, 0x2878b0, 0x25b},
};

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

BuildMenu stockBuilder(const TsmHost* host, const void* game, int& selector)
{
    if (!host || !host->exeBase || host->exeSize != 0xae9000 || game != host->exeBase + gameRva ||
        read<Byte>(host->exeBase, worldLoaded) || read<Byte>(host->exeBase, pendingLoad) ||
        read<Byte>(game, 0xadd0) || read<int>(game, 0x5480) > 0) return nullptr;
    selector = read<int>(game, selectorOffset);
    const auto* site = std::find_if(std::begin(sites), std::end(sites), [&](const MenuSite& entry) {
        return entry.selector == selector;
    });
    if (site == std::end(sites)) return nullptr;

    auto* entry = host->exeBase + site->rva;
    if (selector == workshopSelector) {
        constexpr Byte signature[]{0x40, 0x53, 0x41, 0x57, 0x48, 0x83, 0xec, 0x48, 0x48, 0x8b, 0xd9};
        const auto* workshop = read<const Byte*>(game, 0xd448);
        if (!workshop || !host->readablePtr(workshop, 0x34) || read<int>(workshop, 0x30)) return nullptr;
        return std::memcmp(entry, signature, sizeof signature) ? nullptr : reinterpret_cast<BuildMenu>(entry);
    }
    if (selector == creditsSelector) {
        constexpr Byte signature[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0xf3, 0x0f, 0x10, 0x0d};
        return std::memcmp(entry, signature, sizeof signature) ? nullptr : reinterpret_cast<BuildMenu>(entry);
    }

    const bool campaign = selector == 0x62;
    const bool category = selector == 0x13;
    const std::array<Byte, 23> signature{
        0x48, 0x89, 0x5c, 0x24, Byte(campaign ? 0x10 : 8), 0x48, 0x89, 0x74, 0x24, Byte(campaign ? 0x18 : 0x10),
        0x57, 0x48, 0x83, 0xec, Byte(campaign || category ? 0x30 : 0x20), 0x48, 0x8b, 0xd9, 0xba,
        Byte(site->heading), Byte(site->heading >> 8), 0, 0,
    };
    return std::memcmp(entry, signature.data(), signature.size()) ? nullptr : reinterpret_cast<BuildMenu>(entry);
}

void buildRows(BuildMenu builder, void* game, int row)
{
    const int pressed = read<int>(game, pressedOffset);
    const int selected = read<int>(game, selectedOffset);
    write(game, rowCountOffset, 0);
    write(game, pressedOffset, row >= 0 ? 1 : 0);
    write(game, selectedOffset, row);
    builder(game);
    write(game, pressedOffset, pressed);
    write(game, selectedOffset, selected);
}

std::string utf8(const wchar_t* text, std::size_t limit)
{
    const auto* end = text ? std::wmemchr(text, L'\0', limit) : nullptr;
    if (!end || end == text) return {};
    const int length = static_cast<int>(end - text);
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr);
    if (!bytes) return {};
    std::string result(static_cast<std::size_t>(bytes), '\0');
    if (!WideCharToMultiByte(CP_UTF8, 0, text, length, result.data(), bytes, nullptr, nullptr)) return {};
    return result;
}

std::string localized(const TsmHost* host, int id, std::size_t capacity = textCapacity)
{
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Lookup>(host->exeBase, 0x8b1930);
    const auto* text = lookup ? lookup(host->exeBase + 0x9e15a0, id) : nullptr;
    return text && host->readablePtr(text, capacity * sizeof(wchar_t)) ? utf8(text, capacity) : std::string{};
}

std::vector<CreditLine> readCredits(const TsmHost* host)
{
    const auto body = localized(host, 0x256, 10000);
    if (body.empty()) return {};

    std::vector<CreditLine> lines;
    std::string_view remaining(body);
    while (!remaining.empty()) {
        const auto next = remaining.find('\n');
        auto current = remaining.substr(0, next);
        if (!current.empty() && current.back() == '\r') current.remove_suffix(1);
        const bool heading = current.find('$') != std::string_view::npos;
        auto& line = lines.emplace_back(CreditLine{std::string(current), heading});
        line.text.erase(std::remove(line.text.begin(), line.text.end(), '$'), line.text.end());
        if (next == std::string_view::npos) break;
        remaining.remove_prefix(next + 1);
    }
    return lines;
}

bool locked(const void* game, int selector, int status)
{
    // The native row renderer gates campaign status 2 while cheats are off.
    return selector == 0x62 && status == 2 && !read<Byte>(game, 9);
}

constexpr std::size_t workshopOwnerOffset = 0xd448, workshopSourceOffset = 0x5c8c;
constexpr std::size_t workshopConfirmOffset = 0x5c98, workshopItemBytes = 0x1d910;
constexpr std::size_t workshopItemsPerPage = 12, maxWorkshopItems = 16384;
constexpr std::size_t workshopFilteredOffset = 0x18, workshopPageOffset = 0x5c90;
constexpr std::size_t workshopLastPageOffset = 0x5c94, workshopCategoryOffset = 0xad24;
constexpr std::size_t configRva = 0xa07fd0;

struct WorkshopSetting {
    const char* key;
    int locale;
    const char* fallback;
    WorkshopAction action;
};

std::array<WorkshopSetting, 3> workshopSettings(bool subscribed)
{
    using Action = WorkshopAction;
    return {{
        subscribed ? WorkshopSetting{"DISABLESUBSCRIBED", 0x9ca8, "Disable subscribed items", Action::ToggleSource}
                   : WorkshopSetting{"DISABLEWORKSHOP", 0x9ca7, "Disable workshop items", Action::ToggleSource},
        {"WORKSHOP_ENUMERATE_USED_ONLY", 0x9c60, "Enable only used items", Action::ToggleUsedOnly},
        {"WORKSHOPADVANCEDLOG", 0x9ca9, "Debug logging", Action::ToggleDebugLog},
    }};
}

struct WorkshopRows {
    const Byte* const* items = nullptr;
    std::size_t count = 0;
    bool valid = false;
};

struct WorkshopItem {
    const Byte* record;
    std::wstring_view title;
    std::uint64_t id, bytes;
    int category;
};

struct WorkshopMetadataDraft {
    const Byte* record = nullptr;
    std::wstring path;
    std::string source, originalTitle, originalDescription, error;
    workshop_metadata::Document document;
    std::array<char, 1024> title{};
    std::array<char, 7999> description{};
};

struct WorkshopBrowseState {
    const void* owner = nullptr;
    const Byte* selected = nullptr;
    std::uint64_t selectedId = 0;
    std::array<char, 96> search{};
    int category = -1, sort = 1;
    std::size_t page = 0;
    bool subscribed = false, ascending = true, nativeControls = false, confirmUnsubscribe = false;
    std::optional<WorkshopMetadataDraft> metadata;
    std::string metadataError;
};

WorkshopBrowseState workshopBrowse;

struct WorkshopUploadState {
    const void* owner = nullptr;
    void* record = nullptr;
    bool creating = false;
    bool nativeControls = false;
    bool synced = false;
    std::array<char, 256> title{};
    std::array<char, 16384> description{};
    std::string statusError;
};

WorkshopUploadState workshopUploadState;

constexpr std::size_t workshopCreatingOffset = 0x5c9d, workshopModalOffset = 0x5ca0;
constexpr std::size_t workshopModalBodyOffset = 0x5ca4, workshopModalTitleOffset = 0x64a4;
constexpr std::size_t workshopDescOffset = 0x6ca4, workshopTitleOffset = 0xab24;
constexpr std::size_t workshopTagsOffset = 0xad28, workshopVisibilityOffset = 0xad8c;
constexpr std::size_t workshopPreviewOffset = 0xad98;
constexpr std::size_t workshopActiveRecordRva = 0x9e03f8;
constexpr std::size_t workshopCreatingAsyncRva = 0x9e039e;
constexpr std::size_t workshopUploadingAsyncRva = 0x9e039f;
constexpr std::size_t workshopDeletingAsyncRva = 0x9e03bc;
constexpr std::size_t workshopRecordBytes = 0xb4118;

void openExternalUrl(const char* url)
{
    if (!url || !*url) return;
    HMODULE shell = GetModuleHandleA("shell32.dll");
    if (!shell) shell = LoadLibraryA("shell32.dll");
    if (!shell) return;
    using Exec = HINSTANCE(WINAPI*)(HWND, LPCSTR, LPCSTR, LPCSTR, LPCSTR, INT);
    const auto exec = reinterpret_cast<Exec>(reinterpret_cast<void*>(GetProcAddress(shell, "ShellExecuteA")));
    if (exec) exec(nullptr, "open", url, nullptr, "", SW_SHOW);
}

std::size_t boundedWideLength(const wchar_t* text, std::size_t limit)
{
    const auto* end = text ? std::wmemchr(text, L'\0', limit) : nullptr;
    return end ? static_cast<std::size_t>(end - text) : limit;
}

void* steamInterface(const TsmHost* host, std::size_t contextRva)
{
    constexpr Byte steamSite[]{0x48, 0x8d, 0x0d, 0xef, 0x92, 0x15, 0x00, 0xff, 0x15, 0xc1, 0x02, 0x03, 0x00};
    if (!host || !host->exeBase || std::memcmp(host->exeBase + 0x882e92, steamSite, sizeof steamSite)) return nullptr;
    const auto init = read<void** (*)(void*)>(host->exeBase, 0x8b3160);
    if (!init) return nullptr;
    void** slot = init(const_cast<Byte*>(host->exeBase) + contextRva);
    if (!slot || !host->readablePtr(slot, sizeof(void*)) || !*slot || !host->readablePtr(*slot, sizeof(void*)))
        return nullptr;
    return *slot;
}

void writeWideBuffer(void* dst, std::size_t offset, std::size_t capacity, const wchar_t* src)
{
    auto* out = reinterpret_cast<wchar_t*>(static_cast<Byte*>(dst) + offset);
    if (!capacity) return;
    if (!src) {
        out[0] = L'\0';
        return;
    }
    std::size_t i = 0;
    while (i + 1 < capacity && src[i] != L'\0') {
        out[i] = src[i];
        ++i;
    }
    out[i] = L'\0';
}

void writeWideUtf8(void* dst, std::size_t offset, std::size_t capacity, const char* src)
{
    auto* out = reinterpret_cast<wchar_t*>(static_cast<Byte*>(dst) + offset);
    if (!capacity) return;
    if (!src || !*src) {
        out[0] = L'\0';
        return;
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, src, -1, out, static_cast<int>(capacity));
    if (n <= 0) out[0] = L'\0';
    else out[std::min(static_cast<std::size_t>(n - 1), capacity - 1)] = L'\0';
}

const wchar_t* localizedWide(const TsmHost* host, int id)
{
    using Lookup = const wchar_t* (*)(const void*, int);
    const auto lookup = read<Lookup>(host->exeBase, 0x8b1930);
    const auto* text = lookup && id > 0 ? lookup(host->exeBase + 0x9e15a0, id) : nullptr;
    return text && host->readablePtr(text, sizeof(wchar_t)) ? text : nullptr;
}

void setUploadModal(const TsmHost* host, void* game, int state, int titleId, int bodyId, int errorCode = 0)
{
    write(game, workshopModalOffset, state);
    writeWideBuffer(game, workshopModalTitleOffset, 512, localizedWide(host, titleId));
    writeWideBuffer(game, workshopModalBodyOffset, 1024, localizedWide(host, bodyId));
    if (errorCode > 1) {
        auto* body = reinterpret_cast<wchar_t*>(static_cast<Byte*>(game) + workshopModalBodyOffset);
        const std::size_t len = boundedWideLength(body, 960);
        wchar_t suffix[64]{};
        std::swprintf(suffix, std::size(suffix), L"\r\n\r\n(Error code %d)", errorCode);
        writeWideBuffer(body, len * sizeof(wchar_t), 1024 - len, suffix);
    }
}

void applySteamResultModal(const TsmHost* host, void* game, int failTitleId, int resultCode, int errorCode)
{
    switch (resultCode) {
    case 1: setUploadModal(host, game, 1, failTitleId, 0x9c73, errorCode); break;
    case 2: setUploadModal(host, game, 1, failTitleId, 0x9c74, errorCode); break;
    case 3: setUploadModal(host, game, 1, failTitleId, 0x9c75, errorCode); break;
    case 4: setUploadModal(host, game, 1, failTitleId, 0x9c77, errorCode); break;
    case 5: setUploadModal(host, game, 2, failTitleId, 0x9c79, errorCode); break;
    case 6: setUploadModal(host, game, 1, failTitleId, 0x9c78, errorCode); break;
    case 7: setUploadModal(host, game, 1, failTitleId, 0x9c76, errorCode); break;
    default: break;
    }
}

const void* workshopUploadOwner(const TsmHost* host, const void* game)
{
    constexpr Byte dispatch[]{0x83, 0xf8, 0x16, 0x75, 0x08, 0x48, 0x8b, 0xcf, 0xe8, 0x17, 0x6e, 0x00, 0x00};
    constexpr Byte body[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7c, 0x24};
    if (!host || !host->exeBase || !host->readablePtr || host->exeSize != 0xae9000 || game != host->exeBase + gameRva ||
        read<Byte>(host->exeBase, worldLoaded) || read<Byte>(host->exeBase, pendingLoad) ||
        read<int>(game, selectorOffset) != workshopUploadSelector || read<Byte>(game, 0xadd0) ||
        read<int>(game, 0x5480) >= 0 ||
        std::memcmp(host->exeBase + 0x27cb3c, dispatch, sizeof dispatch) ||
        std::memcmp(host->exeBase + 0x283960, body, sizeof body)) return nullptr;
    const void* owner = read<const void*>(game, workshopOwnerOffset);
    if (!owner || !host->readablePtr(owner, 0xe8)) return nullptr;
    return owner;
}

WorkshopRows workshopRows(const TsmHost* host, const void* owner)
{
    const auto first = read<std::uintptr_t>(owner, 0), end = read<std::uintptr_t>(owner, sizeof(void*));
    if (end < first || (end - first) % sizeof(void*) || (end - first) / sizeof(void*) > maxWorkshopItems ||
        (end != first && (!first || !host->readablePtr(reinterpret_cast<const void*>(first), end - first)))) return {};
    return {reinterpret_cast<const Byte* const*>(first), (end - first) / sizeof(void*), true};
}

const void* workshopOwner(const TsmHost* host, const void* game)
{
    constexpr Byte dispatch[]{0x83, 0xf8, 0x15, 0x75, 0x0a, 0x48, 0x8b, 0xcf, 0xe8, 0x46, 0x3c, 0, 0};
    constexpr Byte body[]{0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x70, 0x18, 0x48, 0x89, 0x78, 0x20};
    if (!host || !host->exeBase || !host->readablePtr || host->exeSize != 0xae9000 || game != host->exeBase + gameRva ||
        read<Byte>(host->exeBase, worldLoaded) || read<Byte>(host->exeBase, pendingLoad) ||
        read<int>(game, selectorOffset) != workshopItemsSelector || read<Byte>(game, 0xadd0) ||
        read<int>(game, 0x5480) >= 0 || read<int>(game, workshopConfirmOffset) >= 0 ||
        std::memcmp(host->exeBase + 0x27cb2d, dispatch, sizeof dispatch) ||
        std::memcmp(host->exeBase + 0x280780, body, sizeof body)) return nullptr;
    const void* owner = read<const void*>(game, workshopOwnerOffset);
    if (!owner || !host->readablePtr(owner, 0x34) || read<int>(owner, 0x30) || !workshopRows(host, owner).valid) return nullptr;
    return owner;
}

constexpr std::size_t metadataTitleOffset = 0x70, metadataDescriptionOffset = 0x270;
constexpr std::size_t metadataIdOffset = 0x40f0, metadataOwnerOffset = 0x40f8, metadataDirectoryOffset = 0x4100;
constexpr std::size_t metadataDescriptionCapacity = (metadataIdOffset - metadataDescriptionOffset) / sizeof(wchar_t);

const Byte* workshopMetadataRecord(const TsmHost* host, const WorkshopPage& page, const Byte* record, std::uint64_t id)
{
    if (!record || !id || page.subscribed || !host->readablePtr(page.owner, 0x74) || read<int>(page.owner, 0x70))
        return nullptr;
    const auto rows = workshopRows(host, page.owner);
    if (!rows.count || std::find(rows.items, rows.items + rows.count, record) == rows.items + rows.count ||
        !host->readablePtr(record, workshopItemBytes) || record[0] || read<std::uint64_t>(record, metadataIdOffset) != id)
        return nullptr;
    return record;
}

std::wstring workshopMetadataPath(const TsmHost* host, const Byte* record, std::uint64_t id)
{
    constexpr Byte resolveSite[]{0xff, 0x15, 0x28, 0x09, 0x03, 0};
    if (std::memcmp(host->exeBase + 0x880aa2, resolveSite, sizeof resolveSite)) return {};
    const std::string folder = "workshop_wip/" + std::to_string(id);
    if (std::memcmp(record + metadataDirectoryOffset, folder.c_str(), folder.size() + 1)) return {};
    const auto resolve = read<void (*)(char*, const char*)>(host->exeBase, 0x8b13d0);
    if (!resolve) return {};
    const auto nativePath = folder + "/workshopconfig.ini";
    char resolved[4608]{};
    resolve(resolved, nativePath.c_str());
    wchar_t wide[1024]{}, full[1024]{}, executable[1024]{};
    if (!MultiByteToWideChar(CP_ACP, 0, resolved, -1, wide, std::size(wide))) return {};
    const auto length = GetFullPathNameW(wide, std::size(full), full, nullptr);
    const auto moduleLength = GetModuleFileNameW(reinterpret_cast<HMODULE>(host->exeBase), executable, std::size(executable));
    if (!length || length >= std::size(full) || !moduleLength || moduleLength >= std::size(executable)) return {};
    std::wstring root(executable, moduleLength);
    const auto file = root.find_last_of(L"\\/");
    if (file == std::wstring::npos) return {};
    root.resize(file + 1);
    for (const auto& directory : {std::wstring(L"media_soviet"), std::wstring(L"workshop_wip"), std::to_wstring(id)}) {
        root += directory;
        const auto attributes = GetFileAttributesW(root.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return {};
        root += L'\\';
    }
    root += L"workshopconfig.ini";
    return CompareStringOrdinal(root.c_str(), -1, full, -1, TRUE) == CSTR_EQUAL ? root : std::wstring{};
}

struct WorkshopFile {
    HANDLE handle = INVALID_HANDLE_VALUE;
    WorkshopFile(const wchar_t* path, DWORD access, DWORD share, DWORD mode)
        : handle(CreateFileW(path, access, share, nullptr, mode, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)) {}
    WorkshopFile(const WorkshopFile&) = delete;
    WorkshopFile& operator=(const WorkshopFile&) = delete;
    ~WorkshopFile() { close(); }
    explicit operator bool() const { return handle != INVALID_HANDLE_VALUE; }
    void close() {
        if (*this) CloseHandle(std::exchange(handle, INVALID_HANDLE_VALUE));
    }
};

std::optional<std::string> readWorkshopMetadata(const WorkshopFile& file, BY_HANDLE_FILE_INFORMATION& identity)
{
    if (!file || GetFileType(file.handle) != FILE_TYPE_DISK || !GetFileInformationByHandle(file.handle, &identity) ||
        (identity.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        identity.nFileSizeHigh || !identity.nFileSizeLow || identity.nFileSizeLow > 256 * 1024) return std::nullopt;
    std::string source(identity.nFileSizeLow, '\0');
    DWORD readBytes = 0;
    if (!ReadFile(file.handle, source.data(), identity.nFileSizeLow, &readBytes, nullptr) ||
        readBytes != identity.nFileSizeLow) return std::nullopt;
    return source;
}

bool replaceWorkshopMetadata(const std::wstring& path, const std::string& value, const BY_HANDLE_FILE_INFORMATION& expected)
{
    const auto temp = path + L".republic-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    WorkshopFile replacement(temp.c_str(), GENERIC_WRITE, 0, CREATE_NEW);
    if (!replacement) return false;
    DWORD written = 0;
    const auto bytes = static_cast<DWORD>(value.size());
    const bool ready = WriteFile(replacement.handle, value.data(), bytes, &written, nullptr) &&
        written == bytes && FlushFileBuffers(replacement.handle);
    replacement.close();
    BY_HANDLE_FILE_INFORMATION identity{};
    WorkshopFile target(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, OPEN_EXISTING);
    const bool sameFile = ready && target && GetFileInformationByHandle(target.handle, &identity) &&
        identity.dwVolumeSerialNumber == expected.dwVolumeSerialNumber &&
        identity.nFileIndexHigh == expected.nFileIndexHigh && identity.nFileIndexLow == expected.nFileIndexLow;
    // Wine refuses to replace an open destination even when the handle allows deletion.
    target.close();
    if (sameFile && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temp.c_str());
    return false;
}

bool writableWorkshopMemory(const void* ptr, std::size_t bytes)
{
    MEMORY_BASIC_INFORMATION memory{};
    if (!ptr || !VirtualQuery(ptr, &memory, sizeof memory) || memory.State != MEM_COMMIT || memory.Protect & PAGE_GUARD)
        return false;
    const auto offset = reinterpret_cast<std::uintptr_t>(ptr) - reinterpret_cast<std::uintptr_t>(memory.BaseAddress);
    return offset < memory.RegionSize && bytes <= memory.RegionSize - offset &&
        (memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}

bool workshopMetadataMatches(const WorkshopMetadataDraft& draft, const Byte* record)
{
    return read<std::uint64_t>(record, metadataOwnerOffset) == draft.document.owner &&
        utf8(reinterpret_cast<const wchar_t*>(record + metadataTitleOffset), textCapacity) == draft.originalTitle &&
        utf8(reinterpret_cast<const wchar_t*>(record + metadataDescriptionOffset), metadataDescriptionCapacity) == draft.originalDescription;
}

bool openWorkshopMetadata(const TsmHost* host, const WorkshopPage& page)
{
    const auto id = workshopBrowse.selectedId;
    const auto* record = workshopMetadataRecord(host, page, workshopBrowse.selected, id);
    if (!record) return false;
    WorkshopMetadataDraft draft;
    draft.record = record;
    draft.path = workshopMetadataPath(host, record, id);
    WorkshopFile file(draft.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, OPEN_EXISTING);
    BY_HANDLE_FILE_INFORMATION identity{};
    auto source = readWorkshopMetadata(file, identity);
    if (!source) return false;
    const auto document = workshop_metadata::parse(*source);
    if (!document || document->id != id) return false;
    draft.originalTitle = workshop_metadata::lineEndings(document->title.value(*source), false);
    draft.originalDescription = workshop_metadata::lineEndings(document->description.value(*source), false);
    draft.document = *document;
    if (draft.originalTitle.size() >= draft.title.size() || draft.originalDescription.size() >= draft.description.size() ||
        !workshopMetadataMatches(draft, record)) return false;
    draft.source = std::move(*source);
    std::memcpy(draft.title.data(), draft.originalTitle.c_str(), draft.originalTitle.size() + 1);
    std::memcpy(draft.description.data(), draft.originalDescription.c_str(), draft.originalDescription.size() + 1);
    workshopBrowse.metadata = std::move(draft);
    return true;
}

bool applyWorkshopMetadata(const TsmHost* host, const WorkshopPage& page)
{
    if (!workshopBrowse.metadata) return false;
    auto& draft = *workshopBrowse.metadata;
    const auto* record = workshopMetadataRecord(host, page, draft.record, draft.document.id);
    if (!record || !workshopMetadataMatches(draft, record) ||
        draft.path != workshopMetadataPath(host, record, draft.document.id)) {
        draft.error = "The local item changed. Reopen its metadata editor.";
        return false;
    }
    const std::string_view title(draft.title.data()), description(draft.description.data());
    wchar_t wideTitle[textCapacity]{}, wideDescription[metadataDescriptionCapacity]{};
    const auto titleSize = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, draft.title.data(), -1,
                                              wideTitle, std::size(wideTitle));
    const auto descriptionSize = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, draft.description.data(), -1,
                                                    wideDescription, std::size(wideDescription));
    if (!titleSize || !descriptionSize || (titleSize > 46 && title != draft.originalTitle) ||
        !workshop_metadata::supportedText(title, false) || !workshop_metadata::supportedText(description, true)) {
        draft.error = "Enter a title of up to 45 characters. The title and description cannot contain double quotes.";
        return false;
    }
    if (!writableWorkshopMemory(record + metadataTitleOffset, titleSize * sizeof(wchar_t)) ||
        !writableWorkshopMemory(record + metadataDescriptionOffset, descriptionSize * sizeof(wchar_t))) return false;

    WorkshopFile file(draft.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, OPEN_EXISTING);
    BY_HANDLE_FILE_INFORMATION identity{};
    const auto source = readWorkshopMetadata(file, identity);
    if (!source || *source != draft.source) {
        draft.error = "The local metadata file changed. Reopen its metadata editor.";
        return false;
    }
    const auto changed = workshop_metadata::replace(*source, draft.document, title, description);
    file.close();
    if (changed != draft.source && !replaceWorkshopMetadata(draft.path, changed, identity)) {
        draft.error = "The local metadata file could not be saved.";
        return false;
    }
    if (title != draft.originalTitle)
        std::memcpy(const_cast<Byte*>(record) + metadataTitleOffset, wideTitle, titleSize * sizeof(wchar_t));
    if (description != draft.originalDescription)
        std::memcpy(const_cast<Byte*>(record) + metadataDescriptionOffset, wideDescription, descriptionSize * sizeof(wchar_t));
    workshopBrowse.metadata.reset();
    return true;
}

int* workshopSettingValue(const TsmHost* host, const WorkshopSetting& setting)
{
    // Both stock branches call the same configurator lookup and persistence imports.
    constexpr Byte lookupSite[]{0xff, 0x15, 0x85, 0xf5, 0x62, 0};
    constexpr Byte saveSite[]{0xff, 0x15, 0xe0, 0xf4, 0x62, 0};
    if (std::memcmp(host->exeBase + 0x282435, lookupSite, sizeof lookupSite) ||
        std::memcmp(host->exeBase + 0x2824e2, saveSite, sizeof saveSite)) return nullptr;
    auto* config = host->exeBase + configRva;
    if (!host->readablePtr(config, 0xa0)) return nullptr;
    const auto exists = read<bool (*)(void*, const char*)>(host->exeBase, 0x8b1d58);
    const auto lookup = read<int* (*)(void*, const char*)>(host->exeBase, 0x8b19c0);
    const auto save = read<int (*)(void*)>(host->exeBase, 0x8b19c8);
    auto* value = exists && lookup && save && exists(config, setting.key) ? lookup(config, setting.key) : nullptr;
    return writableWorkshopMemory(value, sizeof(int)) && (*value == 0 || *value == 1) ? value : nullptr;
}

struct WorkshopFilteredVector {
    std::uintptr_t first = 0;
    std::size_t capacity = 0;
    bool valid = false;
};

WorkshopFilteredVector workshopFilteredVector(const void* vector)
{
    constexpr auto stride = sizeof(const Byte*);
    if (!writableWorkshopMemory(vector, 3 * stride)) return {};
    const auto first = read<std::uintptr_t>(vector, 0);
    const auto end = read<std::uintptr_t>(vector, stride);
    const auto capacity = read<std::uintptr_t>(vector, 2 * stride);
    if (end < first || capacity < end || first % stride || end % stride || capacity % stride ||
        (capacity - first) / stride > 2 * maxWorkshopItems ||
        (first && !writableWorkshopMemory(reinterpret_cast<const void*>(first), capacity - first)) ||
        (!first && capacity)) return {};
    return {first, (capacity - first) / stride, true};
}

bool workshopRefreshAvailable(const TsmHost* host, const WorkshopPage& page)
{
    constexpr Byte wipCall[]{0x45, 0x33, 0xc9, 0x45, 0x33, 0xc0, 0x33, 0xd2, 0xe8, 0x86, 0x05, 0x60, 0};
    constexpr Byte subCall[]{0x45, 0x33, 0xc9, 0x45, 0x33, 0xc0, 0x33, 0xd2, 0xe8, 0x8a, 0x02, 0x60, 0};
    constexpr Byte refresh[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7c, 0x24, 0x20};
    constexpr Byte reserve[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18};
    return !(page.subscribed ? std::memcmp(host->exeBase + 0x282209, subCall, sizeof subCall)
                             : std::memcmp(host->exeBase + 0x281f0d, wipCall, sizeof wipCall)) &&
        !std::memcmp(host->exeBase + 0x8824a0, refresh, sizeof refresh) &&
        !std::memcmp(host->exeBase + 0x004410, reserve, sizeof reserve) &&
        workshopFilteredVector(static_cast<const Byte*>(page.owner) + workshopFilteredOffset).valid;
}

void rebuildWorkshopStockRows(const TsmHost* host, void* game, const WorkshopPage& page, void* vector)
{
    const auto rows = workshopRows(host, page.owner);
    if (!rows.valid) return;
    const int category = read<int>(game, workshopCategoryOffset);
    std::vector<const Byte*> filtered;
    for (std::size_t i = 0; i < rows.count; ++i) {
        const auto* row = rows.items[i];
        if (row && host->readablePtr(row, 8) && (row[0] != 0) == page.subscribed &&
            (category < 0 || category >= 8 || read<int>(row, 4) == category)) filtered.push_back(row);
    }

    auto destination = workshopFilteredVector(vector);
    if (!destination.valid) return;
    if (destination.capacity < filtered.size()) {
        const auto reserve = reinterpret_cast<void (*)(void*, std::size_t)>(host->exeBase + 0x004410);
        reserve(vector, filtered.size());
        destination = workshopFilteredVector(vector);
    }
    if (!destination.valid || destination.capacity < filtered.size()) return;
    const auto bytes = filtered.size() * sizeof(const Byte*);
    if (bytes) std::memcpy(reinterpret_cast<void*>(destination.first), filtered.data(), bytes);
    write(vector, sizeof(void*), destination.first + bytes);
    write(game, workshopLastPageOffset, static_cast<int>(filtered.size() / workshopItemsPerPage));
}

bool applyWorkshopSetting(const TsmHost* host, void* game, const WorkshopPage& page, WorkshopAction action)
{
    const auto settings = workshopSettings(page.subscribed);
    const auto setting = std::find_if(settings.begin(), settings.end(), [action](const auto& entry) {
        return entry.action == action;
    });
    if (setting == settings.end()) return false;
    auto* value = workshopSettingValue(host, *setting);
    if (!value || *value != page.settings[setting - settings.begin()]) return false;
    const bool refreshSource = action == WorkshopAction::ToggleSource;
    void* owner = const_cast<void*>(page.owner);
    auto* vector = static_cast<Byte*>(owner) + workshopFilteredOffset;
    if (refreshSource && !workshopRefreshAvailable(host, page)) return false;

    *value = 1 - *value;
    const auto save = read<int (*)(void*)>(host->exeBase, 0x8b19c8);
    save(host->exeBase + configRva);
    if (refreshSource) {
        // The rescan frees the master records. Clear the borrowed stock rows before it runs.
        workshopBrowse.selected = nullptr;
        workshopBrowse.selectedId = 0;
        workshopBrowse.page = 0;
        write(vector, sizeof(void*), read<std::uintptr_t>(vector, 0));
        write(game, workshopPageOffset, 0);
        write(game, workshopLastPageOffset, 0);
        const auto refresh = reinterpret_cast<void (*)(void*, char, char, char)>(host->exeBase + 0x8824a0);
        refresh(owner, 0, 0, 0);
        if (workshopOwner(host, game) == owner && read<int>(game, workshopSourceOffset) == int(page.subscribed))
            rebuildWorkshopStockRows(host, game, page, vector);
    }
    return true;
}

std::string workshopLabel(const TsmHost* host, int key, const char* fallback)
{
    auto label = localized(host, key);
    return label.empty() ? fallback : label;
}

WorkshopAction drawWorkshopMetadata(const TsmHost* host, WorkshopMetadataDraft& draft)
{
    ImGui::TextUnformatted("Title");
    ImGui::SetNextItemWidth(-1.f);
    ImGui::InputText("##Workshop metadata title", draft.title.data(), draft.title.size());
    review::nameItem("Workshop item title");
    ImGui::TextUnformatted("Description");
    const float footer = ImGui::GetTextLineHeightWithSpacing() + ImGui::GetFrameHeightWithSpacing();
    ImGui::InputTextMultiline("##Workshop metadata description", draft.description.data(), draft.description.size(),
                              {-1.f, std::max(ImGui::GetTextLineHeight() * 3.f, ImGui::GetContentRegionAvail().y - footer)});
    review::nameItem("Workshop item description");
    if (!draft.error.empty()) {
        ImGui::TextWrapped("%s", draft.error.c_str());
        review::nameItem(draft.error.c_str());
    }
    const bool changed = draft.originalTitle != draft.title.data() || draft.originalDescription != draft.description.data();
    ImGui::BeginDisabled(!changed);
    const bool apply = ImGui::Button("Save local metadata");
    ImGui::SameLine();
    if (ImGui::Button("Revert changes")) {
        std::memcpy(draft.title.data(), draft.originalTitle.c_str(), draft.originalTitle.size() + 1);
        std::memcpy(draft.description.data(), draft.originalDescription.c_str(), draft.originalDescription.size() + 1);
        draft.error.clear();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(workshopLabel(host, 0x26a, "Cancel").c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        return WorkshopAction::CancelMetadata;
    return apply ? WorkshopAction::ApplyMetadata : WorkshopAction::None;
}

std::string workshopCategory(const TsmHost* host, int category)
{
    constexpr const char* names[]{"Text modification", "Vehicle skin", "Vehicle", "Building", "Landscape", "Building skin",
                                  "Building editor parts", "Script"};
    if (category < 0) return workshopLabel(host, 0x9c44, "All items");
    if (category >= static_cast<int>(std::size(names))) return "Uncategorized";
    return workshopLabel(host, 0x9c45 + category, names[category]);
}

bool workshopNameMatches(std::wstring_view name, std::wstring_view search)
{
    if (search.empty()) return true;
    for (std::size_t i = 0; i + search.size() <= name.size(); ++i) {
        if (CompareStringOrdinal(name.data() + i, static_cast<int>(search.size()), search.data(),
                                 static_cast<int>(search.size()), TRUE) == CSTR_EQUAL) return true;
    }
    return false;
}

std::vector<WorkshopItem> filteredWorkshopItems(const TsmHost* host, const WorkshopPage& page)
{
    const auto rows = workshopRows(host, page.owner);
    wchar_t search[96]{};
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, workshopBrowse.search.data(), -1, search, std::size(search));
    std::vector<WorkshopItem> items;
    for (std::size_t i = 0; i < rows.count; ++i) {
        const auto* record = rows.items[i];
        if (!record || !host->readablePtr(record, workshopItemBytes) || (record[0] != 0) != page.subscribed) continue;
        const int category = read<int>(record, 4);
        if (workshopBrowse.category >= 0 && category != workshopBrowse.category) continue;
        const auto* start = reinterpret_cast<const wchar_t*>(record + 0x70);
        const auto* end = std::wmemchr(start, L'\0', textCapacity);
        if (!end) continue;
        const std::wstring_view name(start, static_cast<std::size_t>(end - start));
        if (workshopNameMatches(name, search))
            items.push_back({record, name, read<std::uint64_t>(record, 0x40f0), read<std::uint64_t>(record, 0x1d908), category});
    }
    std::stable_sort(items.begin(), items.end(), [](const WorkshopItem& a, const WorkshopItem& b) {
        const auto& left = workshopBrowse.ascending ? a : b;
        const auto& right = workshopBrowse.ascending ? b : a;
        if (workshopBrowse.sort == 0) return left.title < right.title;
        if (workshopBrowse.sort == 2) return left.bytes < right.bytes;
        return left.id < right.id;
    });
    return items;
}

std::string workshopItemName(const WorkshopItem& item)
{
    if (!item.title.empty()) return utf8(item.title.data(), item.title.size() + 1);
    return item.id ? "Item " + std::to_string(item.id) : "Unnamed item";
}

void workshopReadout(const std::string& text)
{
    ImGui::TextWrapped("%s", text.c_str());
    review::nameHoverRegion(text.c_str());
}

Sprite workshopPreview(const TsmHost* host, const WorkshopPage& page, const Byte* record)
{
    const auto* path = reinterpret_cast<const char*>(record + 0x4500);
    const auto* end = static_cast<const char*>(std::memchr(path, 0, 256));
    if (!end) return {};
    const std::string_view filename(path, static_cast<std::size_t>(end - path));
    const std::string_view folder = page.subscribed ? "workshop_subscribed/" : "workshop_wip/";
    constexpr std::string_view suffix = "/previewimage.png";
    if (filename.size() <= folder.size() + suffix.size() || filename.substr(0, folder.size()) != folder ||
        filename.substr(filename.size() - suffix.size()) != suffix ||
        filename.find_first_not_of("0123456789", folder.size()) != filename.size() - suffix.size()) return {};

    // The game's image loader resolves the subscribed folder through its local Steam path map.
    using Create = void* (*)(void*, const char*);
    const auto create = read<Create>(host->exeBase, 0x8b1518);
    auto* texture = create ? create(host->exeBase + 0xa34d90, path) : nullptr;
    if (!texture || !host->readablePtr(texture, sizeof(void*))) return {};
    const auto* vtable = read<const Byte*>(texture, 0);
    if (!vtable || !host->readablePtr(vtable, 0x18)) return {};
    using Load = void (*)(void*, const char*, int, int, int, int);
    const auto load = read<Load>(vtable, 0x10);
    if (!load) return {};
    load(texture, path, 0, 0, 1, 0);
    return managedSprite(host, texture);
}

void workshopDetails(const TsmHost* host, const WorkshopPage& page, const WorkshopItem& item)
{
    const auto name = workshopItemName(item);
    ImGui::TextWrapped("%s", name.c_str());
    workshopReadout(workshopCategory(host, item.category));
    if (item.id) workshopReadout(workshopLabel(host, 0x9c86, "Item ID:") + " " + std::to_string(item.id));
    const auto size = workshopLabel(host, 0x9e36, "Size") + "  ";
    if (item.bytes >= 1048576) workshopReadout(size + std::to_string(item.bytes >> 20) + " MB");
    else if (item.bytes >= 1024) workshopReadout(size + std::to_string(item.bytes >> 10) + " kB");
    else workshopReadout(size + std::to_string(item.bytes) + " B");
    if (!page.subscribed) {
        constexpr const char* visibility[]{"Unpublished", "Friends only", "Public"};
        const int status = read<int>(item.record, 0x6c);
        if (status >= 0 && status < static_cast<int>(std::size(visibility)))
            workshopReadout(workshopLabel(host, 0x9c83 + status, visibility[status]));
        if (item.record[1]) workshopReadout(workshopLabel(host, 0x9ca2, "Same item is also subscribed"));
    } else if (item.record[1]) {
        workshopReadout(workshopLabel(host, 0xded0, "Required DLC is unavailable"));
    }
    const auto image = workshopPreview(host, page, item.record);
    const float side = std::min(ImGui::GetContentRegionAvail().x, 150.f);
    if (image.image && side > 0.f) {
        ImGui::Image(image.image, {side, side}, image.min, image.max);
        review::nameHoverRegion("Workshop item preview");
    }
    const auto description = utf8(reinterpret_cast<const wchar_t*>(item.record + 0x270), (0x40f0 - 0x270) / sizeof(wchar_t));
    if (!description.empty()) ImGui::TextWrapped("%s", description.c_str());
}

} // namespace

ProgressionMenu readProgressionMenu(const TsmHost* host, void* game)
{
    int selector = 0;
    const auto builder = stockBuilder(host, game, selector);
    if (!builder) return {};
    buildRows(builder, game, -1);
    const int count = read<int>(game, rowCountOffset);
    if (count < 1 || static_cast<std::size_t>(count) > maxRows) return {};
    const auto* bytes = static_cast<const Byte*>(game);
    ProgressionMenu menu;
    menu.selector = selector;
    menu.title = utf8(reinterpret_cast<const wchar_t*>(bytes + headingOffset), textCapacity);
    if (selector == creditsSelector) {
        menu.credits = readCredits(host);
        if (menu.credits.empty()) return {};
    }
    menu.rows.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const auto* record = bytes + rowsOffset + static_cast<std::size_t>(i) * rowStride;
        const bool hasStatus = selector != workshopSelector && selector != creditsSelector;
        const int status = hasStatus ? read<int>(record, 0x200) : 0;
        auto& row = menu.rows.emplace_back();
        row.index = i;
        row.label = utf8(reinterpret_cast<const wchar_t*>(record), textCapacity);
        row.disabled = locked(game, selector, status);
        if (status == 1) row.icon = read<const void*>(game, 0xb580);
        else if (status == 2) row.icon = read<const void*>(game, 0xb588);
        else if (status == 3) row.icon = read<const void*>(game, 0xb118);
        if (row.disabled) row.tooltip = localized(host, 0xafd3);
        else if (status == 3) row.tooltip = localized(host, 0xded0);
    }
    return menu;
}

bool activateProgressionRow(const TsmHost* host, void* game, const ProgressionMenu& menu, int index)
{
    int selector = 0;
    const auto builder = stockBuilder(host, game, selector);
    if (!builder || !menu || selector != menu.selector || index < 0 ||
        static_cast<std::size_t>(index) >= menu.rows.size() || menu.rows[static_cast<std::size_t>(index)].disabled) return false;
    buildRows(builder, game, -1);
    if (index >= read<int>(game, rowCountOffset)) return false;
    const auto offset = rowsOffset + static_cast<std::size_t>(index) * rowStride;
    if (locked(game, selector, read<int>(game, offset + 0x200))) return false;
    if (selector != workshopSelector && read<void*>(game, 0xfda8)) {
        const auto play = reinterpret_cast<void (*)(void*, const char*, bool)>(host->exeBase + 0x422e60);
        play(game, "gui_confirm", true);
    }
    buildRows(builder, game, index);
    return true;
}

void drawProgressionCredits(const ProgressionMenu& menu)
{
    if (menu.credits.empty()) return;
    const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    if (ImGui::BeginChild("##credits", {0, -footer})) {
        if (ImGui::IsWindowAppearing()) ImGui::SetScrollY(0);
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(menu.credits.size()), ImGui::GetTextLineHeightWithSpacing());
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto& line = menu.credits[static_cast<std::size_t>(i)];
                const float space = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(line.text.c_str()).x;
                if (space > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + space * .5f);
                if (line.heading) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(147, 32, 27, 255));
                ImGui::TextUnformatted(line.text.c_str());
                if (line.heading) ImGui::PopStyleColor();
            }
        }
    }
    ImGui::EndChild();
}

WorkshopPage readWorkshopPage(const TsmHost* host, void* game)
{
    if (!host || !host->exeBase || host->exeSize != 0xae9000 || game != host->exeBase + gameRva) return {};
    if (read<int>(game, selectorOffset) != workshopItemsSelector) {
        workshopBrowse = {};
        return {};
    }
    const auto* owner = workshopOwner(host, game);
    const int source = read<int>(game, workshopSourceOffset);
    if (!owner || (source != 0 && source != 1)) return {};
    const bool subscribed = source == 1;
    if (workshopBrowse.owner != owner || workshopBrowse.subscribed != subscribed) {
        workshopBrowse = {};
        workshopBrowse.owner = owner;
        workshopBrowse.subscribed = subscribed;
    }
    if (workshopBrowse.nativeControls) return {};
    WorkshopPage page{workshopLabel(host, 0x9c41 + source, subscribed ? "Subscribed items" : "Your items (WIP)"), owner, subscribed};
    const auto settings = workshopSettings(subscribed);
    for (std::size_t i = 0; i < settings.size(); ++i) {
        if (settings[i].action == WorkshopAction::ToggleSource && !workshopRefreshAvailable(host, page)) continue;
        if (const auto* value = workshopSettingValue(host, settings[i])) page.settings[i] = *value;
    }
    return page;
}

WorkshopAction drawWorkshopPage(const TsmHost* host, const WorkshopPage& page)
{
    if (workshopBrowse.metadata) return drawWorkshopMetadata(host, *workshopBrowse.metadata);
    const float rowWidth = ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemWidth(rowWidth * .42f);
    if (ImGui::InputTextWithHint("##workshop search", "Search Workshop items", workshopBrowse.search.data(), workshopBrowse.search.size()))
        workshopBrowse.page = 0;
    review::nameItem("Search Workshop items");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(rowWidth * .28f);
    const auto category = workshopCategory(host, workshopBrowse.category);
    if (ImGui::BeginCombo("##workshop category", category.c_str(), ImGuiComboFlags_HeightLarge)) {
        for (int i = -1; i < 8; ++i) {
            const auto label = workshopCategory(host, i);
            if (ImGui::Selectable(label.c_str(), workshopBrowse.category == i)) {
                workshopBrowse.category = i;
                workshopBrowse.page = 0;
            }
        }
        ImGui::EndCombo();
    }
    review::nameItem("Category filter");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(rowWidth * .22f);
    constexpr const char* sorts[]{"Name", "Date added", "Size"};
    const auto order = workshopLabel(host, 0x9e34 + workshopBrowse.sort, sorts[workshopBrowse.sort]);
    if (ImGui::BeginCombo("##workshop sort", order.c_str())) {
        for (int i = 0; i < static_cast<int>(std::size(sorts)); ++i) {
            const auto label = workshopLabel(host, 0x9e34 + i, sorts[i]);
            if (ImGui::Selectable(label.c_str(), workshopBrowse.sort == i)) {
                workshopBrowse.sort = i;
                workshopBrowse.page = 0;
            }
        }
        ImGui::EndCombo();
    }
    review::nameItem("Sort by");
    const auto ascendingLabel = workshopLabel(host, 0x9eff, "Sort ascending");
    if (ImGui::Checkbox(ascendingLabel.c_str(), &workshopBrowse.ascending)) workshopBrowse.page = 0;
    float optionsWidth = ImGui::GetItemRectSize().x;
    WorkshopAction action = WorkshopAction::None;
    const auto settings = workshopSettings(page.subscribed);
    for (std::size_t i = 0; i < settings.size(); ++i) {
        if (page.settings[i] < 0) continue;
        const auto label = workshopLabel(host, settings[i].locale, settings[i].fallback);
        const auto& style = ImGui::GetStyle();
        const float width = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize(label.c_str()).x;
        if (optionsWidth + style.ItemSpacing.x + width <= rowWidth) {
            ImGui::SameLine();
            optionsWidth += style.ItemSpacing.x;
        } else {
            optionsWidth = 0;
        }
        bool checked = page.settings[i] == 1;
        if (ImGui::Checkbox(label.c_str(), &checked)) action = settings[i].action;
        optionsWidth += width;
    }

    const auto items = filteredWorkshopItems(host, page);
    const auto pages = std::max(std::size_t{1}, (items.size() + workshopItemsPerPage - 1) / workshopItemsPerPage);
    workshopBrowse.page = std::min(workshopBrowse.page, pages - 1);
    const auto first = workshopBrowse.page * workshopItemsPerPage;
    const auto last = std::min(items.size(), first + workshopItemsPerPage);
    const WorkshopItem* selected = nullptr;
    for (std::size_t i = first; i < last; ++i) {
        if (items[i].record == workshopBrowse.selected && items[i].id == workshopBrowse.selectedId) selected = &items[i];
    }
    if (!selected && first < last) selected = &items[first];
    const float bodyHeight = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing();
    if (ImGui::BeginChild("##workshop items", {rowWidth * .4f, bodyHeight}, ImGuiChildFlags_Borders)) {
        if (items.empty()) workshopReadout(workshopBrowse.category >= 0 || workshopBrowse.search[0] ?
            "No items match these filters" : page.subscribed ? "No subscribed items available" : "No work-in-progress items available");
        for (std::size_t i = first; i < last; ++i) {
            const auto name = workshopItemName(items[i]);
            ImGui::PushID(items[i].record);
            if (ImGui::Selectable((name + "###workshop item").c_str(), selected == &items[i])) selected = &items[i];
            review::nameItem(name.c_str());
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    if (ImGui::BeginChild("##workshop details", {0.f, bodyHeight}, ImGuiChildFlags_Borders) && selected) {
        if (workshopBrowse.selected != selected->record || workshopBrowse.selectedId != selected->id) {
            ImGui::SetScrollY(0.f);
            workshopBrowse.metadataError.clear();
            workshopBrowse.confirmUnsubscribe = false;
        }
        if (!page.subscribed) {
            if (ImGui::Button(workshopLabel(host, 0x9c53, "Edit item").c_str()))
                action = WorkshopAction::EditWorkshopItem;
            if (workshopMetadataRecord(host, page, selected->record, selected->id)) {
                ImGui::SameLine();
                if (ImGui::Button("Edit local metadata")) action = WorkshopAction::EditMetadata;
            }
            if (selected->id) {
                ImGui::SameLine();
                if (ImGui::Button("Open on Steam")) action = WorkshopAction::OpenSteamPage;
            }
            if (!workshopBrowse.metadataError.empty()) workshopReadout(workshopBrowse.metadataError);
        } else if (selected->id) {
            if (ImGui::Button("Open on Steam")) action = WorkshopAction::OpenSteamPage;
            ImGui::SameLine();
            if (!workshopBrowse.confirmUnsubscribe) {
                if (ImGui::Button(workshopLabel(host, 0x9c5e, "Unsubscribe").c_str()))
                    action = WorkshopAction::RequestUnsubscribe;
            } else {
                ImGui::TextWrapped("%s", workshopLabel(host, 0x9c5f, "Really unsubscribe from this item?").c_str());
                if (ImGui::Button(workshopLabel(host, 0x26b, "Confirm").c_str()))
                    action = WorkshopAction::ConfirmUnsubscribe;
                ImGui::SameLine();
                if (ImGui::Button(workshopLabel(host, 0x26a, "Cancel").c_str()))
                    action = WorkshopAction::CancelUnsubscribe;
            }
        }
        workshopDetails(host, page, *selected);
    }
    ImGui::EndChild();
    workshopBrowse.selected = selected ? selected->record : nullptr;
    workshopBrowse.selectedId = selected ? selected->id : 0;

    if (ImGui::Button(workshopLabel(host, 0x266, "Back").c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        action = WorkshopAction::Back;
    ImGui::SameLine();
    if (!page.subscribed) {
        if (ImGui::Button(workshopLabel(host, 0x9c43, "Create new item").c_str()))
            action = WorkshopAction::CreateItem;
    } else {
        if (ImGui::Button(workshopLabel(host, 0x9c42, "Browse Steam Workshop").c_str()))
            action = WorkshopAction::BrowseSteamWorkshop;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(workshopBrowse.page == 0);
    if (ImGui::Button(workshopLabel(host, 0x12c, "Previous page").c_str())) --workshopBrowse.page;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(workshopBrowse.page + 1 >= pages);
    if (ImGui::Button(workshopLabel(host, 0x12d, "Next page").c_str())) ++workshopBrowse.page;
    ImGui::EndDisabled();
    ImGui::SameLine();
    workshopReadout("Page " + std::to_string(workshopBrowse.page + 1) + " of " + std::to_string(pages));
    ImGui::SameLine();
    if (ImGui::Button("Stock Workshop controls")) action = WorkshopAction::StockControls;
    return action;
}

namespace {

void returnToWorkshopList(const TsmHost* host, void* game, void* owner)
{
    write(game, selectorOffset, workshopItemsSelector);
    write(game, workshopSourceOffset, 0);
    write(game, workshopPageOffset, 0);
    write(game, workshopLastPageOffset, 0);
    constexpr Byte refresh[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7c, 0x24, 0x20};
    constexpr Byte reserve[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18};
    if (!owner || std::memcmp(host->exeBase + 0x8824a0, refresh, sizeof refresh) ||
        std::memcmp(host->exeBase + 0x004410, reserve, sizeof reserve)) return;
    auto* vector = static_cast<Byte*>(owner) + workshopFilteredOffset;
    if (workshopFilteredVector(vector).valid)
        write(vector, sizeof(void*), read<std::uintptr_t>(vector, 0));
    reinterpret_cast<void (*)(void*, char, char, char)>(host->exeBase + 0x8824a0)(owner, 0, 0, 0);
    WorkshopPage wipPage{"", owner, false};
    rebuildWorkshopStockRows(host, game, wipPage, vector);
}

void syncUploadDraftFromGame(const TsmHost* host, const void* game)
{
    const auto* bytes = static_cast<const Byte*>(game);
    const auto title = utf8(reinterpret_cast<const wchar_t*>(bytes + workshopTitleOffset), textCapacity);
    const auto desc = utf8(reinterpret_cast<const wchar_t*>(bytes + workshopDescOffset),
                           (workshopTitleOffset - workshopDescOffset) / sizeof(wchar_t));
    workshopUploadState.title.fill('\0');
    workshopUploadState.description.fill('\0');
    if (!title.empty()) {
        const auto n = std::min(title.size(), workshopUploadState.title.size() - 1);
        std::memcpy(workshopUploadState.title.data(), title.data(), n);
    }
    if (!desc.empty()) {
        const auto n = std::min(desc.size(), workshopUploadState.description.size() - 1);
        std::memcpy(workshopUploadState.description.data(), desc.data(), n);
    }
    (void)host;
    workshopUploadState.synced = true;
}

void loadWorkshopPreviewTexture(const TsmHost* host, void* game, const Byte* record)
{
    const auto* path = reinterpret_cast<const char*>(record + 0x4500);
    const auto* end = static_cast<const char*>(std::memchr(path, 0, 256));
    if (!end || end == path) {
        write<void*>(game, workshopPreviewOffset, nullptr);
        return;
    }
    using Create = void* (*)(void*, const char*);
    const auto create = read<Create>(host->exeBase, 0x8b1518);
    auto* texture = create ? create(host->exeBase + 0xa34d90, path) : nullptr;
    write<void*>(game, workshopPreviewOffset, texture);
    if (!texture || !host->readablePtr(texture, sizeof(void*))) return;
    const auto* vtable = read<const Byte*>(texture, 0);
    if (!vtable || !host->readablePtr(vtable, 0x18)) return;
    using Load = void (*)(void*, const char*, int, int, int, int);
    const auto load = read<Load>(vtable, 0x10);
    if (load) load(texture, path, 0, 0, 1, 0);
}

void deleteLocalWorkshopFolder(std::uint64_t itemId)
{
    if (!itemId) return;
    wchar_t cwd[512]{};
    const auto len = GetCurrentDirectoryW(static_cast<DWORD>(std::size(cwd)), cwd);
    if (!len || len >= std::size(cwd)) return;
    const std::wstring dir = std::wstring(cwd, len) + L"\\media_soviet\\workshop_wip\\" + std::to_wstring(itemId) + L"\\";
    WIN32_FIND_DATAW find{};
    HANDLE handle = FindFirstFileW((dir + L"*.*").c_str(), &find);
    if (handle != INVALID_HANDLE_VALUE) {
        do {
            if (std::wcscmp(find.cFileName, L".") != 0 && std::wcscmp(find.cFileName, L"..") != 0)
                DeleteFileW((dir + find.cFileName).c_str());
        } while (FindNextFileW(handle, &find));
        FindClose(handle);
    }
    RemoveDirectoryW(dir.c_str());
}

void pollWorkshopUploadAsync(const TsmHost* host, void* game, void* owner)
{
    auto* exe = const_cast<Byte*>(host->exeBase);
    const int busy = read<int>(owner, 0x70);
    const int errorCode = read<int>(owner, 0x74);

    if (read<Byte>(exe, workshopCreatingAsyncRva)) {
        if (busy == 0) {
            const int result = read<int>(owner, 0xa8);
            if (result == 0) {
                constexpr Byte opNewSig[]{0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9, 0xeb, 0x21, 0x48};
                constexpr Byte writeDiskSig[]{0x48, 0x89, 0x5c, 0x24, 0x20, 0x56, 0x57, 0x41, 0x56, 0xb8, 0x40, 0x84, 0x00, 0x00};
                if (!std::memcmp(exe + 0x890c14, opNewSig, sizeof opNewSig) &&
                    !std::memcmp(exe + 0x8809d0, writeDiskSig, sizeof writeDiskSig)) {
                    auto* item = reinterpret_cast<void* (*)(std::size_t)>(exe + 0x890c14)(workshopRecordBytes);
                    if (item) {
                        std::memset(item, 0, workshopRecordBytes);
                        write<std::uint64_t>(item, metadataIdOffset, read<std::uint64_t>(owner, 0x78));
                        write<Byte>(item, 0x81914, 0);
                        write<Byte>(item, 0x81d14, 0);
                        std::uint64_t steamId = 0;
                        if (void* user = steamInterface(host, 0x9dc110)) {
                            const auto* vt = read<const Byte*>(user, 0);
                            if (vt && host->readablePtr(vt, 0x18)) {
                                if (const auto getId = read<void (*)(void*, std::uint64_t*)>(vt, 0x10))
                                    getId(user, &steamId);
                            }
                        }
                        write<std::uint64_t>(item, metadataOwnerOffset, steamId);
                        writeWideBuffer(item, metadataTitleOffset, textCapacity,
                                        reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(game) + workshopTitleOffset));
                        writeWideBuffer(item, metadataDescriptionOffset, metadataDescriptionCapacity,
                                        reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(game) + workshopDescOffset));
                        write<int>(item, 0x6c, read<int>(game, workshopVisibilityOffset));
                        write<int>(item, 4, read<int>(game, workshopCategoryOffset));
                        std::memcpy(static_cast<Byte*>(item) + 8, static_cast<const Byte*>(game) + workshopTagsOffset, 100);
                        reinterpret_cast<void (*)(void*, void*, void*, char)>(exe + 0x8809d0)(
                            nullptr, item, read<void*>(game, workshopPreviewOffset), 1);
                        write<Byte>(game, workshopCreatingOffset, 0);
                        write<void*>(exe, workshopActiveRecordRva, item);
                        setUploadModal(host, game, 1, 0x9c41, 0x9c7d, errorCode);
                    }
                }
            } else {
                applySteamResultModal(host, game, 0x9c71, result, errorCode);
            }
            write<Byte>(exe, workshopCreatingAsyncRva, 0);
        } else {
            setUploadModal(host, game, 0, 0x9c7e, 0x9c7f);
        }
    }

    if (read<Byte>(exe, workshopUploadingAsyncRva)) {
        if (busy == 0) {
            const int result = read<int>(owner, 0xe0);
            if (result == 0) setUploadModal(host, game, 1, 0x9c94, 0x9c95, errorCode);
            else applySteamResultModal(host, game, 0x9c70, result, errorCode);
            write<Byte>(exe, workshopUploadingAsyncRva, 0);
        } else {
            std::uint64_t done = 0, total = 0;
            if (void* ugc = steamInterface(host, 0x9dc188)) {
                const auto* vt = read<const Byte*>(ugc, 0);
                if (vt && host->readablePtr(vt, 0x1a8)) {
                    if (const auto progress = read<int (*)(void*, std::uint64_t, std::uint64_t*, std::uint64_t*)>(vt, 0x1a0))
                        progress(ugc, read<std::uint64_t>(owner, 0xb0), &done, &total);
                }
            }
            write(game, workshopModalOffset, 0);
            writeWideBuffer(game, workshopModalTitleOffset, 512, localizedWide(host, 0x9c97));
            const auto* label = localizedWide(host, 0x9c96);
            wchar_t formatted[1024]{};
            std::swprintf(formatted, std::size(formatted), L"%ls\r\n(%llu KB / %llu KB)",
                          label ? label : L"Upload in progress.",
                          static_cast<unsigned long long>(done >> 10),
                          static_cast<unsigned long long>(total >> 10));
            writeWideBuffer(game, workshopModalBodyOffset, 1024, formatted);
        }
    }

    if (read<Byte>(exe, workshopDeletingAsyncRva)) {
        if (busy == 0) {
            const int result = read<int>(owner, 0xe4);
            if (result == 0) {
                void* item = read<void*>(exe, workshopActiveRecordRva);
                if (item && host->readablePtr(item, metadataIdOffset + sizeof(std::uint64_t)))
                    deleteLocalWorkshopFolder(read<std::uint64_t>(item, metadataIdOffset));
                constexpr Byte freeSig[]{0xe9, 0x17, 0x01, 0x00, 0x00, 0xcc, 0xcc, 0xcc};
                if (item && !std::memcmp(exe + 0x890c04, freeSig, sizeof freeSig)) {
                    reinterpret_cast<void (*)(void*)>(exe + 0x890c04)(item);
                    write<void*>(exe, workshopActiveRecordRva, nullptr);
                }
                write<Byte>(exe, workshopDeletingAsyncRva, 0);
                write(game, workshopModalOffset, -1);
                returnToWorkshopList(host, game, owner);
                return;
            }
            applySteamResultModal(host, game, 0x9c6f, result, errorCode);
            write<Byte>(exe, workshopDeletingAsyncRva, 0);
        } else {
            setUploadModal(host, game, 0, 0x9c97, 0x9c96);
        }
    }
}

std::vector<std::string> workshopUploadWarnings(const TsmHost* host, const void* game)
{
    std::vector<std::string> warnings;
    const auto* title = reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(game) + workshopTitleOffset);
    const auto* desc = reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(game) + workshopDescOffset);
    const std::size_t titleLen = boundedWideLength(title, textCapacity);
    const std::size_t descLen = boundedWideLength(desc, (workshopTitleOffset - workshopDescOffset) / sizeof(wchar_t));
    if (titleLen == 7 && std::wmemcmp(title, L"Unnamed", 7) == 0)
        warnings.push_back(workshopLabel(host, 0x9c9a, "Name is invalid."));
    if (titleLen < 4)
        warnings.push_back(workshopLabel(host, 0x9c99, "Name is too short."));
    if (descLen == 0)
        warnings.push_back(workshopLabel(host, 0x9c9c, "Missing description."));
    else if (descLen < 15)
        warnings.push_back(workshopLabel(host, 0x9c9b, "Description is too short."));
    if (!read<const void*>(game, workshopPreviewOffset))
        warnings.push_back(workshopLabel(host, 0x9c98, "No preview texture."));
    return warnings;
}

} // namespace

bool applyWorkshopAction(const TsmHost* host, void* game, const WorkshopPage& page, WorkshopAction action)
{
    if (!page || action == WorkshopAction::None || workshopOwner(host, game) != page.owner ||
        read<int>(game, workshopSourceOffset) != int(page.subscribed)) return false;
    if (action == WorkshopAction::StockControls) workshopBrowse.nativeControls = true;
    else if (action == WorkshopAction::Back) write(game, selectorOffset, workshopSelector);
    else if (action == WorkshopAction::EditMetadata) {
        workshopBrowse.metadataError.clear();
        if (openWorkshopMetadata(host, page)) return true;
        workshopBrowse.metadataError = "This item’s local metadata could not be opened.";
        return false;
    } else if (action == WorkshopAction::ApplyMetadata) return applyWorkshopMetadata(host, page);
    else if (action == WorkshopAction::CancelMetadata) workshopBrowse.metadata.reset();
    else if (action == WorkshopAction::OpenSteamPage) {
        if (!workshopBrowse.selectedId) return false;
        char url[128]{};
        std::snprintf(url, sizeof url, "https://steamcommunity.com/sharedfiles/filedetails/?id=%llu",
                      static_cast<unsigned long long>(workshopBrowse.selectedId));
        openExternalUrl(url);
    } else if (action == WorkshopAction::BrowseSteamWorkshop) {
        constexpr const char* url = "http://steamcommunity.com/app/784150/workshop/";
        bool opened = false;
        if (void* friends = steamInterface(host, 0x9dc170)) {
            const auto* vt = read<const Byte*>(friends, 0);
            if (vt && host->readablePtr(vt, 0xf8)) {
                if (const auto openOverlay = read<void (*)(void*, const char*)>(vt, 0xf0)) {
                    openOverlay(friends, url);
                    opened = true;
                }
            }
        }
        if (!opened) openExternalUrl(url);
    } else if (action == WorkshopAction::RequestUnsubscribe) {
        workshopBrowse.confirmUnsubscribe = true;
    } else if (action == WorkshopAction::CancelUnsubscribe) {
        workshopBrowse.confirmUnsubscribe = false;
    } else if (action == WorkshopAction::ConfirmUnsubscribe) {
        workshopBrowse.confirmUnsubscribe = false;
        constexpr Byte unsubSig[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec};
        if (!workshopBrowse.selectedId || std::memcmp(host->exeBase + 0x883180, unsubSig, sizeof unsubSig)) return false;
        reinterpret_cast<void (*)(void*, std::uint64_t)>(const_cast<Byte*>(host->exeBase) + 0x883180)(
            const_cast<void*>(page.owner), workshopBrowse.selectedId);
    } else if (action == WorkshopAction::CreateItem) {
        if (page.subscribed) return false;
        write(game, selectorOffset, workshopUploadSelector);
        write<Byte>(game, workshopCreatingOffset, 1);
        write<void*>(const_cast<Byte*>(host->exeBase), workshopActiveRecordRva, nullptr);
        std::memset(static_cast<Byte*>(game) + workshopTagsOffset, 0, 100);
        write(game, workshopModalOffset, -1);
        write(game, workshopCategoryOffset, 1);
        write(game, workshopVisibilityOffset, 0);
        write<Byte>(game, 0xad94, 0);
        write<wchar_t>(game, workshopDescOffset, L'\0');
        write<void*>(game, workshopPreviewOffset, nullptr);
        writeWideBuffer(game, workshopTitleOffset, textCapacity, L"Unnamed");
        workshopUploadState = {};
    } else if (action == WorkshopAction::EditWorkshopItem) {
        if (page.subscribed || !workshopBrowse.selected ||
            !host->readablePtr(workshopBrowse.selected, workshopItemBytes)) return false;
        const auto* record = workshopBrowse.selected;
        write(game, selectorOffset, workshopUploadSelector);
        write<Byte>(game, workshopCreatingOffset, 0);
        write(game, workshopModalOffset, -1);
        write(game, workshopCategoryOffset, read<int>(record, 4));
        write<const void*>(const_cast<Byte*>(host->exeBase), workshopActiveRecordRva, record);
        std::memcpy(static_cast<Byte*>(game) + workshopTagsOffset, record + 8, 100);
        write(game, workshopVisibilityOffset, read<int>(record, 0x6c));
        write<Byte>(game, 0xad94, 0);
        writeWideBuffer(game, workshopTitleOffset, textCapacity,
                        reinterpret_cast<const wchar_t*>(record + metadataTitleOffset));
        writeWideBuffer(game, workshopDescOffset, (workshopTitleOffset - workshopDescOffset) / sizeof(wchar_t),
                        reinterpret_cast<const wchar_t*>(record + metadataDescriptionOffset));
        loadWorkshopPreviewTexture(host, game, record);
        write(game, 0x14de4, 100);
        workshopUploadState = {};
    } else return applyWorkshopSetting(host, game, page, action);
    return true;
}

WorkshopUploadPage readWorkshopUpload(const TsmHost* host, void* game)
{
    if (!host || !host->exeBase || host->exeSize != 0xae9000 || game != host->exeBase + gameRva) return {};
    if (read<int>(game, selectorOffset) != workshopUploadSelector) {
        workshopUploadState = {};
        return {};
    }
    const auto* owner = workshopUploadOwner(host, game);
    if (!owner) return {};
    pollWorkshopUploadAsync(host, game, const_cast<void*>(owner));
    if (read<int>(game, selectorOffset) != workshopUploadSelector) {
        workshopUploadState = {};
        return {};
    }
    const bool creating = read<Byte>(game, workshopCreatingOffset) != 0;
    void* record = read<void*>(host->exeBase, workshopActiveRecordRva);
    if (workshopUploadState.owner != owner || workshopUploadState.record != record ||
        workshopUploadState.creating != creating) {
        const bool keepNative = workshopUploadState.owner == owner && workshopUploadState.nativeControls;
        workshopUploadState = {};
        workshopUploadState.owner = owner;
        workshopUploadState.record = record;
        workshopUploadState.creating = creating;
        workshopUploadState.nativeControls = keepNative;
        syncUploadDraftFromGame(host, game);
    }
    if (workshopUploadState.nativeControls) return {};
    if (!workshopUploadState.synced) syncUploadDraftFromGame(host, game);

    WorkshopUploadPage page;
    page.title = workshopLabel(host, creating ? 0x9c43 : 0x9c53, creating ? "Create new item" : "Edit item");
    page.owner = owner;
    page.record = record;
    page.creating = creating;
    page.busy = read<Byte>(host->exeBase, workshopCreatingAsyncRva) != 0 ||
                read<Byte>(host->exeBase, workshopUploadingAsyncRva) != 0 ||
                read<Byte>(host->exeBase, workshopDeletingAsyncRva) != 0;
    page.modalState = read<int>(game, workshopModalOffset);
    if (page.modalState >= 0) {
        page.modalTitle = utf8(reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(game) + workshopModalTitleOffset), 512);
        page.modalBody = utf8(reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(game) + workshopModalBodyOffset), 1024);
    }
    return page;
}

WorkshopUploadAction drawWorkshopUpload(const TsmHost* host, void* game, const WorkshopUploadPage& page)
{
    WorkshopUploadAction action = WorkshopUploadAction::None;
    if (page.modalState >= 0) {
        if (!page.modalTitle.empty()) ImGui::SeparatorText(page.modalTitle.c_str());
        if (!page.modalBody.empty()) ImGui::TextWrapped("%s", page.modalBody.c_str());
        ImGui::Spacing();
        if (page.modalState == 0) {
            ImGui::ProgressBar(-static_cast<float>(ImGui::GetTime()), {-1.f, 0.f}, "");
        } else if (page.modalState == 1) {
            if (ImGui::Button(workshopLabel(host, 0x26b, "OK").c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                action = WorkshopUploadAction::DismissModal;
        } else if (page.modalState == 2) {
            if (ImGui::Button(workshopLabel(host, 0x26b, "Open license page").c_str()))
                action = WorkshopUploadAction::OpenAgreement;
            ImGui::SameLine();
            if (ImGui::Button(workshopLabel(host, 0x26a, "Cancel").c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                action = WorkshopUploadAction::DismissModal;
        } else if (page.modalState == 3) {
            if (ImGui::Button(workshopLabel(host, 0x26b, "Delete").c_str()))
                action = WorkshopUploadAction::ConfirmDelete;
            ImGui::SameLine();
            if (ImGui::Button(workshopLabel(host, 0x26a, "Cancel").c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                action = WorkshopUploadAction::DismissModal;
        }
        return action;
    }

    const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    const float bodyHeight = std::max(120.f, ImGui::GetContentRegionAvail().y - footer);
    const float totalWidth = ImGui::GetContentRegionAvail().x;

    if (ImGui::BeginChild("##workshop upload left", {totalWidth * .32f, bodyHeight}, ImGuiChildFlags_Borders)) {
        ImGui::TextUnformatted(workshopLabel(host, 0x9c55, "Item image").c_str());
        const auto preview = managedSprite(host, read<const void*>(game, workshopPreviewOffset));
        const float side = std::min(ImGui::GetContentRegionAvail().x, 210.f);
        if (preview.image && side > 0.f) {
            ImGui::Image(preview.image, {side, side}, preview.min, preview.max);
        } else {
            ImGui::TextDisabled("%s", workshopLabel(host, 0x9c98, "No preview texture.").c_str());
        }
        if (ImGui::Button(workshopLabel(host, 0x9c80, "Replace image (Browse PNG)").c_str(), {-1.f, 0.f}))
            action = WorkshopUploadAction::BrowseImage;
        if (!page.creating && page.record && host->readablePtr(page.record, metadataIdOffset + sizeof(std::uint64_t))) {
            const auto id = read<std::uint64_t>(page.record, metadataIdOffset);
            if (id) {
                ImGui::Separator();
                workshopReadout(workshopLabel(host, 0x9c86, "Item ID:") + " " + std::to_string(id));
            }
        }
        const auto warnings = workshopUploadWarnings(host, game);
        if (!warnings.empty()) {
            ImGui::Separator();
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(210, 72, 60, 255));
            for (const auto& w : warnings) ImGui::BulletText("%s", w.c_str());
            ImGui::PopStyleColor();
        }
        if (!workshopUploadState.statusError.empty()) {
            ImGui::Separator();
            ImGui::TextWrapped("%s", workshopUploadState.statusError.c_str());
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();

    if (ImGui::BeginChild("##workshop upload form", {0.f, bodyHeight}, ImGuiChildFlags_Borders)) {
        ImGui::TextUnformatted(workshopLabel(host, 0x9c54, "Item name").c_str());
        ImGui::SetNextItemWidth(-1.f);
        if (ImGui::InputText("##workshop upload name", workshopUploadState.title.data(), 46)) {
            writeWideUtf8(game, workshopTitleOffset, textCapacity, workshopUploadState.title.data());
        }
        review::nameItem("Workshop item name");

        int category = std::clamp(read<int>(game, workshopCategoryOffset), 0, 7);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .52f);
        if (ImGui::BeginCombo("Category", workshopCategory(host, category).c_str())) {
            for (int i = 0; i < 8; ++i) {
                if (ImGui::Selectable(workshopCategory(host, i).c_str(), category == i)) {
                    write(game, workshopCategoryOffset, i);
                    if (page.creating) std::memset(static_cast<Byte*>(game) + workshopTagsOffset, 0, 100);
                }
            }
            ImGui::EndCombo();
        }

        int visibility = std::clamp(read<int>(game, workshopVisibilityOffset), 0, 2);
        constexpr const char* visibilityNames[]{"Unpublished", "Friends only", "Public"};
        const auto visLabel = workshopLabel(host, 0x9c82, "Item visibility");
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .52f);
        if (ImGui::BeginCombo(visLabel.c_str(), workshopLabel(host, 0x9c83 + visibility, visibilityNames[visibility]).c_str())) {
            for (int i = 0; i < 3; ++i) {
                if (ImGui::Selectable(workshopLabel(host, 0x9c83 + i, visibilityNames[i]).c_str(), visibility == i))
                    write(game, workshopVisibilityOffset, i);
            }
            ImGui::EndCombo();
        }

        category = std::clamp(read<int>(game, workshopCategoryOffset), 0, 7);
        if (category == 2 || category == 3) {
            ImGui::SeparatorText(workshopLabel(host, 0x9cac, "Item tags").c_str());
            const int baseLocale = category == 2 ? 0x9d1f : 0x9cad;
            const int count = category == 2 ? 18 : 15;
            if (ImGui::BeginTable("##workshop tags", 3, ImGuiTableFlags_SizingStretchSame)) {
                for (int i = 0; i < count; ++i) {
                    ImGui::TableNextColumn();
                    const auto tagOffset = workshopTagsOffset + static_cast<std::size_t>(i) * sizeof(int);
                    bool checked = read<int>(game, tagOffset) != 0;
                    const auto label = workshopLabel(host, baseLocale + i, "Tag");
                    ImGui::PushID(i);
                    if (ImGui::Checkbox(label.c_str(), &checked)) write<int>(game, tagOffset, checked ? 1 : 0);
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }

        ImGui::Separator();
        ImGui::TextUnformatted(workshopLabel(host, 0x9c56, "Item description").c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(workshopLabel(host, 0x9c81, "Replace description (TXT)").c_str()))
            action = WorkshopUploadAction::BrowseDescription;
        const float descHeight = std::max(ImGui::GetTextLineHeight() * 5.f, ImGui::GetContentRegionAvail().y - 4.f);
        if (ImGui::InputTextMultiline("##workshop upload desc", workshopUploadState.description.data(),
                                      workshopUploadState.description.size(), {-1.f, descHeight})) {
            writeWideUtf8(game, workshopDescOffset, (workshopTitleOffset - workshopDescOffset) / sizeof(wchar_t),
                          workshopUploadState.description.data());
        }
        review::nameItem("Workshop item description");
    }
    ImGui::EndChild();

    const bool canSubmit = workshopUploadWarnings(host, game).empty() && !page.busy;
    if (ImGui::Button(workshopLabel(host, 0x266, "Back").c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        action = WorkshopUploadAction::Back;
    ImGui::SameLine();
    ImGui::BeginDisabled(!canSubmit);
    const auto submitLabel = workshopLabel(host, page.creating ? 0x9c43 : 0x9c7c,
                                           page.creating ? "Create new item" : "Save changes");
    if (ImGui::Button(submitLabel.c_str())) action = WorkshopUploadAction::Submit;
    ImGui::EndDisabled();
    if (!page.creating && page.record) {
        if (read<int>(game, workshopCategoryOffset) == 4) {
            ImGui::SameLine();
            if (ImGui::Button(workshopLabel(host, 0x9ca6, "Import terrain").c_str()))
                action = WorkshopUploadAction::ImportTerrain;
            ImGui::SameLine();
            if (ImGui::Button(workshopLabel(host, 0x32f0, "Run terrain editor").c_str()))
                action = WorkshopUploadAction::RunTerrainEditor;
        }
        ImGui::SameLine();
        if (ImGui::Button("Delete item")) action = WorkshopUploadAction::RequestDelete;
    }
    ImGui::SameLine();
    if (ImGui::Button("Stock Workshop controls")) action = WorkshopUploadAction::StockControls;
    return action;
}

bool applyWorkshopUpload(const TsmHost* host, void* game, const WorkshopUploadPage& page, WorkshopUploadAction action)
{
    if (!page || action == WorkshopUploadAction::None || workshopUploadOwner(host, game) != page.owner) return false;
    auto* exe = const_cast<Byte*>(host->exeBase);
    void* owner = const_cast<void*>(page.owner);

    if (action == WorkshopUploadAction::StockControls) {
        workshopUploadState.nativeControls = true;
        return true;
    }
    if (action == WorkshopUploadAction::Back) {
        workshopUploadState = {};
        returnToWorkshopList(host, game, owner);
        return true;
    }
    if (action == WorkshopUploadAction::DismissModal) {
        write(game, workshopModalOffset, -1);
        return true;
    }
    if (action == WorkshopUploadAction::OpenAgreement) {
        openExternalUrl("http://steamcommunity.com/workshop/workshoplegalagreement");
        write(game, workshopModalOffset, -1);
        return true;
    }
    if (action == WorkshopUploadAction::RequestDelete) {
        write(game, workshopModalOffset, 3);
        writeWideBuffer(game, workshopModalTitleOffset, 512, L"Delete item");
        writeWideBuffer(game, workshopModalBodyOffset, 1024, L"Delete this item from Steam Workshop and local WIP?");
        return true;
    }
    if (action == WorkshopUploadAction::ConfirmDelete) {
        constexpr Byte delSig[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec};
        if (std::memcmp(exe + 0x883b90, delSig, sizeof delSig) || !page.record) return false;
        reinterpret_cast<void (*)(void*)>(exe + 0x883b90)(owner);
        write<Byte>(exe, workshopDeletingAsyncRva, 1);
        write(game, workshopModalOffset, 0);
        return true;
    }
    if (action == WorkshopUploadAction::BrowseImage) {
        constexpr Byte pngSig[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0xb8, 0x00, 0x12, 0x00, 0x00, 0xe8, 0x00, 0xec};
        if (std::memcmp(exe + 0x283580, pngSig, sizeof pngSig)) return false;
        ShowCursor(TRUE);
        reinterpret_cast<void (*)(void*)>(exe + 0x283580)(game);
        ShowCursor(FALSE);
        return true;
    }
    if (action == WorkshopUploadAction::BrowseDescription) {
        constexpr Byte txtSig[]{0x48, 0x89, 0x74, 0x24, 0x18, 0x55, 0x57, 0x41, 0x56, 0x48, 0x8d, 0xac, 0x24, 0xd0};
        if (std::memcmp(exe + 0x283770, txtSig, sizeof txtSig)) return false;
        ShowCursor(TRUE);
        reinterpret_cast<void (*)(void*)>(exe + 0x283770)(game);
        ShowCursor(FALSE);
        syncUploadDraftFromGame(host, game);
        return true;
    }
    if (action == WorkshopUploadAction::Submit) {
        if (!workshopUploadWarnings(host, game).empty()) return false;
        if (page.creating) {
            constexpr Byte createSig[]{0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec};
            if (std::memcmp(exe + 0x882e80, createSig, sizeof createSig)) return false;
            reinterpret_cast<void (*)(void*)>(exe + 0x882e80)(owner);
            write<Byte>(exe, workshopCreatingAsyncRva, 1);
            return true;
        }
        constexpr Byte writeDiskSig[]{0x48, 0x89, 0x5c, 0x24, 0x20, 0x56, 0x57, 0x41, 0x56, 0xb8, 0x40, 0x84, 0x00, 0x00};
        constexpr Byte uploadSig[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7c, 0x24};
        if (!page.record || !writableWorkshopMemory(page.record, metadataIdOffset) ||
            std::memcmp(exe + 0x8809d0, writeDiskSig, sizeof writeDiskSig) ||
            std::memcmp(exe + 0x883300, uploadSig, sizeof uploadSig)) return false;
        write<int>(page.record, 4, read<int>(game, workshopCategoryOffset));
        std::memcpy(static_cast<Byte*>(page.record) + 8, static_cast<const Byte*>(game) + workshopTagsOffset, 100);
        write<int>(page.record, 0x6c, read<int>(game, workshopVisibilityOffset));
        writeWideBuffer(page.record, metadataTitleOffset, textCapacity,
                        reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(game) + workshopTitleOffset));
        writeWideBuffer(page.record, metadataDescriptionOffset, metadataDescriptionCapacity,
                        reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(game) + workshopDescOffset));
        reinterpret_cast<void (*)(void*, void*, void*, char)>(exe + 0x8809d0)(
            nullptr, page.record, read<void*>(game, workshopPreviewOffset), 0);
        reinterpret_cast<void (*)(void*)>(exe + 0x883300)(owner);
        write<Byte>(exe, workshopUploadingAsyncRva, 1);
        return true;
    }
    if (action == WorkshopUploadAction::ImportTerrain) {
        constexpr Byte prepSig[]{0x33, 0xc0, 0x48, 0xc7, 0x81, 0xb0, 0x0d, 0x00, 0x00, 0x00, 0x00, 0x20, 0x41, 0x89};
        constexpr Byte listSig[]{0x89, 0x54, 0x24, 0x10, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0xb8};
        constexpr Byte refreshSig[]{0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7c, 0x24, 0x20};
        if (!page.record || !host->readablePtr(page.record, metadataDirectoryOffset + 256) ||
            std::memcmp(exe + 0x2a0220, prepSig, sizeof prepSig) ||
            std::memcmp(exe + 0x4606b0, listSig, sizeof listSig) ||
            std::memcmp(exe + 0x8824a0, refreshSig, sizeof refreshSig)) return false;
        const auto* dir = reinterpret_cast<const char*>(static_cast<const Byte*>(page.record) + metadataDirectoryOffset);
        const auto* dirEnd = static_cast<const char*>(std::memchr(dir, 0, 256));
        if (!dirEnd) return false;
        std::memcpy(static_cast<Byte*>(game) + 0x527e, dir, static_cast<std::size_t>(dirEnd - dir) + 1);
        writeWideBuffer(game, 0x507e, 256,
                        reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(page.record) + metadataTitleOffset));
        void* listTarget = reinterpret_cast<void* (*)(void*)>(exe + 0x2a0220)(game);
        write(game, 0x5078, 3);
        write(game, selectorOffset, 2);
        write<std::uint16_t>(game, 0xadd2, 0);
        write<Byte>(game, 0xadd1, 0);
        write(game, 0xadd4, 0);
        reinterpret_cast<void (*)(void*, int)>(exe + 0x4606b0)(listTarget, 3);
        reinterpret_cast<void (*)(void*, char, char, char)>(exe + 0x8824a0)(owner, 0, 0, 0);
        workshopUploadState = {};
        return true;
    }
    if (action == WorkshopUploadAction::RunTerrainEditor) {
        constexpr Byte verSig[]{0x48, 0x89, 0x5c, 0x24, 0x18, 0x57, 0x48, 0x81, 0xec, 0x40, 0x04, 0x00, 0x00, 0x48};
        constexpr Byte resolveSite[]{0xff, 0x15, 0x28, 0x09, 0x03, 0};
        if (!page.record || !host->readablePtr(page.record, metadataDirectoryOffset + 256) ||
            std::memcmp(exe + 0x4551e0, verSig, sizeof verSig) ||
            std::memcmp(exe + 0x880aa2, resolveSite, sizeof resolveSite)) return false;
        const auto* dir = reinterpret_cast<const char*>(static_cast<const Byte*>(page.record) + metadataDirectoryOffset);
        const auto* dirEnd = static_cast<const char*>(std::memchr(dir, 0, 256));
        if (!dirEnd) return false;
        const std::string folder(dir, static_cast<std::size_t>(dirEnd - dir));
        const auto resolve = read<void (*)(char*, const char*)>(exe, 0x8b13d0);
        if (!resolve) return false;
        write<Byte>(game, 0x10c0, 1);
        write<Byte>(exe, pendingLoad, 1);
        write<Byte>(exe, 0x9ddc74, 0);
        char resolved[4608]{};
        const std::string scriptPath = folder + "/script.ini";
        resolve(resolved, scriptPath.c_str());
        if (std::FILE* file = std::fopen(resolved, "r")) {
            std::fclose(file);
            std::memcpy(exe + 0x9deca0, folder.c_str(), std::min(folder.size() + 1, std::size_t{256}));
            const char blocked = reinterpret_cast<char (*)(void*, const char*)>(exe + 0x4551e0)(game, folder.c_str());
            if (blocked && read<int>(game, 0x14de4) > 125) {
                write<Byte>(exe, pendingLoad, 0);
                workshopUploadState.statusError = workshopLabel(host, 0x2ee, "This map was created with a newer version of the game.");
                return false;
            }
        } else {
            std::memcpy(exe + 0x9deca0, "terrain5", 9);
        }
        write<Byte>(exe, 0x9ddc77, 0);
        std::memcpy(static_cast<Byte*>(game) + 0xa20, folder.c_str(), std::min(folder.size() + 1, std::size_t{256}));
        writeWideBuffer(game, 0x720, 256,
                        reinterpret_cast<const wchar_t*>(static_cast<const Byte*>(page.record) + metadataTitleOffset));
        workshopUploadState = {};
        return true;
    }
    return false;
}

} // namespace live_ui
