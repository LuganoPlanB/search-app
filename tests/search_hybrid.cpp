// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "hybrid_progress.hpp"

#include <libffssw.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace planb::hybrid;
using Clock = std::chrono::steady_clock;

void require(bool ok, const char *description) {
    if (!ok)
        throw std::runtime_error(description);
}

class Gate {
public:
    void hold() {
        std::unique_lock lock(mutex_);
        entered_ = true;
        changed_.notify_all();
        if (!changed_.wait_for(lock, 5s, [&] { return released_; }))
            expired_ = true;
    }

    bool entered() {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, 3s, [&] { return entered_; });
    }

    void release() {
        {
            std::lock_guard lock(mutex_);
            released_ = true;
        }
        changed_.notify_all();
    }

    bool expired() const noexcept { return expired_; }

    static void interrupt(void *context) noexcept {
        static_cast<Gate *>(context)->release();
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool entered_ = false;
    bool released_ = false;
    bool expired_ = false;
};

Hit make_hit(std::u16string name, uint32_t rank) {
    return {{1, 0, name, {}, u"/fixture/" + name}, name, PLANB_SEARCH_KIND_FILE, rank, std::nullopt};
}

std::unique_ptr<planb_search_hybrid_event> next(Progressive &stream) {
    std::unique_ptr<planb_search_hybrid_event> event;
    require(stream.next(3000, event).code == PLANB_SEARCH_OK && event, "read mock stream event");
    return event;
}

void progressive() {
    Gate provider;
    Progressive stream(7, 1, u"report", 0);
    constexpr planb_search_status failure{PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_DOMAIN_RECOLL,
        PLANB_SEARCH_RECOLL_PROCESS_FAILED, 0};
    stream.start([](Progressive::Writer &writer) {
        if (writer.send(make_hit(u"A-report", 1)))
            static_cast<void>(writer.send(make_hit(u"B-report", 7)));
    }, [&](Progressive::Writer &writer) {
        const Progressive::Writer::Interrupt interrupt(writer, Gate::interrupt, &provider);
        provider.hold();
        auto hit = make_hit(u"B-report", 1);
        hit.content = ContentMatch{"file:///fixture/B-report", {}, "text/plain", {}, {}, "passage"};
        if (writer.send(std::move(hit)))
            static_cast<void>(writer.error(1, failure));
    });
    require(provider.entered(), "confirmed content is blocked before reading names");
    const auto first = next(stream);
    const auto second = next(stream);
    require(first->info.type == PLANB_SEARCH_HYBRID_INSERT && first->info.position == 0 &&
        first->info.sources == filename_source && first->info.query_id == 7 &&
        second->info.type == PLANB_SEARCH_HYBRID_INSERT && second->info.position == 1 &&
        second->info.sources == filename_source, "filename events arrive while content is blocked");
    std::unique_ptr<planb_search_hybrid_event> empty;
    require(stream.next(0, empty).code == PLANB_SEARCH_TIMED_OUT && !empty,
        "nonblocking poll while other source waits");
    provider.release();

    const auto enriched = next(stream);
    const auto reordered = next(stream);
    const auto error = next(stream);
    const auto final = next(stream);
    require(second->info.anchor == enriched->info.anchor &&
        enriched->info.type == PLANB_SEARCH_HYBRID_ENRICH &&
        enriched->info.sources == (filename_source | content_source) &&
        enriched->info.position == 1 && enriched->content->passage == "passage",
        "enrichment retains anchor and supplies content");
    require(reordered->info.type == PLANB_SEARCH_HYBRID_REORDER &&
        reordered->info.anchor == enriched->info.anchor &&
        reordered->info.previous_position == 1 && reordered->info.position == 0,
        "better fused rank emits the row move");
    require(error->info.type == PLANB_SEARCH_HYBRID_ERROR && error->info.root_id == 1 &&
        error->info.status.code == failure.code && error->info.status.detail == failure.detail &&
        error->info.sources == content_source, "provider error remains independently observable");
    require(final->info.type == PLANB_SEARCH_HYBRID_FINAL &&
        final->info.filename_health.state == PLANB_SEARCH_HYBRID_COMPLETE &&
        final->info.filename_health.candidates == 2 &&
        final->info.content_health.state == PLANB_SEARCH_HYBRID_FAILED &&
        final->info.content_health.candidates == 1 &&
        final->info.content_health.status.detail == failure.detail && !provider.expired(),
        "terminal health records both providers and the held source was released");
    require(stream.next(0, empty).code == PLANB_SEARCH_OK && !empty, "final followed by EOF");
}

void ai_progressive() {
    Gate semantic;
    Gate ranking;
    {
        Progressive stream(42, 4, u"exact", 0);
        stream.start([](Progressive::Writer &writer) {
            static_cast<void>(writer.send(make_hit(u"exact", 1)));
        }, {}, [&](Progressive::Writer &writer) {
            const Progressive::Writer::Interrupt interrupt(writer, Gate::interrupt, &semantic);
            semantic.hold();
            auto hit = make_hit(u"other", 1);
            hit.semantic = SemanticMatch{"/fixture/other", {}, "rev", "passage"};
            static_cast<void>(writer.send(std::move(hit)));
        }, [&](const std::vector<std::string> &passages, std::vector<float> &scores, Progressive::Writer &writer) {
            const Progressive::Writer::Interrupt interrupt(writer, Gate::interrupt, &ranking);
            ranking.hold();
            scores.assign(passages.size(), 1);
            return planb_search_status{};
        }, 12);
        require(semantic.entered(), "semantic worker reached its hold point");
        const auto first = next(stream);
        require(first->info.exact_filename && first->info.position == 0 &&
            first->info.sources == filename_source, "exact name arrives while semantic inference is held");
        semantic.release();
        const auto passage = next(stream);
        require(passage->info.position == 1 && passage->info.sources == semantic_source &&
            passage->semantic && passage->semantic->passage == "passage", "semantic-only row appends after exact name");
        std::unique_ptr<planb_search_hybrid_event> empty;
        require(stream.next(20, empty).code == PLANB_SEARCH_TIMED_OUT && !empty && ranking.entered(),
            "reranking starts on a worker and never blocks polling beyond the requested timeout");
        stream.cancel();
        require(stream.next(0, empty).code == PLANB_SEARCH_CANCELLED && !empty,
            "an in-flight reranker cannot deliver stale rows after query cancellation");
    }
    require(!semantic.expired() && !ranking.expired(), "shutdown releases and joins both held AI workers");
}

void queued_access() {
    for (size_t lane = 0; lane < 3; ++lane) {
        std::promise<void> committed;
        auto queued = committed.get_future();
        std::atomic<bool> authorized = true;
        std::array<Progressive::Source, 3> sources;
        sources[lane] = [&](Progressive::Writer &writer) {
            auto hit = make_hit(u"deny-after-enqueue", 1);
            if (lane == 1)
                hit.content = ContentMatch{"file:///fixture/deny-after-enqueue", {}, "text/plain", {}, {}, "text"};
            if (lane == 2)
                hit.semantic = SemanticMatch{"/fixture/deny-after-enqueue", {}, "v1", "semantic text"};
            require(writer.send(std::move(hit)), "provider queued its result");
            committed.set_value();
        };
        Progressive stream(43 + lane, 1, {}, 0);
        stream.start(std::move(sources[0]), std::move(sources[1]), std::move(sources[2]), {}, 0,
            [&](const Occurrence &, uint32_t) { return authorized.load(); });
        require(queued.wait_for(3s) == std::future_status::ready, "revocation starts after packet is queued");
        authorized = false;
        const auto final = next(stream);
        require(final->info.type == PLANB_SEARCH_HYBRID_FINAL && final->path.empty() &&
            !final->content && !final->semantic, "revoked packet cannot disclose results on any lane");
    }
}

void cancellation() {
    Gate provider;
    std::promise<void> saturated;
    auto full = saturated.get_future();
    std::promise<void> sent;
    auto second_settled = sent.get_future();
    std::atomic<unsigned> writes = 0;
    std::atomic<bool> name_finished = false;
    std::atomic<bool> content_finished = false;
    {
        Progressive stream(8, 1, {}, 0);
        stream.start([&](Progressive::Writer &writer) {
            if (writer.send(make_hit(u"old", 1))) {
                ++writes;
                saturated.set_value();
                if (writer.send(make_hit(u"older", 2)))
                    ++writes;
                sent.set_value();
            }
            name_finished = true;
        }, [&](Progressive::Writer &writer) {
            const Progressive::Writer::Interrupt interrupt(writer, Gate::interrupt, &provider);
            provider.hold();
            content_finished = true;
        });
        require(provider.entered() && full.wait_for(3s) == std::future_status::ready,
            "confirmed provider blockage and one queued hit before slow-consumer check");
        require(second_settled.wait_for(20ms) == std::future_status::timeout &&
            writes == 1 && !name_finished, "queue capacity limits producer while reader is idle");
        std::jthread cancel([&] { stream.cancel(); });
        stream.cancel();
        std::unique_ptr<planb_search_hybrid_event> event;
        require(stream.next(0, event).code == PLANB_SEARCH_CANCELLED && !event,
            "cancel suppresses buffered events from the previous edit");
        Progressive replacement(9, 1, {}, 0);
        replacement.start([](Progressive::Writer &writer) {
            static_cast<void>(writer.send(make_hit(u"new", 1)));
        }, {});
        require(next(replacement)->info.query_id == 9, "a new query can deliver while the old query settles");
    }
    require(writes == 1 && name_finished && content_finished && !provider.expired(),
        "shutdown joins both workers and releases every gate");

    for (uint64_t id = 10; id < 25; ++id) {
        Progressive replacement(id, 1, {}, 0);
        replacement.start([](Progressive::Writer &writer) {
            static_cast<void>(writer.send(make_hit(u"new", 1)));
        }, {});
        require(next(replacement)->info.query_id == id, "events belong to the current edit");
    }

    Gate waiting;
    Progressive stream(25, 1, {}, 0);
    stream.start([&](Progressive::Writer &writer) {
        const Progressive::Writer::Interrupt interrupt(writer, Gate::interrupt, &waiting);
        waiting.hold();
    }, {});
    require(waiting.entered(), "confirmed no provider can deliver before cancellation");
    std::promise<void> reading;
    auto reader_started = reading.get_future();
    auto read = std::async(std::launch::async, [&] {
        std::unique_ptr<planb_search_hybrid_event> event;
        reading.set_value();
        return stream.next(2000, event).code;
    });
    const bool started = reader_started.wait_for(1s) == std::future_status::ready;
    const bool pending = read.wait_for(20ms) == std::future_status::timeout;
    stream.cancel();
    require(started && pending && read.wait_for(1s) == std::future_status::ready &&
        read.get() == PLANB_SEARCH_CANCELLED, "concurrent cancellation wakes a waiting reader");
}

class Fixture {
public:
    Fixture() : path(fs::temp_directory_path() /
        ("planb-hybrid-" + std::to_string(Clock::now().time_since_epoch().count()))) {
        fs::create_directories(path);
    }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(path, error);
    }
    fs::path path;
};

using Engine = std::unique_ptr<planb_search_engine, decltype(&planb_search_engine_release)>;
using Root = std::unique_ptr<planb_search_root, decltype(&planb_search_root_release)>;
using Query = std::unique_ptr<planb_search_hybrid_query, decltype(&planb_search_hybrid_release)>;
using Event = std::unique_ptr<planb_search_hybrid_event, decltype(&planb_search_hybrid_event_release)>;

Engine engine() {
    planb_search_engine *raw = nullptr;
    const planb_search_engine_options options{PLANB_SEARCH_ENGINE_OPTIONS_V1_SIZE,
        PLANB_SEARCH_ABI_VERSION, PLANB_SEARCH_CAP_HYBRID, 0};
    require(planb_search_engine_open(&options, &raw).code == PLANB_SEARCH_OK, "open hybrid SDK engine");
    return Engine(raw, planb_search_engine_release);
}

std::vector<uint16_t> units(const fs::path &path) {
    const auto spelling = path.u16string();
    return {spelling.begin(), spelling.end()};
}

Root root(const Engine &engine, const fs::path &path) {
    const auto encoded = units(path);
    const planb_search_root_options options{PLANB_SEARCH_ROOT_OPTIONS_V1_SIZE,
        PLANB_SEARCH_ROOT_FOLDER, encoded.data(), encoded.size(), nullptr, nullptr};
    planb_search_root *raw = nullptr;
    require(planb_search_root_open(engine.get(), &options, &raw).code == PLANB_SEARCH_OK, "pin fixture root");
    return Root(raw, planb_search_root_release);
}

Query query(const planb_search_hybrid_source *roots, size_t count,
    const planb_search_query_options &name, uint32_t limit, uint32_t queue, uint64_t id) {
    const planb_search_hybrid_options options{PLANB_SEARCH_HYBRID_OPTIONS_V1_SIZE,
        limit, queue, 0, id, roots, count, &name, nullptr};
    planb_search_hybrid_query *raw = nullptr;
    require(planb_search_hybrid_open(&options, &raw).code == PLANB_SEARCH_OK, "open public hybrid query");
    return Query(raw, planb_search_hybrid_release);
}

Event next(const Query &query) {
    planb_search_hybrid_event *raw = nullptr;
    require(planb_search_hybrid_next(query.get(), 3000, &raw).code == PLANB_SEARCH_OK,
        "read public hybrid event");
    return Event(raw, planb_search_hybrid_event_release);
}

planb_search_hybrid_event_info info(const Event &event) {
    planb_search_hybrid_event_info out{};
    out.size = PLANB_SEARCH_HYBRID_EVENT_INFO_V1_SIZE;
    require(planb_search_hybrid_event_get(event.get(), &out).code == PLANB_SEARCH_OK,
        "read public event fields");
    return out;
}

void public_names() {
    Fixture fixture;
    fs::create_directory(fixture.path / "child");
    std::ofstream(fixture.path / "child/report.txt") << "report";
    fs::create_hard_link(fixture.path / "child/report.txt", fixture.path / "alias-report.txt");
    for (unsigned i = 0; i < 10; ++i)
        std::ofstream(fixture.path / ("0" + std::to_string(i) + "-report.txt")) << "partial";
    auto owner = engine();
    auto child = root(owner, fixture.path / "child");
    auto parent = root(owner, fixture.path);
    const std::array sources{planb_search_hybrid_source{parent.get(), nullptr},
        planb_search_hybrid_source{child.get(), nullptr}};
    const uint16_t term[] = {'r', 'e', 'p', 'o', 'r', 't', '.', 't', 'x', 't'};
    planb_search_query_options name{PLANB_SEARCH_QUERY_OPTIONS_V1_SIZE,
        PLANB_SEARCH_QUERY_FILES_ONLY, term, std::size(term), nullptr, 0};
    auto full = query(sources.data(), sources.size(), name, 32, 1, 47);
    auto limited = query(sources.data(), 1, name, 1, 1, 48);

    name.flags |= UINT32_C(128);
    auto invalid = query(sources.data(), 1, name, 8, 2, 49);
    require(info(next(invalid)).type == PLANB_SEARCH_HYBRID_ERROR &&
        info(next(invalid)).filename_health.state == PLANB_SEARCH_HYBRID_FAILED,
        "adapter failure comes through public events");
    name.flags &= ~UINT32_C(128);

    planb_search_engine_shutdown(owner.get());
    const planb_search_hybrid_options options{PLANB_SEARCH_HYBRID_OPTIONS_V1_SIZE,
        1, 1, 0, 50, sources.data(), 1, &name, nullptr};
    planb_search_hybrid_query *closed = nullptr;
    require(planb_search_hybrid_open(&options, &closed).code == PLANB_SEARCH_SHUTDOWN && !closed,
        "closed engine rejects new hybrid admission");
    parent.reset();
    child.reset();
    owner.reset();

    size_t rows = 0;
    size_t exact = 0;
    uint64_t anchor = 0;
    Event retained(nullptr, planb_search_hybrid_event_release);
    for (auto event = next(full); event; event = next(full)) {
        const auto row = info(event);
        require(row.query_id == 47, "public query ID on all events");
        if (row.type == PLANB_SEARCH_HYBRID_INSERT) {
            ++rows;
            if (row.exact_filename) {
                ++exact;
                anchor = row.anchor;
            }
        } else if (row.type == PLANB_SEARCH_HYBRID_ENRICH) {
            require(row.anchor == anchor && row.position == 0 &&
                std::u16string(row.path, row.path + row.path_units) == u"report.txt",
                "overlap enriches canonical root provenance while retaining the anchor");
            retained = std::move(event);
        } else {
            require(row.type == PLANB_SEARCH_HYBRID_FINAL &&
                row.content_health.state == PLANB_SEARCH_HYBRID_DISABLED,
                "name-only query final reports content disabled");
        }
    }
    require(rows == 12 && exact == 1 && retained, "real ffssw overlap dedup preserves the hard link");
    full.reset();
    require(info(retained).path_units == 10, "event lifetime survives public query destruction");

    require(!info(next(limited)).exact_filename, "ordinary first page arrives at a one-row source limit");
    const auto protected_name = info(next(limited));
    require(protected_name.type == PLANB_SEARCH_HYBRID_INSERT && protected_name.exact_filename &&
        protected_name.position == 0, "late exact match remains reachable past the ordinary source limit");
    const auto final = info(next(limited));
    require(final.type == PLANB_SEARCH_HYBRID_FINAL &&
        final.filename_health.state == PLANB_SEARCH_HYBRID_LIMITED &&
        final.filename_health.candidates == 2 && !next(limited),
        "bounded exact reserve and final limited health");
}

void latency() {
    Fixture fixture;
    for (unsigned i = 0; i < 800; ++i)
        std::ofstream(fixture.path / ("sample-" + std::to_string(i) + ".txt")) << "fixture";
    auto owner = engine();
    auto source_root = root(owner, fixture.path);
    const planb_search_hybrid_source source{source_root.get(), nullptr};
    const auto path = units(fixture.path);
    ffssw_index *raw = nullptr;
    uint64_t skipped = 0;
    require(ffssw_open_folder(path.data(), path.size(), nullptr, nullptr, &raw, &skipped) == FFSSW_OK,
        "pin same synthetic root directly in ffssw");
    const std::unique_ptr<ffssw_index, decltype(&ffssw_index_release)> index(raw, ffssw_index_release);
    const uint16_t term[] = {'s', 'a', 'm', 'p', 'l', 'e'};
    const planb_search_query_options options{PLANB_SEARCH_QUERY_OPTIONS_V1_SIZE, 0,
        term, std::size(term), nullptr, 0};
    std::vector<int64_t> direct_samples;
    std::vector<int64_t> hybrid_samples;
    const auto direct = [&](bool recorded) {
        std::array<ffssw_entry_id, 16> page{};
        size_t count = 0;
        ffssw_query *raw_query = nullptr;
        const auto start = Clock::now();
        require(ffssw_query_create(index.get(), term, std::size(term), FFSSW_MATCH_EXACT,
            &raw_query) == FFSSW_OK, "open direct ffssw query");
        const std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)> cursor(raw_query, ffssw_query_release);
        require(ffssw_query_next(cursor.get(), page.data(), page.size(), &count) == FFSSW_OK &&
            count == page.size(), "obtain first direct ffssw page");
        if (recorded)
            direct_samples.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
    };
    const auto hybrid = [&](uint64_t id, bool recorded) {
        const auto start = Clock::now();
        const auto stream = query(&source, 1, options, 32, 16, id);
        for (size_t i = 0; i < 16; ++i) {
            const auto row = info(next(stream));
            require(row.type == PLANB_SEARCH_HYBRID_INSERT && row.query_id == id,
                "obtain first 16 progressive filename inserts");
        }
        if (recorded)
            hybrid_samples.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
    };
    for (uint64_t round = 1; round <= 45; ++round) {
        if (round % 2) {
            direct(round > 5);
            hybrid(round, round > 5);
        } else {
            hybrid(round, round > 5);
            direct(round > 5);
        }
    }
    std::ranges::sort(direct_samples);
    std::ranges::sort(hybrid_samples);
    const auto direct_p95 = direct_samples[37];
    const auto hybrid_p95 = hybrid_samples[37];
    std::cout << "first 16 results, 40 samples, p95 ns: direct ffssw=" << direct_p95
              << ", hybrid=" << hybrid_p95 << '\n';
    require(hybrid_p95 <= direct_p95 + 20000000, "progressive first-page p95 within 20 ms of direct ffssw");
}

} // namespace

int main(int argc, char **argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string_view mode(argv[1]);
        if (mode == "progressive")
            progressive();
        else if (mode == "ai-progressive")
            ai_progressive();
        else if (mode == "queued-access")
            queued_access();
        else if (mode == "cancellation")
            cancellation();
        else if (mode == "names")
            public_names();
        else if (mode == "latency")
            latency();
        else
            return 2;
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
