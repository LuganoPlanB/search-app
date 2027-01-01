// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "model_install_internal.hpp"

#include <array>
#include <atomic>
#include <future>
#include <iostream>
#include <limits>
#include <random>
#include <thread>
#include <utility>

namespace fs = std::filesystem;
using namespace planb::llm;
using namespace std::chrono_literals;

namespace {

using Clock = std::chrono::steady_clock;
#ifdef _WIN32
using NativeSocket = SOCKET;
using SocketLength = int;
constexpr auto invalid_socket = INVALID_SOCKET;
constexpr int send_flags = 0;
#else
using NativeSocket = int;
using SocketLength = socklen_t;
constexpr auto invalid_socket = -1;
constexpr int send_flags = MSG_NOSIGNAL;
#endif

const ModelManifest pinned{
    "fixtures/test", std::string(40, '1'),
    {{"weights.gguf", 3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"}},
    "Synthetic model fixture\nLicense: CC0-1.0\n"
};
constexpr std::string_view secret = "fixture-secret-value";

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

class Fixture {
public:
    Fixture() {
        std::random_device random;
        const auto temporary = fs::temp_directory_path();
        for (int attempt = 0; attempt < 20; ++attempt) {
            const auto directory = temporary / ("planb-acquisition-" + std::to_string(random()));
            if (fs::create_directory(directory)) {
                root = directory;
                return;
            }
        }
        throw std::runtime_error("Cannot allocate the loopback test fixture.");
    }

    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    ~Fixture() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }

    ModelStorage storage() const { return {root / "registry", root / "hub", root / "compiled"}; }
    fs::path root;
};

class SocketRuntime {
public:
    SocketRuntime() {
#ifdef _WIN32
        WSADATA state{};
        require(WSAStartup(MAKEWORD(2, 2), &state) == 0, "Cannot start Winsock for loopback tests.");
#endif
    }
    SocketRuntime(const SocketRuntime&) = delete;
    SocketRuntime& operator=(const SocketRuntime&) = delete;
    ~SocketRuntime() {
#ifdef _WIN32
        WSACleanup();
#endif
    }
};

class Socket {
public:
    explicit Socket(NativeSocket socket) : socket_(socket) {
        require(socket_ != invalid_socket, "Cannot open the loopback fixture socket.");
    }
    Socket() : Socket(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)) {}
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket() {
#ifdef _WIN32
        closesocket(socket_);
#else
        close(socket_);
#endif
    }

    NativeSocket get() const noexcept { return socket_; }

private:
    NativeSocket socket_;
};

sockaddr_in loopback_address(std::uint16_t port) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    return address;
}

bool readable(const Socket& socket, long milliseconds) {
    fd_set readers;
    FD_ZERO(&readers);
    FD_SET(socket.get(), &readers);
    timeval timeout{milliseconds / 1000, (milliseconds % 1000) * 1000};
#ifdef _WIN32
    const int limit = 0;
#else
    const int limit = socket.get() + 1;
#endif
    const auto result = select(limit, &readers, nullptr, nullptr, &timeout);
    require(result >= 0, "Cannot poll the loopback fixture socket.");
    return result != 0;
}

void send_text(const Socket& socket, std::string_view text) {
    while (!text.empty()) {
        const auto count = send(socket.get(), text.data(), static_cast<int>(text.size()), send_flags);
        require(count > 0, "Cannot write to the loopback fixture socket.");
        text.remove_prefix(static_cast<std::size_t>(count));
    }
}

std::string read_headers(const Socket& socket) {
    std::array<char, 1024> buffer{};
    std::string data;
    const auto deadline = Clock::now() + 5s;
    while (data.find("\r\n\r\n") == data.npos) {
        require(Clock::now() < deadline && readable(socket, 1000), "Loopback fixture headers timed out.");
        const auto count = recv(socket.get(), buffer.data(), static_cast<int>(buffer.size()), 0);
        require(count > 0, "Loopback fixture headers were interrupted.");
        data.append(buffer.data(), static_cast<std::size_t>(count));
        require(data.size() < 8192, "Loopback fixture headers exceeded their bound.");
    }
    return data;
}

std::string request_path(const ModelManifest& manifest, const ModelFile& file) {
    return "/" + manifest.repository + "/resolve/" + manifest.revision + "/" + file.name;
}

class Loopback {
public:
    using Response = std::function<std::string(std::string_view, std::stop_token)>;

    explicit Loopback(Response response) {
        auto address = loopback_address(0);
        require(bind(listener_.get(), reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0 &&
                listen(listener_.get(), 4) == 0, "Cannot listen on the loopback fixture.");
        SocketLength length = sizeof(address);
        require(getsockname(listener_.get(), reinterpret_cast<sockaddr*>(&address), &length) == 0,
                "Cannot determine loopback fixture port.");
        port_ = ntohs(address.sin_port);
        worker_ = std::jthread([this, reply = std::move(response)](std::stop_token stop) {
            try {
                while (!stop.stop_requested()) {
                    if (!readable(listener_, 25))
                        continue;
                    Socket client(accept(listener_.get(), nullptr, nullptr));
                    ++connections_;
                    const auto request = read_headers(client);
                    require(request.find(secret) == request.npos, "A bearer token leaked to the loopback fixture.");
                    send_text(client, reply(request, stop));
                }
            } catch (...) {
                failure_ = std::current_exception();
            }
        });
    }

    unsigned connections() const { return connections_; }
    unsigned transfers() const { return transfers_; }

    detail::ModelTransfer transport() {
        return [this](const ModelManifest& manifest, const ModelFile& file, std::string_view token,
                      const detail::ModelSink& sink, std::stop_token stop, detail::TransferDeadline deadline) {
            ++transfers_;
#ifdef _WIN32
            detail::transfer_winhttp(manifest, file, token, sink, stop, deadline, port_);
#else
            // Linux's portable checks use a socket fixture. Windows exercises the SDK transport itself.
            (void)token;
            Socket socket;
            const auto endpoint = loopback_address(port_);
            require(connect(socket.get(), reinterpret_cast<const sockaddr*>(&endpoint), sizeof(endpoint)) == 0,
                    "Cannot connect to the loopback fixture.");
            send_text(socket, "GET " + request_path(manifest, file) + " HTTP/1.1\r\n"
                              "Host: 127.0.0.1\r\nConnection: close\r\n\r\n");
            const auto initial = read_headers(socket);
            if (!initial.starts_with("HTTP/1.1 200 "))
                throw ModelError(ModelErrorCode::network, "Loopback model response failed.");
            const auto body = std::string_view(initial).substr(initial.find("\r\n\r\n") + 4);
            if (!body.empty())
                sink(std::span(body.data(), body.size()));
            std::array<char, 1024> buffer{};
            while (true) {
                detail::check_stop(stop);
                require(Clock::now() < deadline && readable(socket, 1000), "Loopback fixture read timed out.");
                const auto count = recv(socket.get(), buffer.data(), static_cast<int>(buffer.size()), 0);
                require(count >= 0, "Cannot read the loopback fixture response.");
                if (count == 0)
                    return;
                sink(std::span(buffer.data(), static_cast<std::size_t>(count)));
            }
#endif
        };
    }

    void finish() {
        worker_.request_stop();
        worker_.join();
        if (failure_)
            std::rethrow_exception(failure_);
    }

private:
    Socket listener_;
    std::uint16_t port_ = 0;
    std::atomic_uint connections_{0};
    std::atomic_uint transfers_{0};
    std::exception_ptr failure_;
    std::jthread worker_;
};

std::string reply(std::string_view body, int length) {
    return "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + std::to_string(length) +
           "\r\n\r\n" + std::string(body);
}

ModelAcquisitionOptions consent() {
    return {.consent = DownloadConsent::granted, .bearer_token = std::string(secret)};
}

template<typename Run>
void require_error(ModelErrorCode expected, Run run, bool accept_transport_error = false) {
    try {
        run();
    } catch (const ModelError& error) {
        const std::string_view message = error.what();
        require(message.find(secret) == message.npos, "Model diagnostics exposed a bearer token.");
        require(error.code() == expected || (accept_transport_error && error.code() == ModelErrorCode::network),
                error.what());
        return;
    }
    throw std::runtime_error("Expected a model acquisition error.");
}

template<typename Predicate>
void require_soon(Predicate predicate, const char* message) {
    const auto deadline = Clock::now() + 4s;
    while (!predicate() && Clock::now() < deadline)
        std::this_thread::sleep_for(5ms);
    require(predicate(), message);
}

void concurrent_install() {
    Fixture fixture;
    const auto storage = fixture.storage();
    const auto snapshots = storage.registry / "models--fixtures--test" / "snapshots";
    std::atomic_bool release{false};
    Loopback server([&](std::string_view request, std::stop_token stop) {
        require(request.starts_with("GET " + request_path(pinned, pinned.files.front()) + " "),
                "Download did not request the pinned immutable file.");
        const auto deadline = Clock::now() + 6s;
        while (!release && !stop.stop_requested() && Clock::now() < deadline)
            std::this_thread::sleep_for(5ms);
        require(release, "Concurrent-install fixture release was not observed.");
        return reply("abc", 3);
    });

    auto active = consent();
    std::vector<InstallProgress> events;
    active.install.progress = [&](InstallProgress p) { events.push_back(p); };
    auto waiting = consent();
    std::atomic_bool second_waiting{false};
    waiting.install.progress = [&](InstallProgress p) {
        if (p.phase == InstallPhase::waiting)
            second_waiting = true;
    };
    auto first = std::async(std::launch::async, [&] {
        return detail::acquire_with_transport(pinned, storage, active, server.transport());
    });
    require_soon([&] { return server.connections() == 1; }, "First install did not enter the loopback fixture.");
    auto second = std::async(std::launch::async, [&] {
        return detail::acquire_with_transport(pinned, storage, waiting, server.transport());
    });
    std::stop_source cancel_waiter;
    std::atomic_bool third_waiting{false};
    auto cancelled = consent();
    cancelled.install.stop = cancel_waiter.get_token();
    cancelled.install.progress = [&](InstallProgress p) {
        if (p.phase == InstallPhase::waiting)
            third_waiting = true;
    };
    auto third = std::async(std::launch::async, [&] {
        require_error(ModelErrorCode::cancelled, [&] {
            (void)detail::acquire_with_transport(pinned, storage, cancelled, server.transport());
        });
    });
    try {
        require_soon([&] { return second_waiting.load(); }, "Second install did not reach the registry lock.");
        require_soon([&] { return third_waiting.load(); }, "Cancelled install did not reach the registry lock.");
        require(!fs::exists(snapshots / pinned.revision), "Model bytes became visible before verification.");
        require(second.wait_for(50ms) == std::future_status::timeout, "Second install ignored the held lock.");
        require(third.wait_for(50ms) == std::future_status::timeout, "Third install ignored the held lock.");
        cancel_waiter.request_stop();
        require(third.wait_for(2s) == std::future_status::ready, "Lock waiter ignored cancellation.");
        third.get();
    } catch (...) {
        cancel_waiter.request_stop();
        release = true;
        throw;
    }
    release = true;
    require(first.wait_for(5s) == std::future_status::ready && second.wait_for(5s) == std::future_status::ready,
            "Concurrent model installs did not settle.");
    require(first.get().files == second.get().files, "Concurrent installs disagreed about the published snapshot.");
    server.finish();
    require(server.connections() == 1 && server.transfers() == 1, "The same pinned install downloaded twice.");
    require(events.size() >= 4 && events.back().phase == InstallPhase::ready && events.back().bytes == 3,
            "Acquisition never delivered its final bounded progress event.");
    std::uint64_t received = 0;
    for (const auto& event : events) {
        require(event.total_bytes == 3 && event.bytes >= received && event.bytes <= event.total_bytes,
                "Acquisition progress exceeded the locked manifest.");
        received = event.bytes;
    }
    require(fs::is_regular_file(snapshots / pinned.revision / ".planb-notice.txt"),
            "Acquisition did not publish the model notice.");
}

void failed_download(std::string body, int length, ModelErrorCode error, bool short_response = false) {
    Fixture fixture;
    const auto storage = fixture.storage();
    Loopback server([&](std::string_view, std::stop_token) { return reply(body, length); });
    const auto options = consent();
    require_error(error, [&] {
        (void)detail::acquire_with_transport(pinned, storage, options, server.transport());
    }, short_response);
    server.finish();
    require(server.connections() == 1 && server.transfers() == 1, "Fixture did not deliver the failed acquisition.");
    const auto snapshots = storage.registry / "models--fixtures--test" / "snapshots";
    require(fs::is_empty(snapshots), "Failed download left staged or published bytes.");

    Loopback retry([](std::string_view, std::stop_token) { return reply("abc", 3); });
    const auto ready = detail::acquire_with_transport(pinned, storage, options, retry.transport());
    retry.finish();
    require(ready.files.size() == 1 && retry.connections() == 1 && fs::is_regular_file(ready.files.front()),
            "Retry after failed acquisition did not converge.");
}

void acquisition() {
    concurrent_install();
    failed_download("abd", 3, ModelErrorCode::integrity);
    failed_download("ab", 3, ModelErrorCode::integrity, true);
    failed_download("abcd", 4, ModelErrorCode::integrity);

    Fixture fixture;
    const auto storage = fixture.storage();
    Loopback server([](std::string_view, std::stop_token) { return reply("abc", 3); });
    auto too_large = pinned;
    too_large.files.front().bytes = std::numeric_limits<std::uint64_t>::max() / 4;
    require_error(ModelErrorCode::storage, [&] {
        (void)detail::acquire_with_transport(too_large, storage, consent(), server.transport());
    });
    require(server.transfers() == 0 && server.connections() == 0, "Disk-space rejection attempted a download.");
    auto no_notice = pinned;
    no_notice.notice.clear();
    require_error(ModelErrorCode::invalid_manifest, [&] {
        (void)detail::acquire_with_transport(no_notice, storage, consent(), server.transport());
    });
    require(server.transfers() == 0 && server.connections() == 0, "Missing notice attempted a download.");
    std::stop_source stop;
    auto stopped = consent();
    stopped.install.stop = stop.get_token();
    stopped.install.progress = [&](InstallProgress p) {
        if (p.phase == InstallPhase::verifying)
            stop.request_stop();
    };
    require_error(ModelErrorCode::cancelled, [&] {
        (void)detail::acquire_with_transport(pinned, storage, stopped, server.transport());
    });
    server.finish();
    require(server.connections() == 1 && server.transfers() == 1, "Cancellation fixture did not transfer.");
    require(fs::is_empty(storage.registry / "models--fixtures--test" / "snapshots"),
            "Cancelled acquisition left staged or published bytes.");

#ifdef _WIN32
    Loopback redirect([](std::string_view request, std::stop_token) {
        if (request.starts_with("GET /fixture-redirect?opaque=1 "))
            return reply("abc", 3);
        return std::string("HTTP/1.1 302 Found\r\nConnection: close\r\nContent-Length: 0\r\n"
                           "Location: /fixture-redirect?opaque=1\r\n\r\n");
    });
    (void)detail::acquire_with_transport(pinned, storage, consent(), redirect.transport());
    redirect.finish();
    require(redirect.connections() == 2 && redirect.transfers() == 1,
            "WinHTTP did not follow the bounded loopback redirect.");

    Fixture blocked;
    Loopback external([](std::string_view, std::stop_token) {
        return std::string("HTTP/1.1 302 Found\r\nConnection: close\r\nContent-Length: 0\r\n"
                           "Location: https://127.0.0.1:1/signed?token=fixture-secret-value\r\n\r\n");
    });
    require_error(ModelErrorCode::network, [&] {
        (void)detail::acquire_with_transport(pinned, blocked.storage(), consent(), external.transport());
    });
    external.finish();
    require(external.connections() == 1 && external.transfers() == 1, "Redirect fixture did not execute.");
#endif
}

void offline(std::string_view mode) {
    Fixture fixture;
    Loopback server([](std::string_view, std::stop_token) { return reply("abc", 3); });
    if (mode == "offline") {
        require_error(ModelErrorCode::consent_required, [&] {
            (void)detail::acquire_with_transport(pinned, fixture.storage(), {}, server.transport());
        });
    }
    auto options = consent();
    options.offline = mode == "offline";
    require_error(ModelErrorCode::offline, [&] {
        (void)detail::acquire_with_transport(pinned, fixture.storage(), options, server.transport());
    });
    server.finish();
    require(server.connections() == 0 && server.transfers() == 0, "Offline cache miss attempted a network connection.");
    require(fs::is_empty(fixture.root), "Offline cache miss created registry state.");
}

} // namespace

int main(int argc, char** argv) {
    try {
        SocketRuntime sockets;
        require(argc == 2, "Provide one acquisition test case.");
        const std::string_view mode = argv[1];
        if (mode == "acquisition")
            acquisition();
        else if (mode == "offline" || mode == "offline-hf" || mode == "offline-transformers")
            offline(mode);
        else
            throw std::runtime_error("Unknown acquisition test case.");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
