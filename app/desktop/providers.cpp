// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "providers.hpp"
#include "../neural_profiles.hpp"
#include "../source_file.hpp"

#include <planb/commands.h>
#include <planb/media.h>
#include <planb/models.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <limits>
#include <numeric>
#include <utility>

namespace planb::app::desktop {
namespace {

using namespace std::chrono_literals;

template<class T, void (*Release)(T*)>
using Handle = std::unique_ptr<T, decltype(Release)>;

planb_search_utf8_view text(std::string_view value) { return {value.data(), value.size()}; }
planb_llm_utf8 llm_text(std::string_view value) { return {value.data(), value.size()}; }
const char* optional(const std::string& value) { return value.empty() ? nullptr : value.c_str(); }

void check(planb_search_status value) { search::detail::check(value); }

class CancelToken {
public:
    explicit CancelToken(const Cancelled& cancelled) {
        planb_llm_cancel* raw = nullptr;
        if (planb_llm_cancel_create(&raw) != PLANB_LLM_OK)
            throw std::runtime_error("Could not allocate a model operation.");
        token_.reset(raw);
        monitor_ = std::jthread([&cancelled, raw](std::stop_token stop) {
            while (!stop.stop_requested()) {
                if (cancelled()) {
                    planb_llm_cancel_request(raw);
                    return;
                }
                std::this_thread::sleep_for(15ms);
            }
        });
    }

    const planb_llm_cancel* get() const { return token_.get(); }

private:
    Handle<planb_llm_cancel, planb_llm_cancel_destroy> token_{nullptr, planb_llm_cancel_destroy};
    std::jthread monitor_;
};

int cancel_poll(void* context) {
    return (*static_cast<const Cancelled*>(context))() ? 1 : 0;
}

planb_search_content_run content_run(const Cancelled& cancelled) {
    return {sizeof(planb_search_content_run), 120000, cancel_poll, const_cast<Cancelled*>(&cancelled)};
}

using Predicates = Handle<planb_search_predicates, planb_search_predicates_release>;

Predicates prepare(const std::vector<Condition>& conditions, std::string_view literal,
    uint32_t origin, planb_search_predicate_preview& inspected) {
    std::vector<planb_search_predicate> views;
    views.reserve(conditions.size());
    for (const auto& condition : conditions)
        views.push_back({text(condition.field), text(condition.value)});
    const planb_search_predicate_options options{sizeof(options), origin, PLANB_SEARCH_DATE_ISO,
        0, views.data(), views.size(), text(literal)};
    planb_search_predicates* raw = nullptr;
    check(planb_search_predicates_prepare(&options, &raw));
    Predicates result(raw, planb_search_predicates_release);
    inspected.size = sizeof(inspected);
    check(planb_search_predicates_preview(result.get(), &inspected));
    return result;
}

std::string predicate_reason(const planb_search_predicate_preview& value) {
    switch (value.reason) {
        case PLANB_SEARCH_PREDICATE_UNKNOWN: return "Choose one of the supported filter fields.";
        case PLANB_SEARCH_PREDICATE_INVALID: return "One of the filters has an invalid value.";
        case PLANB_SEARCH_PREDICATE_CONFLICT: return "The filters conflict. Edit or remove a value.";
        default: return "Enter at least one valid filter.";
    }
}

std::string folded_extension(std::string value) {
    for (auto& ch : value)
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
    return value;
}

struct QueryControls {
    std::string extension;
    std::vector<Condition> conditions;
    bool files_only;
    bool folders_only;
    std::string conflict;
};

QueryControls query_controls(const Filter& filter) {
    QueryControls controls{
        filter.kind == ItemKind::folders ? std::string{} : folded_extension(filter.extension),
        filter.conditions, filter.kind == ItemKind::files, filter.kind == ItemKind::folders, {}};
    controls.files_only |= !controls.extension.empty();
    for (auto& condition : controls.conditions) {
        if (condition.field == "extension") {
            condition.value = folded_extension(std::move(condition.value));
            if (!controls.extension.empty() && controls.extension != condition.value)
                controls.conflict = "The extension field conflicts with the edited extension filter.";
            controls.files_only = true;
        } else if (condition.field == "kind") {
            controls.files_only |= condition.value == "file";
            controls.folders_only |= condition.value == "directory";
        }
    }
    if (controls.files_only && controls.folders_only)
        controls.conflict = "Folder-only search conflicts with a file or extension filter.";
    return controls;
}

std::string llm_failure(planb_llm_status code) {
    if (code == PLANB_LLM_MODEL_MISSING) return "Missing local model";
    if (code == PLANB_LLM_INTEGRITY_ERROR) return "Local model or runtime failed verification";
    if (code == PLANB_LLM_PROVIDER_UNAVAILABLE) return "Provider unavailable in this SDK or installation";
    if (code == PLANB_LLM_CANCELLED) return "Cancelled";
    return "Model could not run";
}

bool missing_path(const std::string& path, bool directory = false) {
    if (path.empty())
        return false;
    std::error_code error;
    const auto location = native_path(path);
    return directory ? !fs::is_directory(location, error) : !fs::is_regular_file(location, error);
}

std::optional<uint64_t> occupied(const fs::path& root, const Cancelled& cancelled) {
    if (root.empty())
        return 0;
    std::error_code error;
    if (!fs::exists(root, error))
        return error ? std::nullopt : std::optional<uint64_t>(0);
    fs::recursive_directory_iterator item(root, error), end;
    uint64_t bytes = 0;
    size_t visited = 0;
    for (; !error && item != end; item.increment(error)) {
        if (++visited > 50000 || cancelled())
            return std::nullopt;
        const auto status = item->symlink_status(error);
        if (!error && fs::is_regular_file(status)) {
            const auto size = item->file_size(error);
            if (error || size > std::numeric_limits<uint64_t>::max() - bytes)
                return std::nullopt;
            bytes += size;
        }
    }
    return error ? std::nullopt : std::optional<uint64_t>(bytes);
}

int media_access(void* opaque, const planb_search_media_source* source) noexcept {
    try {
        const auto& root = *static_cast<const fs::path*>(opaque);
        const auto path = native_path(search_view(source->path));
        const auto relative = path.lexically_relative(root);
        const auto checked = selected_file(root, relative.u16string());
        return checked && stamp(*checked) == search_view(source->revision);
    } catch (const std::exception&) {
        return 0;
    }
}

} // namespace

FeatureStatus onnx_status(const planb_llm_selection& selected) {
    const bool fallback = selected.requested == PLANB_LLM_ONNX_HARDWARE && selected.device == PLANB_LLM_DEVICE_CPU;
    const auto* device = fallback ? "CPU fallback" : selected.device == PLANB_LLM_DEVICE_NPU ? "NPU" :
        selected.device == PLANB_LLM_DEVICE_GPU ? "GPU" : "CPU";
    if (experimental_device(selected.requested))
        return {selected.run_succeeded ? "Experimental · ran" : "Experimental · ready", device,
            selected.run_succeeded ? "OpenVINO inference completed on the selected device. Full operator placement is unverified." :
                "OpenVINO compiled for the selected device. Inference is pending."};
    std::string detail;
    if (fallback) {
        switch (selected.reason) {
            case PLANB_LLM_UNSUPPORTED_PLATFORM: detail = "Hardware ONNX is unavailable on this platform."; break;
            case PLANB_LLM_NO_INSTALLED_PROVIDER: detail = "No qualified installed ONNX provider was admitted."; break;
            case PLANB_LLM_PLACEMENT_REJECTED: detail = "The hardware graph did not meet placement requirements."; break;
            case PLANB_LLM_GRAPH_REJECTED: detail = "The ONNX provider rejected this graph."; break;
            case PLANB_LLM_PROVIDER_REGISTRATION_FAILED: detail = "ONNX provider registration failed."; break;
            case PLANB_LLM_SETUP_TIMED_OUT: detail = "Hardware graph setup timed out."; break;
            default: detail = "Hardware ONNX setup could not complete."; break;
        }
    }
    if (!selected.run_succeeded) {
        if (!detail.empty()) detail += ' ';
        detail += std::string("Selected ") + device + "; waiting for a successful run.";
    }
    return {selected.run_succeeded ? "Verified model · ran" : "Verified model · ready",
        selected.run_succeeded ? device : "Unconfirmed", std::move(detail)};
}

FilterPreview inspect_conditions(const std::vector<Condition>& conditions) {
    if (conditions.empty())
        return {{}, "Add a filter to apply it.", {}, false, false};
    planb_search_predicate_preview result{};
    try {
        const auto owned = prepare(conditions, {}, PLANB_SEARCH_PREDICATE_LITERAL, result);
        if (result.disposition == PLANB_SEARCH_PREDICATE_READY)
            return {conditions, "Ready to apply", safe_text(search_view(result.interpreted)), false, true};
    } catch (const search::error&) {
        return {conditions, "The SDK could not validate these filters.", {}, false, false};
    }
    return {conditions, predicate_reason(result), {}, false, false};
}

FilterPreview inspect_filters(const Filter& filter) {
    const auto controls = query_controls(filter);
    if (!controls.conflict.empty())
        return {controls.conditions, controls.conflict, {}, false, false};
    return inspect_conditions(controls.conditions);
}

Evidence content_evidence(const planb_search_content_hit& hit) {
    std::string location = "Document match";
    if (hit.location_kind == PLANB_SEARCH_CONTENT_LOCATION_PAGE && hit.location)
        location = "Page " + std::to_string(hit.location);
    if (hit.location_kind == PLANB_SEARCH_CONTENT_LOCATION_LINE && hit.location)
        location = "Line " + std::to_string(hit.location);
    return {EvidenceKind::document, safe_text(search_view(hit.ipath)),
        safe_text(search_view(hit.passage)), std::move(location)};
}

std::string cue_time(uint64_t ms) {
    const auto seconds = ms / 1000;
    char buffer[40];
    std::snprintf(buffer, sizeof(buffer), "%02llu:%02llu:%02llu.%03llu",
        static_cast<unsigned long long>(seconds / 3600), static_cast<unsigned long long>(seconds / 60 % 60),
        static_cast<unsigned long long>(seconds % 60), static_cast<unsigned long long>(ms % 1000));
    return buffer;
}

struct Providers::Impl {
    LocalSettings settings;
    fs::path base;
    fs::path folder;
    fs::path scope;
    LocalReport info;
    Handle<planb_search_content, planb_search_content_release> content{nullptr, planb_search_content_release};
    Handle<planb_search_semantic, planb_search_semantic_release> semantic{nullptr, planb_search_semantic_release};
    Handle<planb_llm_reranker, planb_llm_reranker_destroy> ranker{nullptr, planb_llm_reranker_destroy};
    Handle<planb_llm_query_parser, planb_llm_query_parser_destroy> parser{nullptr, planb_llm_query_parser_destroy};
    Handle<planb_search_media_index, planb_search_media_index_release> media{nullptr, planb_search_media_index_release};

    void measure(const Cancelled& cancelled) {
        info.index_bytes = occupied(base.empty() ? fs::path{} : base / "profiles", cancelled);
        const auto storage = llm::model_storage();
        const std::array paths{storage.registry, storage.hub, storage.compiled};
        uint64_t total = 0;
        info.cache_bytes.reset();
        for (size_t i = 0; i < paths.size(); ++i) {
            const auto before = paths.begin() + static_cast<std::ptrdiff_t>(i);
            if (std::find(paths.begin(), before, paths[i]) != before)
                continue;
            const auto bytes = occupied(paths[i], cancelled);
            if (!bytes || *bytes > std::numeric_limits<uint64_t>::max() - total)
                return;
            total += *bytes;
        }
        info.cache_bytes = total;
    }

    void content_index(const Cancelled& cancelled) {
        if (settings.recoll_bundle.empty())
            return;
        info.content = {"Missing local bundle", {}, "Select the approved Plan A Recoll bundle."};
        if (missing_path(settings.recoll_bundle, true))
            return;
        const auto bundle = utf16(settings.recoll_bundle);
        const auto profile = utf16(utf8(scope / "recoll"));
        const planb_search_content_options options{sizeof(options), 0,
            bundle.data(), bundle.size(), profile.data(), profile.size()};
        planb_search_content* raw = nullptr;
        const auto opened = planb_search_content_open(&options, &raw);
        if (opened.code != PLANB_SEARCH_OK) {
            info.content = {"Unavailable", {}, "The SDK could not open this local Recoll bundle or profile."};
            return;
        }
        content.reset(raw);
        const auto root_path = utf16(utf8(folder));
        const planb_search_content_sync_options sync{sizeof(sync), PLANB_SEARCH_CONTENT_SYNC_JOURNAL,
            root_path.data(), root_path.size(), nullptr, nullptr};
        const auto run = content_run(cancelled);
        planb_search_content_sync_info outcome{};
        outcome.size = sizeof(outcome);
        const auto status = planb_search_content_sync(content.get(), &sync, &run, &outcome);
        if (status.code == PLANB_SEARCH_OK && outcome.coverage == PLANB_SEARCH_CONTENT_COVERAGE_COMPLETE) {
            info.content = {"Indexed", {}, "Recoll document passages are available."};
        } else if (status.code == PLANB_SEARCH_PARTIAL || outcome.coverage == PLANB_SEARCH_CONTENT_COVERAGE_PARTIAL) {
            info.content = {"Partial index", {}, "Available document matches are kept. Refresh to retry omitted files."};
        } else {
            info.content = {"Index unavailable", {}, "The content index could not finish. Filename search remains available."};
            content.reset();
        }
    }

    void semantic_index(const search::root& inventory, const Cancelled& cancelled) {
        if (settings.embedding == ModelChoice::off)
            return;
        const bool experimental = settings.embedding == ModelChoice::alternative;
        if (experimental && !settings.hardware) {
            info.embedding = {"Select hardware mode", {}, "E5 FP16 requires an explicit OpenVINO device."};
            return;
        }
        const auto mode = experimental ? experimental_mode(settings) : PLANB_LLM_CPU;
        const auto& runtime = experimental ? settings.openvino_runtime : settings.runtime;
        const auto& pack = experimental ? settings.experimental_embedding_directory : settings.embedding_directory;
        if (runtime.empty() || missing_path(runtime)) {
            info.embedding = {"Missing runtime", {}, experimental ? "Select the pinned OpenVINO library." :
                "Select the pinned ONNX Runtime library."};
            return;
        }
        if ((experimental && pack.empty()) || missing_path(pack, true)) {
            info.embedding = {"Missing local model", {}, experimental ? "Select the pinned E5 FP16 directory." :
                "The selected E5 INT8 directory is absent."};
            return;
        }
        const auto directory = scope / semantic_store(mode);
        if (inventory.partial() && !fs::is_directory(directory)) {
            info.embedding = {"Incomplete source index", {}, "Complete the folder scan before building a search generation."};
            return;
        }
        const auto profile = utf8(directory);
        const planb_llm_session_options session{sizeof(session), mode, nullptr, 0, 0};
        const planb_search_semantic_model model{sizeof(model),
            experimental ? PLANB_LLM_E5_FP16 : PLANB_LLM_E5_INT8, runtime.c_str(), optional(pack), &session};
        const planb_search_semantic_options options{sizeof(options), 0, profile.c_str(), 512ull * 1024 * 1024,
            semantic_access, &folder, &model};
        CancelToken stop(cancelled);
        planb_search_semantic* raw = nullptr;
        const auto status = planb_search_semantic_open(&options, stop.get(), &raw);
        if (status.code != PLANB_SEARCH_OK) {
            info.embedding = {status.domain == PLANB_SEARCH_DOMAIN_LLM ? llm_failure(status.detail) : "Unavailable",
                {}, experimental ? "The experimental E5 FP16 profile could not open on the selected device." :
                    "E5 INT8 requires a verified local model and CPU ONNX Runtime."};
            return;
        }
        semantic.reset(raw);
        embedding_status();
        if (inventory.partial()) {
            info.embedding.detail = "The incomplete scan preserves the earlier semantic generation.";
            return;
        }
        constexpr size_t corpus_limit = 128 * 1024 * 1024;
        constexpr size_t file_limit = 100000;
        const planb_search_query_options files{sizeof(files), PLANB_SEARCH_QUERY_FILES_ONLY, nullptr, 0, nullptr, 0};
        const auto cursor = search::query::open(inventory, files);
        std::vector<Document> corpus;
        size_t bytes = 0;
        std::array<planb_search_hit, PLANB_SEARCH_PAGE_MAX> page{};
        while (!cancelled()) {
            const auto hits = cursor.next(page, cancel_poll, const_cast<Cancelled*>(&cancelled));
            if (hits.empty())
                break;
            for (const auto& hit : hits) {
                if (cancelled())
                    return;
                std::optional<Document> doc;
                try {
                    const auto path = folder / fs::path(cursor.path(hit.id));
                    if (supported_text(path))
                        doc = read_document(folder, path);
                } catch (const fs::filesystem_error&) {
                    // A changing or inaccessible file cannot enter the generation.
                }
                if (!doc)
                    continue;
                if (corpus.size() == file_limit || doc->text.size() > corpus_limit - bytes) {
                    info.embedding.detail = "The local text limit was reached; the earlier generation was preserved.";
                    return;
                }
                bytes += doc->text.size();
                corpus.push_back(std::move(*doc));
            }
        }
        if (cancelled())
            return;
        std::vector<planb_search_semantic_document> documents;
        documents.reserve(corpus.size());
        for (const auto& doc : corpus)
            documents.push_back({{text(doc.path), {}, text(doc.revision)}, text(doc.text)});
        planb_search_semantic_refresh_info outcome{};
        outcome.size = sizeof(outcome);
        const auto result = planb_search_semantic_refresh(semantic.get(), documents.data(), documents.size(),
            nullptr, nullptr, nullptr, stop.get(), &outcome);
        if (result.code == PLANB_SEARCH_OK)
            embedding_status();
        else
            info.embedding.detail = "The semantic refresh did not complete; the earlier generation was preserved.";
    }

    void embedding_status() {
        planb_llm_selection actual{};
        if (semantic && planb_search_semantic_selection(semantic.get(), &actual).code == PLANB_SEARCH_OK)
            info.embedding = onnx_status(actual);
    }

    void open_ranker(const Cancelled& cancelled) {
        if (settings.reranking == ModelChoice::off)
            return;
        const bool experimental = settings.reranking == ModelChoice::alternative;
        if (experimental && !settings.hardware) {
            info.reranking = {"Select hardware mode", {}, "Floating-point mMARCO requires an explicit OpenVINO device."};
            return;
        }
        const auto mode = experimental ? experimental_mode(settings) : PLANB_LLM_CPU;
        const auto& runtime = experimental ? settings.openvino_runtime : settings.runtime;
        const auto& pack = experimental ? settings.experimental_reranker_directory : settings.reranker_directory;
        if (runtime.empty() || missing_path(runtime)) {
            info.reranking = {"Missing runtime", {}, experimental ? "Select the pinned OpenVINO library." :
                "Select the pinned ONNX Runtime library."};
            return;
        }
        if ((experimental && pack.empty()) || missing_path(pack, true)) {
            info.reranking = {"Missing local model", {}, experimental ? "Select the pinned floating-point mMARCO directory." :
                "The selected mMARCO INT8 directory is absent."};
            return;
        }
        const planb_llm_session_options options{sizeof(options), mode, nullptr, 0, 0};
        CancelToken stop(cancelled);
        planb_llm_reranker* raw = nullptr;
        const auto status = planb_llm_reranker_open_with_options(runtime.c_str(), optional(pack), &options, stop.get(), &raw);
        if (status != PLANB_LLM_OK) {
            info.reranking = {llm_failure(status), {}, experimental ?
                "The experimental floating-point mMARCO profile could not open on the selected device." :
                "Reranking requires the verified local mMARCO INT8 pack."};
            return;
        }
        ranker.reset(raw);
        ranker_status();
    }

    void ranker_status() {
        planb_llm_selection actual{};
        if (ranker && planb_llm_reranker_selection(ranker.get(), &actual) == PLANB_LLM_OK)
            info.reranking = onnx_status(actual);
    }

    void open_media() {
        if (media)
            return;
        const auto profile = utf8(scope / "transcripts");
        const auto root = utf8(folder);
        const auto root_view = text(root);
        const planb_search_media_index_options options{sizeof(options), 0, profile.c_str(), &root_view,
            1, media_access, &folder};
        planb_search_media_index* raw = nullptr;
        check(planb_search_media_index_open(&options, &raw));
        media.reset(raw);
    }

    void speech_status() {
        if (settings.speech != ModelChoice::off) {
            if (missing_path(settings.transcribe.path))
                info.speech = {"Missing Transcribe CLI", {}, "Select the approved local executable and release identity."};
            else if (missing_path(settings.speech_model))
                info.speech = {"Missing local model", {}, "Select the verified multilingual Whisper model file."};
            else
                info.speech = {"Opted in", "Unconfirmed", "The approved Transcribe CLI uses offline CPU per file."};
        }
    }
};

Providers::Providers() : data_(std::make_unique<Impl>()) {}
Providers::~Providers() = default;

void Providers::refresh(const LocalSettings& settings, const fs::path& private_base, const fs::path& folder,
    const search::root* inventory, const Cancelled& cancelled) {
    data_ = std::make_unique<Impl>();
    auto& p = *data_;
    p.settings = settings;
    p.info.requested_hardware = settings.hardware;
    p.info.requested_experimental_gpu = settings.experimental_gpu;
    p.base = private_base;
    p.folder = folder.empty() ? folder : fs::canonical(folder);
    if (settings.filters != ModelChoice::off)
        p.info.filters = missing_path(settings.filter_model) ? FeatureStatus{"Missing local model", {},
            "The selected BotPsy GGUF is absent."} : FeatureStatus{"Ready to check", "Unconfirmed",
            "BotPsy is CPU-only. Preview a query to verify the local pack."};
    p.speech_status();
    if (inventory && (settings.embedding != ModelChoice::off || settings.speech != ModelChoice::off ||
            !settings.recoll_bundle.empty())) {
        try {
            p.scope = private_scope(private_base, p.folder);
            const auto storage = llm::model_storage();
            const std::array layout{native_path(settings.recoll_bundle), native_path(settings.runtime),
                native_path(settings.openvino_runtime), native_path(settings.experimental_embedding_directory),
                native_path(settings.experimental_reranker_directory),
                native_path(settings.embedding_directory), native_path(settings.reranker_directory),
                native_path(settings.filter_model), native_path(settings.speech_model),
                native_path(settings.transcribe.path), native_path(settings.providers[0].path),
                native_path(settings.providers[1].path), storage.registry, storage.hub, storage.compiled};
            for (const auto& asset : layout) {
                if (asset.empty()) continue;
                const auto canonical = fs::weakly_canonical(asset);
                if (inside(canonical, p.scope) || inside(p.scope, canonical)) {
                    p.scope.clear();
                    throw std::runtime_error("Keep private indexes separate from model caches, runtimes and provider files.");
                }
            }
            if (!cancelled()) p.content_index(cancelled);
            if (!cancelled()) p.semantic_index(*inventory, cancelled);
            if (!cancelled() && settings.speech != ModelChoice::off && fs::is_directory(p.scope / "transcripts"))
                p.open_media();
        } catch (const std::exception& error) {
            p.info.message = error.what();
        }
    } else if (!inventory) {
        if (!settings.recoll_bundle.empty()) p.info.content.availability = "Choose a folder to index";
        if (settings.embedding != ModelChoice::off) p.info.embedding.availability = "Choose a folder to index";
    }
    if (!cancelled()) p.open_ranker(cancelled);
    if (!cancelled()) p.measure(cancelled);
}

LocalReport Providers::report() const { return data_->info; }

Hybrid Providers::query(const search::root& root, const Filter& filter, uint64_t id) {
    const auto controls = query_controls(filter);
    if (!controls.conflict.empty())
        throw std::invalid_argument(controls.conflict);
    const auto term = utf16(filter.text);
    const auto extension = utf16(controls.extension);
    auto flags = PLANB_SEARCH_QUERY_IGNORE_CASE;
    if (controls.files_only) flags |= PLANB_SEARCH_QUERY_FILES_ONLY;
    if (controls.folders_only) flags |= PLANB_SEARCH_QUERY_DIRECTORIES_ONLY;
    const planb_search_query_options names{sizeof(names), flags, term.data(), term.size(),
        extension.data(), extension.size()};
    const planb_search_content_query_options content{sizeof(content), PLANB_SEARCH_CONTENT_LITERAL,
        filter.text.data(), filter.text.size(), 0, 0, 0, 0};
    auto* recoll = filter.text.empty() || controls.folders_only ? nullptr : data_->content.get();
    const bool joint = data_->semantic && data_->ranker && !filter.text.empty() && !controls.folders_only;
    const planb_search_hybrid_source source{root.get(), recoll};
    const planb_search_hybrid_options options{sizeof(options), joint ? PLANB_SEARCH_HYBRID_JOINT_SOURCE_LIMIT :
        PLANB_SEARCH_HYBRID_LIMIT_MAX, PLANB_SEARCH_HYBRID_QUEUE_MAX, recoll ? 8000u : 0u,
        id, &source, 1, &names, recoll ? &content : nullptr};
    const planb_search_hybrid_ai_options ai{sizeof(ai), PLANB_SEARCH_HYBRID_JOINT_PAIRS,
        data_->semantic.get(), data_->ranker.get(), nullptr, text(filter.text)};
    planb_search_hybrid_query* raw = nullptr;
    if (!controls.conditions.empty()) {
        planb_search_predicate_preview preview{};
        const auto predicates = prepare(controls.conditions, filter.text, PLANB_SEARCH_PREDICATE_LITERAL, preview);
        if (preview.disposition != PLANB_SEARCH_PREDICATE_READY)
            throw std::invalid_argument(predicate_reason(preview));
        check(planb_search_hybrid_open_predicates(&options, predicates.get(), joint ? &ai : nullptr, &raw));
    } else if (joint) {
        check(planb_search_hybrid_open_joint(&options, &ai, &raw));
    } else if (recoll && controls.files_only) {
        // The size-only options select the restricted Recoll path without
        // opting in to any model. The bare hybrid call restricts filenames only.
        planb_search_hybrid_ai_options restrictions{};
        restrictions.size = sizeof(restrictions);
        check(planb_search_hybrid_open_ai(&options, &restrictions, &raw));
    } else {
        check(planb_search_hybrid_open(&options, &raw));
    }
    return {raw, planb_search_hybrid_release};
}

void Providers::query_completed(const planb_search_hybrid_event_info& final,
    const planb_search_hybrid_ai_event_info& ai) {
    if (final.content_health.state == PLANB_SEARCH_HYBRID_FAILED)
        data_->info.content.detail = "Document search was unavailable for this query. Filename matches are preserved.";
    data_->embedding_status();
    data_->ranker_status();
    if (ai.semantic_health.state == PLANB_SEARCH_HYBRID_FAILED)
        data_->info.embedding.detail = "The semantic provider failed on the latest query.";
    if (ai.rerank_health.state == PLANB_SEARCH_HYBRID_FAILED)
        data_->info.reranking.detail = "The reranking provider failed on the latest query.";
}

void Providers::append_transcripts(const Filter& filter, std::vector<Match>& rows, const Cancelled& cancelled) {
    auto& p = *data_;
    if (!p.media || filter.kind == ItemKind::folders || !filter.conditions.empty() || filter.text.empty())
        return;
    planb_search_media_results* raw = nullptr;
    const auto status = planb_search_media_query(p.media.get(), text(filter.text), 48, &raw);
    if (status.code != PLANB_SEARCH_OK)
        return;
    const Handle<planb_search_media_results, planb_search_media_results_release> results(raw, planb_search_media_results_release);
    for (size_t i = 0; i < planb_search_media_results_count(results.get()) && !cancelled(); ++i) {
        planb_search_media_hit hit{};
        hit.size = sizeof(hit);
        if (planb_search_media_results_hit(results.get(), i, &hit).code != PLANB_SEARCH_OK)
            continue;
        const auto path = native_path(search_view(hit.source.path));
        const auto locator = path.lexically_relative(p.folder).u16string();
        const auto checked = selected_file(p.folder, locator);
        if (!checked)
            continue;
        if (!filter.extension.empty() &&
            folded_extension(utf8(path.extension())) != "." + folded_extension(filter.extension))
            continue;
        auto found = std::ranges::find(rows, locator, &Match::locator);
        if (found == rows.end()) {
            rows.push_back({0, locator, utf8(path.lexically_relative(p.folder)), utf8(path.filename()),
                PLANB_SEARCH_KIND_FILE, {}});
            found = std::prev(rows.end());
        }
        found->evidence.push_back({EvidenceKind::transcript, {}, safe_text(search_view(hit.text)),
            cue_time(hit.start_ms) + " to " + cue_time(hit.end_ms)});
    }
}

FilterPreview Providers::propose(std::string_view input, const Cancelled& cancelled) {
    auto& p = *data_;
    if (p.settings.filters == ModelChoice::off)
        return {{}, "Enable BotPsy in Settings to interpret a query.", {}, false, false};
    if (input.empty() || input.size() > PLANB_LLM_QUERY_MAX_BYTES || !valid_utf8(input))
        return {{}, "Enter up to 1024 UTF-8 bytes to preview filters.", {}, false, false};
    if (missing_path(p.settings.filter_model)) {
        p.info.filters = {"Missing local model", {}, "The selected BotPsy GGUF is absent."};
        return {{}, "BotPsy is missing. Search text stays literal.", {}, false, false};
    }
    CancelToken stop(cancelled);
    if (!p.parser) {
        planb_llm_query_parser* raw = nullptr;
        const auto opened = planb_llm_query_parser_open(optional(p.settings.filter_model), stop.get(), &raw);
        if (opened != PLANB_LLM_OK) {
            p.info.filters = {llm_failure(opened), {}, "Use a verified local BotPsy GGUF or keep literal search."};
            return {{}, llm_failure(opened) + ". Search text stays literal.", {}, false, false};
        }
        p.parser.reset(raw);
    }
    const auto today = std::chrono::year_month_day(std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now()));
    char reference[20];
    std::snprintf(reference, sizeof(reference), "%04d-%02u-%02u", int(today.year()), unsigned(today.month()),
        unsigned(today.day()));
    const planb_llm_query_options settings{sizeof(settings), llm_text(input), llm_text("en-US"),
        llm_text(reference), llm_text("UTC"), 30000};
    planb_llm_query_proposal* raw = nullptr;
    const auto status = planb_llm_query_propose(p.parser.get(), &settings, stop.get(), &raw);
    if (status != PLANB_LLM_OK)
        return {{}, llm_failure(status) + ". Search text stays literal.", {}, false, false};
    const Handle<planb_llm_query_proposal, planb_llm_query_proposal_destroy> proposal(raw, planb_llm_query_proposal_destroy);
    planb_llm_query_view view{};
    view.size = sizeof(view);
    if (planb_llm_query_proposal_view(proposal.get(), &view) != PLANB_LLM_OK)
        return {{}, "The proposal could not be read. Search text stays literal.", {}, false, false};
    if (view.disposition != PLANB_LLM_QUERY_READY) {
        const auto* why = view.disposition == PLANB_LLM_QUERY_CLARIFY ? "Clarify the file type, folder or date."
            : "BotPsy supplied no filters. Search text stays literal.";
        p.info.filters = {"Verified model · ready", "Unconfirmed", why};
        return {{}, why, {}, false, false};
    }
    p.info.filters = {"Verified model · ran", "CPU", "The GGUF parser returned a read-only proposal."};
    std::vector<Condition> conditions;
    const auto borrowed = [](planb_llm_utf8 value) { return std::string(value.data ? value.data : "", value.bytes); };
    for (size_t i = 0; i < view.count; ++i)
        conditions.push_back({borrowed(view.conditions[i].field), borrowed(view.conditions[i].value)});
    planb_search_predicate_preview inspected{};
    const auto reviewed = prepare(conditions, input, PLANB_SEARCH_PREDICATE_PROPOSED, inspected);
    if (inspected.disposition != PLANB_SEARCH_PREDICATE_READY)
        return {{}, "The SDK blocked the proposal. Search text stays literal.", {}, false, false};
    return {std::move(conditions), "Review and edit before applying", safe_text(search_view(inspected.interpreted)), false, true};
}

void Providers::transcribe(std::u16string_view locator, const Cancelled& cancelled) {
    auto& p = *data_;
    const auto path = selected_file(p.folder, locator);
    const auto& artifact = p.settings.transcribe;
    const auto bytes = artifact_size(artifact);
    if (p.settings.speech == ModelChoice::off || !path || !supported_media(*path) || !bytes || p.scope.empty()) {
        p.info.message = "Select a supported local media file and enable transcript indexing first.";
        return;
    }
    if (missing_path(p.settings.speech_model)) {
        p.info.speech = {"Missing local model", {}, "Select a verified multilingual Whisper file."};
        p.info.message = "The selected speech model file is missing.";
        return;
    }
    p.open_media();
    const auto native = utf8(*path);
    const auto revision = stamp(*path);
    const planb_search_media_cli cli{sizeof(cli), 0, artifact.path.c_str(), p.settings.transcribe_version.c_str(),
        artifact.digest.c_str(), *bytes};
    const planb_search_media_request request{sizeof(request), p.settings.speech == ModelChoice::tiny ?
        PLANB_SEARCH_MEDIA_WHISPER_TINY : PLANB_SEARCH_MEDIA_WHISPER_TURBO, 1800000, 0,
        {text(native), text(revision)}, optional(p.settings.speech_model)};
    CancelToken stop(cancelled);
    const auto status = planb_search_media_transcribe(p.media.get(), &cli, &request, stop.get());
    if (status.code == PLANB_SEARCH_OK) {
        p.info.speech = {"Verified CLI · ran", "CPU", "The SDK stored validated offline transcript cues."};
        p.info.message = "Transcript indexed. Search words from the recording to find its cues.";
        p.info.index_bytes = occupied(p.base / "profiles", cancelled);
    } else if (status.domain == PLANB_SEARCH_DOMAIN_MEDIA && status.detail == PLANB_SEARCH_MEDIA_MODEL_MISSING) {
        p.info.speech = {"Missing local model", {}, "The SDK found no compatible cached Whisper model."};
        p.info.message = "No transcript was indexed because the model is missing.";
    } else {
        p.info.speech = {"Transcription unavailable", {}, "Check the approved helper identity and local model."};
        p.info.message = "No transcript was indexed. Check the CLI and model in Settings.";
    }
}

} // namespace planb::app::desktop
