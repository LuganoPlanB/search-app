// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "search.hpp"
#include "providers.hpp"
#include "../source_file.hpp"

#include <planb/search.hpp>

#include <algorithm>
#include <optional>
#include <utility>

namespace planb::app::desktop {
namespace {

using namespace std::chrono_literals;

void apply_match(std::vector<Match>& rows, const planb_search_hybrid_event_info& item,
    const planb_search_hybrid_event* event) {
    if (item.type == PLANB_SEARCH_HYBRID_REORDER) {
        const auto previous = item.previous_position;
        if (previous >= rows.size() || item.position >= rows.size() || rows[previous].anchor != item.anchor)
            throw std::runtime_error("The search index returned inconsistent result positions");
        auto row = std::move(rows[previous]);
        rows.erase(rows.begin() + previous);
        rows.insert(rows.begin() + item.position, std::move(row));
        return;
    }
    if (item.type == PLANB_SEARCH_HYBRID_INSERT) {
        if (item.position > rows.size())
            throw std::runtime_error("The search index returned an invalid result position");
        const auto locator = item.path_units ? std::u16string(item.path, item.path + item.path_units) : std::u16string{};
        rows.insert(rows.begin() + item.position, {item.anchor, locator,
            display(item.path, item.path_units), display(item.basename, item.basename_units), item.kind, {}});
    }
    if (item.position >= rows.size() || rows[item.position].anchor != item.anchor)
        throw std::runtime_error("The search index returned inconsistent evidence positions");
    auto& evidence = rows[item.position].evidence;
    const auto add = [&](Evidence value) {
        const auto repeated = std::ranges::any_of(evidence, [&](const Evidence& prior) {
            return prior.kind == value.kind && prior.member == value.member && prior.location == value.location;
        });
        if (!repeated)
            evidence.push_back(std::move(value));
    };
    if (item.content.url.data)
        add(content_evidence(item.content));
    if (item.sources & PLANB_SEARCH_HYBRID_SEMANTIC) {
        planb_search_hybrid_ai_event_info ai{};
        ai.size = sizeof(ai);
        search::detail::check(planb_search_hybrid_event_get_ai(event, &ai));
        if (ai.semantic.size)
            add({EvidenceKind::semantic, safe_text(search_view(ai.semantic.source.member)),
                safe_text(search_view(ai.semantic.passage)), "Passage at byte " + std::to_string(ai.semantic.start_byte)});
    }
}

struct ScanPoll {
    std::stop_token stop;
    std::mutex& mutex;
    const uint64_t& current;
    uint64_t requested;

    static int check(void* arg) {
        auto& self = *static_cast<ScanPoll*>(arg);
        const std::lock_guard lock(self.mutex);
        return self.stop.stop_requested() || self.current != self.requested;
    }
};

std::string search_error(planb_search_code code) {
    if (code == PLANB_SEARCH_ACCESS_DENIED)
        return "Access was denied. Check the folder permissions or choose another folder.";
    if (code == PLANB_SEARCH_INVALID_ARGUMENT)
        return "This search could not run. Try a shorter search or clear the extension filter.";
    return "Search could not finish. Refresh the folder and try again.";
}

} // namespace

WorkspaceSearch::WorkspaceSearch() : worker_([this](std::stop_token stop) { run(stop); }) {}
WorkspaceSearch::~WorkspaceSearch() = default;

void WorkspaceSearch::choose(fs::path folder) {
    if (folder.empty())
        return;
    const std::lock_guard lock(mutex_);
    ++scope_;
    ++scan_;
    ++query_;
    ++proposal_;
    ++transcript_;
    proposal_request_.clear();
    transcript_request_.clear();
    view_ = SearchView{};
    view_.folder = std::move(folder);
    view_.index = IndexState::scanning;
    wake_.notify_one();
}

void WorkspaceSearch::pause() {
    const std::lock_guard lock(mutex_);
    if (view_.folder.empty() || view_.index == IndexState::paused)
        return;
    ++scan_;
    view_.index = IndexState::paused;
    wake_.notify_one();
}

void WorkspaceSearch::refresh() {
    const std::lock_guard lock(mutex_);
    if (view_.folder.empty())
        return;
    ++scan_;
    ++query_;
    view_.index = IndexState::scanning;
    view_.error.clear();
    wake_.notify_one();
}

void WorkspaceSearch::search(Filter filter) {
    const std::lock_guard lock(mutex_);
    if (filter_ == filter)
        return;
    filter_ = std::move(filter);
    ++query_;
    query_after_ = Clock::now() + 110ms;
    view_.searching = view_.has_snapshot;
    view_.error.clear();
    wake_.notify_one();
}

void WorkspaceSearch::configure(LocalSettings settings, fs::path private_base) {
    const std::lock_guard lock(mutex_);
    settings_ = std::move(settings);
    private_base_ = std::move(private_base);
    ++configuration_;
    ++proposal_;
    ++transcript_;
    ++query_;
    proposal_request_.clear();
    transcript_request_.clear();
    view_.preview = {};
    view_.local = {};
    view_.local.busy = true;
    view_.local.requested_hardware = settings_.hardware;
    view_.searching = view_.has_snapshot;
    wake_.notify_one();
}

void WorkspaceSearch::propose_filters(std::string request) {
    if (request.empty())
        return;
    const std::lock_guard lock(mutex_);
    proposal_request_ = std::move(request);
    ++proposal_;
    view_.preview = {};
    view_.preview.busy = true;
    wake_.notify_one();
}

void WorkspaceSearch::cancel_proposal() {
    const std::lock_guard lock(mutex_);
    proposal_request_.clear();
    ++proposal_;
    view_.preview = {};
    wake_.notify_one();
}

void WorkspaceSearch::transcribe(std::u16string locator) {
    if (locator.empty())
        return;
    const std::lock_guard lock(mutex_);
    transcript_request_ = std::move(locator);
    ++transcript_;
    view_.local.transcribing = true;
    view_.local.message = "Transcribing locally…";
    wake_.notify_one();
}

void WorkspaceSearch::cancel_transcript() {
    const std::lock_guard lock(mutex_);
    transcript_request_.clear();
    ++transcript_;
    view_.local.transcribing = false;
    view_.local.message = "Transcript indexing cancelled.";
    wake_.notify_one();
}

SearchView WorkspaceSearch::view() const {
    const std::lock_guard lock(mutex_);
    return view_;
}

void WorkspaceSearch::run(std::stop_token stop) {
    std::optional<search::engine> engine;
    std::shared_ptr<const search::root> root;
    auto providers = std::make_unique<Providers>();
    uint64_t root_scope = 0;
    uint64_t scanned = 0;
    uint64_t queried = 0;
    uint64_t configured = 0;
    uint64_t proposed = 0;
    uint64_t transcribed = 0;
    struct SetupResult {
        uint64_t configuration;
        uint64_t scope;
        uint64_t scan;
        LocalReport report;
        std::unique_ptr<Providers> providers;
    };
    std::optional<SetupResult> setup_result;
    std::jthread setup;
    std::unique_lock lock(mutex_);
    while (!stop.stop_requested()) {
        const auto has_scan = [&] { return scanned != scan_ && view_.index == IndexState::scanning; };
        const auto has_query = [&] { return root && root_scope == scope_ && queried != query_; };
        const auto has_config = [&] { return !setup.joinable() && configured != configuration_; };
        const auto has_proposal = [&] { return !setup.joinable() && proposed != proposal_ && !proposal_request_.empty(); };
        const auto has_transcript = [&] { return !setup.joinable() && transcribed != transcript_ && !transcript_request_.empty(); };
        if (!wake_.wait(lock, stop, [&] {
                return setup_result || has_scan() || has_query() || has_config() || has_proposal() || has_transcript();
            }))
            break;

        if (setup_result) {
            // The producer has released its last locked publication before this
            // join. A stale completion cannot publish handles for another scope.
            setup.join();
            auto completed = std::move(*setup_result);
            setup_result.reset();
            if (completed.configuration == configuration_ && completed.scope == scope_) {
                if (completed.scan == scan_) {
                    providers = std::move(completed.providers);
                    completed.report.transcribing = view_.local.transcribing;
                    view_.local = std::move(completed.report);
                    if (view_.has_snapshot) {
                        ++query_;
                        view_.searching = true;
                    }
                } else {
                    view_.local.busy = false;
                }
            }
            continue;
        }

        if (has_scan()) {
            const auto request = scanned = scan_;
            const auto scope = scope_;
            const auto folder = view_.folder;
            lock.unlock();
            std::optional<search::root> latest;
            uint64_t skipped = 0;
            IndexState state = IndexState::unavailable;
            try {
                if (!engine)
                    engine.emplace(search::engine::open(PLANB_SEARCH_CAP_HYBRID));
                const auto path = utf16(utf8(folder));
                ScanPoll cancel{stop, mutex_, scan_, request};
                const planb_search_root_options options{sizeof(options), PLANB_SEARCH_ROOT_FOLDER,
                    path.data(), path.size(), ScanPoll::check, &cancel};
                latest.emplace(search::root::open(*engine, options));
                const planb_search_query_options all{sizeof(all), 0, nullptr, 0, nullptr, 0};
                skipped = search::query::open(*latest, all).info().skipped;
                state = latest->partial() ? IndexState::partial : IndexState::ready;
            } catch (const search::error& error) {
                if (error.result().code == PLANB_SEARCH_ACCESS_DENIED)
                    state = IndexState::denied;
            } catch (const std::exception&) {
                // The unavailable state covers invalid paths and local resource failures.
            }
            lock.lock();
            if (request != scan_ || stop.stop_requested())
                continue;
            if (scope != root_scope)
                providers = std::make_unique<Providers>();
            if (state == IndexState::ready || state == IndexState::partial) {
                root = std::make_shared<search::root>(std::move(*latest));
                root_scope = scope;
                view_.has_snapshot = true;
                view_.skipped = skipped;
                view_.searching = true;
                ++query_;
                ++configuration_;
            } else {
                root.reset();
                providers = std::make_unique<Providers>();
                ++configuration_;
                view_.has_snapshot = false;
                view_.searching = false;
                view_.matches = std::make_shared<const std::vector<Match>>();
            }
            view_.index = state;
            continue;
        }

        if (has_config()) {
            const auto request = configured = configuration_;
            const auto scope = scope_;
            const auto scan = scan_;
            const auto settings = settings_;
            const auto base = private_base_;
            const auto folder = root && root_scope == scope ? view_.folder : fs::path{};
            const auto snapshot = folder.empty() ? std::shared_ptr<const search::root>{} : root;
            view_.local.busy = true;
            // Release old profile handles before refreshing. Queries can use the
            // filename snapshot while the separate local providers settle.
            providers = std::make_unique<Providers>();
            setup = std::jthread([&, request, scope, scan, settings, base, folder, snapshot](std::stop_token done) {
                const Cancelled cancelled = [&] {
                    const std::lock_guard state_lock(mutex_);
                    return stop.stop_requested() || done.stop_requested() || configuration_ != request ||
                        scope_ != scope || scan_ != scan;
                };
                SetupResult result{request, scope, scan, {}, std::make_unique<Providers>()};
                result.report.requested_hardware = settings.hardware;
                result.report.requested_experimental_gpu = settings.experimental_gpu;
                try {
                    result.providers->refresh(settings, base, folder, snapshot.get(), cancelled);
                    result.report = result.providers->report();
                } catch (const std::exception&) {
                    result.report.message = "Some local providers could not open. Filename search remains available.";
                }
                const std::lock_guard state_lock(mutex_);
                setup_result.emplace(std::move(result));
                wake_.notify_one();
            });
            continue;
        }

        if (has_proposal()) {
            const auto request = proposed = proposal_;
            const auto configuration = configuration_;
            const auto input = proposal_request_;
            const Cancelled cancelled = [&] {
                const std::lock_guard state_lock(mutex_);
                return stop.stop_requested() || request != proposal_ || configuration != configuration_;
            };
            lock.unlock();
            FilterPreview proposal;
            try {
                proposal = providers->propose(input, cancelled);
            } catch (const std::exception&) {
                proposal.status = "The local filter model could not finish. Search text stays literal.";
            }
            lock.lock();
            if (request == proposal_) {
                view_.preview = std::move(proposal);
                view_.local.filters = providers->report().filters;
            }
            continue;
        }

        if (has_transcript()) {
            const auto request = transcribed = transcript_;
            const auto configuration = configuration_;
            const auto locator = transcript_request_;
            const Cancelled cancelled = [&] {
                const std::lock_guard state_lock(mutex_);
                return stop.stop_requested() || request != transcript_ || configuration != configuration_;
            };
            lock.unlock();
            std::string failure;
            try {
                providers->transcribe(locator, cancelled);
            } catch (const std::exception&) {
                failure = "Transcript indexing failed. The earlier index was preserved.";
            }
            lock.lock();
            if (request == transcript_) {
                view_.local = providers->report();
                if (!failure.empty()) view_.local.message = std::move(failure);
                if (view_.has_snapshot) ++query_;
            }
            continue;
        }

        if (Clock::now() < query_after_) {
            const auto pending = query_;
            wake_.wait_until(lock, stop, query_after_, [&] {
                return setup_result || pending != query_ || has_scan() || has_config() || has_proposal() || has_transcript();
            });
            continue;
        }
        const auto request = queried = query_;
        const auto scan = scan_;
        const auto filter = filter_;
        lock.unlock();

        std::vector<Match> matches;
        std::string failure;
        bool limited = false;
        const Cancelled cancelled = [&] {
            const std::lock_guard state_lock(mutex_);
            return request != query_ || (scan != scan_ && has_scan()) || stop.stop_requested();
        };
        try {
            const auto cursor = providers->query(*root, filter, request);
            for (;;) {
                if (cancelled()) {
                    planb_search_hybrid_cancel(cursor.get());
                    break;
                }
                planb_search_hybrid_event* raw = nullptr;
                const auto status = planb_search_hybrid_next(cursor.get(), 30, &raw);
                if (status.code == PLANB_SEARCH_TIMED_OUT)
                    continue;
                search::detail::check(status);
                const std::unique_ptr<planb_search_hybrid_event, decltype(&planb_search_hybrid_event_release)>
                    event(raw, planb_search_hybrid_event_release);
                if (!event)
                    break;
                planb_search_hybrid_event_info item{};
                item.size = sizeof(item);
                search::detail::check(planb_search_hybrid_event_get(event.get(), &item));
                if (item.type == PLANB_SEARCH_HYBRID_FINAL) {
                    limited = item.filename_health.state == PLANB_SEARCH_HYBRID_LIMITED ||
                        item.content_health.state == PLANB_SEARCH_HYBRID_LIMITED;
                    planb_search_hybrid_ai_event_info ai{};
                    ai.size = sizeof(ai);
                    search::detail::check(planb_search_hybrid_event_get_ai(event.get(), &ai));
                    providers->query_completed(item, ai);
                    break;
                }
                if (item.type == PLANB_SEARCH_HYBRID_ERROR)
                    failure = search_error(item.status.code);
                else
                    apply_match(matches, item, event.get());
            }
            if (!cancelled())
                providers->append_transcripts(filter, matches, cancelled);
        } catch (const search::error& error) {
            failure = search_error(error.result().code);
        } catch (const std::invalid_argument& error) {
            failure = safe_text(error.what());
        } catch (const std::exception&) {
            failure = "Search could not finish. Refresh the folder and try again.";
        }

        lock.lock();
        if (request == query_ && !stop.stop_requested()) {
            view_.matches = std::make_shared<const std::vector<Match>>(std::move(matches));
            view_.limited = limited;
            view_.searching = false;
            view_.error = std::move(failure);
            if (!setup.joinable()) {
                const auto updated = providers->report();
                view_.local.content = updated.content;
                view_.local.embedding = updated.embedding;
                view_.local.reranking = updated.reranking;
            }
        }
    }
}

} // namespace planb::app::desktop
