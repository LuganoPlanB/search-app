#include <planb/llm.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <locale>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr std::string_view query = "Where can I leave my luggage at the railway station?";
constexpr std::array<std::string_view, 3> passages{
    "The railway station has luggage lockers beside platform two.",
    "La gare dispose de consignes à bagages près du quai deux.",
    "The garden club sells tomato seeds and watering cans.",
};

std::FILE* json_stream() {
    // Keep diagnostics from native runtimes separate from the machine-readable result.
    std::fflush(stdout);
#ifdef _WIN32
    const auto copy = _dup(_fileno(stdout));
    if (copy == -1)
        return nullptr;
    auto* stream = _fdopen(copy, "w");
    if (!stream) {
        _close(copy);
        return nullptr;
    }
    const bool redirected = _dup2(_fileno(stderr), _fileno(stdout)) == 0 &&
                            SetStdHandle(STD_OUTPUT_HANDLE, GetStdHandle(STD_ERROR_HANDLE));
#else
    const auto copy = dup(STDOUT_FILENO);
    if (copy == -1)
        return nullptr;
    auto* stream = fdopen(copy, "w");
    if (!stream) {
        close(copy);
        return nullptr;
    }
    const bool redirected = dup2(STDERR_FILENO, STDOUT_FILENO) != -1;
#endif
    if (!redirected) {
        std::fclose(stream);
        return nullptr;
    }
    return stream;
}

std::string utf8(const fs::path& value) {
    const auto text = value.u8string();
    return {text.begin(), text.end()};
}

std::string absolute_utf8(const fs::path& path) {
    if (!path.is_absolute())
        throw std::invalid_argument("absolute paths are required");
    return utf8(path);
}

uint64_t number(std::string_view text, uint64_t minimum, uint64_t maximum) {
    uint64_t value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
        value < minimum || value > maximum)
        throw std::invalid_argument("integer argument out of range");
    return value;
}

double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

void array(std::ostream& json, const auto& values) {
    json << '[';
    bool first = true;
    for (const auto value : values) {
        if (!first)
            json << ',';
        first = false;
        json << value;
    }
    json << ']';
}

void selection(std::ostream& json, const planb_llm_selection& value) {
    json << "{\"device\":" << value.device << ",\"placement\":" << value.placement
         << ",\"reason\":" << value.reason << ",\"phases\":" << value.phases
         << ",\"vendor_id\":" << value.vendor_id << ",\"device_id\":" << value.device_id
         << ",\"last_hardware_placement\":" << value.last_hardware_placement
         << ",\"run_succeeded\":" << (value.run_succeeded ? "true" : "false") << '}';
}

struct Work {
    unsigned warmup;
    unsigned samples;
    unsigned seconds;
    planb_llm_device expected_device;
};

struct Report {
    planb_llm_status sdk_status = PLANB_LLM_OK;
    const char* stage = "open";
    double open_ms = 0;
    double first_ms = 0;
    planb_llm_selection admitted{};
    planb_llm_selection observed{};
    std::string provider;
    std::string runtime;
    std::vector<float> first;
    std::vector<float> last;
    std::vector<double> warm_ms;
    double measured_ms = 0;
    unsigned warmup_completed = 0;
    bool admitted_known = false;
    bool observed_known = false;
};

template<class Session, class Open, class Infer>
bool measure(Report& out, const Work& work, size_t output_size, Open open, Infer infer,
             planb_llm_status (*read_selection)(const Session*, planb_llm_selection*),
             planb_llm_status (*read_info)(const Session*, planb_llm_provider_info*),
             void (*destroy)(Session*)) {
    Session* raw = nullptr;
    const auto start = Clock::now();
    out.sdk_status = open(&raw);
    out.open_ms = elapsed(start);
    const std::unique_ptr<Session, decltype(destroy)> session(raw, destroy);
    if (out.sdk_status != PLANB_LLM_OK || !session)
        return false;

    const auto expected_placement = work.expected_device == PLANB_LLM_DEVICE_CPU
        ? PLANB_LLM_PLACEMENT_CPU : PLANB_LLM_PLACEMENT_HARDWARE;
    const auto matches = [&](const planb_llm_selection& value) {
        return value.device == work.expected_device && value.placement == expected_placement;
    };
    out.stage = "admission";
    out.sdk_status = read_selection(session.get(), &out.admitted);
    out.admitted_known = out.sdk_status == PLANB_LLM_OK;
    if (!out.admitted_known || !matches(out.admitted))
        return false;

    planb_llm_provider_info info{};
    out.sdk_status = read_info(session.get(), &info);
    if (out.sdk_status != PLANB_LLM_OK)
        return false;
    const auto safe_metadata = [](const char* value) {
        return value && *value && std::string_view(value).find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") == std::string_view::npos;
    };
    if (!safe_metadata(info.provider) || !safe_metadata(info.runtime_version))
        return false;
    // The info strings are borrowed from the session.
    out.provider = info.provider;
    out.runtime = info.runtime_version;

    out.stage = "first-inference";
    out.first.resize(output_size);
    const auto first_start = Clock::now();
    out.sdk_status = infer(session.get(), out.first);
    out.first_ms = elapsed(first_start);
    if (out.sdk_status != PLANB_LLM_OK) {
        out.first.clear();
        return false;
    }
    const auto finite = [](const auto& values) {
        return std::ranges::all_of(values, [](float value) { return std::isfinite(value); });
    };
    if (!finite(out.first)) {
        out.first.clear();
        return false;
    }

    out.stage = "first-selection";
    out.sdk_status = read_selection(session.get(), &out.observed);
    out.observed_known = out.sdk_status == PLANB_LLM_OK;
    if (!out.observed_known || !matches(out.observed) || !out.observed.run_succeeded)
        return false;

    out.stage = "warmup";
    std::vector<float> values(output_size);
    for (; out.warmup_completed < work.warmup; ++out.warmup_completed) {
        out.sdk_status = infer(session.get(), values);
        if (out.sdk_status != PLANB_LLM_OK || !finite(values))
            return false;
    }

    out.stage = "measured-inference";
    const auto measured = Clock::now();
    constexpr size_t max_samples = 50000;
    do {
        const auto call = Clock::now();
        out.sdk_status = infer(session.get(), values);
        const auto call_ms = elapsed(call);
        out.measured_ms = elapsed(measured);
        if (out.sdk_status != PLANB_LLM_OK || !finite(values))
            return false;
        out.warm_ms.push_back(call_ms);
    } while (out.warm_ms.size() < max_samples &&
             (out.warm_ms.size() < work.samples || out.measured_ms < work.seconds * 1000.0));
    if (out.warm_ms.size() < work.samples || out.measured_ms < work.seconds * 1000.0)
        return false;
    out.last = std::move(values);

    out.stage = "observed-selection";
    out.sdk_status = read_selection(session.get(), &out.observed);
    out.observed_known = out.sdk_status == PLANB_LLM_OK;
    return out.observed_known && matches(out.observed) && out.observed.run_succeeded;
}
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    const auto close_file = [](std::FILE* file) { std::fclose(file); };
    const auto reply = std::unique_ptr<std::FILE, decltype(close_file)>(json_stream(), close_file);
    if (!reply)
        return 2;
    try {
        if (argc != 8 && argc != 11)
            throw std::invalid_argument("invalid number of arguments");
        const auto mode = utf8(argv[1]);
        const auto target = mode == "cpu" ? PLANB_LLM_DEVICE_CPU
            : mode == "npu" ? PLANB_LLM_DEVICE_NPU : PLANB_LLM_DEVICE_GPU;
        if (mode != "cpu" && mode != "gpu" && mode != "npu")
            throw std::invalid_argument("expected cpu, npu or gpu");
        const auto workload = utf8(argv[2]);
        if (workload != "e5" && workload != "mmarco")
            throw std::invalid_argument("expected e5 or mmarco");
        const auto runtime = absolute_utf8(argv[3]);
        const auto model = absolute_utf8(argv[4]);
        const Work work{static_cast<unsigned>(number(utf8(argv[5]), 0, 100)),
                        static_cast<unsigned>(number(utf8(argv[6]), 1, 10000)),
                        static_cast<unsigned>(number(utf8(argv[7]), 0, 180)), target};

        auto options = planb_llm_session_options{sizeof(planb_llm_session_options),
            mode == "cpu" ? PLANB_LLM_CPU : mode == "npu" ? PLANB_LLM_ONNX_FORCE_NPU : PLANB_LLM_ONNX_FORCE_GPU,
            nullptr, 0, 0};
        std::string provider_path, provider_pin;
        planb_llm_installed_provider provider{};
        if (argc == 11) {
            if (mode == "cpu")
                throw std::invalid_argument("CPU control does not take EP arguments");
            provider_path = absolute_utf8(argv[8]);
            provider_pin = utf8(argv[10]);
            if (provider_pin.size() != 64 || provider_pin.find_first_not_of("0123456789abcdef") != std::string::npos)
                throw std::invalid_argument("expected lowercase provider SHA-256");
            provider = {provider_path.c_str(), number(utf8(argv[9]), 1, std::numeric_limits<uint64_t>::max()),
                        provider_pin.c_str()};
            options.installed_providers = &provider;
            options.installed_provider_count = 1;
        }

        Report report;
        bool passed;
        if (workload == "e5") {
            std::array<planb_llm_text, passages.size() + 1> texts{};
            texts[0] = {query.data(), query.size(), PLANB_LLM_QUERY};
            for (size_t i = 0; i < passages.size(); ++i)
                texts[i + 1] = {passages[i].data(), passages[i].size(), PLANB_LLM_PASSAGE};
            passed = measure<planb_llm_embedder>(report, work, texts.size() * PLANB_LLM_EMBEDDING_DIMENSIONS,
                [&](planb_llm_embedder** session) {
                    return planb_llm_embedder_open_with_options(PLANB_LLM_E5_INT8, runtime.c_str(), model.c_str(),
                                                               &options, nullptr, session);
                }, [&](const planb_llm_embedder* session, std::vector<float>& output) {
                    return planb_llm_embed(session, texts.data(), texts.size(), nullptr, output.data(), output.size());
                }, planb_llm_embedder_selection, planb_llm_embedder_info, planb_llm_embedder_destroy);
        } else {
            std::array<planb_llm_utf8, passages.size()> pairs{};
            for (size_t i = 0; i < passages.size(); ++i)
                pairs[i] = {passages[i].data(), passages[i].size()};
            passed = measure<planb_llm_reranker>(report, work, pairs.size(),
                [&](planb_llm_reranker** session) {
                    return planb_llm_reranker_open_with_options(runtime.c_str(), model.c_str(), &options, nullptr, session);
                }, [&](const planb_llm_reranker* session, std::vector<float>& output) {
                    return planb_llm_rerank(session, {query.data(), query.size()}, pairs.data(), pairs.size(),
                                           nullptr, output.data(), output.size());
                }, planb_llm_reranker_selection, planb_llm_reranker_info, planb_llm_reranker_destroy);
        }

        std::ostringstream json;
        json.imbue(std::locale::classic());
        json << std::setprecision(9)
             << "{\"schema\":1,\"status\":\"" << (passed ? "ok" : "failed")
             << "\",\"stage\":\"" << (passed ? "complete" : report.stage)
             << "\",\"sdk_status\":" << report.sdk_status << ",\"device_requested\":\"" << mode
             << "\",\"workload\":\"" << workload << "\",\"fixture\":\"station-luggage-v1\""
             << ",\"provider\":\"" << report.provider << "\",\"runtime\":\"" << report.runtime
             << "\",\"open_ms\":" << report.open_ms << ",\"first_ms\":" << report.first_ms
             << ",\"warmup_completed\":" << report.warmup_completed << ",\"measured_ms\":" << report.measured_ms
             << ",\"admitted\":";
        if (report.admitted_known)
            selection(json, report.admitted);
        else
            json << "null";
        json << ",\"observed\":";
        if (report.observed_known)
            selection(json, report.observed);
        else
            json << "null";
        json << ",\"warm_ms\":";
        json << std::setprecision(6);
        array(json, report.warm_ms);
        json << std::setprecision(std::numeric_limits<float>::max_digits10);
        json << ",\"first_output\":";
        array(json, report.first);
        json << ",\"last_output\":";
        array(json, report.last);
        json << ",\"physical_execution\":\"unverified\"}\n";
        const auto line = json.str();
        if (std::fwrite(line.data(), 1, line.size(), reply.get()) != line.size() || std::fflush(reply.get()))
            return 2;
        if (report.sdk_status != PLANB_LLM_OK)
            std::fprintf(stderr, "%s\n", planb_llm_status_string(report.sdk_status));
        return passed ? 0 : 1;
    } catch (const std::exception&) {
        std::fputs("Usage: planb_sdk_bench <cpu|npu|gpu> <e5|mmarco> <absolute-runtime> "
                   "<absolute-model-dir> <warmup> <samples> <seconds> [absolute-EP bytes sha256]\n", stderr);
        std::fputs("{\"schema\":1,\"status\":\"failed\",\"stage\":\"client\"}\n", reply.get());
        return 2;
    }
}
