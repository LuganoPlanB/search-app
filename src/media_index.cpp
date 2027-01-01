// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "media.hpp"

#include "content.hpp"
#include "llm_internal.hpp"
#include "models_internal.hpp"
#include "semantic_storage.hpp"

#include <algorithm>
#include <fstream>
#include <map>
#include <mutex>

namespace planb::media {
namespace {

using content::status;
constexpr std::string_view signature = "PBM1\r\n";
constexpr uint64_t index_limit = 32 * 1024 * 1024;
constexpr size_t max_field = 32768;
constexpr size_t max_sources = 4096;

struct Document {
    std::string path;
    std::string revision;
    std::string stamp;
    std::string srt;
    std::vector<Cue> cues;
};

using Documents = std::map<std::string, std::shared_ptr<const Document>, std::less<>>;

struct Profile {
    Profile(fs::path directory, std::vector<fs::path> roots,
            planb_search_media_access_fn access, void* context)
        : directory(std::move(directory)), roots(std::move(roots)),
          access(access), context(context),
          storage(this->directory, semantic::StorageMode::create_or_open, "transcripts") {}

    fs::path directory;
    std::vector<fs::path> roots;
    planb_search_media_access_fn access;
    void* context;
    semantic::PrivateStorage storage;
    std::mutex mutex;
    Documents documents;
    std::map<std::string, const void*, std::less<>> running;
};

struct Hit {
    std::shared_ptr<const Document> document;
    size_t cue;
};

planb_search_status media_error(planb_search_code code, int32_t detail) {
    return status(code, PLANB_SEARCH_DOMAIN_MEDIA, detail);
}

template<typename Operation>
planb_search_status boundary(Operation run) noexcept {
    return content::boundary([&] {
        try {
            return run();
        } catch (planb_search_code code) {
            return status(code);
        }
    });
}

planb_search_utf8_view view(std::string_view value) {
    return {value.data(), value.size()};
}

std::string_view checked_view(planb_search_utf8_view value, size_t limit = max_field) {
    if (!value.data || !value.bytes || value.bytes > limit)
        throw PLANB_SEARCH_INVALID_ARGUMENT;
    const std::string_view text(value.data, value.bytes);
    if (!valid_utf8(text))
        throw PLANB_SEARCH_INVALID_ARGUMENT;
    return text;
}

std::string to_utf8(const fs::path& path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

fs::path checked_path(std::string_view value) {
    if (value.size() > max_field || !valid_utf8(value))
        throw PLANB_SEARCH_INVALID_ARGUMENT;
    auto path = llm::detail::utf8_path(value);
    if (!local_path(path))
        throw PLANB_SEARCH_INVALID_ARGUMENT;
    return path;
}

bool watched(const Profile& profile, const fs::path& path) {
    return std::any_of(profile.roots.begin(), profile.roots.end(), [&](const auto& root) {
        return llm::detail::inside(root, path);
    });
}

bool permits(const Profile& profile, std::string_view path, std::string_view revision) {
    const planb_search_media_source info{view(path), view(revision)};
    return profile.access(profile.context, &info) > 0;
}

bool current(const Profile& profile, const Document& document) {
    const auto path = llm::detail::utf8_path(document.path);
    return watched(profile, path) && permits(profile, document.path, document.revision) &&
           source_stamp(path) == document.stamp;
}

std::optional<std::string> read_file(const fs::path& file, uint64_t limit) {
    std::error_code error;
    if (fs::symlink_status(file, error).type() != fs::file_type::regular || error)
        return {};
    const auto size = fs::file_size(file, error);
    if (error || size > limit)
        return {};
    std::ifstream input(file, std::ios::binary);
    std::string data(static_cast<size_t>(size), '\0');
    if (!input.read(data.data(), static_cast<std::streamsize>(size)) ||
        input.peek() != std::char_traits<char>::eof() || input.bad())
        return {};
    return data;
}

void write_number(std::ostream& out, uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8)
        out.put(static_cast<char>((value >> shift) & 0xff));
}

uint32_t read_number(std::string_view& data) {
    if (data.size() < 4)
        throw PLANB_SEARCH_IO_ERROR;
    uint32_t value = 0;
    for (unsigned index = 0; index < 4; ++index)
        value |= uint32_t(static_cast<unsigned char>(data[index])) << (8 * index);
    data.remove_prefix(4);
    return value;
}

std::string read_field(std::string_view& data, uint64_t limit) {
    const auto length = read_number(data);
    if (length > limit || length > data.size())
        throw PLANB_SEARCH_IO_ERROR;
    std::string result(data.substr(0, length));
    data.remove_prefix(length);
    return result;
}

void load(Profile& profile) {
    const auto active = profile.storage.active();
    if (fs::symlink_status(active).type() == fs::file_type::not_found)
        return;
    auto bytes = read_file(active, index_limit);
    if (!bytes || !bytes->starts_with(signature))
        throw PLANB_SEARCH_IO_ERROR;
    std::string_view body(*bytes);
    body.remove_prefix(signature.size());
    const auto count = read_number(body);
    if (count > max_sources)
        throw PLANB_SEARCH_IO_ERROR;
    for (uint32_t i = 0; i < count; ++i) {
        auto document = std::make_shared<Document>();
        document->path = read_field(body, max_field);
        document->revision = read_field(body, max_field);
        document->stamp = read_field(body, 512);
        document->srt = read_field(body, transcript_limit);
        if (!valid_utf8(document->revision) || document->stamp.empty() ||
            document->stamp.find_first_not_of("0123456789:-") != std::string::npos)
            throw PLANB_SEARCH_IO_ERROR;
        const auto path = checked_path(document->path);
        if (path != path.lexically_normal())
            throw PLANB_SEARCH_IO_ERROR;
        auto parsed = parse_srt(document->srt);
        if (!parsed || parsed->empty())
            throw PLANB_SEARCH_IO_ERROR;
        document->cues = std::move(*parsed);
        if (watched(profile, path) && !profile.documents.emplace(document->path, document).second)
            throw PLANB_SEARCH_IO_ERROR;
    }
    if (!body.empty())
        throw PLANB_SEARCH_IO_ERROR;
}

planb_search_status publish(Profile& profile, Documents next, std::stop_token stop = {}) {
    uint64_t bytes = signature.size() + 4;
    for (const auto& [key, document] : next)
        bytes += 16 + key.size() + document->revision.size() + document->stamp.size() + document->srt.size();
    if (bytes > index_limit || next.size() > max_sources)
        return media_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_MEDIA_INDEX_LIMIT);

    profile.storage.discard_pending();
    std::ofstream out(profile.storage.pending(), std::ios::binary | std::ios::trunc);
    out.write(signature.data(), static_cast<std::streamsize>(signature.size()));
    write_number(out, static_cast<uint32_t>(next.size()));
    for (const auto& [key, document] : next)
        for (const auto* field : {&key, &document->revision, &document->stamp, &document->srt}) {
            write_number(out, static_cast<uint32_t>(field->size()));
            out.write(field->data(), static_cast<std::streamsize>(field->size()));
        }
    out.close();
    if (!out || stop.stop_requested()) {
        profile.storage.discard_pending();
        return status(stop.stop_requested() ? PLANB_SEARCH_CANCELLED : PLANB_SEARCH_IO_ERROR);
    }
    try {
        profile.storage.commit();
    } catch (...) {
        profile.storage.discard_pending();
        throw;
    }
    profile.documents.swap(next);
    return status(PLANB_SEARCH_OK);
}

struct Flight {
    Profile& profile;
    const std::string& path;
    bool registered = false;

    bool reserve() {
        std::scoped_lock lock(profile.mutex);
        registered = profile.running.emplace(path, this).second;
        return registered;
    }

    // Must hold profile.mutex.
    bool active() const {
        const auto entry = profile.running.find(path);
        return entry != profile.running.end() && entry->second == this;
    }

    ~Flight() {
        if (registered) {
            std::scoped_lock lock(profile.mutex);
            if (active())
                profile.running.erase(path);
        }
    }
};

std::string folded(std::string_view text) {
    std::string result(text);
    for (auto& ch : result)
        if (ch >= 'A' && ch <= 'Z')
            ch += 'a' - 'A';
    return result;
}

} // namespace
} // namespace planb::media

struct planb_search_media_index {
    std::shared_ptr<planb::media::Profile> profile;
};

struct planb_search_media_results {
    std::shared_ptr<planb::media::Profile> profile;
    std::vector<planb::media::Hit> hits;
};

namespace planb::media {

planb_search_status transcribe(planb_search_media_index& index, const planb_search_media_cli& cli,
    const planb_search_media_request& request, const llm::ModelManifest& manifest, std::stop_token stop) {
    return boundary([&] {
        if (stop.stop_requested())
            return status(PLANB_SEARCH_CANCELLED);
        if (request.reserved || !request.timeout_ms || request.timeout_ms > 86400000)
            return status(PLANB_SEARCH_INVALID_ARGUMENT);

        auto& profile = *index.profile;
        const auto path = fs::weakly_canonical(checked_path(checked_view(request.source.path)));
        const auto key = to_utf8(path);
        const std::string revision(checked_view(request.source.revision));
        if (!local_path(path) || !watched(profile, path) || !valid_utf8(key) || key.size() > max_field)
            return status(PLANB_SEARCH_ACCESS_DENIED);

        Flight flight{profile, key};
        if (!flight.reserve())
            return status(PLANB_SEARCH_BUSY);
        fs::path executable;
        const auto identity = verify_cli(cli, stop, executable);
        if (identity.code != PLANB_SEARCH_OK)
            return identity;

        JobRequest job_request{
            {path, revision}, profile.directory, profile.roots,
            [&](const Source& source) { return permits(profile, to_utf8(source.path), source.revision); },
            {}, request.model_path ? checked_path(request.model_path) : fs::path{}};
        std::unique_ptr<Job> job;
        const auto prepared = prepare_job(job_request, manifest, stop, job);
        if (prepared.code != PLANB_SEARCH_OK)
            return prepared;

        const auto as_argument = [](const char* value) { return fs::path(value).native(); };
        const std::vector<fs::path::string_type> arguments{
            job->source.path.native(), as_argument("--offline"), as_argument("--model"), job->model.native(),
            as_argument("--format"), as_argument("srt"), as_argument("--output-dir"), job->directory.native(),
            as_argument("--device"), as_argument("CPU")};
        const auto access = check_access(job_request, *job);
        if (job->source.path != path || access.code != PLANB_SEARCH_OK)
            return media_error(PLANB_SEARCH_ACCESS_DENIED, PLANB_SEARCH_MEDIA_SOURCE_CHANGED);
        {
            std::scoped_lock lock(profile.mutex);
            if (!flight.active())
                return media_error(PLANB_SEARCH_CANCELLED, PLANB_SEARCH_MEDIA_SOURCE_CHANGED);
        }
        ProcessOutput output;
        const auto ran = run_process(executable, arguments, job->directory,
                                     std::chrono::milliseconds(request.timeout_ms), stop, output);
        if (ran.code != PLANB_SEARCH_OK)
            return ran;
        if (output.exit_code == 130 || stop.stop_requested())
            return status(PLANB_SEARCH_CANCELLED);
        if (output.exit_code)
            return media_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_MEDIA_PROCESS_FAILED);

        auto transcript = job->directory / path.filename();
        transcript.replace_extension(".srt");
        auto checkpoint = transcript;
        checkpoint += ".local-ai-state";
        auto raw = fs::exists(fs::symlink_status(checkpoint)) ?
            std::optional<std::string>{} : read_file(transcript, transcript_limit);
        auto parsed = raw ? parse_srt(*raw) : std::nullopt;
        if (!parsed || parsed->empty())
            return media_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_MEDIA_TRANSCRIPT_INVALID);
        auto document = std::make_shared<Document>(
            Document{key, revision, job->stamp, std::move(*raw), std::move(*parsed)});
        if (!current(profile, *document))
            return media_error(PLANB_SEARCH_ACCESS_DENIED, PLANB_SEARCH_MEDIA_SOURCE_CHANGED);

        std::scoped_lock lock(profile.mutex);
        if (!flight.active())
            return media_error(PLANB_SEARCH_CANCELLED, PLANB_SEARCH_MEDIA_SOURCE_CHANGED);
        if (stop.stop_requested())
            return status(PLANB_SEARCH_CANCELLED);
        auto next = profile.documents;
        next[key] = std::move(document);
        return publish(profile, std::move(next), stop);
    });
}

} // namespace planb::media

using namespace planb::media;

planb_search_status planb_search_media_index_open(const planb_search_media_index_options* options,
                                                 planb_search_media_index** out) {
    if (!out)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    *out = nullptr;
    planb_search_media_index_options input;
    if (!planb::content::read_options(options, input) || input.reserved || !input.access ||
        !input.directory || !input.watched_roots || !input.watched_root_count || input.watched_root_count > 256)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return boundary([&] {
        const auto supplied = checked_path(input.directory).lexically_normal();
        const auto directory = fs::canonical(supplied.parent_path()) / supplied.filename();
        if (supplied.filename().empty() || !local_path(directory))
            return status(PLANB_SEARCH_INVALID_ARGUMENT);
        std::vector<fs::path> roots;
        roots.reserve(input.watched_root_count);
        for (size_t i = 0; i < input.watched_root_count; ++i) {
            auto root = fs::weakly_canonical(checked_path(checked_view(input.watched_roots[i])));
            if (!local_path(root) || planb::llm::detail::inside(root, directory) ||
                planb::llm::detail::inside(directory, root))
                return status(PLANB_SEARCH_INVALID_ARGUMENT);
            roots.push_back(std::move(root));
        }
        auto index = std::make_unique<planb_search_media_index>();
        index->profile = std::make_shared<Profile>(directory, std::move(roots), input.access, input.access_context);
        load(*index->profile);
        *out = index.release();
        return status(PLANB_SEARCH_OK);
    });
}

void planb_search_media_index_release(planb_search_media_index* index) {
    delete index;
}

planb_search_status planb_search_media_transcribe(planb_search_media_index* index,
    const planb_search_media_cli* cli, const planb_search_media_request* request,
    const planb_llm_cancel* cancel) {
    planb_search_media_cli helper;
    planb_search_media_request input;
    if (!index || !planb::content::read_options(cli, helper) ||
        !planb::content::read_options(request, input) ||
        (input.model != PLANB_SEARCH_MEDIA_WHISPER_TURBO && input.model != PLANB_SEARCH_MEDIA_WHISPER_TINY))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return boundary([&] {
        return transcribe(*index, helper, input, whisper_model(input.model == PLANB_SEARCH_MEDIA_WHISPER_TINY),
                          planb::llm::detail::stop_token(cancel));
    });
}

planb_search_status planb_search_media_index_remove(planb_search_media_index* index,
                                                  planb_search_utf8_view path) {
    if (!index)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return boundary([&] {
        const auto source = fs::weakly_canonical(checked_path(checked_view(path)));
        const auto key = to_utf8(source);
        auto& profile = *index->profile;
        std::scoped_lock lock(profile.mutex);
        profile.running.erase(key);
        if (!profile.documents.contains(key))
            return status(PLANB_SEARCH_OK);
        auto next = profile.documents;
        next.erase(key);
        return publish(profile, std::move(next));
    });
}

planb_search_status planb_search_media_query(const planb_search_media_index* index,
    planb_search_utf8_view query, uint32_t limit, planb_search_media_results** out) {
    if (!out)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    *out = nullptr;
    if (!index || !limit || limit > PLANB_SEARCH_MEDIA_MAX_RESULTS)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return boundary([&] {
        const auto needle = folded(checked_view(query, 512));
        auto results = std::make_unique<planb_search_media_results>();
        results->profile = index->profile;
        Documents documents;
        {
            std::scoped_lock lock(results->profile->mutex);
            documents = results->profile->documents;
        }
        for (const auto& [key, document] : documents) {
            bool checked = false;
            for (size_t i = 0; i < document->cues.size() && results->hits.size() < limit; ++i) {
                if (folded(document->cues[i].text).find(needle) == std::string::npos)
                    continue;
                if (!checked && !current(*results->profile, *document))
                    break;
                checked = true;
                results->hits.push_back({document, i});
            }
            if (results->hits.size() == limit)
                break;
        }
        *out = results.release();
        return status(PLANB_SEARCH_OK);
    });
}

size_t planb_search_media_results_count(const planb_search_media_results* results) {
    return results ? results->hits.size() : 0;
}

planb_search_status planb_search_media_results_hit(const planb_search_media_results* results,
                                                 size_t position, planb_search_media_hit* out) {
    if (!out || out->size < sizeof(*out))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    *out = {sizeof(*out), 0, {}, 0, 0, {}};
    if (!results || position >= results->hits.size())
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return boundary([&] {
        const auto& hit = results->hits[position];
        const auto& document = *hit.document;
        auto& profile = *results->profile;
        if (!current(profile, document))
            return status(PLANB_SEARCH_ACCESS_DENIED);
        std::scoped_lock lock(profile.mutex);
        const auto active = profile.documents.find(document.path);
        if (active == profile.documents.end() || active->second != hit.document)
            return media_error(PLANB_SEARCH_ACCESS_DENIED, PLANB_SEARCH_MEDIA_SOURCE_CHANGED);
        const auto& cue = document.cues[hit.cue];
        *out = {sizeof(*out), 0, {view(document.path), view(document.revision)},
                cue.start_ms, cue.end_ms, view(cue.text)};
        return status(PLANB_SEARCH_OK);
    });
}

void planb_search_media_results_release(planb_search_media_results* results) {
    delete results;
}
