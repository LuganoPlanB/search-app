// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "media.hpp"

#include "content.hpp"

#include <algorithm>
#include <array>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#ifndef __GLIBC__
#include <linux/close_range.h>
#include <sys/syscall.h>
#endif
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace planb::media {
namespace {

using content::status;
constexpr std::size_t output_limit = 64 * 1024;
using Clock = std::chrono::steady_clock;

planb_search_status process_error(int32_t detail = PLANB_SEARCH_MEDIA_PROCESS_FAILED) {
    return status(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_DOMAIN_MEDIA, detail);
}

#ifdef _WIN32

struct Close {
    void operator()(void* handle) const noexcept { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, Close>;

std::wstring quote_argument(std::wstring_view argument) {
    std::wstring result(1, L'"');
    std::size_t backslashes = 0;
    for (auto character : argument) {
        if (character == L'\\') {
            ++backslashes;
            continue;
        }
        result.append(character == L'"' ? 2 * backslashes + 1 : backslashes, L'\\');
        result.push_back(character);
        backslashes = 0;
    }
    return result.append(2 * backslashes, L'\\').append(1, L'"');
}

class InheritedHandles {
public:
    ~InheritedHandles() {
        if (list)
            DeleteProcThreadAttributeList(list);
    }

    bool initialize(HANDLE (&handles)[2]) {
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        if (!bytes)
            return false;
        storage.resize(bytes);
        auto* candidate = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(candidate, 1, 0, &bytes))
            return false;
        list = candidate;
        return UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                         handles, sizeof(handles), nullptr, nullptr) != FALSE;
    }

    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;

private:
    std::vector<unsigned char> storage;
};

class Child {
public:
    ~Child() {
        if (process) {
            job.reset();
            WaitForSingleObject(process.get(), 5000);
        }
    }

    Handle job;
    Handle process;
};

planb_search_status read_output(HANDLE pipe, std::string& output) {
    DWORD available = 0;
    if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr))
        return GetLastError() == ERROR_BROKEN_PIPE ? status(PLANB_SEARCH_OK) : process_error();
    if (available > output_limit - output.size())
        return process_error(PLANB_SEARCH_MEDIA_OUTPUT_LIMIT);
    while (available) {
        std::array<char, 4096> block;
        DWORD bytes = 0;
        const auto count = (std::min)(available, static_cast<DWORD>(block.size()));
        if (!ReadFile(pipe, block.data(), count, &bytes, nullptr) || !bytes)
            return process_error();
        output.append(block.data(), bytes);
        available -= bytes;
    }
    return status(PLANB_SEARCH_OK);
}

#else

struct File {
    int fd = -1;
    ~File() { if (fd >= 0) close(fd); }
};

// Keep pipe descriptors away from standard streams, even in a daemon.
bool move_above_stdio(File& file) {
    if (file.fd > STDERR_FILENO)
        return true;
    const int copy = fcntl(file.fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
    if (copy < 0)
        return false;
    close(file.fd);
    file.fd = copy;
    return true;
}

struct SpawnActions {
    posix_spawn_file_actions_t actions;
    bool ready = posix_spawn_file_actions_init(&actions) == 0;
    ~SpawnActions() { if (ready) posix_spawn_file_actions_destroy(&actions); }
};

struct SpawnAttributes {
    posix_spawnattr_t attributes;
    bool ready = posix_spawnattr_init(&attributes) == 0;
    ~SpawnAttributes() { if (ready) posix_spawnattr_destroy(&attributes); }
};

class Child {
public:
    ~Child() {
        if (pid > 0) {
            kill(-pid, SIGKILL);
            while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
        }
    }
    pid_t pid = -1;
};

planb_search_status read_output(int pipe, std::string& output) {
    for (;;) {
        std::array<char, 4096> block;
        const auto bytes = read(pipe, block.data(), block.size());
        if (!bytes || (bytes < 0 && errno == EAGAIN))
            return status(PLANB_SEARCH_OK);
        if (bytes < 0) {
            if (errno == EINTR)
                continue;
            return process_error();
        }
        if (static_cast<std::size_t>(bytes) > output_limit - output.size())
            return process_error(PLANB_SEARCH_MEDIA_OUTPUT_LIMIT);
        output.append(block.data(), static_cast<std::size_t>(bytes));
    }
}

#endif
} // namespace

planb_search_status run_process(const fs::path& executable,
    const std::vector<fs::path::string_type>& arguments, const fs::path& directory,
    std::chrono::milliseconds timeout, std::stop_token stop, ProcessOutput& out) {
    const auto deadline = Clock::now() + timeout;
    out = {};
    if (stop.stop_requested())
        return status(PLANB_SEARCH_CANCELLED);

#ifdef _WIN32
    std::wstring command = quote_argument(executable.native());
    for (const auto& argument : arguments)
        command.append(L" ").append(quote_argument(argument));
    if (command.size() >= 32767)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);

    std::array<wchar_t, MAX_PATH> windows{};
    const auto units = GetWindowsDirectoryW(windows.data(), static_cast<UINT>(windows.size()));
    if (!units || units >= windows.size())
        return process_error();
    std::wstring environment;
    constexpr wchar_t offline[] = L"HF_HUB_OFFLINE=1\0";
    environment.append(offline, std::size(offline) - 1);
    environment.append(L"SystemRoot=").append(windows.data(), units).push_back(L'\0');
    environment.append(L"TRANSFORMERS_OFFLINE=1").push_back(L'\0');
    environment.push_back(L'\0');

    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (input.get() == INVALID_HANDLE_VALUE) {
        input.release();
        return process_error();
    }
    HANDLE read_end = nullptr, write_end = nullptr;
    if (!CreatePipe(&read_end, &write_end, &security, 0))
        return process_error();
    Handle reader(read_end), writer(write_end);
    if (!SetHandleInformation(reader.get(), HANDLE_FLAG_INHERIT, 0))
        return process_error();

    InheritedHandles inherited;
    HANDLE handles[]{input.get(), writer.get()};
    if (!inherited.initialize(handles))
        return process_error();
    Child child;
    child.job.reset(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!child.job || !SetInformationJobObject(child.job.get(), JobObjectExtendedLimitInformation,
                                              &limits, sizeof(limits)))
        return process_error();
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input.get();
    startup.StartupInfo.hStdOutput = writer.get();
    startup.StartupInfo.hStdError = writer.get();
    startup.lpAttributeList = inherited.list;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
        environment.data(), directory.c_str(), &startup.StartupInfo, &process))
        return process_error();
    child.process.reset(process.hProcess);
    Handle thread(process.hThread);
    writer.reset();
    if (!AssignProcessToJobObject(child.job.get(), child.process.get())) {
        TerminateProcess(child.process.get(), 1);
        return process_error();
    }
    if (ResumeThread(thread.get()) == static_cast<DWORD>(-1))
        return process_error();

    while (Clock::now() < deadline) {
        if (stop.stop_requested())
            return status(PLANB_SEARCH_CANCELLED);
        const auto wait = WaitForSingleObject(child.process.get(), 10);
        if (wait == WAIT_FAILED)
            return process_error();
        const auto result = read_output(reader.get(), out.text);
        if (result.code != PLANB_SEARCH_OK)
            return result;
        if (wait == WAIT_OBJECT_0) {
            DWORD code = 0;
            if (!GetExitCodeProcess(child.process.get(), &code))
                return process_error();
            out.exit_code = code;
            return status(PLANB_SEARCH_OK);
        }
    }
#else
    int pipe[2];
    if (pipe2(pipe, O_CLOEXEC) != 0)
        return process_error();
    File reader{pipe[0]}, writer{pipe[1]};
    if (!move_above_stdio(reader) || !move_above_stdio(writer) ||
        fcntl(reader.fd, F_SETFL, O_NONBLOCK) < 0)
        return process_error();
    SpawnActions spawn;
    SpawnAttributes attributes;
    sigset_t defaults, mask;
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGINT);
    sigaddset(&defaults, SIGTERM);
    sigemptyset(&mask);
    if (!spawn.ready || !attributes.ready ||
        posix_spawn_file_actions_addopen(&spawn.actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) ||
        posix_spawn_file_actions_adddup2(&spawn.actions, writer.fd, STDOUT_FILENO) ||
        posix_spawn_file_actions_adddup2(&spawn.actions, writer.fd, STDERR_FILENO) ||
#ifdef __GLIBC__
        posix_spawn_file_actions_addclosefrom_np(&spawn.actions, STDERR_FILENO + 1) ||
#endif
        posix_spawn_file_actions_addchdir_np(&spawn.actions, directory.c_str()) ||
        posix_spawnattr_setflags(&attributes.attributes,
                                POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK) ||
        posix_spawnattr_setsigdefault(&attributes.attributes, &defaults) ||
        posix_spawnattr_setsigmask(&attributes.attributes, &mask) ||
        posix_spawnattr_setpgroup(&attributes.attributes, 0))
        return process_error();

    std::vector<char*> argv{const_cast<char*>(executable.c_str())};
    for (const auto& argument : arguments)
        argv.push_back(const_cast<char*>(argument.c_str()));
    argv.push_back(nullptr);
    char offline[] = "HF_HUB_OFFLINE=1";
    char transformers[] = "TRANSFORMERS_OFFLINE=1";
    char* environment[]{offline, transformers, nullptr};
    Child child;
    pid_t pid;
    const auto launch = [&] {
        return posix_spawn(&pid, executable.c_str(), &spawn.actions, &attributes.attributes,
                           argv.data(), environment);
    };
#ifdef __GLIBC__
    const int error = launch();
#else
    // musl lacks addclosefrom_np. A short-lived thread marks its private
    // descriptor table close-on-exec without touching other SDK users.
    int error = -1;
    std::thread launcher([&] {
        if (syscall(SYS_close_range, 3u, ~0u, CLOSE_RANGE_UNSHARE | CLOSE_RANGE_CLOEXEC) == 0)
            error = launch();
    });
    launcher.join();
#endif
    if (error)
        return process_error();
    child.pid = pid;
    close(writer.fd);
    writer.fd = -1;

    auto stop_deadline = deadline;
    bool interrupted = false;
    while (Clock::now() < stop_deadline) {
        if (stop.stop_requested() && !interrupted) {
            kill(-child.pid, SIGINT);
            interrupted = true;
            stop_deadline = std::min(deadline, Clock::now() + std::chrono::milliseconds(300));
        }
        siginfo_t info{};
        if (waitid(P_PID, static_cast<id_t>(child.pid), &info, WEXITED | WNOHANG | WNOWAIT) < 0) {
            if (errno == EINTR)
                continue;
            return process_error();
        }
        const auto result = read_output(reader.fd, out.text);
        if (result.code != PLANB_SEARCH_OK)
            return interrupted ? status(PLANB_SEARCH_CANCELLED) : result;
        if (info.si_pid == child.pid) {
            out.exit_code = info.si_code == CLD_EXITED ? info.si_status : 128 + info.si_status;
            return interrupted ? status(PLANB_SEARCH_CANCELLED) : status(PLANB_SEARCH_OK);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
#endif
    return status(stop.stop_requested() ? PLANB_SEARCH_CANCELLED : PLANB_SEARCH_TIMED_OUT);
}

} // namespace planb::media
