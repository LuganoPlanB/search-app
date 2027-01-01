// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "mmarco.hpp"

#include <chrono>
#include <cmath>
#include <fstream>
#include <future>
#include <iostream>
#include <numeric>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

namespace {

using namespace planb::llm;

constexpr size_t candidates_per_query = 4;

struct Case {
    std::string language;
    std::string query;
    std::vector<std::string> passages;
    size_t relevant = candidates_per_query;

    [[nodiscard]] std::array<std::string_view, candidates_per_query> candidates() const {
        return {passages.at(0), passages.at(1), passages.at(2), passages.at(3)};
    }
};

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

std::vector<Case> read_cases(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::vector<Case> tests;
    for (std::string line; std::getline(input, line);) {
        if (line.ends_with('\r'))
            line.pop_back();
        require(line.size() >= 6 && line[2] == '\t' && line[4] == '\t', "Malformed mMARCO pair fixture.");
        const auto language = line.substr(0, 2);
        const auto content = line.substr(5);
        if (line[3] == 'q') {
            tests.push_back({language, content, {}, candidates_per_query});
        } else {
            require(!tests.empty() && tests.back().language == language, "Passage has no matching query.");
            auto& current = tests.back();
            if (line[3] == '1') {
                require(current.relevant == candidates_per_query, "Expected one relevant passage per query.");
                current.relevant = current.passages.size();
            } else {
                require(line[3] == '0', "Unexpected relevance label.");
            }
            current.passages.push_back(content);
        }
    }
    require(tests.size() == 4, "Missing language fixture.");
    for (const auto& test : tests)
        require(test.passages.size() == candidates_per_query && test.relevant < test.passages.size(),
                "Invalid candidate or relevant passage count.");
    return tests;
}

std::array<size_t, candidates_per_query> ranking(std::span<const float> scores) {
    std::array<size_t, candidates_per_query> result{};
    std::iota(result.begin(), result.end(), size_t{0});
    std::ranges::stable_sort(result, std::greater<>{}, [&](size_t i) { return scores[i]; });
    return result;
}

std::array<float, candidates_per_query> read_logits(std::istream& input) {
    std::array<float, candidates_per_query> result{};
    for (auto& value : result)
        require(static_cast<bool>(input >> value) && std::isfinite(value), "Missing or invalid golden logit.");
    return result;
}

void compare(const Reranker& scorer, const std::filesystem::path& fixtures) {
    const auto tests = read_cases(fixtures / "mmarco-pairs.tsv");
    const auto profile = std::string("mmarco-int8-ort-") + scorer.info().runtime_version;
    std::ifstream int8(fixtures / (profile + ".txt"));
    std::ifstream int8_no_avx(fixtures / (profile + "-no-avx.txt"));
    std::ifstream legacy_int8(fixtures / "mmarco-int8.txt");
    std::ifstream legacy_int8_no_avx(fixtures / "mmarco-int8-no-avx.txt");
    std::ifstream fp32(fixtures / "mmarco-fp32.txt");
    double before_mrr = 0;
    double after_mrr = 0;
    double reference_mrr = 0;
    double int8_delta = 0;
    double int8_no_avx_delta = 0;
    double fp32_delta = 0;
    double legacy_int8_delta = 0;
    double legacy_int8_no_avx_delta = 0;
    size_t first_hits = 0;
    size_t order_matches = 0;
    for (const auto& test : tests) {
        const auto scores = scorer.score(test.query, test.candidates());
        const auto int8_scores = read_logits(int8);
        const auto int8_no_avx_scores = read_logits(int8_no_avx);
        const auto legacy_int8_scores = read_logits(legacy_int8);
        const auto legacy_int8_no_avx_scores = read_logits(legacy_int8_no_avx);
        const auto fp32_scores = read_logits(fp32);
        const auto order = ranking(scores);
        const auto reference_order = ranking(fp32_scores);
        const auto reciprocal_rank = [&](const auto& sorted) {
            return 1.0 / (std::ranges::find(sorted, test.relevant) - sorted.begin() + 1);
        };
        require(order == ranking(int8_scores) && order == ranking(int8_no_avx_scores),
                "INT8 candidate ordering differs from its runtime reference.");
        require(order == ranking(legacy_int8_scores) && order == ranking(legacy_int8_no_avx_scores),
                "INT8 candidate ordering differs from a legacy reference.");
        for (size_t i = 0; i < scores.size(); ++i) {
            int8_delta = std::max(int8_delta, std::abs(static_cast<double>(scores[i]) - int8_scores[i]));
            int8_no_avx_delta = std::max(int8_no_avx_delta,
                std::abs(static_cast<double>(scores[i]) - int8_no_avx_scores[i]));
            fp32_delta = std::max(fp32_delta, std::abs(static_cast<double>(scores[i]) - fp32_scores[i]));
            legacy_int8_delta = std::max(legacy_int8_delta,
                std::abs(static_cast<double>(scores[i]) - legacy_int8_scores[i]));
            legacy_int8_no_avx_delta = std::max(legacy_int8_no_avx_delta,
                std::abs(static_cast<double>(scores[i]) - legacy_int8_no_avx_scores[i]));
        }
        first_hits += order.front() == test.relevant;
        order_matches += order == reference_order;
        before_mrr += 1.0 / static_cast<double>(test.relevant + 1);
        after_mrr += reciprocal_rank(order);
        reference_mrr += reciprocal_rank(reference_order);
        std::cout << "Language " << test.language << ", top candidate " << order.front() + 1
                  << ", relevant candidate " << test.relevant + 1 << '\n';
    }
    std::string extra;
    require(!(int8 >> extra) && int8.eof() && !(int8_no_avx >> extra) && int8_no_avx.eof() &&
            !(legacy_int8 >> extra) && legacy_int8.eof() &&
            !(legacy_int8_no_avx >> extra) && legacy_int8_no_avx.eof() &&
            !(fp32 >> extra) && fp32.eof(), "Unexpected golden rows.");
    const auto count = static_cast<double>(tests.size());
    std::cout << "Legacy INT8 max logit delta native " << legacy_int8_delta
              << ", no-AVX " << legacy_int8_no_avx_delta << '\n';
    std::cout << "Max logit delta versus native INT8 " << int8_delta << ", no-AVX INT8 " << int8_no_avx_delta
              << ", versus FP32 " << fp32_delta
              << "; FP32 full ordering agreement " << order_matches << '/' << tests.size() << '\n'
              << "Recall@1 " << first_hits << '/' << tests.size() << "; input MRR@4 " << before_mrr / count
              << ", INT8 MRR@4 " << after_mrr / count << ", FP32 MRR@4 " << reference_mrr / count << '\n';
    require(std::min(int8_delta, int8_no_avx_delta) <= 0.12 && fp32_delta <= 0.85,
            "Pair logits exceeded the reference tolerance for the tested CPU profiles.");
    require(order_matches == tests.size() && after_mrr == reference_mrr && after_mrr > before_mrr,
            "Ranking quality diverged from the fixed FP32 evaluation.");
}

void token_windows(const std::filesystem::path& model) {
    const auto& file = reranking_manifest().files[1];
    const detail::XlmRTokenizer tokenizer(model / file.name, file, {});
    const std::string world = "world";
    const std::array passages{planb_llm_utf8{world.data(), world.size()}, planb_llm_utf8{nullptr, 0}};
    const auto batch = detail::mmarco_batch(tokenizer, "hello", passages, {});
    const std::vector<int64_t> expected{0, 33600, 31, 2, 2, 8999, 2, 0, 33600, 31, 2, 2, 2, 1};
    require(batch.shape == std::array<int64_t, 2>{2, 7} && batch.ids == expected && batch.mask.back() == 0 &&
            std::count(batch.mask.begin(), batch.mask.end(), 1) == 13 && batch.types.empty(), "Wrong pair packing.");

    std::string repeated;
    for (int i = 0; i < 700; ++i)
        repeated += "hello world ";
    const std::array long_passages{planb_llm_utf8{repeated.data(), repeated.size()}};
    const auto long_pair = detail::mmarco_batch(tokenizer, repeated, long_passages, {});
    require(long_pair.shape == std::array<int64_t, 2>{1, 512} && long_pair.ids[0] == 0 &&
            long_pair.ids[128] > 3 && long_pair.ids[129] == 2 && long_pair.ids[130] == 2 &&
            long_pair.ids[131] > 3 && long_pair.ids[511] == 2 &&
            std::ranges::all_of(long_pair.mask, [](int64_t value) { return value == 1; }),
            "Pair truncation lost query, passage, separator or end token.");
    const auto empty_pair = detail::mmarco_batch(tokenizer, {}, std::span(passages).last(1), {});
    require(empty_pair.ids == std::vector<int64_t>{0, 2, 2, 2}, "Wrong empty pair.");
}

void validate(const Reranker& scorer) {
    const std::array<std::string_view, 2> passages{"Gare centrale", "Saumon frais"};
    constexpr std::string_view query = "Où est la gare ?";
    const auto first = scorer.score(query, passages);
    require(first.size() == passages.size() && std::ranges::all_of(first, [](float logit) { return std::isfinite(logit); }),
            "Missing or invalid logits.");
    require(first == scorer.score(query, passages), "Repeated scoring changed the warm result.");

    const auto expect = [&](planb_llm_status expected, std::string_view text, std::span<const std::string_view> candidates,
                            std::stop_token stop = {}) {
        try {
            (void)scorer.score(text, candidates, stop);
        } catch (const InferenceError& error) {
            require(error.status() == expected, "Wrong reranker diagnostic.");
            return;
        }
        throw std::runtime_error("Invalid or cancelled reranker call unexpectedly succeeded.");
    };
    expect(PLANB_LLM_INVALID_ARGUMENT, query, {});
    expect(PLANB_LLM_INVALID_ARGUMENT, query, std::array<std::string_view, PLANB_LLM_MAX_BATCH + 1>{});
    expect(PLANB_LLM_INVALID_ARGUMENT, "\xc0\xaf", passages);
    expect(PLANB_LLM_INVALID_ARGUMENT, query, std::array{std::string_view("a\0b", 3)});
    expect(PLANB_LLM_INVALID_ARGUMENT, std::string(PLANB_LLM_MAX_TEXT_BYTES + 1, 'a'), passages);

    std::stop_source stop;
    std::string long_text;
    for (int i = 0; i < 700; ++i)
        long_text += "gare centrale ";
    std::array<std::string_view, PLANB_LLM_MAX_BATCH> busy{};
    busy.fill(long_text);
    std::promise<void> dispatched;
    std::promise<planb_llm_status> status;
    auto ready = dispatched.get_future();
    auto outcome = status.get_future();
    std::jthread worker([&] {
        dispatched.set_value();
        try {
            (void)scorer.score(query, busy, stop.get_token());
            status.set_value(PLANB_LLM_OK);
        } catch (const InferenceError& error) {
            status.set_value(error.status());
        } catch (...) {
            status.set_exception(std::current_exception());
        }
    });
    require(ready.wait_for(std::chrono::seconds(3)) == std::future_status::ready, "Worker did not start.");
    stop.request_stop();
    require(outcome.wait_for(std::chrono::seconds(30)) == std::future_status::ready &&
            outcome.get() == PLANB_LLM_CANCELLED, "Concurrent cancellation failed to settle.");
    worker.join();
    require(first == scorer.score(query, passages), "Cancelled call affected the warm session.");
}

uint64_t peak_rss_bytes() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS usage{};
    require(K32GetProcessMemoryInfo(GetCurrentProcess(), &usage, sizeof(usage)) != 0, "Peak memory unavailable.");
    return usage.PeakWorkingSetSize;
#else
    struct rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "Peak memory unavailable.");
    return static_cast<uint64_t>(usage.ru_maxrss) * 1024;
#endif
}

void benchmark(const Reranker& scorer, const std::filesystem::path& fixtures) {
    constexpr size_t repetitions = 40;
    const auto tests = read_cases(fixtures / "mmarco-pairs.tsv");
    for (const auto& test : tests)
        (void)scorer.score(test.query, test.candidates());

    std::vector<double> milliseconds;
    for (size_t i = 0; i < repetitions; ++i) {
        const auto& test = tests[i % tests.size()];
        const auto start = std::chrono::steady_clock::now();
        const auto logits = scorer.score(test.query, test.candidates());
        const auto end = std::chrono::steady_clock::now();
        require(logits.size() == candidates_per_query, "Benchmark did not score every candidate.");
        milliseconds.push_back(std::chrono::duration<double, std::milli>(end - start).count());
    }
    std::ranges::sort(milliseconds);
    const double p50 = milliseconds[19];
    const double p95 = milliseconds[37];
    const auto peak = peak_rss_bytes();
    require(p50 > 0 && p95 >= p50 && peak > 0, "Benchmark observations are invalid.");
    std::cout << "Warm batches " << repetitions << ", candidates per batch " << candidates_per_query
              << ", p50 ms " << p50 << ", p95 ms " << p95 << ", peak RSS bytes " << peak << '\n';
    std::cout << "Model " << scorer.info().model_revision << ' ' << scorer.info().signature << '\n';
}

int run(int argc, const std::filesystem::path* args) {
    require(argc == 5, "Expected case, runtime, model and fixture directory.");
    const auto& test = args[1];
    const auto& runtime = args[2];
    const auto& model = args[3];
    const auto& fixtures = args[4];
    if (test == "tokens") {
        token_windows(model);
        return 0;
    }
    const Reranker scorer(runtime, model);
    const auto info = scorer.info();
    const auto& manifest = reranking_manifest();
    const std::string_view signature(info.signature);
    require(std::string_view(info.provider) == "CPUExecutionProvider" &&
            std::string_view(info.runtime_version) == "1.32.0" && info.model_revision == manifest.revision &&
            signature.find(manifest.files[0].sha256) != signature.npos &&
            signature.find(manifest.files[1].sha256) != signature.npos &&
            signature.ends_with("preprocessing=mmarco-xlm-r-pair-v1;output=f32[batch,1];semantics=descending-logits") &&
            info.max_tokens == 512 && info.dimensions == 1, "Wrong mMARCO provider or signature.");
    if (test == "compare")
        compare(scorer, fixtures);
    else if (test == "validation")
        validate(scorer);
    else if (test == "benchmark")
        benchmark(scorer, fixtures);
    else
        throw std::runtime_error("Unknown mMARCO test case.");
    return 0;
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        std::vector<std::filesystem::path> paths(argv, argv + argc);
        return run(argc, paths.data());
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
