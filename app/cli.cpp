// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "cli.hpp"
#include "neural_profiles.hpp"
#include "source_file.hpp"

#include <planb/commands.h>
#include <planb/media.h>
#include <planb/models.hpp>
#include <planb/predicates.h>
#include <planb/search.hpp>
#include <planb/semantic.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <thread>

#ifdef _WIN32
#include <io.h>
#endif

namespace planb::app {
namespace {

using namespace std::chrono_literals;

template<class T, void (*Release)(T*)>
using Handle = std::unique_ptr<T, decltype(Release)>;

void check(planb_search_status status) { search::detail::check(status); }

struct Failure {
    std::string status;
    std::string message;
    int code;
    std::string fields;
};

struct Result {
    std::string fields;
    std::string status = "ok";
    int code = 0;
};

[[noreturn]] void usage(std::string message) {
    throw Failure{"invalid_argument", std::move(message), 2, {}};
}

std::string number(uint64_t value) { return std::to_string(value); }
const char* boolean(bool value) { return value ? "true" : "false"; }
std::string_view view(planb_search_utf8_view text) {
    return text.data ? std::string_view(text.data, text.bytes) : std::string_view{};
}
std::string_view view(planb_llm_utf8 text) {
    return text.data ? std::string_view(text.data, text.bytes) : std::string_view{};
}
planb_search_utf8_view search_text(std::string_view value) { return {value.data(), value.size()}; }
planb_llm_utf8 llm_text(std::string_view value) { return {value.data(), value.size()}; }

std::string sdk_status(planb_search_status status) {
    return "{\"code\":" + number(status.code) + ",\"domain\":" + number(status.domain) +
        ",\"detail\":" + std::to_string(status.detail) + "}";
}

Failure failure(planb_search_status status) {
    std::string name = "sdk_error";
    int code = 5;
    switch (status.code) {
    case PLANB_SEARCH_INVALID_ARGUMENT: name = "invalid_argument"; code = 2; break;
    case PLANB_SEARCH_UNSUPPORTED: name = "provider_unavailable"; code = 3; break;
    case PLANB_SEARCH_CANCELLED: name = "cancelled"; code = 130; break;
    case PLANB_SEARCH_PARTIAL: name = "partial"; code = 4; break;
    case PLANB_SEARCH_ACCESS_DENIED: name = "access_denied"; break;
    case PLANB_SEARCH_TIMED_OUT: name = "timed_out"; break;
    case PLANB_SEARCH_BUSY: name = "busy"; break;
    }
    if (status.domain == PLANB_SEARCH_DOMAIN_LLM &&
        (status.detail == PLANB_LLM_MODEL_MISSING || status.detail == PLANB_LLM_PROVIDER_UNAVAILABLE)) {
        name = status.detail == PLANB_LLM_MODEL_MISSING ? "model_missing" : "provider_unavailable";
        code = 3;
    }
    if (status.domain == PLANB_SEARCH_DOMAIN_LLM && status.detail == PLANB_LLM_INTEGRITY_ERROR)
        name = "model_integrity_error";
    if (status.domain == PLANB_SEARCH_DOMAIN_MEDIA) {
        if (status.detail == PLANB_SEARCH_MEDIA_CLI_MISSING) {
            name = "provider_unavailable";
            code = 3;
        } else if (status.detail == PLANB_SEARCH_MEDIA_MODEL_MISSING) {
            name = "model_missing";
            code = 3;
        }
    }
    if (status.domain == PLANB_SEARCH_DOMAIN_RECOLL &&
        status.detail == PLANB_SEARCH_RECOLL_PACKAGE_MISSING) {
        name = "provider_unavailable";
        code = 3;
    }
    return {name, "SDK operation returned " + name, code, ",\"sdk_status\":" + sdk_status(status)};
}

void check_llm(planb_llm_status status) {
    if (status == PLANB_LLM_OK)
        return;
    auto code = PLANB_SEARCH_IO_ERROR;
    if (status == PLANB_LLM_INVALID_ARGUMENT)
        code = PLANB_SEARCH_INVALID_ARGUMENT;
    if (status == PLANB_LLM_CANCELLED)
        code = PLANB_SEARCH_CANCELLED;
    if (status == PLANB_LLM_MODEL_MISSING || status == PLANB_LLM_PROVIDER_UNAVAILABLE)
        code = PLANB_SEARCH_UNSUPPORTED;
    auto error = failure({code, PLANB_SEARCH_DOMAIN_LLM, status, 0});
    error.message = planb_llm_status_string(status);
    throw error;
}

struct Options {
    std::map<std::string_view, std::string, std::less<>> values;
    std::vector<std::string> positional;
    std::vector<std::array<std::string, 3>> providers;
    bool literal_positionals = false;

    bool has(std::string_view key) const { return values.contains(key); }
    std::string get(std::string_view key, std::string fallback = {}) const {
        if (const auto it = values.find(key); it != values.end())
            return it->second;
        return fallback;
    }
    std::string require(std::string_view key) const {
        const auto value = get(key);
        if (value.empty())
            usage("Provide " + std::string(key));
        return value;
    }
};

Options parse(const std::vector<std::string>& arguments, std::initializer_list<std::string_view> allowed) {
    Options result;
    bool literal = false;
    for (size_t i = 1; i < arguments.size(); ++i) {
        const std::string_view arg = arguments[i];
        if (!literal && arg == "--") {
            literal = true;
            result.literal_positionals = result.positional.empty();
        } else if (!literal && arg.starts_with("--")) {
            if (arg != "--cancel-file" && std::find(allowed.begin(), allowed.end(), arg) == allowed.end())
                usage("Unexpected option for this command");
            if (arg == "--ep") {
                if (arguments.size() - i < 4 || result.providers.size() == 8)
                    usage("--ep requires PATH BYTES SHA256, up to eight times");
                result.providers.push_back({arguments[i + 1], arguments[i + 2], arguments[i + 3]});
                i += 3;
            } else {
                if (result.has(arg) || i + 1 == arguments.size() || arguments[i + 1].starts_with("--"))
                    usage("Provide one value for " + std::string(arg));
                result.values.emplace(arg, arguments[++i]);
            }
        } else {
            result.positional.emplace_back(arg);
        }
    }
    return result;
}

template<class Int>
Int integer(std::string_view text, Int low, Int high, std::string_view key) {
    Int value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value < low || value > high)
        usage("Invalid " + std::string(key));
    return value;
}

std::string query_text(const Options& options, size_t max_bytes, bool allow_empty = false) {
    if (options.positional.size() != 1)
        usage("Provide one query argument, or '-' to read UTF-8 from stdin");
    auto text = options.positional.front();
    if (text == "-" && !options.literal_positionals) {
        text.resize(max_bytes + 3);
        std::cin.read(text.data(), static_cast<std::streamsize>(text.size()));
        if (std::cin.bad() || !std::cin.eof())
            usage("Query input could not be read within the byte limit");
        text.resize(static_cast<size_t>(std::cin.gcount()));
        if (text.ends_with('\n')) {
            text.pop_back();
            if (text.ends_with('\r'))
                text.pop_back();
        }
    }
    if ((!allow_empty && text.empty()) || text.size() > max_bytes || !valid_utf8(text))
        usage("Invalid UTF-8 query length or encoding");
    return text;
}

void no_positionals(const Options& options) {
    if (!options.positional.empty())
        usage("This command accepts options only");
}

fs::path location(const Options& options, std::string_view key) {
    if (!options.has(key))
        return {};
    const auto raw = options.require(key);
    return fs::weakly_canonical(fs::absolute(native_path(raw)));
}

struct Files {
    fs::path root;
    fs::path profile;
    fs::path bundle;
    std::string runtime;
    std::string openvino;
    std::string models;

    explicit Files(const Options& options)
        : root(location(options, "--root")), profile(location(options, "--profile")),
          bundle(location(options, "--recoll-bundle")), runtime(utf8(location(options, "--onnx-runtime"))),
          openvino(utf8(location(options, "--openvino-runtime"))),
          models(utf8(location(options, "--model-dir"))) {
        if (profile.empty())
            return;
        const auto storage = llm::model_storage();
        const std::array other_paths{root, bundle, native_path(models), native_path(runtime), native_path(openvino),
            location(options, "--query-model-file"), location(options, "--speech-model-file"),
            storage.registry, storage.hub, storage.compiled};
        for (const auto& other : other_paths) {
            if (other.empty())
                continue;
            const auto checked = fs::weakly_canonical(other);
            if (inside(checked, profile) || inside(profile, checked))
                usage("Keep the profile separate from watched roots, bundles, runtimes and model storage");
        }
        for (const auto* name : {"recoll", "semantic", "transcripts", semantic_store(PLANB_LLM_OPENVINO_NPU),
                                 semantic_store(PLANB_LLM_OPENVINO_GPU)})
            if (fs::is_symlink(fs::symlink_status(profile / name)))
                usage("Use profile stores without symbolic links");
    }
    void require_root() const {
        if (root.empty())
            usage("Provide --root");
    }
    void require_profile() const {
        if (profile.empty())
            usage("Provide --profile");
    }
};

struct Stop {
    fs::path sentinel;
    bool requested() const noexcept {
        if (interrupted.load(std::memory_order_relaxed))
            return true;
        std::error_code error;
        return !sentinel.empty() && fs::exists(sentinel, error);
    }
    void check_now() const {
        if (requested())
            check({PLANB_SEARCH_CANCELLED, 0, 0, 0});
    }
    static int poll(void* context) {
        return static_cast<Stop*>(context)->requested() ? 1 : 0;
    }
};

struct LlmStop {
    Handle<planb_llm_cancel, planb_llm_cancel_destroy> token{nullptr, planb_llm_cancel_destroy};
    std::jthread monitor;

    explicit LlmStop(const Stop& stop) {
        planb_llm_cancel* raw = nullptr;
        check_llm(planb_llm_cancel_create(&raw));
        token.reset(raw);
        monitor = std::jthread([&stop, raw](std::stop_token done) {
            while (!done.stop_requested()) {
                if (stop.requested()) {
                    planb_llm_cancel_request(raw);
                    return;
                }
                std::this_thread::sleep_for(20ms);
            }
        });
    }
};

search::root open_root(const search::engine& engine, const Files& files, Stop& stop) {
    files.require_root();
    const auto path = utf16(utf8(files.root));
    const planb_search_root_options options{sizeof(options), PLANB_SEARCH_ROOT_FOLDER,
        path.data(), path.size(), Stop::poll, &stop};
    return search::root::open(engine, options);
}

using Content = Handle<planb_search_content, planb_search_content_release>;

Content open_content(const Files& files) {
    if (files.bundle.empty())
        return {nullptr, planb_search_content_release};
    files.require_profile();
    const auto bundle = utf16(utf8(files.bundle));
    const auto profile = utf16(utf8(files.profile / "recoll"));
    const planb_search_content_options options{sizeof(options), 0,
        bundle.data(), bundle.size(), profile.data(), profile.size()};
    planb_search_content* raw = nullptr;
    check(planb_search_content_open(&options, &raw));
    return {raw, planb_search_content_release};
}

planb_search_content_run content_run(const Options& options, Stop& stop) {
    return {sizeof(planb_search_content_run), integer<uint32_t>(options.get("--timeout-ms", "120000"),
        1, 300000, "--timeout-ms"), Stop::poll, &stop};
}

enum class NeuralChoice { off, pinned, experimental };

bool feature(std::string_view value, std::string_view model, std::string_view option) {
    if (value != "off" && value != "auto" && value != model)
        usage("Invalid " + std::string(option));
    return value != "off";
}

NeuralChoice neural_choice(std::string_view value, std::string_view model,
                           std::string_view experimental, std::string_view option) {
    if (value == experimental)
        return NeuralChoice::experimental;
    if (value != "off" && value != "auto" && value != model)
        usage("Invalid " + std::string(option));
    return value == "off" ? NeuralChoice::off : NeuralChoice::pinned;
}

planb_llm_mode requested_mode(const Options& options) {
    const auto mode = options.get("--device", "cpu");
    if (mode == "openvino-npu" || mode == "openvino-gpu") {
        if (!options.providers.empty())
            usage("OpenVINO selections use --openvino-runtime");
        return mode == "openvino-npu" ? PLANB_LLM_OPENVINO_NPU : PLANB_LLM_OPENVINO_GPU;
    }
    if (mode == "onnx")
        return PLANB_LLM_ONNX_HARDWARE;
    if (mode == "npu" || mode == "gpu")
        return mode == "npu" ? PLANB_LLM_ONNX_FORCE_NPU : PLANB_LLM_ONNX_FORCE_GPU;
    if (mode != "cpu" && mode != "auto")
        usage("--device expects auto, cpu, onnx, openvino-npu or openvino-gpu");
    if (!options.providers.empty())
        usage("--ep requires --device onnx, npu or gpu");
    return PLANB_LLM_CPU;
}

std::string_view mode_name(planb_llm_mode mode) {
    switch (mode) {
    case PLANB_LLM_ONNX_HARDWARE: return "onnx";
    case PLANB_LLM_ONNX_FORCE_NPU: return "npu";
    case PLANB_LLM_ONNX_FORCE_GPU: return "gpu";
    case PLANB_LLM_OPENVINO_NPU: return "openvino-npu";
    case PLANB_LLM_OPENVINO_GPU: return "openvino-gpu";
    default: return "cpu";
    }
}

struct Session {
    std::vector<std::string> paths;
    std::vector<planb_llm_installed_provider> providers;
    planb_llm_session_options options{};

    explicit Session(const Options& args) {
        const auto requested = requested_mode(args);
        paths.reserve(args.providers.size());
        providers.reserve(args.providers.size());
        for (const auto& item : args.providers) {
            const auto bytes = integer<uint64_t>(item[1], 1, UINT64_MAX, "--ep byte count");
            if (item[2].size() != 64 || item[2].find_first_not_of("0123456789abcdef") != std::string::npos)
                usage("--ep requires lowercase SHA-256");
            paths.push_back(utf8(fs::weakly_canonical(fs::absolute(native_path(item[0])))));
            providers.push_back({paths.back().c_str(), bytes, item[2].c_str()});
        }
        options = {sizeof(options), requested, providers.data(), providers.size(), 0};
    }

    [[nodiscard]] bool forced() const noexcept {
        return options.mode == PLANB_LLM_ONNX_FORCE_NPU || options.mode == PLANB_LLM_ONNX_FORCE_GPU;
    }

    [[nodiscard]] planb_llm_session_options model_options(NeuralChoice choice, bool probe = false) const {
        if (choice == NeuralChoice::experimental) {
            if (!experimental_device(options.mode))
                usage("An experimental model requires --device openvino-npu or openvino-gpu");
            return options;
        }
        if (probe && !experimental_device(options.mode))
            return options;
        return {sizeof(options), PLANB_LLM_CPU, nullptr, 0, 0};
    }
};

std::string selection(std::string_view model, const planb_llm_provider_info& provider,
                      const planb_llm_selection& selected) {
    return "{\"model\":" + quote(model) + ",\"revision\":" + quote(provider.model_revision) +
        ",\"provider\":" + quote(provider.provider) + ",\"runtime\":" + quote(provider.runtime_version) +
        ",\"signature\":" + quote(provider.signature) + ",\"max_tokens\":" + number(provider.max_tokens) +
        ",\"experimental\":" + boolean(experimental_device(selected.requested)) +
        ",\"requested\":" + quote(mode_name(selected.requested)) + ",\"device\":" + quote(inference_device(selected.device)) +
        ",\"placement\":" + number(selected.placement) + ",\"last_hardware_placement\":" +
        number(selected.last_hardware_placement) + ",\"reason\":" + number(selected.reason) +
        ",\"phases\":" + number(selected.phases) + ",\"vendor_id\":" + number(selected.vendor_id) +
        ",\"device_id\":" + number(selected.device_id) +
        ",\"run_succeeded\":" + boolean(selected.run_succeeded != 0) + "}";
}

const char* optional(const std::string& value) { return value.empty() ? nullptr : value.c_str(); }

std::string model_directory(const Files& files, std::string_view model) {
    // One explicit parent allows independent publisher snapshots per feature.
    return files.models.empty() ? std::string{} : utf8(native_path(files.models) / native_path(model));
}

const std::string& require_runtime(const Files& files, planb_llm_mode mode) {
    const bool direct = experimental_device(mode);
    const auto& runtime = direct ? files.openvino : files.runtime;
    if (runtime.empty())
        throw Failure{"provider_unavailable", direct ? "Provide the pinned --openvino-runtime library" :
            "Provide a pinned --onnx-runtime library", 3, {}};
    if (direct && files.models.empty())
        usage("Provide --model-dir for an experimental publisher model");
    return runtime;
}

using Reranker = Handle<planb_llm_reranker, planb_llm_reranker_destroy>;

const char* embedding_name(NeuralChoice choice) {
    return choice == NeuralChoice::experimental ? "e5-fp16" : "e5-int8";
}

Reranker open_reranker(const Files& files, const planb_llm_session_options& options, const LlmStop& stop) {
    const auto& runtime = require_runtime(files, options.mode);
    const auto directory = model_directory(files, experimental_device(options.mode) ? "mmarco-float" : "mmarco-int8");
    planb_llm_reranker* raw = nullptr;
    check_llm(planb_llm_reranker_open_with_options(runtime.c_str(), optional(directory),
        &options, stop.token.get(), &raw));
    return {raw, planb_llm_reranker_destroy};
}

std::string reranker_selection(const Reranker& model) {
    planb_llm_provider_info provider{};
    planb_llm_selection selected{};
    check_llm(planb_llm_reranker_info(model.get(), &provider));
    check_llm(planb_llm_reranker_selection(model.get(), &selected));
    return selection(experimental_device(selected.requested) ? "mmarco-float" : "mmarco-int8", provider, selected);
}

struct Helper {
    std::string path;
    std::string version;
    std::string sha256;
    uint64_t bytes;

    explicit Helper(const Options& options)
        : path(utf8(location(options, "--transcribe-cli"))),
          version(options.require("--transcribe-version")), sha256(options.require("--transcribe-sha256")),
          bytes(integer<uint64_t>(options.require("--transcribe-bytes"), 1, UINT64_MAX, "--transcribe-bytes")) {
        if (path.empty())
            usage("Provide --transcribe-cli with its release identity");
        if (sha256.size() != 64 || sha256.find_first_not_of("0123456789abcdef") != std::string::npos)
            usage("--transcribe-sha256 requires lowercase SHA-256");
    }

    planb_search_media_cli sdk() const {
        return {sizeof(planb_search_media_cli), 0, path.c_str(), version.c_str(), sha256.c_str(), bytes};
    }
};

Result capabilities(const Options& options) {
    planb_search_capabilities value{};
    value.size = sizeof(value);
    check(planb_search_get_capabilities(&value));
    std::string speech = "null";
    if (options.has("--transcribe-cli") || options.has("--transcribe-version") ||
        options.has("--transcribe-bytes") || options.has("--transcribe-sha256")) {
        const auto helper = Helper(options);
        const auto cli = helper.sdk();
        planb_search_media_capability verified{};
        verified.size = sizeof(verified);
        check(planb_search_media_probe(&cli, &verified));
        speech = "{\"version\":" + quote(verified.release_version) +
            ",\"flags\":" + number(verified.flags) + "}";
    }
#ifdef _WIN32
    constexpr bool recoll_platform = true;
#else
    constexpr bool recoll_platform = false;
#endif
    return {",\"sdk_abi\":" + number(planb_search_get_abi_version()) +
        ",\"flags\":" + number(value.flags) + ",\"path_encoding\":" + number(value.path_encoding) +
        ",\"offline_only\":true,\"recoll_platform\":" + boolean(recoll_platform) +
        ",\"speech_helper\":" + speech + ",\"auto_device\":\"cpu\","
        "\"onnx_preference\":[\"npu\",\"gpu\",\"cpu\"],"
        "\"experimental_models\":{\"embedding\":[\"e5-fp16\"],\"reranking\":[\"mmarco-float\"]},"
        "\"models\":{\"embedding\":[\"e5-int8\"],\"reranking\":[\"mmarco-int8\"],"
        "\"interpretation\":[\"botpsy\"],\"speech\":[\"whisper-turbo\",\"whisper-tiny\"]}"};
}

Result devices(const Options& options, const Files& files, const Stop& stop) {
    no_positionals(options);
    const auto embedding = neural_choice(options.get("--embedding", "off"), "e5-int8", "e5-fp16", "--embedding");
    const auto reranking = neural_choice(options.get("--reranker", "off"), "mmarco-int8", "mmarco-float", "--reranker");
    const Session session(options);
    std::string fields = ",\"requested\":" + quote(mode_name(session.options.mode)) +
        ",\"interpretation\":{\"device\":\"cpu\",\"format\":\"gguf\",\"opened\":false}";
    if (embedding == NeuralChoice::off && reranking == NeuralChoice::off)
        return {fields + ",\"embedding\":null,\"reranking\":null"};
    LlmStop llm_stop(stop);
    std::string embed = "null", rank = "null";
    if (embedding != NeuralChoice::off) {
        const auto model_options = session.model_options(embedding, true);
        const auto& runtime = require_runtime(files, model_options.mode);
        const auto directory = model_directory(files, embedding_name(embedding));
        const auto variant = embedding == NeuralChoice::experimental ? PLANB_LLM_E5_FP16 : PLANB_LLM_E5_INT8;
        planb_llm_embedder* raw = nullptr;
        check_llm(planb_llm_embedder_open_with_options(variant, runtime.c_str(),
            optional(directory), &model_options, llm_stop.token.get(), &raw));
        Handle<planb_llm_embedder, planb_llm_embedder_destroy> model(raw, planb_llm_embedder_destroy);
        planb_llm_provider_info provider{};
        planb_llm_selection selected{};
        check_llm(planb_llm_embedder_info(model.get(), &provider));
        check_llm(planb_llm_embedder_selection(model.get(), &selected));
        embed = selection(embedding_name(embedding), provider, selected);
    }
    if (reranking != NeuralChoice::off)
        rank = reranker_selection(open_reranker(files, session.model_options(reranking, true), llm_stop));
    return {fields + ",\"embedding\":" + embed + ",\"reranking\":" + rank};
}

constexpr size_t corpus_bytes_max = 128 * 1024 * 1024;
constexpr size_t corpus_files_max = 100000;

using Semantic = Handle<planb_search_semantic, planb_search_semantic_release>;

Semantic open_semantic(const Files& files, const planb_llm_session_options& session, NeuralChoice choice,
                       const LlmStop& stop, bool create) {
    files.require_profile();
    const auto& runtime = require_runtime(files, session.mode);
    const auto directory = (files.profile / semantic_store(session.mode));
    if (create)
        fs::create_directories(files.profile);
    else if (!fs::is_directory(directory))
        throw Failure{"index_missing", "Run index or refresh with --embedding first", 3, {}};
    const auto store = utf8(directory);
    const auto model_dir = model_directory(files, embedding_name(choice));
    const auto variant = choice == NeuralChoice::experimental ? PLANB_LLM_E5_FP16 : PLANB_LLM_E5_INT8;
    const planb_search_semantic_model model{sizeof(model), variant, runtime.c_str(), optional(model_dir), &session};
    const planb_search_semantic_options options{sizeof(options), 0, store.c_str(),
        512 * 1024 * 1024, semantic_access, const_cast<fs::path*>(&files.root), &model};
    planb_search_semantic* raw = nullptr;
    check(planb_search_semantic_open(&options, stop.token.get(), &raw));
    return {raw, planb_search_semantic_release};
}

planb_llm_selection semantic_device(const Semantic& index) {
    planb_llm_selection selected{};
    check(planb_search_semantic_selection(index.get(), &selected));
    return selected;
}

std::string semantic_selection(const planb_llm_selection& selected, NeuralChoice choice) {
    return "{\"model\":" + quote(embedding_name(choice)) + ",\"device\":" + quote(inference_device(selected.device)) +
        ",\"policy\":" + quote(experimental_device(selected.requested) ? "experimental_openvino" : "semantic_sdk_cpu") +
        ",\"run_succeeded\":" + boolean(selected.run_succeeded != 0) + "}";
}

std::string refresh_semantic(const Files& files, const search::root& root, const planb_llm_session_options& session,
                             NeuralChoice choice, Stop& stop) {
    if (root.partial())
        throw Failure{"partial", "Refresh requires a complete filename inventory", 4, {}};
    files.require_profile();
    const planb_search_query_options all{sizeof(all), PLANB_SEARCH_QUERY_FILES_ONLY,
        nullptr, 0, nullptr, 0};
    const auto inventory = search::query::open(root, all);
    std::vector<Document> corpus;
    std::array<planb_search_hit, PLANB_SEARCH_PAGE_MAX> page{};
    size_t bytes = 0, unsupported = 0, unreadable = 0;
    for (;;) {
        stop.check_now();
        const auto hits = inventory.next(page, Stop::poll, &stop);
        if (hits.empty())
            break;
        for (const auto& hit : hits) {
            stop.check_now();
            const auto relative = inventory.path(hit.id);
            fs::path path;
            try {
                path = files.root / fs::path(relative);
            } catch (const fs::filesystem_error&) {
                ++unreadable;
                continue;
            }
            if (!supported_text(path)) {
                ++unsupported;
                continue;
            }
            std::optional<Document> document;
            try {
                document = read_document(files.root, path);
            } catch (const fs::filesystem_error&) {
                // A changing or inaccessible file cannot enter the generation.
            }
            if (!document) {
                ++unreadable;
                continue;
            }
            if (corpus.size() == corpus_files_max || document->text.size() > corpus_bytes_max - bytes)
                throw Failure{"corpus_limit", "Semantic corpus exceeds the CLI refresh limit", 5, {}};
            bytes += document->text.size();
            corpus.push_back(std::move(*document));
        }
    }
    std::vector<planb_search_semantic_document> documents;
    documents.reserve(corpus.size());
    for (const auto& item : corpus)
        documents.push_back({{search_text(item.path), {}, search_text(item.revision)}, search_text(item.text)});
    LlmStop llm_stop(stop);
    const auto index = open_semantic(files, session, choice, llm_stop, true);
    planb_search_semantic_refresh_info info{};
    info.size = sizeof(info);
    check(planb_search_semantic_refresh(index.get(), documents.data(), documents.size(), nullptr,
        nullptr, nullptr, llm_stop.token.get(), &info));
    const auto selected = semantic_device(index);
    return "{\"model\":" + quote(embedding_name(choice)) + ",\"device\":" + quote(inference_device(selected.device)) +
        ",\"selection\":" + semantic_selection(selected, choice) +
        ",\"documents\":" + number(info.documents) +
        ",\"passages\":" + number(info.passages) + ",\"reused_documents\":" + number(info.reused_documents) +
        ",\"embedded_passages\":" + number(info.embedded_passages) +
        ",\"unsupported_files\":" + number(unsupported) +
        ",\"ineligible_text_files\":" + number(unreadable) + "}";
}

Result index(const Options& options, const Files& files, Stop& stop) {
    no_positionals(options);
    const auto embedding = neural_choice(options.get("--embedding", "off"), "e5-int8", "e5-fp16", "--embedding");
    const bool embed = embedding != NeuralChoice::off;
    const Session session(options);
    if (session.forced())
        usage("Use devices to open a forced ONNX diagnostic session");
    const auto model = session.model_options(embedding);
    files.require_root();
    if (embed) {
        files.require_profile();
        require_runtime(files, model.mode);
    }
    std::cerr << "index: scanning root\n";
    const auto engine = search::engine::open(PLANB_SEARCH_CAP_FOLDER);
    const auto root = open_root(engine, files, stop);
    const planb_search_query_options all{sizeof(all), 0, nullptr, 0, nullptr, 0};
    const auto info = search::query::open(root, all).info();
    Result result{",\"filename\":{\"generation\":" + number(info.generation) +
        ",\"skipped\":" + number(info.skipped) + "}", root.partial() ? "partial" : "ok",
        root.partial() ? 4 : 0};
    auto content = open_content(files);
    if (content) {
        const auto path = utf16(utf8(files.root));
        const planb_search_content_sync_options sync{sizeof(sync), PLANB_SEARCH_CONTENT_SYNC_JOURNAL,
            path.data(), path.size(), nullptr, nullptr};
        const auto run = content_run(options, stop);
        planb_search_content_sync_info outcome{};
        outcome.size = sizeof(outcome);
        const auto status = planb_search_content_sync(content.get(), &sync, &run, &outcome);
        if (status.code != PLANB_SEARCH_OK && status.code != PLANB_SEARCH_PARTIAL)
            check(status);
        result.fields += ",\"content\":{\"coverage\":" + number(outcome.coverage) +
            ",\"generation\":" + number(outcome.processed_generation) +
            ",\"commits\":" + number(outcome.index_commits) + ",\"submitted\":" + number(outcome.submitted) +
            ",\"removed\":" + number(outcome.removed) + ",\"failed\":" + number(outcome.failed) +
            ",\"sdk_status\":" + sdk_status(status) + "}";
        if (status.code == PLANB_SEARCH_PARTIAL) {
            result.status = "partial";
            result.code = 4;
        }
    } else {
        result.fields += ",\"content\":null";
    }
    result.fields += ",\"semantic\":";
    result.fields += embed ? refresh_semantic(files, root, model, embedding, stop) : "null";
    return result;
}

std::string health(planb_search_hybrid_health value) {
    return "{\"state\":" + number(value.state) + ",\"candidates\":" + number(value.candidates) +
        ",\"sdk_status\":" + sdk_status(value.status) + "}";
}

using Predicates = Handle<planb_search_predicates, planb_search_predicates_release>;

Predicates prepare(const planb_search_predicate_options& options, planb_search_predicate_preview& preview) {
    planb_search_predicates* raw = nullptr;
    check(planb_search_predicates_prepare(&options, &raw));
    Predicates result(raw, planb_search_predicates_release);
    preview.size = sizeof(preview);
    check(planb_search_predicates_preview(result.get(), &preview));
    return result;
}

struct Row {
    uint64_t anchor;
    std::string path;
    std::string name;
    uint32_t kind;
    uint32_t sources;
    bool exact;
    std::string content = "null";
    std::string semantic = "null";

    std::string json() const {
        return "{\"path\":" + quote(path) + ",\"name\":" + quote(name) + ",\"kind\":" + number(kind) +
            ",\"sources\":" + number(sources) + ",\"exact_filename\":" + boolean(exact) +
            ",\"content\":" + content + ",\"semantic\":" + semantic + "}";
    }
};

std::string content_json(const planb_search_content_hit& hit) {
    if (!hit.url.data)
        return "null";
    return "{\"url\":" + quote(view(hit.url)) + ",\"member\":" + quote(view(hit.ipath)) +
        ",\"mime\":" + quote(view(hit.mime_type)) + ",\"title\":" + quote(view(hit.title)) +
        ",\"filename\":" + quote(view(hit.filename)) + ",\"passage\":" + quote(view(hit.passage)) +
        ",\"location_kind\":" + number(hit.location_kind) + ",\"location\":" + number(hit.location) + "}";
}

void apply_event(std::vector<Row>& rows, const planb_search_hybrid_event_info& item,
                 const planb_search_hybrid_event* event) {
    if (item.type == PLANB_SEARCH_HYBRID_REORDER) {
        if (rows.at(item.previous_position).anchor != item.anchor)
            check({PLANB_SEARCH_INTERNAL_ERROR, 0, 0, 0});
        auto row = std::move(rows[item.previous_position]);
        row.sources = item.sources;
        rows.erase(rows.begin() + item.previous_position);
        rows.insert(rows.begin() + item.position, std::move(row));
        return;
    }
    Row row{item.anchor, display(item.path, item.path_units), display(item.basename, item.basename_units),
        item.kind, item.sources, item.exact_filename != 0, content_json(item.content)};
    if (item.sources & PLANB_SEARCH_HYBRID_SEMANTIC) {
        planb_search_hybrid_ai_event_info ai{};
        ai.size = sizeof(ai);
        check(planb_search_hybrid_event_get_ai(event, &ai));
        if (ai.semantic.size) {
            row.semantic = "{\"member\":" + quote(view(ai.semantic.source.member)) +
                ",\"revision\":" + quote(view(ai.semantic.source.revision)) +
                ",\"start_byte\":" + number(ai.semantic.start_byte) +
                ",\"passage\":" + quote(view(ai.semantic.passage)) + "}";
        }
    }
    if (item.type == PLANB_SEARCH_HYBRID_INSERT) {
        if (item.position > rows.size())
            check({PLANB_SEARCH_INTERNAL_ERROR, 0, 0, 0});
        rows.insert(rows.begin() + item.position, std::move(row));
    } else {
        if (rows.at(item.position).anchor != item.anchor)
            check({PLANB_SEARCH_INTERNAL_ERROR, 0, 0, 0});
        rows[item.position] = std::move(row);
    }
}

Result find(const Options& options, const Files& files, Stop& stop) {
    const auto text = query_text(options, PLANB_SEARCH_CONTENT_TEXT_MAX, true);
    const auto offset = integer<uint32_t>(options.get("--offset", "0"), 0, 255, "--offset");
    const auto limit = integer<uint32_t>(options.get("--limit", "24"), 1, 256, "--limit");
    const auto embed_choice = neural_choice(options.get("--embedding", "off"), "e5-int8", "e5-fp16", "--embedding");
    const auto rank_choice = neural_choice(options.get("--reranker", "off"), "mmarco-int8", "mmarco-float", "--reranker");
    const bool embedding = embed_choice != NeuralChoice::off;
    const bool reranking = rank_choice != NeuralChoice::off;
    if (embedding != reranking)
        usage("Joint search requires both --embedding and --reranker");
    if (embedding && text.empty())
        usage("Joint search requires a nonempty query");
    if (offset + limit > (embedding ? PLANB_SEARCH_HYBRID_JOINT_SOURCE_LIMIT : PLANB_SEARCH_HYBRID_LIMIT_MAX))
        usage("Offset plus limit exceeds the search window");
    const Session session(options);
    if (session.forced())
        usage("Use devices to open a forced ONNX diagnostic session");
    const auto embed_session = session.model_options(embed_choice);
    const auto rank_session = session.model_options(rank_choice);
    const bool explicit_trial = embed_choice == NeuralChoice::experimental || rank_choice == NeuralChoice::experimental;
    const auto timeout = content_run(options, stop).timeout_ms;
    const auto engine = search::engine::open(PLANB_SEARCH_CAP_HYBRID);
    const auto root = open_root(engine, files, stop);
    Content content(nullptr, planb_search_content_release);
    planb_search_hybrid_health content_unavailable{};
    std::string warning;
    try {
        if (!text.empty())
            content = open_content(files);
    } catch (const search::error& error) {
        content_unavailable = {PLANB_SEARCH_HYBRID_FAILED, 0, error.result()};
        warning = failure(error.result()).message;
    }
    std::optional<LlmStop> llm_stop;
    Semantic semantic(nullptr, planb_search_semantic_release);
    Reranker reranker(nullptr, planb_llm_reranker_destroy);
    std::string ai_open_error = "null";
    if (embedding) {
        try {
            llm_stop.emplace(stop);
            semantic = open_semantic(files, embed_session, embed_choice, *llm_stop, false);
            reranker = open_reranker(files, rank_session, *llm_stop);
        } catch (const search::error& error) {
            const auto mapped = failure(error.result());
            if (mapped.code == 130 || explicit_trial)
                throw;
            warning = mapped.message;
            ai_open_error = "{\"status\":" + quote(mapped.status) + mapped.fields + "}";
        } catch (const Failure& error) {
            if (error.code == 130 || error.code == 2 || explicit_trial)
                throw;
            warning = error.message;
            ai_open_error = "{\"status\":" + quote(error.status) + error.fields + "}";
        }
    }
    const auto term = utf16(text);
    const planb_search_query_options filename{sizeof(filename), PLANB_SEARCH_QUERY_IGNORE_CASE,
        term.data(), term.size(), nullptr, 0};
    const planb_search_content_query_options content_query{sizeof(content_query),
        PLANB_SEARCH_CONTENT_LITERAL, text.data(), text.size(), 0, 0, 0, 0};
    const planb_search_hybrid_source source{root.get(), content.get()};
    const uint32_t available = embedding ? PLANB_SEARCH_HYBRID_JOINT_SOURCE_LIMIT : PLANB_SEARCH_HYBRID_LIMIT_MAX;
    const planb_search_hybrid_options hybrid{sizeof(hybrid), available, 8,
        content ? timeout : 0, 1, &source, 1, &filename, content ? &content_query : nullptr};
    const planb_search_hybrid_ai_options ai{sizeof(ai), PLANB_SEARCH_HYBRID_JOINT_PAIRS,
        semantic.get(), reranker.get(), llm_stop ? llm_stop->token.get() : nullptr, search_text(text)};
    const bool joint = semantic && reranker;

    const std::array keys{"--extension", "--kind", "--under", "--modified-from", "--modified-through"};
    const std::array fields{"extension", "kind", "under", "modified_from", "modified_through"};
    std::array<std::string, keys.size()> values;
    std::vector<planb_search_predicate> conditions;
    for (size_t i = 0; i < keys.size(); ++i) {
        if (options.has(keys[i])) {
            values[i] = options.require(keys[i]);
            conditions.push_back({search_text(fields[i]), search_text(values[i])});
        }
    }
    planb_search_hybrid_query* raw = nullptr;
    if (!conditions.empty()) {
        planb_search_predicate_preview preview{};
        const planb_search_predicate_options predicates{sizeof(predicates), PLANB_SEARCH_PREDICATE_LITERAL,
            PLANB_SEARCH_DATE_ISO, 0, conditions.data(), conditions.size(), search_text(text)};
        const auto prepared = prepare(predicates, preview);
        if (preview.disposition != PLANB_SEARCH_PREDICATE_READY)
            usage("The SDK rejected a structured search filter");
        check(planb_search_hybrid_open_predicates(&hybrid, prepared.get(), joint ? &ai : nullptr, &raw));
    } else if (joint) {
        check(planb_search_hybrid_open_joint(&hybrid, &ai, &raw));
    } else {
        check(planb_search_hybrid_open(&hybrid, &raw));
    }
    const Handle<planb_search_hybrid_query, planb_search_hybrid_release> cursor(raw, planb_search_hybrid_release);
    std::vector<Row> rows;
    planb_search_hybrid_health names{}, recoll{}, semantic_health{}, rerank_health{};
    for (;;) {
        if (stop.requested()) {
            planb_search_hybrid_cancel(cursor.get());
            stop.check_now();
        }
        planb_search_hybrid_event* next = nullptr;
        const auto status = planb_search_hybrid_next(cursor.get(), 50, &next);
        if (status.code == PLANB_SEARCH_TIMED_OUT)
            continue;
        check(status);
        const Handle<planb_search_hybrid_event, planb_search_hybrid_event_release> event(next,
            planb_search_hybrid_event_release);
        if (!event)
            check({PLANB_SEARCH_INTERNAL_ERROR, 0, 0, 0});
        planb_search_hybrid_event_info info{};
        info.size = sizeof(info);
        check(planb_search_hybrid_event_get(event.get(), &info));
        if (info.type == PLANB_SEARCH_HYBRID_FINAL) {
            names = info.filename_health;
            recoll = content_unavailable.state ? content_unavailable : info.content_health;
            planb_search_hybrid_ai_event_info final{};
            final.size = sizeof(final);
            check(planb_search_hybrid_event_get_ai(event.get(), &final));
            semantic_health = final.semantic_health;
            rerank_health = final.rerank_health;
            break;
        }
        if (info.type == PLANB_SEARCH_HYBRID_ERROR) {
            warning = failure(info.status).message;
        } else {
            apply_event(rows, info, event.get());
        }
    }
    stop.check_now();
    const auto end = std::min<size_t>(rows.size(), offset + limit);
    const bool capped = names.state == PLANB_SEARCH_HYBRID_LIMITED ||
        recoll.state == PLANB_SEARCH_HYBRID_LIMITED;
    const bool has_more = end < rows.size() && end < available;
    std::string output = ",\"query\":" + quote(text) + ",\"offset\":" + number(offset) +
        ",\"limit\":" + number(limit) + ",\"next_offset\":" + (has_more ? number(end) : "null") +
        ",\"window_limited\":" + boolean(capped || rows.size() > available) + ",\"hits\":[";
    for (size_t i = offset; i < end; ++i) {
        if (i != offset)
            output += ',';
        output += rows[i].json();
    }
    output += "],\"health\":{\"filename\":" + health(names) + ",\"content\":" + health(recoll) +
        ",\"semantic\":" + health(semantic_health) + ",\"rerank\":" + health(rerank_health) +
        ",\"ai_open_error\":" + ai_open_error + "}";
    if (embedding) {
        output += ",\"requested_device_mode\":" + quote(mode_name(session.options.mode));
        output += ",\"embedding_device\":";
        output += joint ? semantic_selection(semantic_device(semantic), embed_choice) : "null";
        output += ",\"reranker_selection\":" + (reranker ? reranker_selection(reranker) : "null");
    }
    const bool partial = root.partial() || !warning.empty() || names.state == PLANB_SEARCH_HYBRID_FAILED ||
        recoll.state == PLANB_SEARCH_HYBRID_FAILED || semantic_health.state == PLANB_SEARCH_HYBRID_FAILED ||
        rerank_health.state == PLANB_SEARCH_HYBRID_FAILED;
    if (!warning.empty())
        std::cerr << "search: " << warning << '\n';
    else if (partial)
        std::cerr << "search: SDK operation completed with partial coverage\n";
    return {std::move(output), partial ? "partial" : "ok", partial ? 4 : 0};
}

Result interpret(const Options& options, const Files& files, const Stop& stop) {
    const auto text = query_text(options, PLANB_LLM_QUERY_MAX_BYTES);
    const auto enabled = feature(options.get("--query-model", "off"), "botpsy", "--query-model");
    if (!enabled && options.has("--query-model-file"))
        usage("--query-model-file requires --query-model auto or botpsy");
    auto model_path = utf8(location(options, "--query-model-file"));
    if (model_path.empty() && !files.models.empty())
        model_path = utf8(native_path(files.models) / "botpsy.gguf");
    const auto locale = options.get("--locale", "en-US");
    const auto date = options.require("--date");
    const auto timezone = options.get("--timezone", "UTC");
    const uint32_t timeout = integer<uint32_t>(options.get("--timeout-ms", "30000"), 1, 60000,
        "--timeout-ms");
    LlmStop llm_stop(stop);
    Handle<planb_llm_query_parser, planb_llm_query_parser_destroy> parser(nullptr,
        planb_llm_query_parser_destroy);
    if (enabled) {
        planb_llm_query_parser* raw = nullptr;
        check_llm(planb_llm_query_parser_open(optional(model_path), llm_stop.token.get(), &raw));
        parser.reset(raw);
    }

    const planb_llm_query_options settings{sizeof(settings), llm_text(text), llm_text(locale),
        llm_text(date), llm_text(timezone), timeout};
    planb_llm_query_proposal* raw = nullptr;
    check_llm(planb_llm_query_propose(parser.get(), &settings, llm_stop.token.get(), &raw));
    const Handle<planb_llm_query_proposal, planb_llm_query_proposal_destroy> proposal(raw,
        planb_llm_query_proposal_destroy);
    planb_llm_query_view proposed{};
    proposed.size = sizeof(proposed);
    check_llm(planb_llm_query_proposal_view(proposal.get(), &proposed));
    std::string fields = ",\"query\":" + quote(text) + ",\"model\":" +
        (enabled ? "{\"name\":\"botpsy\",\"device\":\"cpu\",\"format\":\"gguf\"}" : std::string("null")) +
        ",\"disposition\":" + number(proposed.disposition) + ",\"reason\":" + number(proposed.reason) +
        ",\"conditions\":[";
    std::vector<planb_search_predicate> conditions;
    if (proposed.disposition == PLANB_LLM_QUERY_READY) {
        for (size_t i = 0; i < proposed.count; ++i) {
            const auto field = view(proposed.conditions[i].field);
            const auto value = view(proposed.conditions[i].value);
            conditions.push_back({search_text(field), search_text(value)});
        }
    }
    planb_search_predicate_preview reviewed{};
    const planb_search_predicate_options input{sizeof(input), PLANB_SEARCH_PREDICATE_PROPOSED,
        PLANB_SEARCH_DATE_ISO, 0, conditions.data(), conditions.size(), search_text(text)};
    const auto preview = prepare(input, reviewed);
    if (reviewed.disposition == PLANB_SEARCH_PREDICATE_READY) {
        for (size_t i = 0; i < conditions.size(); ++i) {
            if (i)
                fields += ',';
            fields += "{\"field\":" + quote(view(conditions[i].field)) +
                ",\"value\":" + quote(view(conditions[i].value)) + "}";
        }
    }
    return {fields + "],\"literal\":" + quote(view(proposed.original_literal)) +
        ",\"preview\":{\"disposition\":" + number(reviewed.disposition) +
        ",\"reason\":" + number(reviewed.reason) + ",\"interpreted\":" +
        quote(view(reviewed.interpreted)) + "}"};
}

int media_access(void* context, const planb_search_media_source* source) noexcept {
    try {
        const auto path = fs::canonical(native_path(view(source->path)));
        return inside(*static_cast<const fs::path*>(context), path) &&
            stamp(path) == view(source->revision);
    } catch (...) {
        return 0;
    }
}

using Media = Handle<planb_search_media_index, planb_search_media_index_release>;

Media open_media(const Files& files, bool create) {
    files.require_root();
    files.require_profile();
    const auto directory = files.profile / "transcripts";
    if (create)
        fs::create_directories(files.profile);
    else if (!fs::is_directory(directory))
        throw Failure{"index_missing", "The transcript profile does not exist", 3, {}};
    const auto store = utf8(directory);
    const auto root_utf8 = utf8(files.root);
    const auto root = search_text(root_utf8);
    const planb_search_media_index_options options{sizeof(options), 0, store.c_str(), &root, 1,
        media_access, const_cast<fs::path*>(&files.root)};
    planb_search_media_index* raw = nullptr;
    check(planb_search_media_index_open(&options, &raw));
    return {raw, planb_search_media_index_release};
}

Result transcript_index(const Options& options, const Files& files, const Stop& stop) {
    no_positionals(options);
    files.require_root();
    const auto selected = options.get("--speech-model", "off");
    if (selected != "auto" && selected != "whisper-turbo" && selected != "whisper-tiny")
        usage("Select --speech-model auto, whisper-turbo or whisper-tiny");
    const bool tiny = selected == "whisper-tiny";
    const auto path = location(options, "--input");
    if (path.empty() || !inside(files.root, path))
        usage("Provide --input inside --root");
    const Helper helper(options);
    const auto cli = helper.sdk();
    auto model = utf8(location(options, "--speech-model-file"));
    if (model.empty() && !files.models.empty())
        model = utf8(native_path(files.models) / (tiny ? "whisper-tiny.bin" : "whisper-turbo.bin"));
    const auto timeout = integer<uint32_t>(options.get("--timeout-ms", "1800000"),
        1, 86400000, "--timeout-ms");
    const auto media_path = utf8(path);
    const auto revision = stamp(path);
    const planb_search_media_request request{sizeof(request),
        tiny ? PLANB_SEARCH_MEDIA_WHISPER_TINY : PLANB_SEARCH_MEDIA_WHISPER_TURBO, timeout, 0,
        {search_text(media_path), search_text(revision)}, optional(model)};
    const auto index = open_media(files, true);
    LlmStop llm_stop(stop);
    check(planb_search_media_transcribe(index.get(), &cli, &request, llm_stop.token.get()));
    return {",\"path\":" + quote(media_path) + ",\"model\":" +
        quote(tiny ? "whisper-tiny" : "whisper-turbo") + ",\"device\":\"cpu\""};
}

Result transcript_search(const Options& options, const Files& files, const Stop& stop) {
    const auto text = query_text(options, PLANB_SEARCH_CONTENT_TEXT_MAX);
    const auto limit = integer<uint32_t>(options.get("--limit", "24"), 1,
        PLANB_SEARCH_MEDIA_MAX_RESULTS, "--limit");
    const auto index = open_media(files, false);
    planb_search_media_results* raw = nullptr;
    check(planb_search_media_query(index.get(), search_text(text), limit, &raw));
    const Handle<planb_search_media_results, planb_search_media_results_release> results(raw,
        planb_search_media_results_release);
    std::string output = ",\"query\":" + quote(text) + ",\"limit\":" + number(limit) + ",\"hits\":[";
    bool comma = false;
    for (size_t i = 0; i < planb_search_media_results_count(results.get()); ++i) {
        stop.check_now();
        planb_search_media_hit hit{};
        hit.size = sizeof(hit);
        const auto status = planb_search_media_results_hit(results.get(), i, &hit);
        if (status.code == PLANB_SEARCH_ACCESS_DENIED)
            continue;
        check(status);
        if (comma)
            output += ',';
        output += "{\"path\":" + quote(view(hit.source.path)) + ",\"start_ms\":" + number(hit.start_ms) +
            ",\"end_ms\":" + number(hit.end_ms) + ",\"text\":" + quote(view(hit.text)) + "}";
        comma = true;
    }
    return {output + "]"};
}

Result dispatch(std::string_view command, const std::vector<std::string>& arguments) {
    if (command == "help") {
        return {",\"commands\":[\"index\",\"refresh\",\"search\",\"capabilities\",\"devices\","
            "\"interpret\",\"transcript-index\",\"transcript-search\"],"
            "\"usage\":\"planb-search-app COMMAND [OPTIONS] [--] [QUERY]\""};
    }
    Options options;
    if (command == "index" || command == "refresh") {
        options = parse(arguments, {"--root", "--profile", "--recoll-bundle", "--timeout-ms",
            "--onnx-runtime", "--openvino-runtime", "--model-dir", "--embedding", "--device"});
    } else if (command == "search") {
        options = parse(arguments, {"--root", "--profile", "--recoll-bundle", "--timeout-ms", "--offset",
            "--limit", "--extension", "--kind", "--under", "--modified-from", "--modified-through",
            "--onnx-runtime", "--openvino-runtime", "--model-dir", "--embedding", "--reranker", "--device", "--ep"});
    } else if (command == "devices") {
        options = parse(arguments, {"--onnx-runtime", "--openvino-runtime", "--model-dir", "--embedding", "--reranker",
            "--device", "--ep"});
    } else if (command == "interpret") {
        options = parse(arguments, {"--locale", "--date", "--timezone", "--timeout-ms",
            "--model-dir", "--query-model", "--query-model-file"});
    } else if (command == "transcript-index") {
        options = parse(arguments, {"--root", "--profile", "--input", "--transcribe-cli", "--transcribe-bytes",
            "--transcribe-version", "--transcribe-sha256", "--timeout-ms", "--model-dir", "--speech-model",
            "--speech-model-file"});
    } else if (command == "transcript-search") {
        options = parse(arguments, {"--root", "--profile", "--limit"});
    } else if (command == "capabilities") {
        options = parse(arguments, {"--transcribe-cli", "--transcribe-version", "--transcribe-bytes",
            "--transcribe-sha256"});
        no_positionals(options);
    } else {
        usage("Unknown command. Run --help");
    }

    Stop stop{location(options, "--cancel-file")};
    const Files files(options);
    stop.check_now();
    Result result;
    if (command == "index" || command == "refresh")
        result = index(options, files, stop);
    else if (command == "search")
        result = find(options, files, stop);
    else if (command == "devices")
        result = devices(options, files, stop);
    else if (command == "interpret")
        result = interpret(options, files, stop);
    else if (command == "transcript-index")
        result = transcript_index(options, files, stop);
    else if (command == "transcript-search")
        result = transcript_search(options, files, stop);
    else
        result = capabilities(options);
    stop.check_now();
    if (result.code == 4 && command != "search")
        std::cerr << command << ": SDK operation completed with partial coverage\n";
    return result;
}

} // namespace

int run_cli(const std::vector<std::string>& arguments) {
    const auto command = arguments.empty() || arguments.front() == "--help" || arguments.front() == "-h"
        ? std::string("help") : arguments.front();
    Result result;
    std::unique_ptr<std::FILE, decltype(&std::fclose)> device_reply(nullptr, std::fclose);
    try {
#ifdef _WIN32
        if (command == "devices") {
            // Keep the original stdout for JSON. A timed-out driver can still
            // write after dispatch returns, so leave native stdout on stderr.
            const int output = _fileno(stdout);
            const int saved = _dup(output);
            if (saved == -1)
                throw std::runtime_error("Could not preserve device diagnostic stdout");
            device_reply.reset(_fdopen(saved, "w"));
            if (!device_reply) {
                _close(saved);
                throw std::runtime_error("Could not open device diagnostic stdout");
            }
            if (_dup2(_fileno(stderr), output) != 0 ||
                !SetStdHandle(STD_OUTPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(output))))
                throw std::runtime_error("Could not route native device output to stderr");
        }
#endif
        result = dispatch(command, arguments);
    } catch (const search::error& error) {
        const auto detail = failure(error.result());
        std::cerr << "planb-search-app: " << detail.message << '\n';
        result = {detail.fields, detail.status, detail.code};
    } catch (const Failure& error) {
        std::cerr << "planb-search-app: " << error.message << '\n';
        result = {error.fields, error.status, error.code};
    } catch (const std::exception& error) {
        std::cerr << "planb-search-app: " << error.what() << '\n';
        result = {{}, "io_or_resource_error", 5};
    }
    const auto json = "{\"schema_version\":1,\"command\":" + quote(command) +
        ",\"status\":" + quote(result.status) + result.fields + "}\n";
    const bool written = device_reply
        ? std::fwrite(json.data(), 1, json.size(), device_reply.get()) == json.size() &&
            std::fflush(device_reply.get()) == 0
        : static_cast<bool>(std::cout << json << std::flush);
    if (!written) {
        std::cerr << "planb-search-app: could not write JSON output\n";
        return 5;
    }
    return result.code;
}

} // namespace planb::app
