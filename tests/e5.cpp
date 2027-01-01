// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "e5.hpp"

#include <cmath>
#include <fstream>
#include <iostream>
#include <numeric>
#include <sstream>

namespace {

using namespace planb::llm;

struct Case {
    planb_llm_text_role role;
    std::string label;
    std::string text;
};

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

std::vector<Case> read_cases(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    require(stream.good(), "Could not open text fixtures.");
    std::vector<Case> result;
    std::string line;
    while (std::getline(stream, line)) {
        if (line.ends_with('\r'))
            line.pop_back();
        const auto label_end = line.find('\t', 2);
        require(line.size() >= 3 && line[1] == '\t' && (line[0] == 'q' || line[0] == 'p'), "Invalid fixture row.");
        Case row{line[0] == 'q' ? PLANB_LLM_QUERY : PLANB_LLM_PASSAGE,
                 line.substr(2, label_end == line.npos ? line.npos : label_end - 2),
                 label_end == line.npos ? std::string{} : line.substr(label_end + 1)};
        if (row.label == "long") {
            const auto term = row.text;
            for (int i = 1; i < 700; ++i)
                row.text.append(" ").append(term);
        }
        result.push_back(std::move(row));
    }
    return result;
}

std::vector<EmbeddingInput> inputs(std::span<const Case> cases) {
    std::vector<EmbeddingInput> result;
    for (const auto& test : cases)
        result.push_back({test.text, test.role});
    return result;
}

double cosine(const Embedding& left, const Embedding& right) {
    return std::inner_product(left.begin(), left.end(), right.begin(), 0.0);
}

void tokenizer_fixture(const std::filesystem::path& model, const std::filesystem::path& fixtures) {
    const auto& file = embedding_manifest(PLANB_LLM_E5_INT8).files[1];
    const detail::E5Tokenizer tokenizer(model / file.name, file, {});
    const auto cases = read_cases(fixtures / "e5-text.tsv");
    require(cases.size() == 6, "Wrong token fixture count.");
    std::vector<planb_llm_text> text;
    for (const auto& test : cases)
        text.push_back({test.text.data(), test.text.size(), test.role});
    const auto batch = tokenizer.batch(text, {});
    require(batch.shape == std::array<int64_t, 2>{6, 512}, "Incorrect truncation or padding shape.");

    std::ifstream golden(fixtures / "e5-tokens.txt");
    std::string line;
    const auto width = static_cast<size_t>(batch.shape[1]);
    for (size_t row = 0; row < cases.size(); ++row) {
        require(static_cast<bool>(std::getline(golden, line)), "Incomplete golden token fixture.");
        std::istringstream input(line);
        std::vector<int64_t> expected;
        for (int64_t token; input >> token;)
            expected.push_back(token);
        require(!expected.empty() && expected.size() <= width && input.eof(), "Malformed golden token fixture.");
        for (size_t col = 0; col < width; ++col) {
            const auto cell = row * width + col;
            const bool active = col < expected.size();
            require(batch.ids[cell] == (active ? expected[col] : 1), "Golden token mismatch.");
            require(batch.mask[cell] == static_cast<int64_t>(active), "Golden attention mask mismatch.");
            require(batch.types[cell] == 0, "Nonzero E5 token-type ID.");
        }
    }
    require(!(golden >> line), "Unexpected golden token fixture rows.");
}

void vector_fixture(const Embedder& encoder, const std::filesystem::path& fixtures, bool int8) {
    const auto cases = read_cases(fixtures / "e5-text.tsv");
    require(cases.size() == 6, "Wrong vector fixture count.");
    const auto rows = inputs(cases);
    const auto vectors = encoder.embed(rows);
    const auto compare_reference = [&](const std::filesystem::path& path) {
        std::ifstream golden(path);
        double min_cos = 1.0;
        double max_delta = 0.0;
        for (const auto& vector : vectors) {
            Embedding expected{};
            for (auto& value : expected)
                require(static_cast<bool>(golden >> value) && std::isfinite(value), "Missing or invalid golden vector fixture.");
            min_cos = std::min(min_cos, cosine(vector, expected));
            for (size_t d = 0; d < expected.size(); ++d)
                max_delta = std::max(max_delta, std::abs(static_cast<double>(vector[d]) - expected[d]));
        }
        float extra;
        require(!(golden >> extra) && golden.eof(), "Unexpected golden vector fixture values.");
        return std::pair{min_cos, max_delta};
    };
    for (const auto& vector : vectors) {
        require(std::ranges::all_of(vector, [](float value) { return std::isfinite(value); }),
                "Vector contains a nonfinite value.");
        require(std::abs(cosine(vector, vector) - 1.0) < 1e-5, "Vector is not normalized.");
    }
    const auto profile = std::string("e5-int8-ort-") + encoder.info().runtime_version + ".txt";
    const auto [min_cos, max_delta] = compare_reference(fixtures / (int8 ? profile : "e5-fp32.txt"));
    if (int8) {
        const auto [legacy_cos, legacy_delta] = compare_reference(fixtures / "e5-int8.txt");
        std::cout << "Legacy INT8 reference min cosine " << legacy_cos
                  << ", max element delta " << legacy_delta << '\n';
    }
    const auto single = encoder.embed(std::span(rows).first(1));
    const auto padding_cos = cosine(vectors.front(), single.front());
    std::cout << "Vector min cosine " << min_cos << ", max element delta " << max_delta
              << ", padding cosine " << padding_cos << '\n';
    require(min_cos >= (int8 ? 0.99 : 0.99999), "Golden vectors diverge from reference.");
    require(max_delta <= (int8 ? 0.035 : 0.0001), "Golden vector element tolerance exceeded.");
    require(padding_cos >= (int8 ? 0.98 : 0.99999), "Padding changed the embedding beyond tolerance.");
}

void retrieval_fixture(const Embedder& encoder, const std::filesystem::path& fixtures) {
    const auto cases = read_cases(fixtures / "e5-retrieval.tsv");
    const auto split = std::ranges::find(cases, PLANB_LLM_QUERY, &Case::role);
    const std::span passages(cases.begin(), split);
    const std::span queries(split, cases.end());
    require(passages.size() == 8 && queries.size() == 12, "Wrong retrieval fixture count.");
    const auto documents = encoder.embed(inputs(passages));
    const auto searches = encoder.embed(inputs(queries));
    std::ifstream reference(fixtures / "e5-retrieval-fp32.txt");
    size_t matches = 0;
    size_t correct = 0;
    size_t reference_correct = 0;
    double max_delta = 0.0;
    for (size_t query = 0; query < searches.size(); ++query) {
        std::vector<double> scores;
        std::vector<double> expected;
        for (const auto& passage : documents) {
            scores.push_back(cosine(searches[query], passage));
            double value = 0.0;
            require(static_cast<bool>(reference >> value), "Incomplete FP32 retrieval reference.");
            expected.push_back(value);
            max_delta = std::max(max_delta, std::abs(scores.back() - value));
        }
        const auto top = static_cast<size_t>(std::ranges::max_element(scores) - scores.begin());
        const auto ref_top = static_cast<size_t>(std::ranges::max_element(expected) - expected.begin());
        matches += top == ref_top;
        correct += passages[top].label == queries[query].label;
        reference_correct += passages[ref_top].label == queries[query].label;
    }
    double extra;
    require(!(reference >> extra) && reference.eof(), "Unexpected FP32 retrieval reference values.");
    std::cout << "INT8 recall@1 " << correct << '/' << searches.size() << ", FP32 recall@1 "
              << reference_correct << '/' << searches.size() << ", agreement " << matches << '/'
              << searches.size() << ", max score delta " << max_delta << '\n';
    require(correct >= 11 && correct + 1 >= reference_correct && matches >= 11 && max_delta <= 0.06,
            "INT8 retrieval quality regressed against the FP32 reference.");
}

void smoke(const Embedder& encoder) {
    const std::array query{EmbeddingInput{"Gare centrale", PLANB_LLM_QUERY}};
    const auto vector = encoder.embed(query);
    require(std::abs(cosine(vector.front(), vector.front()) - 1.0) < 1e-5, "Invalid smoke-test vector.");
    std::stop_source stop;
    stop.request_stop();
    try {
        (void)encoder.embed(query, stop.get_token());
        throw std::runtime_error("Cancelled request unexpectedly succeeded.");
    } catch (const InferenceError& error) {
        require(error.status() == PLANB_LLM_CANCELLED, "Wrong cancellation diagnostic.");
    }
    for (const auto& invalid : {std::string("\xc0\xaf"), std::string("A\0B", 3),
                               std::string(PLANB_LLM_MAX_TEXT_BYTES + 1, 'a')}) {
        try {
            (void)encoder.embed(std::array{EmbeddingInput{invalid, PLANB_LLM_QUERY}});
            throw std::runtime_error("Malformed request unexpectedly succeeded.");
        } catch (const InferenceError& error) {
            require(error.status() == PLANB_LLM_INVALID_ARGUMENT, "Wrong input-validation diagnostic.");
        }
    }
    (void)encoder.embed(query);
}

int run(int argc, const std::filesystem::path* args) {
    require(argc == 6, "Expected case, variant, runtime, model and fixtures arguments.");
    const auto& test = args[1];
    const auto& runtime = args[3];
    const auto& model = args[4];
    const auto& fixtures = args[5];
    if (test == "tokenizer") {
        tokenizer_fixture(model, fixtures);
        return 0;
    }
    const bool int8 = args[2] == "int8";
    const auto variant = int8 ? PLANB_LLM_E5_INT8 : PLANB_LLM_E5_FP32;
    if (test == "unsupported") {
        try {
            const Embedder encoder(variant, runtime, model);
        } catch (const InferenceError& error) {
            require(error.status() == PLANB_LLM_PROVIDER_UNAVAILABLE, "Wrong unsupported-CPU diagnostic.");
            return 0;
        }
        throw std::runtime_error("Unsupported CPU was accepted.");
    }
    const Embedder encoder(variant, runtime, model);
    const auto info = encoder.info();
    const auto& manifest = embedding_manifest(variant);
    const std::string_view signature(info.signature);
    require(std::string_view(info.provider) == "CPUExecutionProvider" &&
            std::string_view(info.runtime_version) == "1.32.0" && info.model_revision == manifest.revision &&
            info.max_tokens == 512 && info.dimensions == 384 &&
            signature.find(manifest.files[0].sha256) != signature.npos &&
            signature.find(manifest.files[1].sha256) != signature.npos &&
            signature.find("preprocessing=e5-xlm-r-v1;output=f32[batch,384]") != signature.npos,
            "Wrong provider or vector compatibility signature.");
    if (test == "vectors")
        vector_fixture(encoder, fixtures, int8);
    else if (test == "retrieval")
        retrieval_fixture(encoder, fixtures);
    else if (test == "smoke")
        smoke(encoder);
    else
        throw std::runtime_error("Unknown E5 test case.");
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
