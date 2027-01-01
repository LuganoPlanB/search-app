// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ort_cpu.hpp"
#include "models_internal.hpp"
#include "ort_runtime_pin.hpp"

#include <map>
#include <mutex>
#include <unordered_map>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#if defined(_M_X64) && defined(_MSC_VER)
#include <intrin.h>
#elif defined(__x86_64__)
#include <cpuid.h>
#endif

namespace planb::llm::detail {
namespace {

using GetApiBase = const OrtApiBase* (ORT_API_CALL*)();
using Session = OrtPtr<OrtSession, &OrtApi::ReleaseSession>;
using Graph = std::vector<unsigned char>;
#ifdef _WIN32
constexpr bool native_hardware_supported = true;
#else
constexpr bool native_hardware_supported = false;
#endif

bool cpu_baseline_available() noexcept {
#if defined(_M_X64) && defined(_MSC_VER)
    int registers[4]{};
    __cpuid(registers, 1);
    const auto features = static_cast<unsigned>(registers[2]);
#elif defined(__x86_64__)
    unsigned eax = 0, ebx = 0, features = 0, edx = 0;
    if (!__get_cpuid(1, &eax, &ebx, &features, &edx))
        return false;
#endif
#if defined(_M_X64) || defined(__x86_64__)
    // SSSE3, SSE4.1, SSE4.2 and POPCNT are the SDK's x64 provider baseline.
    constexpr unsigned required = (1u << 9) | (1u << 19) | (1u << 20) | (1u << 23);
    return (features & required) == required;
#else
    return true; // Windows and Linux ARM64 use the architecture's baseline SIMD.
#endif
}

void free_module(void* module) noexcept {
#ifdef _WIN32
    FreeLibrary(static_cast<HMODULE>(module));
#else
    dlclose(module);
#endif
}

void check_ort(const OrtApi& api, OrtStatus* status, planb_llm_status error) {
    if (status) {
        api.ReleaseStatus(status);
        throw InferenceError(error);
    }
}

OrtPtr<OrtEnv, &OrtApi::ReleaseEnv> make_cpu_environment(const OrtApi& api) {
    static_assert(ORT_API_VERSION == 32 && std::string_view(ort_runtime_version) == "1.32.0",
                  "Recheck pre-environment telemetry suppression for a new ONNX Runtime pin.");
    // The verified 1.32.0 binary ignores the env argument and disables the default platform provider.
    check_ort(api, api.DisableTelemetryEvents(nullptr), PLANB_LLM_PROVIDER_UNAVAILABLE);
    OrtEnv* environment = nullptr;
    check_ort(api, api.CreateEnv(ORT_LOGGING_LEVEL_FATAL, "PlanB", &environment), PLANB_LLM_PROVIDER_UNAVAILABLE);
    if (!environment)
        throw InferenceError(PLANB_LLM_PROVIDER_UNAVAILABLE);
    OrtPtr<OrtEnv, &OrtApi::ReleaseEnv> owned(environment, {&api});

    // Confirm suppression with the new environment before configuring a session.
    check_ort(api, api.DisableTelemetryEvents(owned.get()), PLANB_LLM_PROVIDER_UNAVAILABLE);
    return owned;
}

} // namespace

struct OrtEnvironment {
    OrtPtr<OrtEnv, &OrtApi::ReleaseEnv> value;
    std::map<std::pair<std::filesystem::path, std::string>, std::vector<const OrtEpDevice*>> registered;
    unsigned next_registration = 0;

    explicit OrtEnvironment(OrtPtr<OrtEnv, &OrtApi::ReleaseEnv> environment) : value(std::move(environment)) {}
};

namespace {

std::shared_ptr<OrtEnvironment> acquire_environment(const OrtApi& api) {
    static std::mutex mutex;
    static std::unordered_map<const OrtApi*, std::weak_ptr<OrtEnvironment>> environments;
    const std::lock_guard lock(mutex);
    // The pinned Windows telemetry flag is global. Apply the controls once
    // while a runtime has active SDK sessions that might read that flag.
    std::erase_if(environments, [](const auto& entry) { return entry.second.expired(); });
    if (const auto found = environments.find(&api); found != environments.end()) {
        if (auto existing = found->second.lock())
            return existing;
    }
    auto environment = std::make_shared<OrtEnvironment>(make_cpu_environment(api));
    environments.insert_or_assign(&api, environment);
    return environment;
}

} // namespace

std::shared_ptr<OrtEnv> acquire_cpu_environment(const OrtApi& api) {
    const auto environment = acquire_environment(api);
    return {environment, environment->value.get()};
}

struct OrtRuntime {
    OrtModule module;
    const OrtApi& api;
    std::shared_ptr<OrtEnvironment> environment;

    OrtRuntime(const std::filesystem::path& path, std::stop_token stop)
        : module(path, stop), api(module.api()) {
        check_stop(stop);
        environment = acquire_environment(api);
    }
};

OrtModule::OrtModule(const std::filesystem::path& path, std::stop_token stop) {
    if (!path.is_absolute())
        throw InferenceError(PLANB_LLM_INVALID_ARGUMENT);
    if (!cpu_baseline_available())
        throw InferenceError(PLANB_LLM_PROVIDER_UNAVAILABLE);
    std::error_code error;
    const auto trusted_path = std::filesystem::canonical(path, error);
    if (error)
        throw InferenceError(PLANB_LLM_PROVIDER_UNAVAILABLE);
    verify_file(trusted_path, {"ONNX Runtime", ort_runtime_bytes, ort_runtime_digest}, stop);
    provider_shared_ = trusted_path.parent_path() / ort_shared_runtime_name;

#ifdef _WIN32
    const auto handle = LoadLibraryExW(trusted_path.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto get_api_base = handle ? reinterpret_cast<GetApiBase>(GetProcAddress(handle, "OrtGetApiBase")) : nullptr;
#else
    const auto handle = dlopen(trusted_path.c_str(), RTLD_NOW | RTLD_LOCAL);
    const auto get_api_base = handle ? reinterpret_cast<GetApiBase>(dlsym(handle, "OrtGetApiBase")) : nullptr;
#endif
    std::unique_ptr<void, decltype(&free_module)> module(handle, free_module);
    const auto* base = get_api_base ? get_api_base() : nullptr;
    if (base && std::string_view(base->GetVersionString()) == ort_runtime_version)
        api_ = base->GetApi(ORT_API_VERSION);
    if (!api_)
        throw InferenceError(PLANB_LLM_PROVIDER_UNAVAILABLE);
    // Keep the module loaded for all objects that borrow its function table.
    module_ = module.release();
}

OrtModule::~OrtModule() {
    free_module(module_);
}

void OrtModule::verify_provider_support(std::stop_token stop) const {
    verify_file(provider_shared_, {"ONNX Runtime provider support", ort_shared_runtime_bytes,
        ort_shared_runtime_digest}, stop);
}

namespace {

auto make_session_options(const OrtApi& api) {
    const auto check = [&](OrtStatus* status) { check_ort(api, status, PLANB_LLM_INFERENCE_ERROR); };
    OrtSessionOptions* options = nullptr;
    check(api.CreateSessionOptions(&options));
    OrtPtr<OrtSessionOptions, &OrtApi::ReleaseSessionOptions> owner(options, {&api});
    check(api.SetIntraOpNumThreads(options, 2));
    check(api.SetInterOpNumThreads(options, 1));
    check(api.SetSessionExecutionMode(options, ORT_SEQUENTIAL));
    check(api.SetSessionGraphOptimizationLevel(options, ORT_ENABLE_EXTENDED));
    return owner;
}

Session make_session(const OrtRuntime& runtime, const Graph& graph, const OrtSessionOptions& options) {
    const auto& api = runtime.api;
    OrtSession* handle = nullptr;
    auto* status = api.CreateSessionFromArray(runtime.environment->value.get(), graph.data(), graph.size(),
        &options, &handle);
    Session session(handle, {&api});
    check_ort(api, status, PLANB_LLM_INFERENCE_ERROR);
    if (!session)
        throw InferenceError(PLANB_LLM_INFERENCE_ERROR);
    return session;
}

struct InstalledLibrary {
    std::filesystem::path path;
    ModelFile pin;
};

struct DiscoveredDevice {
    ProviderDevice device;
    const OrtEpDevice* ep;
};

std::span<const OrtEpDevice* const> ep_devices(OrtRuntime& runtime) {
    const OrtEpDevice* const* list = nullptr;
    size_t count = 0;
    check_ort(runtime.api, runtime.api.GetEpDevices(runtime.environment->value.get(), &list, &count),
        PLANB_LLM_PROVIDER_UNAVAILABLE);
    return {list, count};
}

bool native_hardware_setup() noexcept {
#ifdef _WIN32
    // A timed-out driver can still be executing this module after the caller
    // releases the SDK handle. Keep the host module mapped for that lifetime.
    static int module_address;
    HMODULE host = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(&module_address), &host) != 0;
#else
    return false;
#endif
}

bool local_library_path(const std::filesystem::path& path) {
#ifdef _WIN32
    return path.is_absolute() && path.root_name().native().size() == 2 &&
        path.root_name().native().back() == L':' && GetDriveTypeW(path.root_path().c_str()) == DRIVE_FIXED;
#else
    return path.is_absolute();
#endif
}

std::vector<const OrtEpDevice*> register_devices(OrtRuntime& runtime, const InstalledLibrary& library,
                                                std::stop_token stop) {
    const auto path = std::filesystem::canonical(library.path);
    if (!local_library_path(path))
        throw InferenceError(PLANB_LLM_PROVIDER_UNAVAILABLE);
    verify_file(path, library.pin, stop);
    check_stop(stop);
    auto& environment = *runtime.environment;
    auto& registered = environment.registered;
    const auto key = std::pair{path, library.pin.sha256};
    if (const auto found = registered.find(key); found != registered.end())
        return found->second;
    const auto before = ep_devices(runtime).size();
#ifdef _WIN32
    // Load dependencies from the qualified library's directory and System32.
    // ORT takes its own reference to this exact module when it registers it.
    const auto module = LoadLibraryExW(path.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module)
        throw InferenceError(PLANB_LLM_PROVIDER_UNAVAILABLE);
    const std::unique_ptr<void, decltype(&free_module)> loaded(module, free_module);
#endif
    const auto& api = runtime.api;
    const auto name = "planb-installed-" + std::to_string(++environment.next_registration);
    check_ort(api, api.RegisterExecutionProviderLibrary(environment.value.get(), name.c_str(),
        path.c_str()), PLANB_LLM_PROVIDER_UNAVAILABLE);
    const auto added = ep_devices(runtime).subspan(before);
    return registered.emplace(key, std::vector(added.begin(), added.end())).first->second;
}

ProviderSetup<Session> try_hardware(OrtRuntime& runtime, const Graph& graph,
    const std::vector<InstalledLibrary>& libraries, planb_llm_mode mode, std::stop_token stop,
    std::atomic_uint32_t& phases) {
    ProviderSetup<Session> result;
    auto& info = result.selection.info;
    info.requested = mode;
    info.reason = PLANB_LLM_NO_INSTALLED_PROVIDER;
    info.phases = PLANB_LLM_PHASE_DISCOVERY;
    phases.store(info.phases, std::memory_order_relaxed);
#ifdef _WIN32
    if (!SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX, nullptr)) {
        info.reason = PLANB_LLM_PROVIDER_REGISTRATION_FAILED;
        return result;
    }
#endif
    const auto& api = runtime.api;
    std::vector<DiscoveredDevice> candidates;
    bool provider_support_verified = false;
    for (const auto& library : libraries) {
        if (stop.stop_requested())
            return result;
        if (!local_library_path(library.path))
            continue;
        std::error_code error;
        if (!std::filesystem::is_regular_file(library.path, error))
            continue;
        info.phases |= PLANB_LLM_PHASE_REGISTRATION;
        phases.store(info.phases, std::memory_order_relaxed);
        std::vector<const OrtEpDevice*> devices;
        try {
            if (!provider_support_verified) {
                runtime.module.verify_provider_support(stop);
                provider_support_verified = true;
            }
            devices = register_devices(runtime, library, stop);
        } catch (const InferenceError&) {
            info.reason = PLANB_LLM_PROVIDER_REGISTRATION_FAILED;
            continue;
        } catch (const ModelError&) {
            info.reason = PLANB_LLM_PROVIDER_REGISTRATION_FAILED;
            continue;
        } catch (const std::filesystem::filesystem_error&) {
            info.reason = PLANB_LLM_PROVIDER_REGISTRATION_FAILED;
            continue;
        }
        for (const auto* ep : devices) {
            const auto* device = api.EpDevice_Device(ep);
            const auto type = api.HardwareDevice_Type(device);
            if (type != OrtHardwareDeviceType_NPU && type != OrtHardwareDeviceType_GPU)
                continue;
            const auto kind = type == OrtHardwareDeviceType_NPU ? PLANB_LLM_DEVICE_NPU : PLANB_LLM_DEVICE_GPU;
            const auto* name = api.EpDevice_EpName(ep);
            if (name && *name)
                candidates.push_back({{kind, api.HardwareDevice_VendorId(device), api.HardwareDevice_DeviceId(device),
                    name}, ep});
        }
    }
    select_device(result, std::span<const DiscoveredDevice>(candidates),
        [&](const DiscoveredDevice& candidate, std::optional<Session>& selected) {
            phases.store(info.phases, std::memory_order_relaxed);
            try {
                const auto options = make_session_options(api);
                check_ort(api, api.SessionOptionsAppendExecutionProvider_V2(options.get(),
                    runtime.environment->value.get(), &candidate.ep, 1, nullptr, nullptr, 0),
                    PLANB_LLM_PROVIDER_UNAVAILABLE);
                // Session input devices do not establish operator placement.
                // Require every executable node to work without CPU EP fallback.
                check_ort(api, api.AddSessionConfigEntry(options.get(), "session.disable_cpu_ep_fallback", "1"),
                    PLANB_LLM_PROVIDER_UNAVAILABLE);
                selected.emplace(make_session(runtime, graph, *options));
                return std::pair{PLANB_LLM_SELECTED, PLANB_LLM_PLACEMENT_HARDWARE};
            } catch (const InferenceError&) {
                return std::pair{PLANB_LLM_GRAPH_REJECTED, PLANB_LLM_PLACEMENT_UNKNOWN};
            }
        }, stop);
    return result;
}

} // namespace

OrtCpuSession::OrtCpuSession(const std::filesystem::path& runtime, const std::filesystem::path& model,
    const ModelFile& model_pin, const planb_llm_session_options* options, std::stop_token stop)
    : runtime_(std::make_shared<OrtRuntime>(runtime, stop)), api_(runtime_->api), session_(nullptr, {&api_}),
      memory_(nullptr, {&api_}), selection_(options ? options->mode : PLANB_LLM_CPU) {
    check_stop(stop);

    // Parse the exact bytes that passed validation, even if the source is replaced.
    auto graph = read_verified_file(model, model_pin, stop);
    const auto mode = selection_.info.requested;
    const auto forced = forced_device(mode);
    if (!forced)
        session_ = make_session(*runtime_, graph, *make_session_options(api_));

    OrtMemoryInfo* memory = nullptr;
    check(api_.CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memory));
    memory_.reset(memory);
    if (mode != PLANB_LLM_CPU) {
        selection_.info.reason = PLANB_LLM_NO_INSTALLED_PROVIDER;
        if (!native_hardware_supported) {
            selection_.info.reason = PLANB_LLM_UNSUPPORTED_PLATFORM;
        } else if (options->installed_provider_count == 0) {
            selection_.info.phases |= PLANB_LLM_PHASE_DISCOVERY;
        } else if (!native_hardware_setup()) {
            selection_.info.reason = PLANB_LLM_UNSUPPORTED_PLATFORM;
        } else {
            std::vector<InstalledLibrary> libraries;
            for (size_t i = 0; i < options->installed_provider_count; ++i) {
                const auto& ep = options->installed_providers[i];
                libraries.push_back({utf8_path(ep.library_path), {"installed provider", ep.bytes, ep.sha256}});
            }
            static std::atomic_flag hardware_setup_busy;
            const auto timeout = std::chrono::milliseconds(options->setup_timeout_ms ? options->setup_timeout_ms : 5000);
            try {
                auto hardware = bounded_provider_setup<ProviderSetup<Session>>(hardware_setup_busy, timeout,
                    stop, selection_.info,
                    [owned = runtime_, graph = std::move(graph), libraries = std::move(libraries), mode]
                    (std::stop_token worker_stop, std::atomic_uint32_t& phases) {
                        return try_hardware(*owned, graph, libraries, mode, worker_stop, phases);
                    });
                if (hardware) {
                    selection_ = std::move(hardware->selection);
                    if (hardware->session)
                        session_ = std::move(*hardware->session);
                }
            } catch (...) {
                selection_.info.reason = PLANB_LLM_SETUP_FAILED;
            }
        }
    }
    check_stop(stop);
    if (forced && (!session_ || selection_.info.device != *forced))
        throw InferenceError(PLANB_LLM_PROVIDER_UNAVAILABLE);
    selection_.info.phases |= PLANB_LLM_PHASE_READY;
}

planb_llm_selection OrtCpuSession::selection() const noexcept {
    auto report = selection_.info;
    report.run_succeeded = run_succeeded_.load(std::memory_order_relaxed);
    return report;
}

void OrtCpuSession::check(OrtStatus* status) const {
    check_ort(api_, status, PLANB_LLM_INFERENCE_ERROR);
}

OrtPtr<OrtValue, &OrtApi::ReleaseValue> OrtCpuSession::tensor(std::span<int64_t> data,
                                                            std::span<const int64_t> shape) const {
    OrtValue* value = nullptr;
    check(api_.CreateTensorWithDataAsOrtValue(memory_.get(), data.data(), data.size_bytes(),
        shape.data(), shape.size(), ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &value));
    return {value, {&api_}};
}

OrtPtr<OrtValue, &OrtApi::ReleaseValue> OrtCpuSession::run(TokenBatch& batch, const char* output_name,
                                                        std::stop_token stop) const {
    check_stop(stop);
    const auto ids = tensor(batch.ids, batch.shape);
    const auto mask = tensor(batch.mask, batch.shape);
    const auto types = batch.types.empty() ? OrtPtr<OrtValue, &OrtApi::ReleaseValue>{nullptr, {&api_}}
                                           : tensor(batch.types, batch.shape);
    OrtRunOptions* options = nullptr;
    check(api_.CreateRunOptions(&options));
    const OrtPtr<OrtRunOptions, &OrtApi::ReleaseRunOptions> run_options(options, {&api_});
    const std::stop_callback terminate(stop, [&] {
        if (auto* status = api_.RunOptionsSetTerminate(options))
            api_.ReleaseStatus(status);
    });
    check_stop(stop);
    constexpr std::array names{"input_ids", "attention_mask", "token_type_ids"};
    const std::array<const OrtValue*, 3> input{ids.get(), mask.get(), types.get()};
    OrtValue* value = nullptr;
    auto* status = api_.Run(session_.get(), options, names.data(), input.data(), types ? input.size() : 2,
                            &output_name, 1, &value);
    OrtPtr<OrtValue, &OrtApi::ReleaseValue> result(value, {&api_});
    if (status && stop.stop_requested()) {
        api_.ReleaseStatus(status);
        throw InferenceError(PLANB_LLM_CANCELLED);
    }
    check(status);
    check_stop(stop);
    if (result)
        run_succeeded_.store(true, std::memory_order_relaxed);
    return result;
}

std::span<const float> OrtCpuSession::output(OrtValue& result, std::span<const int64_t> shape) const {
    OrtTensorTypeAndShapeInfo* info = nullptr;
    check(api_.GetTensorTypeAndShape(&result, &info));
    const OrtPtr<OrtTensorTypeAndShapeInfo, &OrtApi::ReleaseTensorTypeAndShapeInfo> tensor_info(info, {&api_});
    ONNXTensorElementDataType type{};
    size_t rank = 0;
    check(api_.GetTensorElementType(info, &type));
    check(api_.GetDimensionsCount(info, &rank));
    std::array<int64_t, 3> dimensions{};
    if (type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || rank != shape.size() || rank > dimensions.size())
        throw InferenceError(PLANB_LLM_INFERENCE_ERROR);
    check(api_.GetDimensions(info, dimensions.data(), rank));
    if (!std::equal(shape.begin(), shape.end(), dimensions.begin()))
        throw InferenceError(PLANB_LLM_INFERENCE_ERROR);
    size_t elements = 0;
    check(api_.GetTensorShapeElementCount(info, &elements));
    void* data = nullptr;
    check(api_.GetTensorMutableData(&result, &data));
    return {static_cast<const float*>(data), elements};
}

} // namespace planb::llm::detail
