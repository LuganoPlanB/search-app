// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/semantic.h>

#include "content.hpp"
#include "llm_internal.hpp"
#include "semantic_query.hpp"
#include "semantic_storage.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <fstream>
#include <limits>
#include <numeric>
#include <queue>
#include <tuple>

namespace planb::semantic {
namespace fs = std::filesystem;
using content::status;
using Vector = std::array<float, PLANB_LLM_EMBEDDING_DIMENSIONS>;
using Embedder = std::shared_ptr<planb_llm_embedder>;

constexpr std::string_view format = "PBV1\r\n";
constexpr std::string_view chunk_version = ";chunk=utf8-480-64-v1";
constexpr size_t chunk_bytes = 480;
constexpr size_t overlap_bytes = 64;
constexpr size_t max_field = 32768;
constexpr size_t max_documents = 100000;
constexpr uint64_t max_quota = 512 * 1024 * 1024;
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);

struct Failure {
    planb_search_status value;
};

[[noreturn]] void fail(planb_search_code code, int32_t detail = 0) {
    throw Failure{status(code, PLANB_SEARCH_DOMAIN_SDK, detail)};
}

template<typename Operation>
planb_search_status boundary(Operation run) noexcept {
    return content::boundary([&] {
        try {
            run();
            return status(PLANB_SEARCH_OK);
        } catch (const Failure &error) {
            return error.value;
        } catch (planb_search_code code) {
            return status(code);
        }
    });
}

void check_llm(planb_llm_status result) {
    if (result == PLANB_LLM_OK)
        return;
    const auto code = result == PLANB_LLM_CANCELLED ? PLANB_SEARCH_CANCELLED :
        result == PLANB_LLM_INVALID_ARGUMENT ? PLANB_SEARCH_INVALID_ARGUMENT :
        (result == PLANB_LLM_MODEL_MISSING || result == PLANB_LLM_PROVIDER_UNAVAILABLE) ?
            PLANB_SEARCH_UNSUPPORTED : PLANB_SEARCH_IO_ERROR;
    throw Failure{status(code, PLANB_SEARCH_DOMAIN_LLM, result)};
}

void check_cancel(const planb_llm_cancel *cancel) {
    if (llm::detail::stop_token(cancel).stop_requested())
        fail(PLANB_SEARCH_CANCELLED);
}

planb_search_utf8_view view(const std::string &text) { return {text.data(), text.size()}; }

fs::path utf8_path(std::string_view text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

bool valid_utf8(std::string_view value) {
    for (size_t offset = 0; offset < value.size();) {
        uint32_t codepoint = 0;
        if (!text::utf8_next(value, offset, codepoint))
            return false;
    }
    return true;
}

std::string_view read_text(planb_search_utf8_view value, size_t max) {
    if (value.bytes > max || (!value.data && value.bytes))
        fail(PLANB_SEARCH_INVALID_ARGUMENT);
    const std::string_view text = value.bytes ? std::string_view(value.data, value.bytes) : std::string_view{};
    if (!valid_utf8(text))
        fail(PLANB_SEARCH_INVALID_ARGUMENT);
    return text;
}

fs::path profile_path(const char *directory) {
    if (!directory)
        fail(PLANB_SEARCH_INVALID_ARGUMENT);
    const std::string_view text = directory;
    if (text.size() > max_field || !valid_utf8(text))
        fail(PLANB_SEARCH_INVALID_ARGUMENT);
    auto path = utf8_path(text);
    if (!path.is_absolute() || path != path.lexically_normal() || !path.has_filename())
        fail(PLANB_SEARCH_INVALID_ARGUMENT);
    return path;
}

struct Source {
    std::string path;
    std::string member;
    std::string revision;

    [[nodiscard]] auto key() const { return std::tie(path, member); }
    [[nodiscard]] planb_search_semantic_source info() const {
        return {view(path), view(member), view(revision)};
    }
};

bool valid_source(const Source &source) {
    if (source.path.empty() || source.revision.empty() || !valid_utf8(source.path) ||
        !valid_utf8(source.member) || !valid_utf8(source.revision))
        return false;
    const auto path = utf8_path(source.path);
    return path.is_absolute() && path == path.lexically_normal();
}

struct Passage {
    uint32_t start;
    std::string text;
    Vector vector{};
};

struct Document {
    Source source;
    std::vector<Passage> passages;
};

struct Generation {
    Embedder model;
    std::string signature;
    std::vector<std::shared_ptr<const Document>> documents;
    uint64_t bytes = 0;
    planb_llm_embedding_variant variant = PLANB_LLM_E5_INT8;
    bool compatible = true;
};

struct Profile {
    planb_search_semantic_access_fn access;
    void *context;
    std::atomic<std::shared_ptr<const Generation>> current;

    [[nodiscard]] bool permits(const Source &source) const {
        const auto info = source.info();
        return access(context, &info) > 0 && readable_source(utf8_path(source.path));
    }
};

uint64_t document_bytes(const Document &document) {
    const auto &s = document.source;
    uint64_t count = 16 + s.path.size() + s.member.size() + s.revision.size();
    for (const auto &passage : document.passages)
        count += 8 + passage.text.size() + sizeof(Vector);
    return count;
}

// Explicit little-endian v1 byte format. Byte counts are checked before
// allocation, including when reading an interrupted or malformed snapshot.
class Reader {
public:
    Reader(const fs::path &path, uint64_t bytes) : stream_(path, std::ios::binary), remaining_(bytes) {}
    [[nodiscard]] uint64_t remaining() const { return remaining_; }

    std::string bytes(size_t count) {
        if (count > remaining_)
            fail(PLANB_SEARCH_IO_ERROR);
        std::string result(count, '\0');
        read(result.data(), count);
        return result;
    }

    uint32_t integer() {
        std::array<unsigned char, 4> bytes{};
        read(reinterpret_cast<char *>(bytes.data()), bytes.size());
        return uint32_t(bytes[0]) | (uint32_t(bytes[1]) << 8) | (uint32_t(bytes[2]) << 16) |
            (uint32_t(bytes[3]) << 24);
    }

    std::string field(size_t max) {
        const auto length = integer();
        if (length > max)
            fail(PLANB_SEARCH_IO_ERROR);
        return bytes(length);
    }

private:
    void read(char *out, size_t count) {
        if (count > remaining_ || !stream_.read(out, static_cast<std::streamsize>(count)))
            fail(PLANB_SEARCH_IO_ERROR);
        remaining_ -= count;
    }
    std::ifstream stream_;
    uint64_t remaining_;
};

void write_integer(std::ostream &out, uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8)
        out.put(static_cast<char>((value >> shift) & 0xff));
}

void write_field(std::ostream &out, std::string_view value) {
    write_integer(out, static_cast<uint32_t>(value.size()));
    out.write(value.data(), static_cast<std::streamsize>(value.size()));
}

void load(const fs::path &path, uint64_t quota, Generation &state) {
    std::error_code error;
    const auto type = fs::symlink_status(path, error).type();
    if (type == fs::file_type::not_found)
        return;
    if (error || type != fs::file_type::regular)
        fail(PLANB_SEARCH_IO_ERROR);
    state.bytes = fs::file_size(path);
    if (state.bytes > quota)
        fail(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_SEMANTIC_QUOTA);
    Reader input(path, state.bytes);
    if (input.bytes(format.size()) != format)
        fail(PLANB_SEARCH_IO_ERROR);
    const auto stored = input.field(max_field);
    state.compatible = stored == state.signature;
    if (!state.compatible) {
        if (state.variant == PLANB_LLM_E5_FP16 || stored.find(";openvino=") != std::string::npos)
            fail(PLANB_SEARCH_UNSUPPORTED, PLANB_SEARCH_SEMANTIC_REBUILD_REQUIRED);
        return;
    }
    const auto count = input.integer();
    if (count > max_documents || count > input.remaining() / 16)
        fail(PLANB_SEARCH_IO_ERROR);
    state.documents.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        auto document = std::make_shared<Document>();
        document->source = {input.field(max_field), input.field(max_field), input.field(max_field)};
        if (!valid_source(document->source) || (!state.documents.empty() &&
                state.documents.back()->source.key() >= document->source.key()))
            fail(PLANB_SEARCH_IO_ERROR);
        const auto passages = input.integer();
        if (passages > PLANB_SEARCH_SEMANTIC_TEXT_MAX || passages > input.remaining() / (9 + sizeof(Vector)))
            fail(PLANB_SEARCH_IO_ERROR);
        document->passages.reserve(passages);
        for (uint32_t p = 0; p < passages; ++p) {
            Passage passage{input.integer(), input.field(chunk_bytes)};
            if (passage.text.empty() || !valid_utf8(passage.text) ||
                passage.start > PLANB_SEARCH_SEMANTIC_TEXT_MAX - passage.text.size() ||
                (p == 0 ? passage.start != 0 : passage.start <= document->passages.back().start))
                fail(PLANB_SEARCH_IO_ERROR);
            for (float &value : passage.vector)
                value = std::bit_cast<float>(input.integer());
            const auto norm = std::inner_product(passage.vector.begin(), passage.vector.end(),
                passage.vector.begin(), 0.0);
            if (!std::isfinite(norm) || std::abs(norm - 1.0) > 0.001)
                fail(PLANB_SEARCH_IO_ERROR);
            document->passages.push_back(std::move(passage));
        }
        state.documents.push_back(std::move(document));
    }
    if (input.remaining())
        fail(PLANB_SEARCH_IO_ERROR);
}

void save(const fs::path &path, const Generation &state, const planb_llm_cancel *cancel) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(format.data(), static_cast<std::streamsize>(format.size()));
    write_field(out, state.signature);
    write_integer(out, static_cast<uint32_t>(state.documents.size()));
    for (const auto &document : state.documents) {
        check_cancel(cancel);
        const auto &s = document->source;
        write_field(out, s.path);
        write_field(out, s.member);
        write_field(out, s.revision);
        write_integer(out, static_cast<uint32_t>(document->passages.size()));
        for (const auto &passage : document->passages) {
            write_integer(out, passage.start);
            write_field(out, passage.text);
            for (const float value : passage.vector)
                write_integer(out, std::bit_cast<uint32_t>(value));
        }
        if (!out)
            fail(PLANB_SEARCH_IO_ERROR);
    }
    const auto size = out.tellp();
    out.close();
    if (!out || size != std::streamoff(state.bytes))
        fail(PLANB_SEARCH_IO_ERROR);
}

std::shared_ptr<Generation> make_generation(const planb_search_semantic_model *model,
    const planb_llm_cancel *cancel) {
    planb_search_semantic_model in{};
    constexpr auto legacy_size = offsetof(planb_search_semantic_model, session);
    if (!model || model->size < legacy_size)
        fail(PLANB_SEARCH_INVALID_ARGUMENT);
    std::memcpy(&in, model, model->size >= sizeof(in) ? sizeof(in) : legacy_size);
    if (in.session && in.session->size < sizeof(planb_llm_session_options))
        fail(PLANB_SEARCH_INVALID_ARGUMENT);
    const auto mode = in.session ? in.session->mode : PLANB_LLM_CPU;
    const bool direct = mode == PLANB_LLM_OPENVINO_NPU || mode == PLANB_LLM_OPENVINO_GPU;
    // The existing INT8 and FP32 signatures identify CPU vectors.
    if (in.variant == PLANB_LLM_E5_FP16 ? !direct : mode != PLANB_LLM_CPU)
        fail(PLANB_SEARCH_INVALID_ARGUMENT);
    auto generation = std::make_shared<Generation>();
    generation->variant = in.variant;
    planb_llm_embedder *raw = nullptr;
    check_llm(planb_llm_embedder_open_with_options(in.variant, in.runtime_path, in.model_directory,
                                                 in.session, cancel, &raw));
    generation->model = Embedder(raw, planb_llm_embedder_destroy);
    planb_llm_provider_info info{};
    check_llm(planb_llm_embedder_info(generation->model.get(), &info));
    if (info.dimensions != PLANB_LLM_EMBEDDING_DIMENSIONS || !info.signature)
        fail(PLANB_SEARCH_UNSUPPORTED);
    generation->signature = info.signature;
    generation->signature.append(chunk_version);
    return generation;
}

bool utf8_continuation(char value) { return (static_cast<unsigned char>(value) & 0xc0) == 0x80; }

std::vector<Passage> split(std::string_view text) {
    std::vector<Passage> result;
    for (size_t start = 0; start < text.size();) {
        size_t end = std::min(start + chunk_bytes, text.size());
        if (end != text.size()) {
            while (utf8_continuation(text[end]))
                --end;
            const auto space = text.find_last_of(" \t\r\n", end - 1);
            if (space != std::string_view::npos && space > start + chunk_bytes / 2)
                end = space + 1;
        }
        result.push_back({static_cast<uint32_t>(start), std::string(text.substr(start, end - start)), {}});
        if (end == text.size())
            break;
        start = end - overlap_bytes;
        while (utf8_continuation(text[start]))
            ++start;
    }
    return result;
}

void embed(Document &document, const Embedder &model, const planb_llm_cancel *cancel) {
    for (size_t begin = 0; begin < document.passages.size(); begin += PLANB_LLM_MAX_BATCH) {
        const auto count = std::min<size_t>(PLANB_LLM_MAX_BATCH, document.passages.size() - begin);
        std::array<planb_llm_text, PLANB_LLM_MAX_BATCH> texts{};
        std::array<float, PLANB_LLM_MAX_BATCH * PLANB_LLM_EMBEDDING_DIMENSIONS> output{};
        for (size_t i = 0; i < count; ++i) {
            const auto &text = document.passages[begin + i].text;
            texts[i] = {text.data(), text.size(), PLANB_LLM_PASSAGE};
        }
        check_llm(planb_llm_embed(model.get(), texts.data(), count, cancel, output.data(), output.size()));
        for (size_t i = 0; i < count; ++i)
            std::copy_n(output.data() + i * PLANB_LLM_EMBEDDING_DIMENSIONS, PLANB_LLM_EMBEDDING_DIMENSIONS,
                document.passages[begin + i].vector.begin());
    }
}

struct Neighbor {
    size_t doc;
    size_t passage;
    float score;

    bool operator<(const Neighbor &other) const {
        if (score != other.score)
            return score > other.score;
        return std::tie(doc, passage) < std::tie(other.doc, other.passage);
    }
};

} // namespace planb::semantic

struct planb_search_semantic {
    planb_search_semantic(std::filesystem::path directory, const planb_search_semantic_options &options)
        : storage(std::move(directory)), quota(options.disk_quota_bytes), profile(std::make_shared<planb::semantic::Profile>()) {
        profile->access = options.access;
        profile->context = options.access_context;
    }

    planb::semantic::PrivateStorage storage;
    uint64_t quota;
    std::shared_ptr<planb::semantic::Profile> profile;
    std::mutex writer;
};

struct planb_search_semantic_results {
    std::weak_ptr<const planb::semantic::Profile> profile;
    std::shared_ptr<const planb::semantic::Generation> generation;
    std::vector<planb::semantic::Neighbor> hits;
};

using namespace planb::semantic;

planb_search_status planb_search_semantic_open(const planb_search_semantic_options *options,
    const planb_llm_cancel *cancel, planb_search_semantic **out) {
    if (!out)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    *out = nullptr;
    planb_search_semantic_options in{};
    if (!planb::content::read_options(options, in) || in.reserved || !in.directory || !in.access ||
        !in.disk_quota_bytes || in.disk_quota_bytes > max_quota)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return boundary([&] {
        auto path = profile_path(in.directory);
        auto generation = make_generation(in.model, cancel);
        auto index = std::make_unique<planb_search_semantic>(std::move(path), in);
        load(index->storage.active(), index->quota, *generation);
        check_cancel(cancel);
        index->profile->current.store(std::move(generation));
        *out = index.release();
    });
}

void planb_search_semantic_release(planb_search_semantic *index) { delete index; }

planb_search_status planb_search_semantic_selection(const planb_search_semantic *index, planb_llm_selection *out) {
    if (!index || !out)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return boundary([&] {
        const auto generation = index->profile->current.load();
        check_llm(planb_llm_embedder_selection(generation->model.get(), out));
    });
}

planb_search_status planb_search_semantic_purge_directory(const char *directory) {
    return boundary([&] {
        auto path = profile_path(directory);
        std::error_code error;
        const auto type = fs::symlink_status(path, error).type();
        if (type == fs::file_type::not_found)
            return;
        if (error)
            fail(PLANB_SEARCH_IO_ERROR);
        if (type != fs::file_type::directory)
            fail(PLANB_SEARCH_ACCESS_DENIED);
        PrivateStorage storage(std::move(path), StorageMode::existing);
        storage.purge();
    });
}

planb_search_status planb_search_semantic_purge(planb_search_semantic *index) {
    if (!index)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return boundary([&] {
        const std::unique_lock lock(index->writer, std::try_to_lock);
        if (!lock)
            fail(PLANB_SEARCH_BUSY);
        const auto previous = index->profile->current.load();
        auto generation = std::make_shared<Generation>();
        generation->model = previous->model;
        generation->signature = previous->signature;
        generation->variant = previous->variant;
        index->storage.purge();
        index->profile->current.store(std::move(generation));
    });
}

planb_search_status planb_search_semantic_refresh(planb_search_semantic *index,
    const planb_search_semantic_document *documents, size_t count, const planb_search_semantic_model *model,
    planb_search_semantic_extract_fn extract, void *extract_context, const planb_llm_cancel *cancel,
    planb_search_semantic_refresh_info *info) {
    if (!index || (!documents && count) || count > max_documents || !info || info->size < sizeof(*info))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return boundary([&] {
        using Input = std::pair<Source, planb_search_utf8_view>;
        const std::unique_lock lock(index->writer, std::try_to_lock);
        if (!lock)
            fail(PLANB_SEARCH_BUSY);
        check_cancel(cancel);
        const auto previous = index->profile->current.load();
        auto next = model ? make_generation(model, cancel) : std::make_shared<Generation>();
        if (model && previous->signature != next->signature &&
            (previous->variant == PLANB_LLM_E5_FP16 || next->variant == PLANB_LLM_E5_FP16))
            fail(PLANB_SEARCH_UNSUPPORTED, PLANB_SEARCH_SEMANTIC_REBUILD_REQUIRED);
        if (!model) {
            next->model = previous->model;
            next->signature = previous->signature;
            next->variant = previous->variant;
        }
        const bool compatible = previous->compatible && previous->signature == next->signature;
        std::vector<Input> ordered;
        ordered.reserve(count);
        uint64_t metadata_bytes = 0;
        for (size_t i = 0; i < count; ++i) {
            check_cancel(cancel);
            const auto &document = documents[i];
            const auto &value = document.source;
            Source source{std::string(read_text(value.path, max_field)), std::string(read_text(value.member, max_field)),
                std::string(read_text(value.revision, max_field))};
            if (!valid_source(source))
                fail(PLANB_SEARCH_INVALID_ARGUMENT);
            metadata_bytes += 16 + source.path.size() + source.member.size() + source.revision.size();
            if (metadata_bytes > index->quota)
                fail(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_SEMANTIC_QUOTA);
            ordered.emplace_back(std::move(source), document.text);
        }
        std::ranges::sort(ordered, [](const Input &left, const Input &right) {
            return left.first.key() < right.first.key();
        });
        if (std::ranges::adjacent_find(ordered, [](const Input &left, const Input &right) {
                return left.first.key() == right.first.key();
            }) != ordered.end())
            fail(PLANB_SEARCH_INVALID_ARGUMENT);

        planb_search_semantic_refresh_info result{sizeof(result), 0, 0, 0, 0, 0, 0};
        const auto budget = index->quota - previous->bytes;
        next->bytes = format.size() + 8 + next->signature.size();
        for (auto &[source, supplied] : ordered) {
            check_cancel(cancel);
            if (!index->profile->permits(source))
                continue;
            const auto old = std::ranges::lower_bound(previous->documents, source.key(), {},
                [](const auto &document) { return document->source.key(); });
            if (compatible && old != previous->documents.end() && (*old)->source.key() == source.key() &&
                (*old)->source.revision == source.revision) {
                next->documents.push_back(*old);
                next->bytes += document_bytes(**old);
                result.passages += (*old)->passages.size();
                ++result.reused_documents;
                continue;
            }
            if (!supplied.data && !supplied.bytes) {
                if (!extract)
                    fail(PLANB_SEARCH_INVALID_ARGUMENT, PLANB_SEARCH_SEMANTIC_REBUILD_REQUIRED);
                const auto ref = source.info();
                const auto extracted = extract(extract_context, &ref, &supplied);
                if (extracted.code != PLANB_SEARCH_OK)
                    throw Failure{extracted};
            }
            auto document = std::make_shared<Document>(Document{std::move(source),
                split(read_text(supplied, PLANB_SEARCH_SEMANTIC_TEXT_MAX))});
            next->bytes += document_bytes(*document);
            if (next->bytes > budget)
                fail(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_SEMANTIC_QUOTA);
            embed(*document, next->model, cancel);
            result.passages += document->passages.size();
            result.embedded_passages += document->passages.size();
            next->documents.push_back(std::move(document));
        }
        if (compatible && next->documents == previous->documents) {
            check_cancel(cancel);
            result.documents = next->documents.size();
            result.active_bytes = previous->bytes;
            *info = result;
            return;
        }
        if (next->bytes > budget)
            fail(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_SEMANTIC_QUOTA);
        result.documents = next->documents.size();
        result.active_bytes = next->bytes;
        try {
            save(index->storage.pending(), *next, cancel);
            for (const auto &document : next->documents)
                if (!index->profile->permits(document->source))
                    fail(PLANB_SEARCH_ACCESS_DENIED);
            check_cancel(cancel);
            index->storage.commit();
        } catch (...) {
            std::error_code ignored;
            fs::remove(index->storage.pending(), ignored);
            throw;
        }
        index->profile->current.store(std::move(next));
        *info = result;
    });
}

namespace planb::semantic {
namespace {

planb_search_status query_generation(const planb_search_semantic *index,
    planb_search_utf8_view query, uint32_t limit, const planb_llm_cancel *cancel, bool int8_only,
    planb_search_semantic_results **out) {
    if (!out)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    *out = nullptr;
    if (!index || !query.bytes || limit == 0 || limit > PLANB_SEARCH_SEMANTIC_RESULT_MAX)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return boundary([&] {
        const auto text = read_text(query, PLANB_SEARCH_CONTENT_TEXT_MAX);
        check_cancel(cancel);
        auto results = std::make_unique<planb_search_semantic_results>();
        results->profile = index->profile;
        const auto generation = index->profile->current.load();
        results->generation = generation;
        if (!generation->compatible)
            fail(PLANB_SEARCH_UNSUPPORTED, PLANB_SEARCH_SEMANTIC_REBUILD_REQUIRED);
        if (int8_only && generation->variant != PLANB_LLM_E5_INT8 && generation->variant != PLANB_LLM_E5_FP16)
            fail(PLANB_SEARCH_UNSUPPORTED, PLANB_SEARCH_SEMANTIC_UNQUALIFIED_MODEL);
        Vector vector{};
        const planb_llm_text input{text.data(), text.size(), PLANB_LLM_QUERY};
        if (!generation->documents.empty())
            check_llm(planb_llm_embed(generation->model.get(), &input, 1, cancel, vector.data(), vector.size()));
        std::priority_queue<Neighbor> closest;
        for (size_t d = 0; d < generation->documents.size(); ++d) {
            check_cancel(cancel);
            const auto &document = *generation->documents[d];
            std::optional<bool> permitted;
            for (size_t p = 0; p < document.passages.size(); ++p) {
                const auto &passage = document.passages[p];
                const auto score = std::inner_product(vector.begin(), vector.end(), passage.vector.begin(), 0.0);
                const Neighbor candidate{d, p, static_cast<float>(score)};
                if (closest.size() == limit && !(candidate < closest.top()))
                    continue;
                if (!permitted.has_value())
                    permitted = index->profile->permits(document.source);
                if (!*permitted)
                    break;
                if (closest.size() == limit)
                    closest.pop();
                closest.push(candidate);
            }
        }
        results->hits.resize(closest.size());
        for (auto item = results->hits.rbegin(); item != results->hits.rend(); ++item) {
            *item = closest.top();
            closest.pop();
        }
        check_cancel(cancel);
        *out = results.release();
    });
}

} // namespace

planb_search_status query_int8(const planb_search_semantic *index, planb_search_utf8_view query,
    uint32_t limit, const planb_llm_cancel *cancel, planb_search_semantic_results **out) {
    return query_generation(index, query, limit, cancel, true, out);
}

} // namespace planb::semantic

planb_search_status planb_search_semantic_query(const planb_search_semantic *index,
    planb_search_utf8_view query, uint32_t limit, const planb_llm_cancel *cancel,
    planb_search_semantic_results **out) {
    return planb::semantic::query_generation(index, query, limit, cancel, false, out);
}

size_t planb_search_semantic_results_count(const planb_search_semantic_results *results) {
    const auto profile = results ? results->profile.lock() : nullptr;
    return profile && profile->current.load() == results->generation ? results->hits.size() : 0;
}

planb_search_status planb_search_semantic_results_hit(const planb_search_semantic_results *results,
    size_t index, planb_search_semantic_hit *out) {
    if (!results || !out || out->size < sizeof(*out) || index >= results->hits.size())
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return boundary([&] {
        const auto &hit = results->hits[index];
        const auto &document = *results->generation->documents[hit.doc];
        const auto profile = results->profile.lock();
        if (!profile || profile->current.load() != results->generation || !profile->permits(document.source) ||
            profile->current.load() != results->generation)
            fail(PLANB_SEARCH_ACCESS_DENIED);
        const auto &passage = document.passages[hit.passage];
        *out = {sizeof(*out), hit.score, document.source.info(), passage.start, view(passage.text)};
    });
}

void planb_search_semantic_results_release(planb_search_semantic_results *results) { delete results; }
