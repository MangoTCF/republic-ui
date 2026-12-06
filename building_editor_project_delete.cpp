#include "building_editor_project_delete.h"

#include <windows.h>

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace live_ui::building_editor_project_delete {
namespace {

class FileHandle {
public:
    FileHandle() = default;
    FileHandle(const std::wstring& path, DWORD access)
        : value_(CreateFileW(path.c_str(), access, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr)) {}
    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;
    FileHandle(FileHandle&& other) noexcept : value_(std::exchange(other.value_, INVALID_HANDLE_VALUE)) {}
    FileHandle& operator=(FileHandle&& other) noexcept
    {
        if (this != &other) {
            close();
            value_ = std::exchange(other.value_, INVALID_HANDLE_VALUE);
        }
        return *this;
    }
    ~FileHandle() { close(); }

    HANDLE get() const { return value_; }
    explicit operator bool() const { return value_ != INVALID_HANDLE_VALUE; }
    void close()
    {
        if (*this) CloseHandle(std::exchange(value_, INVALID_HANDLE_VALUE));
    }

private:
    HANDLE value_ = INVALID_HANDLE_VALUE;
};

struct DirectoryEntry {
    std::wstring name;
    bool directory;
};

bool component(std::wstring_view name)
{
    if (name.empty() || name == L"." || name == L".." || name.back() == L'.' || name.back() == L' ' ||
        name.find_first_of(L"\\/:*?\"<>|") != std::wstring_view::npos) return false;
    for (wchar_t ch : name) if (ch < 32) return false;
    return true;
}

std::wstring currentDirectory()
{
    const DWORD size = GetCurrentDirectoryW(0, nullptr);
    if (!size) return {};
    std::wstring path(size, L'\0');
    const DWORD length = GetCurrentDirectoryW(size, path.data());
    if (!length || length >= size) return {};
    path.resize(length);
    if (path.back() != L'\\') path.push_back(L'\\');
    return path;
}

bool regular(const FileHandle& file, bool directory)
{
    BY_HANDLE_FILE_INFORMATION info{};
    return file && GetFileType(file.get()) == FILE_TYPE_DISK && GetFileInformationByHandle(file.get(), &info) &&
        !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) == directory &&
        (directory || !(info.dwFileAttributes & FILE_ATTRIBUTE_READONLY));
}

bool collect(const FileHandle& directory, std::vector<DirectoryEntry>& entries)
{
    alignas(FILE_ID_BOTH_DIR_INFO) std::array<std::byte, 4096> buffer;
    constexpr std::size_t header = offsetof(FILE_ID_BOTH_DIR_INFO, FileName);
    // Enumerate the handle that pins the directory. A second handle can conflict with its DELETE access.
    while (GetFileInformationByHandleEx(directory.get(), FileIdBothDirectoryInfo, buffer.data(), DWORD(buffer.size()))) {
        std::size_t offset = 0;
        for (;;) {
            const auto& entry = *reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(buffer.data() + offset);
            if (entry.FileNameLength % sizeof(wchar_t) || entry.FileNameLength > buffer.size() - offset - header)
                return false;
            const std::wstring_view name(entry.FileName, entry.FileNameLength / sizeof(wchar_t));
            if (name != L"." && name != L"..") {
                if (!component(name) || name.front() == L'.' || (entry.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    return false;
                entries.push_back({std::wstring(name), (entry.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0});
            }
            if (!entry.NextEntryOffset) break;
            if (entry.NextEntryOffset % alignof(FILE_ID_BOTH_DIR_INFO) ||
                entry.NextEntryOffset < header + entry.FileNameLength ||
                entry.NextEntryOffset > buffer.size() - offset - header) return false;
            offset += entry.NextEntryOffset;
        }
    }
    return GetLastError() == ERROR_NO_MORE_FILES;
}

bool disposition(const FileHandle& file, bool deleting)
{
    FILE_DISPOSITION_INFO info{};
    info.DeleteFile = deleting;
    return SetFileInformationByHandle(file.get(), FileDispositionInfo, &info, sizeof info) != FALSE;
}

} // namespace

bool remove(const TsmHost* host, const wchar_t* name)
{
    if (!host || !name || !component(name)) return false;

    // The native browser enumerates relative to the process's working directory.
    auto path = currentDirectory();
    if (path.empty()) return false;
    constexpr std::array folders{L"media_soviet", L"buildingeditor", L"userbuildings"};
    std::array<FileHandle, folders.size()> parents;
    for (std::size_t index = 0; index < folders.size(); ++index) {
        path += folders[index];
        parents[index] = FileHandle(path, FILE_READ_ATTRIBUTES);
        // Keep each directory open without delete sharing while resolving the next path component.
        if (!regular(parents[index], true)) return false;
        path += L'\\';
    }

    path += name;
    const FileHandle project(path, DELETE | FILE_READ_ATTRIBUTES | FILE_LIST_DIRECTORY);
    if (!regular(project, true)) return false;

    std::vector<DirectoryEntry> entries;
    if (!collect(project, entries)) return false;
    std::vector<FileHandle> members;
    members.reserve(entries.size());
    bool script = false;
    for (const auto& entry : entries) {
        const auto child = path + L'\\' + entry.name;
        auto& handle = members.emplace_back(child, DELETE | (entry.directory ? FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES
                                                                            : GENERIC_READ));
        if (!regular(handle, entry.directory)) return false;
        if (entry.directory) {
            // Stock tries to remove an immediate subdirectory as empty and never descends into it.
            std::vector<DirectoryEntry> inside;
            if (!collect(handle, inside) || !inside.empty()) return false;
        } else if (CompareStringOrdinal(entry.name.c_str(), -1, L"element_script.ini", -1, TRUE) == CSTR_EQUAL) {
            script = true;
        }
    }
    if (!script) return false;

    // Delay deletion until every project member has been opened and accepted for disposition.
    std::size_t marked = 0;
    for (const auto& member : members) {
        if (!disposition(member, true)) {
            while (marked) disposition(members[--marked], false);
            return false;
        }
        ++marked;
    }
    members.clear();
    return disposition(project, true);
}

} // namespace live_ui::building_editor_project_delete
