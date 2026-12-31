#include "ort_cpu.hpp"
#include "models_internal.hpp"
#include "ort_runtime_pin.hpp"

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
    static_assert(ORT_API_VERSION == 22 && std::string_view(ort_runtime_version) == "1.22.1",
                  "Recheck pre-environment telemetry suppression for a new ONNX Runtime pin.");
    // The verified 1.22.1 binary ignores the env argument and disables the default platform provider.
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

std::shared_ptr<OrtEnv> acquire_cpu_environment(const OrtApi& api) {
    static std::mutex mutex;
    static std::unordered_map<const OrtApi*, std::weak_ptr<OrtEnv>> environments;
    const std::lock_guard lock(mutex);
    // The pinned Windows telemetry flag is global. Apply the controls once
    // while a runtime has active SDK sessions that might read that flag.
    std::erase_if(environments, [](const auto& entry) { return entry.second.expired(); });
    if (const auto found = environments.find(&api); found != environments.end()) {
        if (auto existing = found->second.lock())
            return existing;
    }
    std::shared_ptr<OrtEnv> environment(make_cpu_environment(api));
    environments.insert_or_assign(&api, environment);
    return environment;
}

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

OrtCpuSession::OrtCpuSession(const std::filesystem::path& runtime, const std::filesystem::path& model,
                             const ModelFile& model_pin, std::stop_token stop)
    : module_(runtime, stop), api_(module_.api()), session_(nullptr, {&api_}),
      memory_(nullptr, {&api_}) {
    check_stop(stop);
    environment_ = acquire_cpu_environment(api_);
    OrtSessionOptions* options = nullptr;
    check(api_.CreateSessionOptions(&options));
    const OrtPtr<OrtSessionOptions, &OrtApi::ReleaseSessionOptions> session_options(options, {&api_});
    check(api_.SetIntraOpNumThreads(options, 2));
    check(api_.SetInterOpNumThreads(options, 1));
    check(api_.SetSessionExecutionMode(options, ORT_SEQUENTIAL));
    check(api_.SetSessionGraphOptimizationLevel(options, ORT_ENABLE_EXTENDED));

    // Parse the exact bytes that passed validation, even if the source is replaced.
    const auto graph = read_verified_file(model, model_pin, stop);
    OrtSession* session = nullptr;
    check(api_.CreateSessionFromArray(environment_.get(), graph.data(), graph.size(), options, &session));
    session_.reset(session);

    OrtMemoryInfo* memory = nullptr;
    check(api_.CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memory));
    memory_.reset(memory);
    check_stop(stop);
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
