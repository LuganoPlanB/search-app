// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "media.hpp"

#include "content.hpp"
#include "models_internal.hpp"

#include <random>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <sddl.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace planb::media {
namespace {

using content::status;

#ifdef _WIN32
using Handle = std::unique_ptr<void, decltype(&::CloseHandle)>;
#endif

template<typename... Values>
std::string stamp(Values... values) {
    return (std::string{} + ... + (std::to_string(values) + ":"));
}

} // namespace

bool local_path(const fs::path& path) {
#ifdef _WIN32
    const auto& native = path.native();
    return path.is_absolute() && native.size() >= 3 && native[1] == L':' &&
           native.find(L':', 2) == native.npos &&
           GetDriveTypeW(path.root_path().c_str()) == DRIVE_FIXED;
#else
    return path.is_absolute();
#endif
}

std::string source_stamp(const fs::path& path) {
    if (!local_path(path))
        return {};
#ifdef _WIN32
    const auto handle = CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return {};
    Handle file(handle, ::CloseHandle);
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_BASIC_INFO basic{};
    if (GetFileType(file.get()) != FILE_TYPE_DISK || !GetFileInformationByHandle(file.get(), &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        !GetFileInformationByHandleEx(file.get(), FileBasicInfo, &basic, sizeof(basic)))
        return {};
    return stamp(info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow,
                 info.nFileSizeHigh, info.nFileSizeLow, basic.LastWriteTime.QuadPart, basic.ChangeTime.QuadPart);
#else
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return {};
    struct stat info{};
    const bool regular = fstat(fd, &info) == 0 && S_ISREG(info.st_mode);
    close(fd);
    if (!regular)
        return {};
    return stamp(info.st_dev, info.st_ino, info.st_size, info.st_mtim.tv_sec, info.st_mtim.tv_nsec,
                 info.st_ctim.tv_sec, info.st_ctim.tv_nsec);
#endif
}

namespace {
#ifdef _WIN32
struct LocalFree {
    void operator()(void* value) const noexcept { ::LocalFree(value); }
};

std::unique_ptr<void, LocalFree> private_acl() {
    HANDLE raw_token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw_token))
        return {};
    Handle token(raw_token, ::CloseHandle);
    DWORD bytes = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &bytes);
    if (!bytes)
        return {};
    std::vector<unsigned char> data(bytes);
    if (!GetTokenInformation(token.get(), TokenUser, data.data(), bytes, &bytes))
        return {};
    PWSTR sid = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(data.data())->User.Sid, &sid))
        return {};
    std::unique_ptr<wchar_t, LocalFree> sid_string(sid);
    const auto acl = std::wstring(L"D:P(A;OICI;FA;;;") + sid + L")";
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(), SDDL_REVISION_1,
                                                             &descriptor, nullptr))
        return {};
    return std::unique_ptr<void, LocalFree>(descriptor);
}
#endif

fs::path reserve_directory(const fs::path& root) {
#ifdef _WIN32
    auto descriptor = private_acl();
    if (!descriptor)
        return {};
    SECURITY_ATTRIBUTES security{sizeof(security), descriptor.get(), FALSE};
    std::random_device random;
    for (int attempt = 0; attempt < 16; ++attempt) {
        const auto name = L"transcribe-" + std::to_wstring(random()) + L"-" + std::to_wstring(random());
        const auto candidate = root / name;
        if (CreateDirectoryW(candidate.c_str(), &security))
            return candidate;
        if (GetLastError() != ERROR_ALREADY_EXISTS)
            break;
    }
#else
    auto candidate = (root / "transcribe-XXXXXX").native();
    if (mkdtemp(candidate.data()))
        return fs::path(std::move(candidate));
#endif
    return {};
}

planb_search_status model_error(const llm::ModelError& error) {
    using llm::ModelErrorCode;
    if (error.code() == ModelErrorCode::cancelled)
        return status(PLANB_SEARCH_CANCELLED);
    if (error.code() == ModelErrorCode::cache_miss)
        return status(PLANB_SEARCH_UNSUPPORTED, PLANB_SEARCH_DOMAIN_MEDIA, PLANB_SEARCH_MEDIA_MODEL_MISSING);
    return status(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_DOMAIN_MEDIA, PLANB_SEARCH_MEDIA_MODEL_INVALID);
}

} // namespace

Job::~Job() {
    if (!directory.empty()) {
        std::error_code ignored;
        fs::remove_all(directory, ignored);
    }
}

const llm::ModelManifest& whisper_model(bool tiny) {
    static const llm::ModelManifest turbo{
        "ggerganov/whisper.cpp", "5359861c739e955e79d9a303bcbc70fb988958b1",
        {{"ggml-large-v3-turbo.bin", 1624555275,
          "1fc70f774d38eb169993ac391eea357ef47c88757ef72ee5943879b7e8e2bc69"}},
        "Whisper weights by OpenAI, distributed by whisper.cpp under the MIT license."};
    static const llm::ModelManifest small{
        "ggerganov/whisper.cpp", "5359861c739e955e79d9a303bcbc70fb988958b1",
        {{"ggml-tiny.bin", 77691713,
          "be07e048e1e599ad46341c8d2a135645097a538221678b7acdd1b1919c6e1b21"}},
        "Whisper weights by OpenAI, distributed by whisper.cpp under the MIT license."};
    return tiny ? small : turbo;
}

planb_search_status check_access(const JobRequest& request, const Job& job) {
    if (!request.allow || !request.allow(job.source) ||
        job.stamp.empty() || source_stamp(job.source.path) != job.stamp)
        return status(PLANB_SEARCH_ACCESS_DENIED);
    return status(PLANB_SEARCH_OK);
}

planb_search_status prepare_job(const JobRequest& request, const llm::ModelManifest& manifest,
                               std::stop_token stop, std::unique_ptr<Job>& out) {
    out.reset();
    if (stop.stop_requested())
        return status(PLANB_SEARCH_CANCELLED);
    if (!request.allow || !local_path(request.source.path) || request.source.revision.empty() ||
        !local_path(request.private_root) || request.watched_roots.empty() || manifest.files.size() != 1 ||
        (!request.model_override.empty() && !local_path(request.model_override)))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);

    return content::boundary([&] {
        const auto private_root = fs::canonical(request.private_root);
        const auto source = fs::weakly_canonical(request.source.path);
        if (!local_path(private_root) || !local_path(source) || !fs::is_directory(private_root))
            return status(PLANB_SEARCH_INVALID_ARGUMENT);
        bool watched = false;
        for (const auto& configured_root : request.watched_roots) {
            if (!local_path(configured_root))
                return status(PLANB_SEARCH_INVALID_ARGUMENT);
            const auto root = fs::weakly_canonical(configured_root);
            if (!local_path(root) || llm::detail::inside(root, private_root) ||
                llm::detail::inside(private_root, root))
                return status(PLANB_SEARCH_INVALID_ARGUMENT);
            watched = watched || llm::detail::inside(root, source);
        }
        if (!watched || !fs::is_regular_file(fs::symlink_status(source)))
            return status(PLANB_SEARCH_ACCESS_DENIED);

        auto job = std::make_unique<Job>();
        job->source = {source, request.source.revision};
        if (!request.allow(job->source))
            return status(PLANB_SEARCH_ACCESS_DENIED);
        try {
            auto resolved = llm::resolve_model(manifest, llm::model_storage(request.storage),
                                               request.model_override, stop);
            job->model = std::move(resolved.files.front());
            if (!local_path(job->model))
                return status(PLANB_SEARCH_ACCESS_DENIED);
        } catch (const llm::ModelError& error) {
            return model_error(error);
        }
        if (stop.stop_requested())
            return status(PLANB_SEARCH_CANCELLED);
        if (!request.allow(job->source))
            return status(PLANB_SEARCH_ACCESS_DENIED);
        job->stamp = source_stamp(job->source.path);
        if (job->stamp.empty())
            return status(PLANB_SEARCH_ACCESS_DENIED);
        job->directory = reserve_directory(private_root);
        if (job->directory.empty())
            return status(PLANB_SEARCH_IO_ERROR);
        if (stop.stop_requested())
            return status(PLANB_SEARCH_CANCELLED);
        out = std::move(job);
        return status(PLANB_SEARCH_OK);
    });
}

} // namespace planb::media
