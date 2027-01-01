// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <io.h>
#include <fcntl.h>
#include <psapi.h>
// The OpenVINO enumerator collides with the Windows BOOLEAN typedef.
#define BOOLEAN OV_ELEMENT_BOOLEAN
#include <openvino/c/ov_core.h>
#undef BOOLEAN

#include <bit>
#include <memory>
#include <numeric>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

std::string quote(std::string_view text) {
    std::ostringstream s;
    s << '"';
    for (const unsigned char ch : text) {
        if (ch == '"' || ch == '\\')
            s << '\\' << static_cast<char>(ch);
        else if (ch < 32)
            s << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << unsigned(ch);
        else
            s << static_cast<char>(ch);
    }
    s << '"';
    return s.str();
}

std::string sha256(const fs::path& path) {
    const auto size = fs::file_size(path);
    require(size > 0 && size <= 100'000'000, "Runtime or provider DLL has an unexpected size");
    std::vector<unsigned char> data(static_cast<size_t>(size));
    std::ifstream input(path, std::ios::binary);
    require(static_cast<bool>(input.read(reinterpret_cast<char*>(data.data()), data.size())),
            "Could not read runtime or provider DLL");
    BCRYPT_ALG_HANDLE alg = nullptr;
    require(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0,
            "Could not open SHA-256 provider");
    std::array<unsigned char, 32> digest{};
    const auto status = BCryptHash(alg, nullptr, 0, data.data(), static_cast<ULONG>(data.size()),
                                    digest.data(), static_cast<ULONG>(digest.size()));
    BCryptCloseAlgorithmProvider(alg, 0);
    require(status >= 0, "Could not hash runtime or provider DLL");
    std::ostringstream out;
    out << std::hex << std::setfill('0');
    for (auto byte : digest)
        out << std::setw(2) << unsigned(byte);
    return out.str();
}

std::FILE* reserve_stdout() {
    const int fd = _fileno(stdout);
    const int saved = _dup(fd);
    if (saved < 0)
        return nullptr;
    auto* reply = _fdopen(saved, "w");
    if (!reply) {
        _close(saved);
        return nullptr;
    }
    if (_dup2(_fileno(stderr), fd) != 0 ||
        !SetStdHandle(STD_OUTPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(fd)))) {
        std::fclose(reply);
        return nullptr;
    }
    return reply;
}

int64_t integer(std::string_view value) {
    int64_t result = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
    require(error == std::errc{} && end == value.data() + value.size(), "Expected an ASCII integer");
    return result;
}

using TokenRows = std::map<std::string, std::vector<int64_t>>;

std::string_view field(std::string_view& line) {
    constexpr std::string_view whitespace = " \t\r";
    const auto first = line.find_first_not_of(whitespace);
    if (first == std::string_view::npos) {
        line = {};
        return {};
    }
    line.remove_prefix(first);
    const auto end = line.find_first_of(whitespace);
    const auto word = line.substr(0, end);
    line.remove_prefix(word.size());
    return word;
}

bool read_fixture(std::istream& source, size_t count, size_t width, TokenRows& rows) {
    rows.clear();
    for (std::string line; rows.size() < count && std::getline(source, line);) {
        require(line.size() <= 65536, "Fixture row is too long");
        std::string_view remainder(line);
        const auto name = field(remainder);
        if (name.empty())
            continue;
        auto [row, inserted] = rows.try_emplace(std::string(name));
        require(inserted, "Duplicate token row within fixture");
        row->second.reserve(width);
        for (auto value = field(remainder); !value.empty(); value = field(remainder)) {
            require(row->second.size() < width, "Token row exceeds requested sequence length");
            row->second.push_back(integer(value));
        }
        require(row->second.size() == width, "Token row does not match requested sequence length");
    }
    require(rows.size() == count || (source.eof() && rows.empty()), "Incomplete token fixture");
    return !rows.empty();
}

double elapsed_ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

template<class Fn>
Fn load(HMODULE dll, const char* symbol) {
    auto procedure = GetProcAddress(dll, symbol);
    if (!procedure)
        throw std::runtime_error(std::string("OpenVINO C API symbol unavailable: ") + symbol);
    return reinterpret_cast<Fn>(procedure);
}

struct Api {
    HMODULE dll;
#define OV(name) decltype(&::name) name = load<decltype(&::name)>(dll, #name)
    OV(ov_get_last_err_msg);
    OV(ov_get_openvino_version);
    OV(ov_version_free);
    OV(ov_core_create);
    OV(ov_core_free);
    OV(ov_core_get_available_devices);
    OV(ov_available_devices_free);
    OV(ov_core_get_property);
    OV(ov_core_read_model_unicode);
    OV(ov_core_compile_model_props);
    OV(ov_model_free);
    OV(ov_model_inputs_size);
    OV(ov_model_const_input_by_index);
    OV(ov_model_reshape_by_port_indexes);
    OV(ov_port_get_partial_shape);
    OV(ov_port_get_element_type);
    OV(ov_port_get_any_name);
    OV(ov_output_const_port_free);
    OV(ov_partial_shape_create_static);
    OV(ov_partial_shape_free);
    OV(ov_shape_free);
    OV(ov_compiled_model_free);
    OV(ov_compiled_model_get_property);
    OV(ov_compiled_model_output_by_index);
    OV(ov_compiled_model_outputs_size);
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
    OV(ov_free);
#undef OV

    void check(ov_status_e status, const char* action) const {
        if (status == OK)
            return;
        const auto* detail = ov_get_last_err_msg();
        throw std::runtime_error(std::string(action) + " (OpenVINO status " +
                                 std::to_string(int(status)) + "): " + (detail ? detail : ""));
    }
};

template<class T, class Free>
auto own(T* value, Free release) {
    return std::unique_ptr<T, Free>(value, release);
}

void append_operator_profile(std::ostream& json, const Api& api, ov_infer_request_t* request) {
    const auto get_profile = load<decltype(&::ov_infer_request_get_profiling_info)>(
        api.dll, "ov_infer_request_get_profiling_info");
    const auto free_profile = load<decltype(&::ov_profiling_info_list_free)>(
        api.dll, "ov_profiling_info_list_free");
    ov_profiling_info_list_t profile{};
    const auto status = get_profile(request, &profile);
    const auto owned = own(&profile, free_profile);
    json << ",\"operator_profile\":{\"status\":" << int(status) << ",\"entries\":[";
    if (status == OK) {
        const auto text = [](const char* value) { return value ? value : ""; };
        for (size_t i = 0; i < profile.size; ++i) {
            const auto& op = profile.profiling_infos[i];
            json << (i ? "," : "") << "{\"name\":" << quote(text(op.node_name))
                 << ",\"type\":" << quote(text(op.node_type))
                 << ",\"implementation\":" << quote(text(op.exec_type))
                 << ",\"status\":" << int(op.status)
                 << ",\"real_us\":" << op.real_time << ",\"cpu_us\":" << op.cpu_time << '}';
        }
    }
    json << "]}";
}

float half(uint16_t bits) {
    const auto exponent = (bits >> 10) & 31;
    const auto mantissa = bits & 1023;
    if (exponent == 31)
        return std::numeric_limits<float>::quiet_NaN();
    const float magnitude = exponent == 0 ? std::ldexp(float(mantissa), -24)
                                         : std::ldexp(float(1024 + mantissa), exponent - 25);
    return (bits & 0x8000) ? -magnitude : magnitude;
}

bool includes(ov_dimension_t dimension, int64_t extent) {
    return (dimension.min < 0 || extent >= dimension.min) &&
           (dimension.max < 0 || extent <= dimension.max);
}

struct Input {
    std::string name;
    ov_element_type_e type;
};

std::string port_name(const Api& api, ov_output_const_port_t* port, std::string fallback) {
    char* name = nullptr;
    if (api.ov_port_get_any_name(port, &name) != OK)
        return fallback;
    const auto owned = own(name, api.ov_free);
    return name && *name ? std::string(name) : fallback;
}

std::vector<Input> prepare_inputs(const Api& api, ov_model_t* model, std::array<int64_t, 2> dims,
                                  bool& reshaped) {
    size_t count = 0;
    api.check(api.ov_model_inputs_size(model, &count), "Model input count");
    require(count > 0 && count <= 16, "Unexpected model input count");
    std::vector<Input> inputs;
    std::vector<size_t> dynamic_indexes;
    for (size_t i = 0; i < count; ++i) {
        ov_output_const_port_t* port = nullptr;
        api.check(api.ov_model_const_input_by_index(model, i, &port), "Access model input");
        const auto owned_port = own(port, api.ov_output_const_port_free);
        const auto name = port_name(api, port, {});
        require(!name.empty(), "Model input does not have a token row name");
        ov_element_type_e type{};
        api.check(api.ov_port_get_element_type(port, &type), "Read input element type");
        require(type == I32 || type == I64, "Model input is not INT32 or INT64");
        ov_partial_shape_t partial{};
        api.check(api.ov_port_get_partial_shape(port, &partial), "Read input shape");
        const auto owned_shape = own(&partial, api.ov_partial_shape_free);
        require(includes(partial.rank, 2), "Model input rank cannot accept two dimensions");
        bool dynamic = partial.rank.min != 2 || partial.rank.max != 2;
        if (!dynamic) {
            require(partial.dims != nullptr, "Model input shape has no dimensions");
            for (size_t axis = 0; axis < dims.size(); ++axis) {
                require(includes(partial.dims[axis], dims[axis]), "Model input cannot accept [1,sequence]");
                dynamic |= partial.dims[axis].min != dims[axis] || partial.dims[axis].max != dims[axis];
            }
        }
        if (dynamic)
            dynamic_indexes.push_back(i);
        inputs.push_back({name, type});
    }
    reshaped = !dynamic_indexes.empty();
    if (reshaped) {
        ov_partial_shape_t fixed{};
        api.check(api.ov_partial_shape_create_static(2, dims.data(), &fixed), "Build in-memory token shape");
        const auto owned_shape = own(&fixed, api.ov_partial_shape_free);
        const std::vector<ov_partial_shape_t> shapes(dynamic_indexes.size(), fixed);
        api.check(api.ov_model_reshape_by_port_indexes(model, dynamic_indexes.data(), shapes.data(), shapes.size()),
                  "Apply in-memory token shape");
    }
    return inputs;
}

template<class ReadValue>
std::vector<double> masked_mean(int64_t rows, int64_t width, const std::vector<int64_t>& mask, ReadValue value_at) {
    require(mask.size() == static_cast<size_t>(rows), "Attention mask width differs from model output");
    std::vector<double> sums(static_cast<size_t>(width));
    size_t selected = 0;
    for (int64_t row = 0; row < rows; ++row) {
        const auto mask_value = mask[row];
        require(mask_value == 0 || mask_value == 1, "Expected a binary attention mask");
        if (!mask_value)
            continue;
        ++selected;
        for (int64_t column = 0; column < width; ++column)
            sums[column] += value_at(row * width + column);
    }
    require(selected > 0, "Attention mask selects no tokens");
    for (auto& sum : sums)
        sum /= static_cast<double>(selected);
    return sums;
}

struct TensorOutput {
    std::vector<int64_t> shape;
    const char* reduction;
    size_t width;
};

TensorOutput read_tensor(const Api& api, ov_tensor_t* tensor, const TokenRows* onnx_rows,
                         std::vector<float>& values) {
    ov_shape_t shape{};
    api.check(api.ov_tensor_get_shape(tensor, &shape), "Read output shape");
    const auto owned_shape = own(&shape, api.ov_shape_free);
    ov_element_type_e type{};
    api.check(api.ov_tensor_get_element_type(tensor, &type), "Read output element type");
    require(type == F32 || type == F16 || type == BF16, "Output element type is not FLOAT/FP16/BF16");
    require(shape.rank >= 0 && shape.rank <= 3, "Unsupported output rank");
    require(shape.rank < 2 || (shape.dims && shape.dims[0] == 1), "Output batch must be one");
    require(shape.rank < 3 || shape.dims[1] > 0, "Output has no first token");
    const auto width = shape.rank ? shape.dims[shape.rank - 1] : 1;
    require(width > 0 && width <= 8192, "Unsupported output width");
    void* data = nullptr;
    api.check(api.ov_tensor_data(tensor, &data), "Read output tensor data");
    require(data != nullptr, "Null output data");
    const auto value_at = [data, type](int64_t offset) {
        float value;
        if (type == F32) {
            value = static_cast<const float*>(data)[offset];
        } else {
            const auto bits = static_cast<const uint16_t*>(data)[offset];
            value = type == F16 ? half(bits) : std::bit_cast<float>(uint32_t(bits) << 16);
        }
        require(std::isfinite(value), "Nonfinite output value");
        return value;
    };
    const bool use_mean = shape.rank == 3 && onnx_rows;
    std::vector<double> pooled;
    if (use_mean) {
        const auto mask = onnx_rows->find("attention_mask");
        require(mask != onnx_rows->end(), "Rank-three ONNX output requires an attention_mask row");
        pooled = masked_mean(shape.dims[1], width, mask->second, value_at);
    }
    for (int64_t i = 0; i < width; ++i)
        values.push_back(use_mean ? static_cast<float>(pooled[i]) : value_at(i));
    TensorOutput result{{}, use_mean ? "masked_mean" : shape.rank == 3 ? "cls" : "none",
                        static_cast<size_t>(width)};
    if (shape.rank)
        result.shape.assign(shape.dims, shape.dims + shape.rank);
    return result;
}

bool verified_device(std::string_view observed, std::string_view expected) {
    if (observed == expected)
        return true;
    if (!observed.starts_with(expected))
        return false;
    observed.remove_prefix(expected.size());
    return observed.size() >= 2 && observed.front() == '.' &&
           observed.substr(1).find_first_not_of("0123456789") == std::string_view::npos;
}

double percentile(const std::vector<double>& sorted, unsigned percent) {
    return sorted.at((sorted.size() * percent + 99) / 100 - 1);
}

struct OutputFile {
    fs::path final;
    fs::path temporary;
    std::FILE* file = nullptr;

    explicit OutputFile(fs::path path) : final(std::move(path)), temporary(final) {
        require(!fs::exists(final), "Output file already exists");
        temporary += L".partial";
        const auto handle = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                        FILE_ATTRIBUTE_NORMAL, nullptr);
        require(handle != INVALID_HANDLE_VALUE, "Could not create fresh partial output");
        const auto fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_BINARY);
        if (fd >= 0)
            file = _fdopen(fd, "wb");
        if (!file) {
            if (fd >= 0)
                _close(fd);
            else
                CloseHandle(handle);
            DeleteFileW(temporary.c_str());
            throw std::runtime_error("Could not open binary output");
        }
    }

    ~OutputFile() {
        if (file)
            std::fclose(file);
        if (!temporary.empty())
            DeleteFileW(temporary.c_str());
    }

    void write(const std::vector<float>& row) {
        static_assert(sizeof(float) == 4 && std::endian::native == std::endian::little);
        require(std::fwrite(row.data(), sizeof(float), row.size(), file) == row.size(),
                "Could not write binary output");
    }

    void finish() {
        const auto close_status = std::fclose(file);
        file = nullptr;
        require(close_status == 0 && MoveFileExW(temporary.c_str(), final.c_str(), MOVEFILE_WRITE_THROUGH),
                "Could not finalize fresh binary output");
        temporary.clear();
    }
};

}

int wmain(int argc, wchar_t** argv) {
    if (argc != 9 && argc != 10) {
        std::fputs("Usage: ovsustain.exe <cpu|npu|gpu> <openvino_c.dll> <model.xml|model.onnx> <sequence> <fixtures.tsv> <output.f32> <warmup-count> <min-measured-seconds> [max-wall-seconds]\n",
                   stderr);
        return 2;
    }
    const auto reply = own(reserve_stdout(), std::fclose);
    if (!reply) {
        std::fputs("Could not isolate JSON stdout\n", stderr);
        return 2;
    }
    const char* stage = "arguments";
    size_t completed = 0;
    try {
        const auto target = utf8(argv[1]);
        require(target == "cpu" || target == "npu" || target == "gpu", "Expected cpu, npu or gpu mode");
        const auto warmup = integer(utf8(argv[7]));
        const auto minimum = integer(utf8(argv[8]));
        const auto maximum = argc == 10 ? integer(utf8(argv[9])) : 600;
        require(warmup >= 0 && warmup <= 100 && minimum >= 0 && minimum <= 1800 &&
                maximum > minimum && maximum <= 3600, "Invalid warmup or time budget");
        const auto started = Clock::now();
        const auto deadline = started + std::chrono::seconds(maximum);
        const auto check_deadline = [&] { require(Clock::now() < deadline, "Wall-clock budget expired"); };
        const auto fixture = fs::canonical(argv[5]);
        require(fs::is_regular_file(fixture) && fs::file_size(fixture) <= 256 * 1024 * 1024,
                "Invalid or oversized fixture file");
        const auto seq = integer(utf8(argv[4]));
        require(seq > 0 && seq <= 1024, "Unexpected requested sequence length");
        const auto model_path = fs::canonical(argv[3]);
        const bool onnx = model_path.extension() == ".onnx";
        require(onnx || model_path.extension() == ".xml", "Supply a local ONNX or OpenVINO IR model");
        fs::path bin;
        if (!onnx) {
            bin = model_path;
            bin.replace_extension(".bin");
            require(fs::is_regular_file(bin), "The matching IR .bin must be beside the XML");
        }

        stage = "runtime";
        const auto dll = fs::canonical(argv[2]);
        require(sha256(dll) == "f95eaeb91975599caab1f57dbb90754ac3a4b336d9002c0d227d07619f8532b5",
                "Transcribe 3.7.2 x64 OpenVINO C DLL hash mismatch");
        require(sha256(dll.parent_path() / "openvino.dll") ==
                    "d6e3dceec36ae7c9b99c27058b6397c890832f7208ca1a64de0774498d6e9e65",
                "Bundled OpenVINO runtime DLL hash mismatch");
        if (onnx) {
            require(sha256(dll.parent_path() / "openvino_onnx_frontend.dll") ==
                        "7585af3ea53ab2350285e344a93277b9d6d9ceb4f56d02faa7c317b0a5ab3431",
                    "Bundled OpenVINO ONNX frontend DLL hash mismatch");
        }
        const auto module = own(LoadLibraryExW(dll.c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32), &FreeLibrary);
        if (!module)
            throw std::runtime_error("LoadLibraryExW failed: " + std::to_string(GetLastError()));
        const Api api{module.get()};
        ov_version_t version{};
        api.check(api.ov_get_openvino_version(&version), "Query OpenVINO version");
        const auto version_owner = own(&version, api.ov_version_free);
        const std::string version_name = version.buildNumber ? version.buildNumber : "";
        require(version_name.starts_with("2026.5.1"), "Expected OpenVINO 2026.5.1");
        ov_core_t* raw_core = nullptr;
        api.check(api.ov_core_create(&raw_core), "Create OpenVINO core");
        const auto core = own(raw_core, api.ov_core_free);

        stage = "device";
        ov_available_devices_t devices{};
        const auto listed = api.ov_core_get_available_devices(core.get(), &devices);
        const auto devices_owner = own(&devices, api.ov_available_devices_free);
        const char* device = target == "npu" ? "NPU" : target == "gpu" ? "GPU" : "CPU";
        if (listed == OK) {
            bool found = false;
            for (size_t i = 0; i < devices.size; ++i) {
                const std::string_view name = devices.devices[i];
                std::fprintf(stderr, "OpenVINO available device: %s\n", devices.devices[i]);
                found |= (name == device || name.starts_with(std::string(device) + "."));
            }
            require(found, "Explicit OpenVINO device not enumerated");
        } else {
            std::fprintf(stderr, "OpenVINO available-device query returned status %d\n", int(listed));
        }

        stage = "model";
        check_deadline();
        const auto setup = Clock::now();
        ov_model_t* raw_model = nullptr;
        api.check(api.ov_core_read_model_unicode(core.get(), model_path.c_str(), onnx ? L"" : bin.c_str(), &raw_model),
                  "Read model");
        const auto model = own(raw_model, api.ov_model_free);
        const auto model_read_ms = elapsed_ms(setup);
        std::array<int64_t, 2> dims{1, seq};
        bool reshaped = false;
        const auto inputs = prepare_inputs(api, model.get(), dims, reshaped);
        require(inputs.size() == 2 || inputs.size() == 3, "Expected two or three named token inputs");

        stage = "session";
        ov_compiled_model_t* raw_session = nullptr;
        wchar_t profile_mode[2]{};
        const bool profiling = GetEnvironmentVariableW(L"PLANB_OV_PROFILE", profile_mode, 2) == 1
                               && profile_mode[0] == L'1';
        std::vector<ov_property_t> properties{{"CACHE_DIR", ""}};
        if (target == "npu") {
            properties.push_back({"NPU_COMPILER_TYPE", "DRIVER"});
            properties.push_back({"NPU_BYPASS_UMD_CACHING", "YES"});
        }
        if (profiling)
            properties.push_back({"PERF_COUNT", "YES"});
        const auto compile_started = Clock::now();
        api.check(api.ov_core_compile_model_props(core.get(), model.get(), device, properties.size(),
                                                properties.data(), &raw_session), "Open explicit device session");
        const auto compile_ms = elapsed_ms(compile_started);
        const auto session = own(raw_session, api.ov_compiled_model_free);
        const auto setup_ms = elapsed_ms(setup);
        char* execution_devices = nullptr;
        const auto property_status = api.ov_compiled_model_get_property(session.get(), "EXECUTION_DEVICES", &execution_devices);
        const auto property_owner = own(execution_devices, api.ov_free);
        stage = "placement";
        require(property_status == OK && execution_devices && verified_device(execution_devices, device),
                "Session execution device did not match the explicit target");
        check_deadline();
        ov_infer_request_t* raw_req = nullptr;
        api.check(api.ov_compiled_model_create_infer_request(session.get(), &raw_req), "Create inference request");
        const auto request = own(raw_req, api.ov_infer_request_free);
        std::vector<std::unique_ptr<ov_tensor_t, decltype(api.ov_tensor_free)>> tensors;
        std::vector<void*> destinations;
        for (size_t i = 0; i < inputs.size(); ++i) {
            ov_tensor_t* tensor = nullptr;
            api.check(api.ov_tensor_create(inputs[i].type, ov_shape_t{2, dims.data()}, &tensor), "Create input tensor");
            tensors.push_back(own(tensor, api.ov_tensor_free));
            api.check(api.ov_infer_request_set_input_tensor_by_index(request.get(), i, tensor), "Bind input tensor");
            void* destination = nullptr;
            api.check(api.ov_tensor_data(tensor, &destination), "Access input data");
            require(destination != nullptr, "Null input data");
            destinations.push_back(destination);
        }
        size_t output_count = 0;
        api.check(api.ov_compiled_model_outputs_size(session.get(), &output_count), "Count output tensors");
        require(output_count > 0 && output_count <= 8, "Unexpected output count");
        std::vector<std::string> output_names;
        for (size_t i = 0; i < output_count; ++i) {
            ov_output_const_port_t* port = nullptr;
            api.check(api.ov_compiled_model_output_by_index(session.get(), i, &port), "Read output port");
            const auto owned_port = own(port, api.ov_output_const_port_free);
            output_names.push_back(port_name(api, port, "output_" + std::to_string(i)));
        }

        stage = "fixtures";
        std::ifstream source(fixture);
        require(source.is_open(), "Could not open token fixtures");
        TokenRows first, rows;
        require(read_fixture(source, inputs.size(), static_cast<size_t>(seq), first), "No token fixtures");

        const auto infer = [&](const TokenRows& data) {
            check_deadline();
            for (size_t i = 0; i < inputs.size(); ++i) {
                const auto row = data.find(inputs[i].name);
                require(row != data.end(), "Missing required token row");
                if (inputs[i].type == I64) {
                    std::copy(row->second.begin(), row->second.end(), static_cast<int64_t*>(destinations[i]));
                } else {
                    auto* destination = static_cast<int32_t*>(destinations[i]);
                    for (auto value : row->second) {
                        require(value >= std::numeric_limits<int32_t>::min() &&
                                value <= std::numeric_limits<int32_t>::max(), "Token outside INT32 range");
                        *destination++ = static_cast<int32_t>(value);
                    }
                }
            }
            const auto time = Clock::now();
            api.check(api.ov_infer_request_infer(request.get()), "Synchronous inference");
            const auto milliseconds = elapsed_ms(time);
            check_deadline();
            return milliseconds;
        };

        std::vector<TensorOutput> layout;
        const auto output_for = [&](const TokenRows& data, std::vector<float>& values) {
            values.clear();
            const auto initializing = layout.empty();
            for (size_t i = 0; i < output_count; ++i) {
                ov_tensor_t* raw_output = nullptr;
                api.check(api.ov_infer_request_get_output_tensor_by_index(request.get(), i, &raw_output),
                          "Read output");
                const auto output = own(raw_output, api.ov_tensor_free);
                auto item = read_tensor(api, output.get(), onnx ? &data : nullptr, values);
                if (initializing)
                    layout.push_back(std::move(item));
                else
                    require(item.shape == layout[i].shape && item.width == layout[i].width,
                            "Model changed output shape during the run");
            }
        };

        stage = "warmup";
        const auto cold_ms = infer(first);
        const auto warm_start = Clock::now();
        for (int64_t i = 0; i < warmup; ++i)
            infer(first);
        const auto warm_ms = elapsed_ms(warm_start);

        stage = "measured";
        OutputFile output(fs::absolute(argv[6]));
        std::vector<double> samples;
        std::vector<float> first_values, values;
        size_t passes = 0, first_pass_count = 0;
        double first_pass_ms = 0;
        LARGE_INTEGER counter_frequency{}, measured_qpc_start{}, measured_qpc_end{};
        const bool qpc_started = QueryPerformanceFrequency(&counter_frequency) &&
                                 QueryPerformanceCounter(&measured_qpc_start);
        const auto measure_start = Clock::now();
        double measured_ms = 0;
        do {
            source.clear();
            source.seekg(0);
            require(static_cast<bool>(source), "Could not rewind fixtures");
            size_t pass_count = 0;
            while (read_fixture(source, inputs.size(), static_cast<size_t>(seq), rows)) {
                require(++pass_count <= 100000 && completed < 1000000, "Run exceeded fixture/sample cap");
                samples.push_back(infer(rows));
                ++completed;
                if (passes == 0) {
                    output_for(rows, values);
                    if (pass_count == 1)
                        first_values = values;
                    require(pass_count * values.size() <= 256 * 1024 * 1024 / sizeof(float),
                            "Output exceeded 256 MiB cap");
                    output.write(values);
                }
            }
            require(pass_count > 0, "No token fixtures on pass");
            ++passes;
            measured_ms = elapsed_ms(measure_start);
            if (passes == 1) {
                first_pass_count = pass_count;
                first_pass_ms = measured_ms;
            } else {
                require(pass_count == first_pass_count, "Fixture count changed");
            }
        } while (measured_ms < minimum * 1000.0);
        const bool qpc_available = qpc_started && QueryPerformanceCounter(&measured_qpc_end);

        stage = "drift";
        infer(first);
        output_for(first, values);
        require(values.size() == first_values.size(), "Drift output size mismatch");
        double max_abs_drift = 0;
        for (size_t i = 0; i < values.size(); ++i)
            max_abs_drift = std::max(max_abs_drift, std::abs(double(values[i]) - first_values[i]));
        std::sort(samples.begin(), samples.end());

        PROCESS_MEMORY_COUNTERS_EX memory{};
        const bool memory_read = GetProcessMemoryInfo(GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)) != 0;
        stage = "output";
        output.finish();

        std::ostringstream json;
        json.imbue(std::locale::classic());
        json << std::setprecision(9) << "{\"schema\":1,\"status\":\"ok\",\"runtime\":" << quote(version_name)
             << ",\"device_requested\":" << quote(device) << ",\"execution_devices\":" << quote(execution_devices)
             << ",\"device_verified\":true,\"graph_placement\":\"unverified\",\"sequence\":" << seq
             << ",\"reshaped\":" << (reshaped ? "true" : "false") << ",\"setup_ms\":" << setup_ms
             << ",\"model_read_ms\":" << model_read_ms << ",\"compile_ms\":" << compile_ms
             << ",\"first_inference_ms\":" << cold_ms << ",\"warmup_count\":" << warmup
             << ",\"warmup_ms\":" << warm_ms << ",\"first_pass_ms\":" << first_pass_ms
             << ",\"measured_ms\":" << measured_ms << ",\"measured_inferences\":" << completed;
        if (qpc_available)
            json << ",\"measurement_qpc\":{\"frequency\":" << counter_frequency.QuadPart
                 << ",\"start\":" << measured_qpc_start.QuadPart << ",\"end\":" << measured_qpc_end.QuadPart << '}';
        json << ",\"p50_ms\":" << percentile(samples, 50) << ",\"p95_ms\":" << percentile(samples, 95)
             << ",\"throughput_per_second\":" << (1000.0 * completed / measured_ms)
             << ",\"passes\":" << passes << ",\"repeat_passes\":" << passes - 1
             << ",\"fixture_count\":" << first_pass_count << ",\"floats_per_fixture\":" << values.size()
             << ",\"output_bytes\":" << (first_pass_count * values.size() * sizeof(float))
             << ",\"output_format\":\"float32-le\",\"first_vs_last_max_abs\":" << max_abs_drift
             << ",\"peak_working_set_bytes\":";
        if (memory_read)
            json << memory.PeakWorkingSetSize;
        else
            json << "null";
        json << ",\"peak_commit_bytes\":";
        if (memory_read)
            json << memory.PeakPagefileUsage;
        else
            json << "null";
        json << ",\"total_ms\":" << elapsed_ms(started) << ",\"outputs\":[";
        for (size_t i = 0; i < layout.size(); ++i) {
            const auto& item = layout[i];
            json << (i ? "," : "") << "{\"name\":" << quote(output_names[i]) << ",\"shape\":[";
            for (size_t axis = 0; axis < item.shape.size(); ++axis)
                json << (axis ? "," : "") << item.shape[axis];
            json << "],\"reduction\":" << quote(item.reduction) << ",\"floats\":" << item.width << '}';
        }
        json << ']';
        if (profiling)
            append_operator_profile(json, api, request.get());
        json << "}\n";
        const auto line = json.str();
        require(std::fwrite(line.data(), 1, line.size(), reply.get()) == line.size() &&
                std::fflush(reply.get()) == 0, "Unable to write the probe JSON");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s: %s\n", stage, error.what());
        std::fprintf(reply.get(), "{\"schema\":1,\"status\":\"error\",\"stage\":\"%s\",\"measured_inferences\":%zu}\n",
                     stage, completed);
        return 1;
    }
}
