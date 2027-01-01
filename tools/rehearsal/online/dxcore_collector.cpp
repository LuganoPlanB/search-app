// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <initguid.h>
#include <dxcore_interface.h>

#include <algorithm>
#include <bit>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
constexpr size_t max_engines = 256;
constexpr size_t max_windows = 256;
constexpr auto counter = DXCoreAdapterState::AdapterEngineRunningTimeByProcessMicroseconds;
static_assert(sizeof(DXCoreEngineQueryInput) == 12 && offsetof(DXCoreEngineQueryInput, processId) == 8);
static_assert(sizeof(DXCoreEngineQueryOutput) == 16 &&
              offsetof(DXCoreEngineQueryOutput, processQuerySucceeded) == 8);

struct Error {
    const char* stage;
    uint32_t code;
};

void check(HRESULT result, const char* stage) {
    if (FAILED(result))
        throw Error{stage, static_cast<uint32_t>(result)};
}

template<class T>
struct Release {
    void operator()(T* value) const { value->Release(); }
};

auto parse(std::string_view text, uint64_t minimum, uint64_t maximum, int base = 10) {
    uint64_t value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value, base);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
        value < minimum || value > maximum)
        throw Error{"arguments", 0};
    return value;
}

void hex(uint64_t value, int width) {
    std::cout << '"' << std::hex << std::setw(width) << std::setfill('0') << value << std::dec << '"';
}

uint64_t luid_key(LUID value) {
    return static_cast<uint64_t>(static_cast<uint32_t>(value.HighPart)) << 32 | value.LowPart;
}

struct Identity {
    uint64_t luid;
    uint64_t version;
    DXCoreHardwareID hardware;
};

Identity identify(IDXCoreAdapter& adapter, LUID luid) {
    Identity result{luid_key(luid), 0, {}};
    check(adapter.GetProperty(DXCoreAdapterProperty::DriverVersion, &result.version), "driver-version");
    DXCoreHardwareIDParts parts{};
    const auto status = adapter.GetProperty(DXCoreAdapterProperty::HardwareIDParts, &parts);
    if (SUCCEEDED(status)) {
        result.hardware = {parts.vendorID, parts.deviceID,
                           (parts.subSystemID & 0xffff) << 16 | (parts.subVendorID & 0xffff),
                           parts.revisionID};
    } else {
        check(adapter.GetProperty(DXCoreAdapterProperty::HardwareID, &result.hardware), "hardware-identity");
    }
    return result;
}

void identity_json(const Identity& id) {
    std::cout << "{\"luid\":";
    hex(id.luid, 16);
    std::cout << ",\"vendor\":";
    hex(id.hardware.vendorID, 4);
    std::cout << ",\"device\":";
    hex(id.hardware.deviceID, 4);
    std::cout << ",\"subsystem\":";
    hex(id.hardware.subSysID, 8);
    std::cout << ",\"revision\":";
    hex(id.hardware.revision, 2);
    std::cout << ",\"driver\":\"" << (id.version >> 48) << '.' << ((id.version >> 32) & 0xffff)
              << '.' << ((id.version >> 16) & 0xffff) << '.' << (id.version & 0xffff) << "\"}";
}

struct Reading {
    uint64_t before_qpc;
    uint64_t after_qpc;
    uint64_t running_us;
};

struct Delta {
    uint64_t from_qpc;
    uint64_t to_qpc;
    uint64_t elapsed_us;
};

struct Counter {
    std::optional<Reading> previous;
    unsigned good = 0;
    unsigned invalid = 0;
    unsigned failed = 0;
    unsigned reset = 0;
    unsigned comparable = 0;
    unsigned positive = 0;
    uint32_t last_hresult = 0;

    std::optional<Delta> add(Reading current, uint32_t error, bool valid) {
        if (error || !valid) {
            (error ? failed : invalid)++;
            if (error)
                last_hresult = error;
            previous.reset();
            return {};
        }
        ++good;
        const auto old = previous;
        previous = current;
        if (!old)
            return {};
        if (current.running_us < old->running_us) {
            ++reset;
            return {};
        }
        ++comparable;
        if (current.running_us == old->running_us)
            return {};
        ++positive;
        return Delta{old->before_qpc, current.after_qpc, current.running_us - old->running_us};
    }
};

struct Engine {
    DXCoreAdapterEngineIndex index;
    Counter activity;
};

struct Window {
    size_t engine;
    Delta delta;
};

struct Sample {
    Reading reading{};
    HRESULT status = 0;
    bool valid = false;
};

uint64_t qpc() {
    LARGE_INTEGER tick{};
    if (!QueryPerformanceCounter(&tick) || tick.QuadPart < 0)
        throw Error{"qpc", GetLastError()};
    return static_cast<uint64_t>(tick.QuadPart);
}

void observed_process(HANDLE process, DWORD timeout) {
    const auto state = WaitForSingleObject(process, timeout);
    if (state == WAIT_OBJECT_0)
        throw Error{"process-exited", 0};
    if (state != WAIT_TIMEOUT)
        throw Error{"process-wait", GetLastError()};
}

std::vector<Engine> engines_for(IDXCoreAdapter& adapter) {
    IDXCoreAdapter1* raw = nullptr;
    check(adapter.QueryInterface(IID_IDXCoreAdapter1, reinterpret_cast<void**>(&raw)), "adapter1");
    const std::unique_ptr<IDXCoreAdapter1, Release<IDXCoreAdapter1>> extended(raw);
    uint32_t physical = 0;
    check(adapter.GetProperty(DXCoreAdapterProperty::PhysicalAdapterCount, &physical), "physical-count");
    if (physical == 0 || physical > max_engines)
        throw Error{"physical-count-out-of-range", physical};

    std::vector<Engine> engines;
    for (uint32_t node = 0; node < physical; ++node) {
        uint32_t count = 0;
        check(extended->GetPropertyWithInput(DXCoreAdapterProperty::AdapterEngineCount, &node, &count),
              "engine-count");
        if (count > max_engines - engines.size())
            throw Error{"engine-count-out-of-range", count};
        for (uint32_t index = 0; index < count; ++index)
            engines.push_back({{node, index}, {}});
    }
    if (engines.empty())
        throw Error{"no-engines", 0};
    return engines;
}

int observe(IDXCoreAdapter& adapter, IDXCoreAdapterList& list, const Identity& identity, std::string_view kind,
            DWORD pid, unsigned duration, unsigned interval) {
    if (!adapter.IsQueryStateSupported(counter))
        throw Error{"process-counter-unsupported", 0};
    auto engines = engines_for(adapter);
    const auto close = [](HANDLE handle) { CloseHandle(handle); };
    const std::unique_ptr<void, decltype(close)> process(OpenProcess(SYNCHRONIZE, FALSE, pid), close);
    if (!process)
        throw Error{"open-process", GetLastError()};
    observed_process(process.get(), 0);

    LARGE_INTEGER frequency{};
    if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0)
        throw Error{"qpc-frequency", GetLastError()};
    const auto begin = qpc();
    const auto deadline = Clock::now() + std::chrono::milliseconds(duration);
    std::vector<Sample> samples(engines.size());
    std::vector<Window> windows;
    unsigned discarded_windows = 0;
    unsigned scans = 0;
    const char* end = "deadline";
    uint32_t end_code = 0;
    try {
        while (Clock::now() < deadline) {
            observed_process(process.get(), 0);
            if (list.IsStale() || !adapter.IsValid())
                throw Error{"adapter-changed", 0};
            bool complete = true;
            for (size_t i = 0; i < engines.size(); ++i) {
                if (Clock::now() >= deadline) {
                    complete = false;
                    break;
                }
                DXCoreEngineQueryInput input{engines[i].index, pid};
                DXCoreEngineQueryOutput output{};
                auto& sample = samples[i];
                sample.reading.before_qpc = qpc();
                sample.status = adapter.QueryState(counter, &input, &output);
                sample.reading.after_qpc = qpc();
                sample.reading.running_us = output.runningTime;
                sample.valid = output.processQuerySucceeded;
            }
            observed_process(process.get(), 0);
            if (list.IsStale() || !adapter.IsValid())
                throw Error{"adapter-changed", 0};
            if (!complete || Clock::now() >= deadline)
                break;
            ++scans;
            for (size_t i = 0; i < samples.size(); ++i) {
                const auto& sample = samples[i];
                const auto error = sample.status != S_OK ? static_cast<uint32_t>(sample.status) : 0;
                const auto delta = engines[i].activity.add(sample.reading, error, sample.valid);
                if (delta) {
                    if (windows.size() < max_windows)
                        windows.push_back({i, *delta});
                    else
                        ++discarded_windows;
                }
            }
            if (Clock::now() >= deadline)
                break;
            const auto time_left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()).count();
            if (time_left > 0)
                observed_process(process.get(), static_cast<DWORD>(std::min<int64_t>(interval, time_left)));
        }
    } catch (const Error& error) {
        end = error.stage;
        end_code = error.code;
    }
    const auto finish = qpc();
    const auto comparable = std::ranges::count_if(engines, [](const auto& e) { return e.activity.comparable > 0; });
    const auto positive = std::ranges::count_if(engines, [](const auto& e) { return e.activity.positive > 0; });
    const bool ended_normally = std::string_view(end) == "deadline" || std::string_view(end) == "process-exited";
    const auto state = positive ? "activity-observed" : comparable ? "no-delta-observed" : "counter-unverified";
    std::cout << "{\"schema\":1,\"mode\":\"observe\",\"device_kind\":\"" << kind
              << "\",\"target_pid\":" << pid << ",\"status\":\"" << state
              << "\",\"end\":\"" << end << "\",\"end_code\":" << end_code
              << ",\"method\":\"DXCore.AdapterEngineRunningTimeByProcessMicroseconds\",\"adapter\":";
    identity_json(identity);
    std::cout << ",\"qpc_frequency\":" << frequency.QuadPart << ",\"begin_qpc\":" << begin
              << ",\"end_qpc\":" << finish << ",\"duration_ms\":" << duration
              << ",\"interval_ms\":" << interval << ",\"complete_scans\":" << scans
              << ",\"engines_with_comparable_samples\":" << comparable
              << ",\"engines_with_positive_delta\":" << positive
              << ",\"positive_windows_discarded\":" << discarded_windows << ",\"engines\":[";
    bool first = true;
    for (const auto& engine : engines) {
        const auto& a = engine.activity;
        std::cout << (first ? "" : ",") << "{\"physical\":" << engine.index.physicalAdapterIndex
                  << ",\"engine\":" << engine.index.engineIndex << ",\"good\":" << a.good
                  << ",\"invalid\":" << a.invalid << ",\"failed\":" << a.failed
                  << ",\"resets\":" << a.reset << ",\"comparable\":" << a.comparable
                  << ",\"positive\":" << a.positive << ",\"last_hresult\":" << a.last_hresult << '}';
        first = false;
    }
    std::cout << "],\"positive_windows\":[";
    first = true;
    for (const auto& window : windows) {
        const auto& location = engines[window.engine].index;
        std::cout << (first ? "" : ",") << "{\"physical\":" << location.physicalAdapterIndex
                  << ",\"engine\":" << location.engineIndex << ",\"from_qpc\":" << window.delta.from_qpc
                  << ",\"to_qpc\":" << window.delta.to_qpc << ",\"delta_us\":" << window.delta.elapsed_us << '}';
        first = false;
    }
    std::cout << "],\"graph_placement\":\"unverified\"}\n";
    return ended_normally && comparable ? 0 : 1;
}
}

int main(int argc, char** argv) {
    try {
        if (argc != 3 && argc != 7)
            throw Error{"arguments", 0};
        const std::string_view mode = argv[1], kind = argv[2];
        if ((mode != "list" && mode != "observe") || (kind != "gpu" && kind != "npu") ||
            (mode == "list" ? argc != 3 : argc != 7))
            throw Error{"arguments", 0};
        if (mode == "observe" && std::string_view(argv[3]).size() != 16)
            throw Error{"arguments", 0};
        const auto key = mode == "observe" ? parse(argv[3], 0, UINT64_MAX, 16) : 0;
        const auto pid = mode == "observe" ? static_cast<DWORD>(parse(argv[4], 1, UINT32_MAX)) : 0;
        const auto duration = mode == "observe" ? static_cast<unsigned>(parse(argv[5], 250, 240000)) : 0;
        const auto interval = mode == "observe" ? static_cast<unsigned>(parse(argv[6], 50, std::min(duration, 5000u))) : 0;

        const auto release_module = [](HMODULE module) { FreeLibrary(module); };
        const std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(release_module)> library(
            LoadLibraryExW(L"dxcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), release_module);
        if (!library)
            throw Error{"load-system-dxcore", GetLastError()};
        using CreateFactory = HRESULT (WINAPI*)(REFIID, void**);
        const auto symbol = GetProcAddress(library.get(), "DXCoreCreateAdapterFactory");
        if (!symbol)
            throw Error{"factory-symbol", GetLastError()};
        const auto create = std::bit_cast<CreateFactory>(symbol);
        IDXCoreAdapterFactory* raw_factory = nullptr;
        check(create(IID_IDXCoreAdapterFactory, reinterpret_cast<void**>(&raw_factory)), "factory");
        const std::unique_ptr<IDXCoreAdapterFactory, Release<IDXCoreAdapterFactory>> factory(raw_factory);

        const auto& attribute = kind == "npu" ? DXCORE_HARDWARE_TYPE_ATTRIBUTE_NPU : DXCORE_HARDWARE_TYPE_ATTRIBUTE_GPU;
        IDXCoreAdapterList* raw_list = nullptr;
        check(factory->CreateAdapterList(1, &attribute, IID_IDXCoreAdapterList, reinterpret_cast<void**>(&raw_list)),
              "adapter-list");
        const std::unique_ptr<IDXCoreAdapterList, Release<IDXCoreAdapterList>> list(raw_list);
        const auto count = list->GetAdapterCount();
        if (count > 64)
            throw Error{"adapter-count-out-of-range", count};
        std::vector<Identity> inventory;
        for (uint32_t i = 0; i < count; ++i) {
            IDXCoreAdapter* raw_adapter = nullptr;
            check(list->GetAdapter(i, IID_IDXCoreAdapter, reinterpret_cast<void**>(&raw_adapter)), "adapter");
            const std::unique_ptr<IDXCoreAdapter, Release<IDXCoreAdapter>> adapter(raw_adapter);
            LUID luid{};
            check(adapter->GetProperty(DXCoreAdapterProperty::InstanceLuid, &luid), "adapter-luid");
            if (mode == "observe" && luid_key(luid) != key)
                continue;
            bool hardware = false;
            check(adapter->GetProperty(DXCoreAdapterProperty::IsHardware, &hardware), "is-hardware");
            if (!hardware || !adapter->IsAttributeSupported(attribute))
                continue;
            if (list->IsStale() || !adapter->IsValid())
                throw Error{"adapter-changed", 0};
            const auto identity = identify(*adapter, luid);
            if (mode == "observe")
                return observe(*adapter, *list, identity, kind, pid, duration, interval);
            inventory.push_back(identity);
        }
        if (mode == "observe")
            throw Error{"no-matching-adapter", 0};
        std::cout << "{\"schema\":1,\"mode\":\"list\",\"device_kind\":\"" << kind
                  << "\",\"adapters\":[";
        for (size_t i = 0; i < inventory.size(); ++i) {
            if (i)
                std::cout << ',';
            identity_json(inventory[i]);
        }
        std::cout << "]}\n";
        return inventory.empty() ? 1 : 0;
    } catch (const Error& error) {
        if (std::string_view(error.stage) == "arguments")
            std::cerr << "Usage: collector.exe list <gpu|npu> | observe <gpu|npu> <luid-hex> "
                         "<test-pid> <duration-ms> <interval-ms>\n";
        std::cout << "{\"schema\":1,\"status\":\"error\",\"stage\":\"" << error.stage
                  << "\",\"code\":" << error.code << ",\"graph_placement\":\"unverified\"}\n";
        return std::string_view(error.stage) == "arguments" ? 2 : 1;
    }
}
