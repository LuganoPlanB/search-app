#pragma once

#include <planb/llm.hpp>

#include <onnxruntime_c_api.h>

namespace planb::llm::detail {

template<class T, auto Release>
struct OrtRelease {
    const OrtApi* api;
    void operator()(T* resource) const noexcept { (api->*Release)(resource); }
};

template<class T, auto Release>
using OrtPtr = std::unique_ptr<T, OrtRelease<T, Release>>;

[[nodiscard]] std::shared_ptr<OrtEnv> acquire_cpu_environment(const OrtApi& api);

class OrtModule {
public:
    OrtModule(const std::filesystem::path& path, std::stop_token stop);
    ~OrtModule();
    OrtModule(const OrtModule&) = delete;
    OrtModule& operator=(const OrtModule&) = delete;

    [[nodiscard]] const OrtApi& api() const noexcept { return *api_; }

private:
    void* module_ = nullptr;
    const OrtApi* api_ = nullptr;
};

struct TokenBatch {
    std::array<int64_t, 2> shape;
    std::vector<int64_t> ids;
    std::vector<int64_t> mask;
    std::vector<int64_t> types;
};

class OrtCpuSession {
public:
    OrtCpuSession(const std::filesystem::path& runtime, const std::filesystem::path& model,
                  const ModelFile& model_pin, std::stop_token stop);

    [[nodiscard]] OrtPtr<OrtValue, &OrtApi::ReleaseValue> run(TokenBatch& batch,
                                                           const char* output_name,
                                                           std::stop_token stop) const;
    [[nodiscard]] std::span<const float> output(OrtValue& result,
                                                std::span<const int64_t> shape) const;

private:
    void check(OrtStatus* status) const;
    [[nodiscard]] OrtPtr<OrtValue, &OrtApi::ReleaseValue> tensor(std::span<int64_t> data,
                                                               std::span<const int64_t> shape) const;

    OrtModule module_;
    const OrtApi& api_;
    std::shared_ptr<OrtEnv> environment_;
    OrtPtr<OrtSession, &OrtApi::ReleaseSession> session_;
    OrtPtr<OrtMemoryInfo, &OrtApi::ReleaseMemoryInfo> memory_;
};

} // namespace planb::llm::detail
