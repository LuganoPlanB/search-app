// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "openvino_session.hpp"
#include "models_internal.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// OpenVINO's element enum shares a name with the Windows typedef.
#define BOOLEAN OV_ELEMENT_BOOLEAN
#include <openvino/c/ov_core.h>
#undef BOOLEAN

#include <algorithm>
#include <cmath>
#include <limits>

namespace planb::llm::detail {
namespace {

constexpr std::array<int64_t, 2> shape{1, openvino_tokens};

struct RuntimeFile {
    const wchar_t* name;
    uint64_t bytes;
    const char* sha256;
};

constexpr RuntimeFile runtime_files[]{
    {L"openvino_c.dll", 234248, "f95eaeb91975599caab1f57dbb90754ac3a4b336d9002c0d227d07619f8532b5"},
    {L"openvino.dll", 17079560, "d6e3dceec36ae7c9b99c27058b6397c890832f7208ca1a64de0774498d6e9e65"},
    {L"openvino_onnx_frontend.dll", 5503752, "7585af3ea53ab2350285e344a93277b9d6d9ceb4f56d02faa7c317b0a5ab3431"},
    {L"tbb12.dll", 337168, "a6a5587ce493df6174a61f16be52569548d0a054da2d0ab253e81eec14d596b9"},
    {L"tbbbind_2_5.dll", 209160, "b583c485b67890c9a6f6440fb748599ebffb543e6821431feb6dbeeccf26af63"},
    {L"tbbmalloc.dll", 119048, "3b4048491e1197ebe4f5f86ff56bd41e27592c8b5256a2de9a2b04e3c07f056c"},
    {L"tbbmalloc_proxy.dll", 41744, "12d5ab4c5a4b93788850ae1194d8907fc572487e0f5ff0c4901bacea76fb6de6"},
};
constexpr RuntimeFile gpu_files[]{
    {L"openvino_intel_gpu_plugin.dll", 34412808, "1e872c731caf31dcc6dbe3865497a4024cd04d606797fb4fa56e77e23dbb0cf6"},
};
constexpr RuntimeFile npu_files[]{
    {L"openvino_intel_npu_compiler_loader.dll", 576776, "a0c0759a4d9d4bb634684070376256bde0c0503f1a97d334a59cd596d79ba39a"},
    {L"openvino_intel_npu_plugin.dll", 8856336, "b0c98247f25a31c0f893e0147606412ff533c99a2e6e84ade6a93484c1ece1a8"},
    {L"openvino_intel_npu_vm_runtime.dll", 561928, "0febac4a5a37411100f3591a0bbb4fb3fffbf0b5f13c36cb73d3022a6f02d1d0"},
};

[[noreturn]] void unavailable() { throw InferenceError(PLANB_LLM_PROVIDER_UNAVAILABLE); }
void check(ov_status_e result, planb_llm_status error = PLANB_LLM_PROVIDER_UNAVAILABLE) {
    if (result != OK)
        throw InferenceError(error);
}

template<class Fn>
Fn load(HMODULE dll, const char* name) {
    const auto symbol = GetProcAddress(dll, name);
    if (!symbol)
        unavailable();
    return reinterpret_cast<Fn>(symbol);
}

struct Api {
    HMODULE dll;
#define OV(name) decltype(&::name) name = load<decltype(&::name)>(dll, #name)
    OV(ov_get_openvino_version);
    OV(ov_version_free);
    OV(ov_core_create);
    OV(ov_core_free);
    OV(ov_core_read_model_from_memory_buffer);
    OV(ov_model_free);
    OV(ov_model_inputs_size);
    OV(ov_model_const_input_by_index);
    OV(ov_model_reshape_by_port_indexes);
    OV(ov_port_get_element_type);
    OV(ov_port_get_any_name);
    OV(ov_output_const_port_free);
    OV(ov_partial_shape_create_static);
    OV(ov_partial_shape_free);
    OV(ov_core_compile_model_props);
    OV(ov_compiled_model_free);
    OV(ov_compiled_model_get_property);
    OV(ov_compiled_model_outputs_size);
    OV(ov_compiled_model_output_by_index);
    OV(ov_compiled_model_create_infer_request);
    OV(ov_infer_request_free);
    OV(ov_infer_request_set_input_tensor_by_index);
    OV(ov_infer_request_get_output_tensor_by_index);
    OV(ov_infer_request_infer);
    OV(ov_tensor_create);
    OV(ov_tensor_free);
    OV(ov_tensor_data);
    OV(ov_tensor_get_shape);
    OV(ov_tensor_get_element_type);
    OV(ov_shape_free);
    OV(ov_free);
#undef OV
};

using Module = std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)>;

Module open_runtime(const std::filesystem::path& path, bool npu, std::stop_token stop) {
    if (!path.is_absolute() || path.filename() != runtime_files[0].name)
        throw InferenceError(PLANB_LLM_INVALID_ARGUMENT);
    const auto trusted = std::filesystem::canonical(path.parent_path());
    const auto verify = [&](std::span<const RuntimeFile> files) {
        for (const auto& file : files) {
            const auto part = trusted / file.name;
            if (std::filesystem::canonical(part) != part)
                throw InferenceError(PLANB_LLM_INTEGRITY_ERROR);
            verify_file(part, {"", file.bytes, file.sha256}, stop);
        }
    };
    verify(runtime_files);
    verify(npu ? std::span<const RuntimeFile>(npu_files) : std::span<const RuntimeFile>(gpu_files));
    Module dll(LoadLibraryExW((trusted / path.filename()).c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32), &FreeLibrary);
    if (!dll)
        unavailable();
    return dll;
}

std::string port_name(const Api& api, ov_output_const_port_t* port) {
    char* value = nullptr;
    const auto result = api.ov_port_get_any_name(port, &value);
    const std::unique_ptr<char, decltype(api.ov_free)> owned(value, api.ov_free);
    check(result);
    return value ? value : "";
}

bool matches_device(std::string_view reported, std::string_view requested) {
    if (reported == requested)
        return true;
    if (!reported.starts_with(requested))
        return false;
    reported.remove_prefix(requested.size());
    return reported.size() > 1 && reported.front() == '.' &&
           reported.substr(1).find_first_not_of("0123456789") == std::string_view::npos;
}

float half(uint16_t bits) {
    const int exponent = (bits >> 10) & 31;
    const int mantissa = bits & 1023;
    if (exponent == 31)
        return std::numeric_limits<float>::quiet_NaN();
    const float magnitude = exponent == 0 ? std::ldexp(float(mantissa), -24)
                                          : std::ldexp(float(1024 + mantissa), exponent - 25);
    return (bits & 0x8000) ? -magnitude : magnitude;
}

enum class InputRow { ids, mask, types };
struct Input {
    InputRow row;
    ov_element_type_e type;
};

template<class T>
using OvHandle = std::unique_ptr<T, void (*)(T*)>;

} // namespace

struct OpenVinoSession::Impl {
    Impl(const std::filesystem::path& runtime, const std::filesystem::path& model_path,
         const ModelFile& model_pin, planb_llm_mode mode, bool embedding, std::stop_token stop)
        : npu(mode == PLANB_LLM_OPENVINO_NPU), embedding(embedding),
          module(open_runtime(runtime, npu, stop)), api{module.get()},
          core(nullptr, api.ov_core_free), compiled(nullptr, api.ov_compiled_model_free) {
        ov_version_t version{};
        const auto version_status = api.ov_get_openvino_version(&version);
        const auto version_owner = std::unique_ptr<ov_version_t, decltype(api.ov_version_free)>(&version, api.ov_version_free);
        check(version_status);
        if (!version.buildNumber || !std::string_view(version.buildNumber).starts_with(openvino_version))
            unavailable();
        ov_core_t* raw_core = nullptr;
        check(api.ov_core_create(&raw_core));
        core.reset(raw_core);

        const auto weights = read_verified_file(model_path, model_pin, stop);
        ov_model_t* raw_model = nullptr;
        check(api.ov_core_read_model_from_memory_buffer(core.get(),
            reinterpret_cast<const char*>(weights.data()), weights.size(), nullptr, &raw_model));
        const OvHandle<ov_model_t> model(raw_model, api.ov_model_free);
        check_stop(stop);

        size_t count = 0;
        check(api.ov_model_inputs_size(model.get(), &count));
        if (count != (embedding ? 3u : 2u))
            unavailable();
        std::array<bool, 3> seen{};
        for (size_t i = 0; i < count; ++i) {
            ov_output_const_port_t* raw_port = nullptr;
            check(api.ov_model_const_input_by_index(model.get(), i, &raw_port));
            const OvHandle<ov_output_const_port_t> port(raw_port, api.ov_output_const_port_free);
            const auto name = port_name(api, port.get());
            Input input{};
            if (name == "input_ids")
                input.row = InputRow::ids;
            else if (name == "attention_mask")
                input.row = InputRow::mask;
            else if (embedding && name == "token_type_ids")
                input.row = InputRow::types;
            else
                unavailable();
            const auto row = static_cast<size_t>(input.row);
            if (seen[row])
                unavailable();
            seen[row] = true;
            check(api.ov_port_get_element_type(port.get(), &input.type));
            if (input.type != I32 && input.type != I64)
                unavailable();
            inputs.push_back(input);
        }
        ov_partial_shape_t partial{};
        check(api.ov_partial_shape_create_static(2, shape.data(), &partial));
        const auto partial_owner = std::unique_ptr<ov_partial_shape_t, decltype(api.ov_partial_shape_free)>(&partial, api.ov_partial_shape_free);
        const size_t indexes[]{0, 1, 2};
        const ov_partial_shape_t shapes[]{partial, partial, partial};
        check(api.ov_model_reshape_by_port_indexes(model.get(), indexes, shapes, count));
        check_stop(stop);

        const char* device = npu ? "NPU" : "GPU";
        const ov_property_t properties[]{
            {"CACHE_DIR", ""}, {"NPU_COMPILER_TYPE", "DRIVER"}, {"NPU_BYPASS_UMD_CACHING", "YES"},
        };
        ov_compiled_model_t* raw_compiled = nullptr;
        check(api.ov_core_compile_model_props(core.get(), model.get(), device, npu ? 3 : 1,
                                              properties, &raw_compiled));
        compiled.reset(raw_compiled);
        check_stop(stop);
        char* reported = nullptr;
        const auto status = api.ov_compiled_model_get_property(compiled.get(), "EXECUTION_DEVICES", &reported);
        const std::unique_ptr<char, decltype(api.ov_free)> reported_owner(reported, api.ov_free);
        if (status != OK || !reported || !matches_device(reported, device))
            unavailable();

        check(api.ov_compiled_model_outputs_size(compiled.get(), &count));
        const std::string_view expected = embedding ? "last_hidden_state" : "logits";
        for (size_t i = 0; i < count; ++i) {
            ov_output_const_port_t* raw_port = nullptr;
            check(api.ov_compiled_model_output_by_index(compiled.get(), i, &raw_port));
            const OvHandle<ov_output_const_port_t> port(raw_port, api.ov_output_const_port_free);
            if (port_name(api, port.get()) == expected) {
                output_index = i;
                return;
            }
        }
        unavailable();
    }

    [[nodiscard]] std::vector<float> run(const TokenBatch& batch, size_t row, std::stop_token stop) const {
        check_stop(stop);
        const auto inference = [](ov_status_e result) { check(result, PLANB_LLM_INFERENCE_ERROR); };
        ov_infer_request_t* raw_request = nullptr;
        inference(api.ov_compiled_model_create_infer_request(compiled.get(), &raw_request));
        const OvHandle<ov_infer_request_t> request(raw_request, api.ov_infer_request_free);
        std::vector<OvHandle<ov_tensor_t>> tensors;
        const std::span<const int64_t> rows[]{batch.ids, batch.mask, batch.types};
        for (size_t i = 0; i < inputs.size(); ++i) {
            auto dims = shape;
            ov_tensor_t* raw_tensor = nullptr;
            inference(api.ov_tensor_create(inputs[i].type, ov_shape_t{2, dims.data()}, &raw_tensor));
            tensors.emplace_back(raw_tensor, api.ov_tensor_free);
            void* data = nullptr;
            inference(api.ov_tensor_data(raw_tensor, &data));
            const auto values = rows[static_cast<size_t>(inputs[i].row)].subspan(row * openvino_tokens, openvino_tokens);
            if (inputs[i].type == I64)
                std::ranges::copy(values, static_cast<int64_t*>(data));
            else
                std::ranges::transform(values, static_cast<int32_t*>(data), [](int64_t value) { return static_cast<int32_t>(value); });
            inference(api.ov_infer_request_set_input_tensor_by_index(request.get(), i, raw_tensor));
        }
        inference(api.ov_infer_request_infer(request.get()));
        check_stop(stop);
        ov_tensor_t* raw_result = nullptr;
        inference(api.ov_infer_request_get_output_tensor_by_index(request.get(), output_index, &raw_result));
        const OvHandle<ov_tensor_t> output(raw_result, api.ov_tensor_free);
        ov_shape_t dimensions{};
        inference(api.ov_tensor_get_shape(output.get(), &dimensions));
        const auto dimensions_owner = std::unique_ptr<ov_shape_t, decltype(api.ov_shape_free)>(&dimensions, api.ov_shape_free);
        const int64_t expected_embedding[]{1, openvino_tokens, PLANB_LLM_EMBEDDING_DIMENSIONS};
        const int64_t expected_rank[]{1, 1};
        const auto expected = embedding ? std::span<const int64_t>(expected_embedding) : std::span<const int64_t>(expected_rank);
        if (dimensions.rank != static_cast<int64_t>(expected.size()) ||
            !std::ranges::equal(expected, std::span(dimensions.dims, expected.size())))
            throw InferenceError(PLANB_LLM_INFERENCE_ERROR);
        ov_element_type_e type{};
        void* values = nullptr;
        inference(api.ov_tensor_get_element_type(output.get(), &type));
        inference(api.ov_tensor_data(output.get(), &values));
        const size_t count = embedding ? openvino_tokens * PLANB_LLM_EMBEDDING_DIMENSIONS : 1;
        std::vector<float> result(count);
        if (type == F32)
            std::ranges::copy(std::span(static_cast<const float*>(values), count), result.begin());
        else if (type == F16)
            std::ranges::transform(std::span(static_cast<const uint16_t*>(values), count), result.begin(), half);
        else
            throw InferenceError(PLANB_LLM_INFERENCE_ERROR);
        check_stop(stop);
        ran.store(true, std::memory_order_relaxed);
        return result;
    }

    bool npu;
    bool embedding;
    Module module;
    Api api;
    OvHandle<ov_core_t> core;
    OvHandle<ov_compiled_model_t> compiled;
    std::vector<Input> inputs;
    size_t output_index{};
    mutable std::atomic_bool ran{false};
};

OpenVinoSession::OpenVinoSession(const std::filesystem::path& runtime, const std::filesystem::path& model,
    const ModelFile& model_pin, planb_llm_mode mode, bool embedding, std::stop_token stop)
    : data_(std::make_unique<Impl>(runtime, model, model_pin, mode, embedding, stop)) {}

OpenVinoSession::~OpenVinoSession() = default;

planb_llm_selection OpenVinoSession::selection() const noexcept {
    const bool npu = data_->npu;
    return {npu ? PLANB_LLM_OPENVINO_NPU : PLANB_LLM_OPENVINO_GPU,
        npu ? PLANB_LLM_DEVICE_NPU : PLANB_LLM_DEVICE_GPU, 0, 0,
        PLANB_LLM_PLACEMENT_UNKNOWN, PLANB_LLM_PLACEMENT_UNKNOWN, PLANB_LLM_SELECTED,
        PLANB_LLM_PHASE_GRAPH_SETUP | PLANB_LLM_PHASE_READY, data_->ran.load(std::memory_order_relaxed)};
}

std::vector<float> OpenVinoSession::run(const TokenBatch& batch, size_t row, std::stop_token stop) const {
    return data_->run(batch, row, stop);
}

} // namespace planb::llm::detail
