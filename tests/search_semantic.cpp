// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/semantic.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#else
#include <sys/resource.h>
#endif

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)

namespace {
namespace fs = std::filesystem;
using Index = std::unique_ptr<planb_search_semantic, decltype(&planb_search_semantic_release)>;
using Results = std::unique_ptr<planb_search_semantic_results, decltype(&planb_search_semantic_results_release)>;
using Vector = std::array<float, PLANB_LLM_EMBEDDING_DIMENSIONS>;
using namespace std::chrono_literals;

std::string bytes(std::u8string_view text) { return {text.begin(), text.end()}; }
std::string utf8(const fs::path &path) { return bytes(path.u8string()); }
fs::path utf8_path(const std::string &text) { return fs::path(std::u8string(text.begin(), text.end())); }
planb_search_utf8_view view(const std::string &text) { return {text.data(), text.size()}; }
std::string_view text(planb_search_utf8_view value) { return {value.data, value.bytes}; }

struct Workspace {
    fs::path directory;
    Workspace() {
        const auto id = std::chrono::steady_clock::now().time_since_epoch().count();
        directory = fs::temp_directory_path() / ("planb-semantic-" + std::to_string(id));
        CHECK(fs::create_directory(directory));
        CHECK(fs::create_directory(directory / "source"));
    }
    ~Workspace() {
        std::error_code ignored;
        fs::remove_all(directory, ignored);
    }
};

struct Corpus {
    explicit Corpus(const fs::path &root) {
        for (size_t i = 0; i < passages.size(); ++i) {
            const auto path = root / ("file" + std::to_string(i) + ".txt");
            paths[i] = utf8(path);
            std::ofstream(path, std::ios::binary) << passages[i];
        }
    }
    std::array<std::string, 5> passages{
        bytes(u8"Les casiers à bagages sont au sous-sol de la gare centrale."),
        bytes(u8"Die Regenjacke sollte mit kaltem Wasser von Hand gewaschen werden."),
        bytes(u8"Il pane a lievitazione naturale deve riposare dieci ore prima della cottura."),
        "A total solar eclipse happens when the Moon obscures the whole Sun.",
        "Ski helmets should fit snugly and cover the back of the head."};
    std::array<std::string, 5> paths;
    std::string member = "zip:3";
    std::string revision = "initial";

    [[nodiscard]] std::vector<planb_search_semantic_document> input(bool omit_text = false) const {
        std::vector<planb_search_semantic_document> docs;
        for (size_t i = 0; i < paths.size(); ++i)
            docs.push_back({{view(paths[i]), i == 0 ? view(member) : planb_search_utf8_view{}, view(revision)},
                omit_text ? planb_search_utf8_view{} : view(passages[i])});
        return docs;
    }
};

struct Access {
    static int check(void *context, const planb_search_semantic_source *source) {
        const auto &self = *static_cast<const Access *>(context);
        const auto path = text(source->path);
        return path.starts_with(self.root) && (!self.deny_first.load() || !path.ends_with("file0.txt"));
    }
    std::string root;
    std::atomic<bool> deny_first{false};
};

Index open(const fs::path &directory, Access &access, const planb_search_semantic_model &model, uint64_t quota) {
    const auto path = utf8(directory);
    const planb_search_semantic_options options{sizeof(options), 0, path.c_str(), quota, &Access::check, &access, &model};
    planb_search_semantic *raw = nullptr;
    const auto result = planb_search_semantic_open(&options, nullptr, &raw);
    if (result.code != PLANB_SEARCH_OK)
        std::cerr << "open code=" << result.code << " domain=" << result.domain << " detail=" << result.detail << '\n';
    CHECK(result.code == PLANB_SEARCH_OK && raw);
    return Index(raw, planb_search_semantic_release);
}

planb_search_semantic_refresh_info refresh(const Index &index, const std::vector<planb_search_semantic_document> &docs,
    const planb_search_semantic_model *model = nullptr) {
    planb_search_semantic_refresh_info info{sizeof(info)};
    CHECK(planb_search_semantic_refresh(index.get(), docs.data(), docs.size(), model, nullptr, nullptr,
        nullptr, &info).code == PLANB_SEARCH_OK);
    return info;
}

Results search(const Index &index, const std::string &query, uint32_t limit) {
    planb_search_semantic_results *raw = nullptr;
    CHECK(planb_search_semantic_query(index.get(), view(query), limit, nullptr, &raw).code == PLANB_SEARCH_OK && raw);
    return Results(raw, planb_search_semantic_results_release);
}

planb_search_semantic_hit hit(const Results &results, size_t position) {
    planb_search_semantic_hit row{sizeof(row)};
    CHECK(planb_search_semantic_results_hit(results.get(), position, &row).code == PLANB_SEARCH_OK);
    return row;
}

void compare_flat(const Corpus &corpus, const Index &index, const planb_search_semantic_model &model,
    const std::string &query) {
    planb_llm_embedder *raw = nullptr;
    CHECK(planb_llm_embedder_open(model.variant, model.runtime_path, model.model_directory, nullptr, &raw) == PLANB_LLM_OK);
    const std::unique_ptr<planb_llm_embedder, decltype(&planb_llm_embedder_destroy)> embedder(raw, planb_llm_embedder_destroy);
    const planb_llm_text q{query.data(), query.size(), PLANB_LLM_QUERY};
    Vector query_vector;
    CHECK(planb_llm_embed(embedder.get(), &q, 1, nullptr, query_vector.data(), query_vector.size()) == PLANB_LLM_OK);
    std::vector<std::pair<double, size_t>> brute;
    for (size_t i = 0; i < corpus.passages.size(); ++i) {
        const auto &text = corpus.passages[i];
        const planb_llm_text p{text.data(), text.size(), PLANB_LLM_PASSAGE};
        Vector vector;
        CHECK(planb_llm_embed(embedder.get(), &p, 1, nullptr, vector.data(), vector.size()) == PLANB_LLM_OK);
        double cosine = 0, a = 0, b = 0;
        for (size_t j = 0; j < query_vector.size(); ++j) {
            cosine += static_cast<double>(query_vector[j]) * vector[j];
            a += static_cast<double>(query_vector[j]) * query_vector[j];
            b += static_cast<double>(vector[j]) * vector[j];
        }
        brute.emplace_back(cosine / std::sqrt(a * b), i);
    }
    std::sort(brute.begin(), brute.end(), std::greater<>());
    const auto results = search(index, query, 3);
    CHECK(planb_search_semantic_results_count(results.get()) == 3);
    CHECK(brute.front().second == 0);
    size_t matches = 0;
    for (size_t i = 0; i < 3; ++i) {
        const auto row = hit(results, i);
        CHECK(text(row.source.path) == corpus.paths[brute[i].second]);
        CHECK(std::abs(row.similarity - brute[i].first) < 0.00001);
        CHECK(text(row.passage) == corpus.passages[brute[i].second] && row.start_byte == 0);
        ++matches;
    }
    CHECK(text(hit(results, 0).source.member) == corpus.member);
    std::cout << "independent exact top-3 " << matches << "/3; no-keyword paraphrase rank 1\n";
}

void reject_unsafe_directory(const fs::path &directory, Access &access, const planb_search_semantic_model &model) {
    CHECK(fs::create_directory(directory));
#ifdef _WIN32
    PSECURITY_DESCRIPTOR raw = nullptr;
    CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:P(A;OICI;FA;;;WD)", SDDL_REVISION_1, &raw, nullptr));
    const std::unique_ptr<void, decltype(&LocalFree)> descriptor(raw, LocalFree);
    BOOL present = FALSE, defaulted = FALSE;
    PACL acl = nullptr;
    CHECK(GetSecurityDescriptorDacl(raw, &present, &acl, &defaulted) && present && acl);
    auto native = directory.native();
    CHECK(SetNamedSecurityInfoW(native.data(), SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, acl, nullptr) == ERROR_SUCCESS);
#else
    fs::permissions(directory, fs::perms::owner_all | fs::perms::group_read | fs::perms::others_read);
#endif
    std::ofstream(directory / "passages.v1") << "sentinel";
    const auto path = utf8(directory);
    const planb_search_semantic_options options{sizeof(options), 0, path.c_str(), 1048576,
        &Access::check, &access, &model};
    planb_search_semantic *raw_index = nullptr;
    CHECK(planb_search_semantic_open(&options, nullptr, &raw_index).code == PLANB_SEARCH_ACCESS_DENIED && !raw_index);
    CHECK(planb_search_semantic_purge_directory(path.c_str()).code == PLANB_SEARCH_ACCESS_DENIED);
    CHECK(fs::file_size(directory / "passages.v1") == 8);
}

void transactions(const char *runtime, const char *int8, const char *fp32) {
    const Workspace workspace;
    Corpus corpus(workspace.directory / "source");
    Access access{utf8(workspace.directory / "source")};
    const auto profile = workspace.directory / "profile";
    const planb_search_semantic_model low{sizeof(low), PLANB_LLM_E5_INT8, runtime, int8};
    const planb_search_semantic_model high{sizeof(high), PLANB_LLM_E5_FP32, runtime, fp32};
    constexpr uint64_t quota = 1048576;
    const std::string query = "Where can I leave my suitcase at the train station?";
    reject_unsafe_directory(workspace.directory / "public profile", access, low);
    auto index = open(profile, access, low, quota);
    const auto profile_path = utf8(profile);
    CHECK(planb_search_semantic_purge_directory(profile_path.c_str()).code == PLANB_SEARCH_BUSY);
    {
        const auto path = utf8(profile);
        const planb_search_semantic_options options{sizeof(options), 0, path.c_str(), quota, &Access::check, &access, &low};
        planb_search_semantic *raw = nullptr;
        CHECK(planb_search_semantic_open(&options, nullptr, &raw).code == PLANB_SEARCH_BUSY && !raw);
    }
    const auto created = refresh(index, corpus.input());
    CHECK(created.documents == 5 && created.passages == 5 && created.embedded_passages == 5 &&
        created.reused_documents == 0 && created.active_bytes == fs::file_size(profile / "passages.v1"));
    const auto reused = refresh(index, corpus.input(true));
    CHECK(reused.documents == 5 && reused.passages == 5 && reused.embedded_passages == 0 && reused.reused_documents == 5);
    compare_flat(corpus, index, low, query);
    std::cout << "snapshot disk bytes " << created.active_bytes << " for five one-vector documents\n";

    {
        const auto snapshot = [&] {
            std::ifstream file(profile / "passages.v1", std::ios::binary);
            CHECK(file.good());
            return std::string(std::istreambuf_iterator<char>(file), {});
        };
        const auto saved = snapshot();
        const auto docs = corpus.input(true);
        const auto reject = [&](const planb_search_semantic_model &model) {
            const planb_search_semantic_options options{sizeof(options), 0, profile_path.c_str(), quota,
                &Access::check, &access, &model};
            planb_search_semantic *raw = nullptr;
            CHECK(planb_search_semantic_open(&options, nullptr, &raw).code == PLANB_SEARCH_INVALID_ARGUMENT && !raw);
            planb_search_semantic_refresh_info info{sizeof(info)};
            CHECK(planb_search_semantic_refresh(index.get(), docs.data(), docs.size(), &model, nullptr, nullptr,
                nullptr, &info).code == PLANB_SEARCH_INVALID_ARGUMENT);
        };
        for (const auto variant : {PLANB_LLM_E5_INT8, PLANB_LLM_E5_FP32}) {
            auto model = variant == PLANB_LLM_E5_INT8 ? low : high;
            for (const auto mode : {PLANB_LLM_ONNX_HARDWARE, PLANB_LLM_ONNX_FORCE_NPU, PLANB_LLM_ONNX_FORCE_GPU,
                                    PLANB_LLM_OPENVINO_NPU, PLANB_LLM_OPENVINO_GPU}) {
                const planb_llm_session_options session{sizeof(session), mode, nullptr, 0, 0};
                model.session = &session;
                reject(model);
            }
        }
        auto model = low;
        const planb_llm_session_options undersized{0, PLANB_LLM_CPU, nullptr, 0, 0};
        model.session = &undersized;
        reject(model);
        model.variant = PLANB_LLM_E5_FP16;
        model.session = nullptr;
        reject(model);
        const planb_llm_session_options cpu{sizeof(cpu), PLANB_LLM_CPU, nullptr, 0, 0};
        model.session = &cpu;
        reject(model);
        CHECK(snapshot() == saved);
        compare_flat(corpus, index, low, query);
        std::cout << "incompatible device requests preserved the CPU generation and query results\n";
    }

    {
        const auto separate = open(workspace.directory / "separate", access, low, quota);
        CHECK(planb_search_semantic_results_count(search(separate, query, 3).get()) == 0);
    }
    {
        const auto absent = utf8(workspace.directory / "absent");
        const auto target = utf8(workspace.directory / "missing-model-profile");
        const planb_search_semantic_model model{sizeof(model), PLANB_LLM_E5_INT8, runtime, absent.c_str()};
        const planb_search_semantic_options options{sizeof(options), 0, target.c_str(), quota, &Access::check, &access, &model};
        planb_search_semantic *raw = nullptr;
        const auto result = planb_search_semantic_open(&options, nullptr, &raw);
        CHECK(result.domain == PLANB_SEARCH_DOMAIN_LLM && result.detail == PLANB_LLM_MODEL_MISSING && !raw);
        CHECK(!fs::exists(workspace.directory / "missing-model-profile"));
    }

    auto prior = search(index, query, 3);
    CHECK(text(hit(prior, 0).source.path) == corpus.paths[0]);
    access.deny_first = true;
    planb_search_semantic_hit denied{sizeof(denied)};
    CHECK(planb_search_semantic_results_hit(prior.get(), 0, &denied).code == PLANB_SEARCH_ACCESS_DENIED);
    CHECK(text(hit(search(index, query, 3), 0).source.path) != corpus.paths[0]);
    access.deny_first = false;

    // A stopped extractor cannot publish a partially built generation.
    auto update = corpus.input(true);
    const std::string revision = "changed";
    update[0].source.revision = view(revision);
    const auto cancel_extract = [](void *, const planb_search_semantic_source *, planb_search_utf8_view *) {
        return planb_search_status{PLANB_SEARCH_CANCELLED, PLANB_SEARCH_DOMAIN_SDK, 0, 0};
    };
    planb_search_semantic_refresh_info info{sizeof(info)};
    CHECK(planb_search_semantic_refresh(index.get(), update.data(), update.size(), nullptr,
        cancel_extract, nullptr, nullptr, &info).code == PLANB_SEARCH_CANCELLED);
    CHECK(text(hit(prior, 0).source.revision) == corpus.revision);

    // Stage leftovers are ignored on reopen, which simulates a stop before rename.
    index.reset();
    std::ofstream(profile / "passages.pending") << "abandoned partial snapshot";
    index = open(profile, access, low, created.active_bytes + 128);
    CHECK(!fs::exists(profile / "passages.pending"));
    CHECK(text(hit(search(index, query, 3), 0).source.path) == corpus.paths[0]);
    update[0].text = view(corpus.passages[0]);
    auto capacity = planb_search_semantic_refresh(index.get(), update.data(), update.size(), nullptr,
        nullptr, nullptr, nullptr, &info);
    CHECK(capacity.code == PLANB_SEARCH_IO_ERROR && capacity.detail == PLANB_SEARCH_SEMANTIC_QUOTA);
    CHECK(fs::file_size(profile / "passages.v1") == created.active_bytes);
    index.reset();
    index = open(profile, access, low, quota);

    // Exercise format-compatible but model-incompatible storage on both native
    // targets, including hosts with only one model fixture installed.
    index.reset();
    {
        std::fstream snapshot(profile / "passages.v1", std::ios::binary | std::ios::in | std::ios::out);
        std::array<char, 6> magic{};
        snapshot.read(magic.data(), magic.size());
        CHECK(std::string_view(magic.data(), magic.size()) == "PBV1\r\n");
        snapshot.seekp(10); // v1 magic and four-byte signature length
        snapshot.put('!');
        snapshot.close();
        CHECK(snapshot);
    }
    index = open(profile, access, low, quota);
    planb_search_semantic_results *wrong_results = nullptr;
    const auto incompatible = planb_search_semantic_query(index.get(), view(query), 3, nullptr, &wrong_results);
    CHECK(incompatible.code == PLANB_SEARCH_UNSUPPORTED &&
        incompatible.detail == PLANB_SEARCH_SEMANTIC_REBUILD_REQUIRED && !wrong_results);
    CHECK(refresh(index, corpus.input()).embedded_passages == 5);

    if (fp32 && *fp32) {
        const auto migrate = refresh(index, corpus.input(), &high);
        CHECK(migrate.reused_documents == 0 && migrate.embedded_passages == 5);
        index.reset();
        index = open(profile, access, low, quota);
        planb_search_semantic_results *raw = nullptr;
        const auto wrong = planb_search_semantic_query(index.get(), view(query), 3, nullptr, &raw);
        CHECK(wrong.code == PLANB_SEARCH_UNSUPPORTED && wrong.detail == PLANB_SEARCH_SEMANTIC_REBUILD_REQUIRED && !raw);
        index.reset();
        index = open(profile, access, high, quota);
        CHECK(text(hit(search(index, query, 3), 0).source.path) == corpus.paths[0]);
        std::cout << "INT8 -> FP32 rebuild and incompatible reopen checked\n";
    }

    // Block a refresh in extraction. Queries use the previous committed state,
    // and a second writer receives BUSY. Always release and join the worker.
    struct Gate {
        std::promise<void> entered;
        std::shared_future<void> release;
        const std::string *content;
    };
    std::promise<void> release;
    Gate gate{{}, release.get_future().share(), &corpus.passages[0]};
    auto entered = gate.entered.get_future();
    const auto wait_extract = [](void *context, const planb_search_semantic_source *, planb_search_utf8_view *text_out) {
        auto &gate = *static_cast<Gate *>(context);
        gate.entered.set_value();
        if (gate.release.wait_for(10s) != std::future_status::ready)
            return planb_search_status{PLANB_SEARCH_TIMED_OUT, PLANB_SEARCH_DOMAIN_SDK, 0, 0};
        *text_out = view(*gate.content);
        return planb_search_status{};
    };
    update[0].text = {};
    auto worker = std::async(std::launch::async, [&] {
        return planb_search_semantic_refresh(index.get(), update.data(), update.size(), nullptr,
            wait_extract, &gate, nullptr, &info);
    });
    bool observed_old = false;
    bool busy = false;
    try {
        if (entered.wait_for(10s) == std::future_status::ready) {
            prior = search(index, query, 3);
            observed_old = text(hit(prior, 0).source.revision) == corpus.revision;
            busy = planb_search_semantic_purge(index.get()).code == PLANB_SEARCH_BUSY;
        }
    } catch (...) {
        release.set_value();
        worker.wait();
        throw;
    }
    release.set_value();
    const auto settled = worker.get();
    CHECK(observed_old && busy && settled.code == PLANB_SEARCH_OK && info.embedded_passages == 1);
    CHECK(planb_search_semantic_results_count(prior.get()) == 0);
    CHECK(text(hit(search(index, query, 3), 0).source.revision) == revision);

    prior = search(index, query, 3);
    fs::remove(utf8_path(corpus.paths[0]));
    CHECK(planb_search_semantic_results_hit(prior.get(), 0, &denied).code == PLANB_SEARCH_ACCESS_DENIED);
    update.erase(update.begin());
    CHECK(refresh(index, update).documents == 4);
    CHECK(planb_search_semantic_results_count(search(index, query, 5).get()) == 4);
    CHECK(planb_search_semantic_purge(index.get()).code == PLANB_SEARCH_OK);
    CHECK(!fs::exists(profile / "passages.v1") && fs::exists(utf8_path(corpus.paths[1])));
    CHECK(planb_search_semantic_results_count(search(index, query, 3).get()) == 0);

    CHECK(refresh(index, corpus.input()).documents == 4);
    index.reset();
    std::ofstream(profile / "passages.v1", std::ios::binary | std::ios::trunc) << "corrupt";
    std::ofstream(profile / "passages.pending") << "abandoned staging";
    planb_search_semantic *raw = nullptr;
    const planb_search_semantic_options options{sizeof(options), 0, profile_path.c_str(), quota,
        &Access::check, &access, &low};
    CHECK(planb_search_semantic_open(&options, nullptr, &raw).code == PLANB_SEARCH_IO_ERROR && !raw);
    CHECK(planb_search_semantic_purge_directory(profile_path.c_str()).code == PLANB_SEARCH_OK);
    CHECK(planb_search_semantic_purge_directory(profile_path.c_str()).code == PLANB_SEARCH_OK);
    CHECK(!fs::exists(profile / "passages.v1") && !fs::exists(profile / "passages.pending"));
    CHECK(fs::exists(utf8_path(corpus.paths[1])));
    CHECK(planb_search_semantic_purge_directory(utf8(workspace.directory / "absent").c_str()).code == PLANB_SEARCH_OK);
    CHECK(!fs::exists(workspace.directory / "absent"));
    std::cout << "unsafe ACL refused and closed profile purged without a model\n";
}

void offsets(const char *runtime, const char *int8) {
    const Workspace workspace;
    Access access{utf8(workspace.directory / "source")};
    const planb_search_semantic_model model{sizeof(model), PLANB_LLM_E5_INT8, runtime, int8};
    const auto index = open(workspace.directory / "profile", access, model, 1048576);
    const auto file = workspace.directory / "source" / "multilingual.txt";
    const auto path = utf8(file);
    std::string input(479, 'n');
    input += bytes(u8"働き蜂は、巣に花の蜜を集めます。 ");
    for (size_t i = 0; i < 72; ++i)
        input += bytes(u8"蜜蜂が花粉を集める。 ");
    std::ofstream(file, std::ios::binary) << input;
    const std::string revision = "one";
    const auto indexed = refresh(index, {{{view(path), {}, view(revision)}, view(input)}});
    CHECK(indexed.documents == 1 && indexed.passages > 2);
    const auto results = search(index, bytes(u8"花粉を運ぶ昆虫"), PLANB_SEARCH_SEMANTIC_RESULT_MAX);
    CHECK(planb_search_semantic_results_count(results.get()) == indexed.passages);
    uint64_t max_end = 0;
    for (size_t p = 0; p < indexed.passages; ++p) {
        const auto row = hit(results, p);
        CHECK(input.substr(static_cast<size_t>(row.start_byte), row.passage.bytes) == text(row.passage));
        CHECK((static_cast<unsigned char>(input[static_cast<size_t>(row.start_byte)]) & 0xc0) != 0x80);
        max_end = std::max(max_end, row.start_byte + row.passage.bytes);
    }
    CHECK(max_end == input.size());
    std::cout << "UTF-8 passage and offset agreement " << indexed.passages << "/" << indexed.passages << '\n';
}

} // namespace

int main(int argc, char **argv) {
    try {
        CHECK(argc >= 4);
        if (std::string_view(argv[1]) == "transactions")
            transactions(argv[2], argv[3], argc > 4 ? argv[4] : nullptr);
        else
            offsets(argv[2], argv[3]);
#ifndef _WIN32
        struct rusage usage{};
        if (getrusage(RUSAGE_SELF, &usage) == 0)
            std::cout << "peak RSS KiB " << usage.ru_maxrss << '\n';
#endif
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
