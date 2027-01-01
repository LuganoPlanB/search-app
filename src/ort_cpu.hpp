// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <planb/llm.hpp>
#include "provider_selection.hpp"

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
    void verify_provider_support(std::stop_token stop) const;

private:
    void* module_ = nullptr;
    const OrtApi* api_ = nullptr;
    std::filesystem::path provider_shared_;
};

struct TokenBatch {
    std::array<int64_t, 2> shape;
    std::vector<int64_t> ids;
    std::vector<int64_t> mask;
    std::vector<int64_t> types;
};

struct OrtRuntime;

class OrtCpuSession {
public:
    OrtCpuSession(const std::filesystem::path& runtime, const std::filesystem::path& model,
                  const ModelFile& model_pin, const planb_llm_session_options* options, std::stop_token stop);

    [[nodiscard]] const char* provider() const noexcept { return selection_.provider.c_str(); }
    [[nodiscard]] planb_llm_selection selection() const noexcept;

    [[nodiscard]] OrtPtr<OrtValue, &OrtApi::ReleaseValue> run(TokenBatch& batch,
                                                           const char* output_name,
                                                           std::stop_token stop) const;
    [[nodiscard]] std::span<const float> output(OrtValue& result,
                                                std::span<const int64_t> shape) const;

private:
    void check(OrtStatus* status) const;
    [[nodiscard]] OrtPtr<OrtValue, &OrtApi::ReleaseValue> tensor(std::span<int64_t> data,
                                                               std::span<const int64_t> shape) const;

    std::shared_ptr<OrtRuntime> runtime_;
    const OrtApi& api_;
    OrtPtr<OrtSession, &OrtApi::ReleaseSession> session_;
    OrtPtr<OrtMemoryInfo, &OrtApi::ReleaseMemoryInfo> memory_;
    ProviderSelection selection_;
    mutable std::atomic_bool run_succeeded_{false};
};

} // namespace planb::llm::detail
