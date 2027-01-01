// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "semantic_storage.hpp"

#include <planb/search.h>

#include <memory>
#include <system_error>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace planb::semantic {
namespace fs = std::filesystem;

namespace {

[[noreturn]] void storage_error() { throw PLANB_SEARCH_IO_ERROR; }
[[noreturn]] void access_error() { throw PLANB_SEARCH_ACCESS_DENIED; }

#ifdef _WIN32
struct Close {
    void operator()(void *handle) const noexcept {
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle(handle);
    }
};
using Handle = std::unique_ptr<void, Close>;

std::vector<unsigned char> current_user() {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw))
        access_error();
    const Handle token(raw);
    DWORD size = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &size);
    if (!size)
        access_error();
    std::vector<unsigned char> bytes(size);
    if (!GetTokenInformation(token.get(), TokenUser, bytes.data(), size, &size))
        access_error();
    return bytes;
}

void private_directory(const fs::path &path, StorageMode mode) {
    const auto user = current_user();
    PSID sid = reinterpret_cast<const TOKEN_USER *>(user.data())->User.Sid;
    if (mode == StorageMode::create_or_open) {
        wchar_t *raw_sid = nullptr;
        if (!ConvertSidToStringSidW(sid, &raw_sid))
            access_error();
        const std::unique_ptr<wchar_t, decltype(&LocalFree)> sid_text(raw_sid, LocalFree);
        const auto sddl = std::wstring(L"O:") + sid_text.get() + L"D:P(A;OICI;FA;;;" + sid_text.get() + L")";
        PSECURITY_DESCRIPTOR raw = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &raw, nullptr))
            access_error();
        const std::unique_ptr<void, decltype(&LocalFree)> descriptor(raw, LocalFree);
        SECURITY_ATTRIBUTES security{sizeof(security), descriptor.get(), FALSE};
        if (!CreateDirectoryW(path.c_str(), &security) && GetLastError() != ERROR_ALREADY_EXISTS)
            storage_error();
    }
    const Handle dir(CreateFileW(path.c_str(), READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (dir.get() == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(dir.get(), &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        access_error();
    PSID owner = nullptr;
    PACL acl = nullptr;
    PSECURITY_DESCRIPTOR raw = nullptr;
    if (GetSecurityInfo(dir.get(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            &owner, nullptr, &acl, nullptr, &raw) != ERROR_SUCCESS)
        access_error();
    const std::unique_ptr<void, decltype(&LocalFree)> actual(raw, LocalFree);
    SECURITY_DESCRIPTOR_CONTROL control{};
    DWORD revision = 0;
    if (!owner || !EqualSid(owner, sid) || !acl || acl->AceCount != 1 ||
        !GetSecurityDescriptorControl(actual.get(), &control, &revision) || !(control & SE_DACL_PROTECTED))
        access_error();
    void *raw_ace = nullptr;
    if (!GetAce(acl, 0, &raw_ace))
        access_error();
    const auto *ace = static_cast<const ACCESS_ALLOWED_ACE *>(raw_ace);
    if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE ||
        ace->Header.AceFlags != (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE) ||
        ace->Mask != FILE_ALL_ACCESS || !EqualSid(const_cast<DWORD *>(&ace->SidStart), sid))
        access_error();
}

bool ordinary_file(void *handle) {
    BY_HANDLE_FILE_INFORMATION info{};
    return handle != INVALID_HANDLE_VALUE && GetFileType(handle) == FILE_TYPE_DISK &&
        GetFileInformationByHandle(handle, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}
#else
void private_directory(const fs::path &path, StorageMode mode) {
    if (mode == StorageMode::create_or_open && ::mkdir(path.c_str(), 0700) != 0 && errno != EEXIST)
        storage_error();
    struct stat info{};
    if (::lstat(path.c_str(), &info) != 0 || !S_ISDIR(info.st_mode) ||
        info.st_uid != geteuid() || (info.st_mode & 0077) != 0)
        access_error();
}

bool ordinary_file(int fd) {
    struct stat info{};
    return fd >= 0 && ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode);
}
#endif

} // namespace

bool readable_source(const fs::path &path) {
#ifdef _WIN32
    const auto native = path.native();
    // Exclude UNC and device paths. No provider should touch a remote share
    // merely to check a semantic candidate.
    if (!path.is_absolute() || native.size() < 3 || native[1] != L':' ||
        GetDriveTypeW(path.root_path().c_str()) != DRIVE_FIXED)
        return false;
    const Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE |
        FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    return ordinary_file(file.get());
#else
    const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    const bool readable = ordinary_file(fd);
    if (fd >= 0)
        ::close(fd);
    return readable;
#endif
}

PrivateStorage::PrivateStorage(fs::path directory, StorageMode mode, std::string stem)
    : directory_(std::move(directory)), stem_(std::move(stem)) {
    private_directory(directory_, mode);
    const auto lockfile = directory_ / (stem_ + ".lock");
#ifdef _WIN32
    const auto raw = CreateFileW(lockfile.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
        mode == StorageMode::existing ? OPEN_EXISTING : OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    Handle lock(raw);
    if (raw == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION)
        throw PLANB_SEARCH_BUSY;
    if (!ordinary_file(raw))
        storage_error();
    discard_pending();
    lock_ = lock.release();
#else
    const int creation = mode == StorageMode::existing ? 0 : O_CREAT;
    const int fd = ::open(lockfile.c_str(), O_RDWR | creation | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (!ordinary_file(fd)) {
        if (fd >= 0)
            ::close(fd);
        storage_error();
    }
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        const auto error = errno;
        ::close(fd);
        if (error == EWOULDBLOCK)
            throw PLANB_SEARCH_BUSY;
        storage_error();
    }
    try {
        discard_pending();
    } catch (...) {
        ::close(fd);
        throw;
    }
    lock_ = fd;
#endif
}

PrivateStorage::~PrivateStorage() {
#ifdef _WIN32
    CloseHandle(lock_);
#else
    ::close(lock_);
#endif
}

fs::path PrivateStorage::active() const { return directory_ / (stem_ + ".v1"); }
fs::path PrivateStorage::pending() const { return directory_ / (stem_ + ".pending"); }

void PrivateStorage::discard_pending() { fs::remove(pending()); }

void PrivateStorage::commit() {
    const auto staged = pending();
    const auto destination = active();
#ifdef _WIN32
    {
        const Handle file(CreateFileW(staged.c_str(), GENERIC_WRITE, 0, nullptr,
            OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!ordinary_file(file.get()) || !FlushFileBuffers(file.get()))
            storage_error();
    }
    if (!MoveFileExW(staged.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        storage_error();
#else
    const int fd = ::open(staged.c_str(), O_WRONLY | O_CLOEXEC | O_NOFOLLOW);
    const int directory_fd = ::open(directory_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    const bool flushed = ordinary_file(fd) && ::fsync(fd) == 0;
    if (fd >= 0)
        ::close(fd);
    if (!flushed || directory_fd < 0 || ::rename(staged.c_str(), destination.c_str()) != 0) {
        if (directory_fd >= 0)
            ::close(directory_fd);
        storage_error();
    }
    // The logical commit point is rename. After it, in-memory readers must
    // see the new generation even if the filesystem declines a directory sync.
    ::fsync(directory_fd);
    ::close(directory_fd);
#endif
}

void PrivateStorage::purge() {
    discard_pending();
    fs::remove(active());
}

} // namespace planb::semantic
