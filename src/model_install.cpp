// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "model_install_internal.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <fstream>
#include <limits>
#include <random>
#include <thread>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#include <linux/fs.h>
#endif
#endif

namespace planb::llm {
namespace fs = std::filesystem;
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr std::string_view notice_file = ".planb-notice.txt";

[[noreturn]] void storage_error(const char* message) {
    throw ModelError(ModelErrorCode::storage, message);
}

bool entry_exists(const fs::path& path) {
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (error == std::errc::no_such_file_or_directory)
        return false;
    if (error)
        storage_error("Cannot inspect the shared model registry.");
    return fs::exists(status);
}

void ensure_directory(const fs::path& path) {
    std::error_code error;
    fs::create_directory(path, error);
    if (error || !fs::is_directory(fs::symlink_status(path, error)) || error)
        storage_error("Cannot use the shared model registry directory.");
#ifdef _WIN32
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        storage_error("Shared model registry contains a redirected directory.");
#endif
}

class RegistryLock {
public:
    explicit RegistryLock(const fs::path& path) {
#ifdef _WIN32
        handle_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        BY_HANDLE_FILE_INFORMATION info{};
        if (handle_ == INVALID_HANDLE_VALUE)
            storage_error("Cannot open the shared model install lock.");
        if (!GetFileInformationByHandle(handle_, &info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
            CloseHandle(handle_);
            storage_error("Shared model install lock has an unsafe type.");
        }
#else
        handle_ = ::open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
        if (handle_ < 0)
            storage_error("Cannot open the shared model install lock.");
        struct stat info{};
        if (fstat(handle_, &info) != 0 || !S_ISREG(info.st_mode)) {
            ::close(handle_);
            storage_error("Shared model install lock has an unsafe type.");
        }
#endif
    }

    RegistryLock(const RegistryLock&) = delete;
    RegistryLock& operator=(const RegistryLock&) = delete;
    ~RegistryLock() {
#ifdef _WIN32
        if (held_)
            UnlockFileEx(handle_, 0, 1, 0, &range_);
        CloseHandle(handle_);
#else
        ::close(handle_);
#endif
    }

    void wait(std::stop_token stop) {
        const auto deadline = Clock::now() + 30s;
        do {
            detail::check_stop(stop);
#ifdef _WIN32
            if (LockFileEx(handle_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &range_)) {
                held_ = true;
                return;
            }
            if (GetLastError() != ERROR_LOCK_VIOLATION)
#else
            if (flock(handle_, LOCK_EX | LOCK_NB) == 0)
                return;
            if (errno != EWOULDBLOCK && errno != EAGAIN && errno != EINTR)
#endif
                storage_error("Cannot lock the shared model registry.");
            std::this_thread::sleep_for(25ms);
        } while (Clock::now() < deadline);
        storage_error("Shared model install lock timed out.");
    }

private:
#ifdef _WIN32
    HANDLE handle_{};
    OVERLAPPED range_{};
    bool held_ = false;
#else
    int handle_{};
#endif
};

class StagingDirectory {
public:
    StagingDirectory(const fs::path& snapshots, std::string_view revision) {
        std::random_device random;
        for (int attempt = 0; attempt < 20; ++attempt) {
            auto candidate = snapshots / (".planb-partial-" + std::string(revision) + "-" +
                                           std::to_string(random()) + "-" + std::to_string(random()));
            std::error_code error;
            if (fs::create_directory(candidate, error)) {
                path_ = std::move(candidate);
                return;
            }
            if (error && error != std::errc::file_exists)
                storage_error("Cannot allocate a model staging directory.");
        }
        storage_error("Cannot allocate a unique model staging directory.");
    }

    StagingDirectory(const StagingDirectory&) = delete;
    StagingDirectory& operator=(const StagingDirectory&) = delete;
    ~StagingDirectory() {
        if (!path_.empty()) {
            std::error_code ignored;
            fs::remove_all(path_, ignored);
        }
    }

    const fs::path& path() const noexcept { return path_; }

    void publish(const fs::path& destination) {
#ifdef _WIN32
        if (!MoveFileExW(path_.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH))
            storage_error("Cannot publish the shared model snapshot.");
#elif defined(__linux__) && defined(SYS_renameat2)
        if (syscall(SYS_renameat2, AT_FDCWD, path_.c_str(), AT_FDCWD, destination.c_str(), RENAME_NOREPLACE) != 0)
            storage_error("Cannot publish the shared model snapshot.");
#else
        // Cooperative writers hold the registry lock and the destination has been checked under it.
        std::error_code error;
        fs::rename(path_, destination, error);
        if (error)
            storage_error("Cannot publish the shared model snapshot.");
#endif
        path_.clear();
    }

private:
    fs::path path_;
};

std::string uppercase(std::string text) {
    for (auto& ch : text) {
        if (ch >= 'a' && ch <= 'z')
            ch -= 'a' - 'A';
    }
    return text;
}

bool offline_environment() {
    for (const auto* name : {"HF_HUB_OFFLINE", "TRANSFORMERS_OFFLINE"}) {
        const auto value = uppercase(detail::environment_value({}, name));
        if (value == "1" || value == "ON" || value == "YES" || value == "TRUE")
            return true;
    }
    return false;
}

std::uint64_t install_size(const ModelManifest& manifest) {
    if (manifest.notice.size() > 1024 * 1024 || manifest.notice.find('\0') != std::string::npos ||
        manifest.notice.find_first_not_of(" \t\r\n") == std::string::npos)
        throw ModelError(ModelErrorCode::invalid_manifest, "Model installation requires a license notice.");
    std::uint64_t bytes = 0;
    for (const auto& file : manifest.files) {
        const std::string_view name = file.name;
        if (uppercase(std::string(name.substr(0, name.find('/')))) == uppercase(std::string(notice_file)) ||
            file.bytes > std::numeric_limits<std::uint64_t>::max() - manifest.notice.size() - bytes)
            throw ModelError(ModelErrorCode::invalid_manifest, "Model install manifest has an invalid file or total size.");
        bytes += file.bytes;
    }
    return bytes;
}

class Progress {
public:
    Progress(const ModelInstallOptions& options, std::uint64_t total) : options_(options), total_(total) {}

    void phase(InstallPhase phase) {
        phase_ = phase;
        if (phase == InstallPhase::ready)
            bytes_ = total_;
        notify();
    }

    void transferred(std::size_t count) {
        bytes_ += count;
        if (Clock::now() >= next_)
            notify();
    }

private:
    void notify() {
        next_ = Clock::now() + 100ms;
        if (options_.progress) {
            try {
                options_.progress({phase_, bytes_, total_});
            } catch (...) {
                // Progress observers cannot invalidate an install or its post-publication result.
            }
        }
    }

    const ModelInstallOptions& options_;
    const std::uint64_t total_;
    std::uint64_t bytes_ = 0;
    InstallPhase phase_ = InstallPhase::waiting;
    Clock::time_point next_{};
};

using FileSource = std::function<void(std::size_t, const detail::ModelSink&)>;

ResolvedModel install(const ModelManifest& manifest, const ModelStorage& storage,
                       const ModelInstallOptions& options, const FileSource& source) {
    detail::check_stop(options.stop);
    const auto total = install_size(manifest);
    if (storage.registry.empty())
        storage_error("Specify a directory for the shared model registry.");
    const auto registry = detail::absolute_location(storage.registry);
    for (const auto& other : {storage.hub, storage.compiled}) {
        if (other.empty())
            continue;
        const auto boundary = detail::absolute_location(other);
        if (detail::inside(boundary, registry) || detail::inside(registry, boundary))
            storage_error("Shared model registry requires a directory separate from Hub and compiled state.");
    }

    std::error_code error;
    fs::create_directories(registry, error);
    if (error)
        storage_error("Cannot create the shared model registry.");
    const auto repository = registry / detail::cache_repository(manifest);
    ensure_directory(repository);
    const auto snapshots = repository / "snapshots";
    ensure_directory(snapshots);

    Progress progress(options, total);
    progress.phase(InstallPhase::waiting);
    RegistryLock lock(repository / (".planb-install-" + manifest.revision + ".lock"));
    lock.wait(options.stop);
    if (auto existing = detail::resolve_registry(manifest, storage, options.stop)) {
        progress.phase(InstallPhase::ready);
        return std::move(*existing);
    }
    const auto destination = snapshots / manifest.revision;
    if (entry_exists(destination))
        storage_error("A shared model snapshot already exists but is incomplete. Select another registry or repair it locally.");
    const auto space = fs::space(snapshots, error);
    if (error || space.available < total + manifest.notice.size())
        storage_error("Insufficient disk space for the pinned model install.");

    StagingDirectory staged(snapshots, manifest.revision);
    ResolvedModel result{ModelSource::registry, {}, manifest.revision};
    result.files.reserve(manifest.files.size());
    progress.phase(InstallPhase::transferring);
    for (std::size_t index = 0; index < manifest.files.size(); ++index) {
        detail::check_stop(options.stop);
        const auto& file = manifest.files[index];
        const auto relative = detail::utf8_path(file.name);
        const auto path = staged.path() / relative;
        fs::create_directories(path.parent_path(), error);
        if (error)
            storage_error("Cannot create a model staging subdirectory.");
        std::ofstream output(path, std::ios::binary);
        if (!output)
            storage_error("Cannot open a staged model file.");
        std::uint64_t remaining = file.bytes;
        source(index, [&](std::span<const char> bytes) {
            detail::check_stop(options.stop);
            if (bytes.size() > remaining)
                throw ModelError(ModelErrorCode::integrity, "Received model data exceeds its pinned size.");
            output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            if (!output)
                storage_error("Cannot write the staged model file.");
            remaining -= bytes.size();
            progress.transferred(bytes.size());
        });
        output.close();
        if (!output)
            storage_error("Cannot finish writing the staged model file.");
        if (remaining != 0)
            throw ModelError(ModelErrorCode::integrity, "Received model data is shorter than its pinned size.");
        result.files.push_back(destination / relative);
    }
    progress.phase(InstallPhase::verifying);
    for (const auto& file : manifest.files)
        detail::verify_file(staged.path() / detail::utf8_path(file.name), file, options.stop);

    std::ofstream notice(staged.path() / detail::utf8_path(notice_file), std::ios::binary);
    notice.write(manifest.notice.data(), static_cast<std::streamsize>(manifest.notice.size()));
    notice.close();
    if (!notice)
        storage_error("Cannot write the model license notice.");

    detail::check_stop(options.stop);
    staged.publish(destination);
    progress.phase(InstallPhase::ready);
    return result;
}

} // namespace

ResolvedModel import_model(const ModelManifest& manifest, const ModelStorage& storage,
                           const fs::path& source, const ModelInstallOptions& options) {
    if (source.empty())
        throw ModelError(ModelErrorCode::cache_miss, "Select a local model file or directory to import.");
    const auto verified = resolve_model(manifest, storage, source, options.stop);
    return install(manifest, storage, options, [&](std::size_t index, const detail::ModelSink& sink) {
        std::ifstream input(verified.files[index], std::ios::binary);
        if (!input)
            storage_error("Cannot read the selected model import.");
        std::array<char, 64 * 1024> buffer{};
        while (input) {
            input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            if (const auto count = input.gcount(); count > 0)
                sink(std::span(buffer.data(), static_cast<std::size_t>(count)));
        }
        if (!input.eof() || input.bad())
            storage_error("Cannot finish reading the selected model import.");
    });
}

ResolvedModel detail::acquire_with_transport(const ModelManifest& manifest, const ModelStorage& storage,
                                             const ModelAcquisitionOptions& options,
                                             const ModelTransfer& transfer) {
    try {
        return resolve_model(manifest, storage, {}, options.install.stop);
    } catch (const ModelError& error) {
        if (error.code() != ModelErrorCode::cache_miss)
            throw;
    }
    if (options.offline || offline_environment())
        throw ModelError(ModelErrorCode::offline, "Offline model cache miss. Select a verified file set or import the pinned model locally.");
    if (options.consent != DownloadConsent::granted)
        throw ModelError(ModelErrorCode::consent_required, "Review the model notice and approve acquisition, or import a local copy.");
    if (!transfer)
        throw ModelError(ModelErrorCode::network, "HTTPS acquisition is unavailable on this platform. Import a verified local copy.");
    if (options.bearer_token.size() > 4096 ||
        std::ranges::any_of(options.bearer_token, [](unsigned char ch) { return ch <= 32 || ch >= 127; }))
        throw ModelError(ModelErrorCode::network, "Invalid model access token.");

    const auto deadline = Clock::now() + 30min;
    return install(manifest, storage, options.install, [&](std::size_t index, const ModelSink& sink) {
        check_stop(options.install.stop);
        if (Clock::now() >= deadline)
            throw ModelError(ModelErrorCode::network, "Model download timed out.");
        if (offline_environment())
            throw ModelError(ModelErrorCode::offline, "Offline model cache miss. Select a verified file set or import the pinned model locally.");
        transfer(manifest, manifest.files[index], options.bearer_token, sink, options.install.stop, deadline);
    });
}

ResolvedModel acquire_model(const ModelManifest& manifest, const ModelStorage& storage,
                            const ModelAcquisitionOptions& options) {
#ifdef _WIN32
    return detail::acquire_with_transport(manifest, storage, options,
        [](const auto& target, const auto& file, auto token, const auto& sink, auto stop, auto deadline) {
            detail::transfer_winhttp(target, file, token, sink, stop, deadline);
        });
#else
    return detail::acquire_with_transport(manifest, storage, options, {});
#endif
}

} // namespace planb::llm
