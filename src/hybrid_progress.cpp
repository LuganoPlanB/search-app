// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "hybrid_progress.hpp"

#include <algorithm>
#include <numeric>
#include <utility>

namespace planb::hybrid {
namespace {

constexpr planb_search_status status(planb_search_code code) noexcept {
    return {code, PLANB_SEARCH_DOMAIN_SDK, 0, 0};
}

} // namespace

Progressive::Progressive(uint64_t query_id, size_t capacity, std::u16string term, uint32_t flags)
    : query_id_(query_id), merger_(std::move(term), flags) {
    for (auto &lane : lanes_)
        lane.queue.resize(capacity);
}

Progressive::~Progressive() {
    cancel();
    for (auto &worker : workers_)
        if (worker.joinable())
            worker.join();
}

void Progressive::start(Source filename, Source content, Source semantic, Ranker ranker, size_t pairs,
    OccurrenceAccess access) {
    std::array sources{std::move(filename), std::move(content), std::move(semantic)};
    ranker_ = std::move(ranker);
    access_ = std::move(access);
    pairs_ = pairs;
    for (size_t i = 0; i < sources.size(); ++i)
        if (sources[i])
            lanes_[i].health.state = PLANB_SEARCH_HYBRID_RUNNING;
    for (size_t i = 0; i < sources.size(); ++i)
        if (sources[i])
            workers_[i] = std::thread(&Progressive::run, this, i, std::move(sources[i]));
}

void Progressive::cancel() {
    {
        std::lock_guard lock(mutex_);
        if (cancelled_.exchange(true))
            return;
        for (auto &lane : lanes_)
            if (lane.interrupt)
                lane.interrupt(lane.context);
    }
    changed_.notify_all();
}

void Progressive::set_interrupt(size_t index, void (*cancel)(void *) noexcept, void *context) {
    std::lock_guard lock(mutex_);
    auto &lane = lanes_[index];
    lane.interrupt = cancel;
    lane.context = context;
    if (cancel && cancelled_.load())
        cancel(context);
}

Progressive::Writer::Interrupt::Interrupt(
    Writer &writer, void (*cancel)(void *) noexcept, void *context) : writer_(writer) {
    writer_.owner_.set_interrupt(writer_.index_, cancel, context);
}

Progressive::Writer::Interrupt::~Interrupt() {
    writer_.owner_.set_interrupt(writer_.index_, nullptr, nullptr);
}

bool Progressive::Writer::cancelled() const noexcept {
    return owner_.cancelled_.load();
}

bool Progressive::Writer::send(Hit hit, bool *admitted) {
    if (admitted)
        *admitted = false;
    if (cancelled())
        return false;
    if (!permits(hit))
        return !cancelled();
    const bool queued = owner_.push(index_, Packet{std::move(hit)});
    if (admitted)
        *admitted = queued;
    return queued;
}

bool Progressive::Writer::permits(const Hit &hit) const {
    return owner_.permits(hit);
}

bool Progressive::permits(const Hit &hit) const {
    return (!access_ || access_(hit.occurrence, hit.kind)) &&
        (!hit.semantic || !hit.semantic->current || hit.semantic->current());
}

bool Progressive::Writer::error(uint64_t root, planb_search_status result) {
    if (first_error_.code == PLANB_SEARCH_OK)
        first_error_ = result;
    return owner_.push(index_, Packet{std::nullopt, root, result});
}

void Progressive::Writer::scored(uint32_t pairs, planb_search_status result) {
    std::lock_guard lock(owner_.mutex_);
    owner_.lanes_.back().health = {result.code == PLANB_SEARCH_OK ?
        PLANB_SEARCH_HYBRID_COMPLETE : PLANB_SEARCH_HYBRID_FAILED, pairs, result};
}

bool Progressive::push(size_t index, Packet packet) {
    {
        std::unique_lock lock(mutex_);
        auto &lane = lanes_[index];
        changed_.wait(lock, [&] { return cancelled_.load() || lane.size < lane.queue.size(); });
        if (cancelled_.load())
            return false;
        if (packet.hit)
            ++lane.health.candidates;
        lane.queue[(lane.begin + lane.size) % lane.queue.size()] = std::move(packet);
        ++lane.size;
    }
    changed_.notify_all();
    return true;
}

void Progressive::run(size_t index, Source source) {
    Writer writer(*this, index);
    try {
        source(writer);
    } catch (const std::bad_alloc &) {
        static_cast<void>(writer.error(0, status(PLANB_SEARCH_OUT_OF_MEMORY)));
    } catch (...) {
        static_cast<void>(writer.error(0, status(PLANB_SEARCH_INTERNAL_ERROR)));
    }
    {
        std::lock_guard lock(mutex_);
        auto &health = lanes_[index].health;
        health.status = writer.first_error_;
        health.state = writer.first_error_.code != PLANB_SEARCH_OK ? PLANB_SEARCH_HYBRID_FAILED :
            writer.limited_ ? PLANB_SEARCH_HYBRID_LIMITED : PLANB_SEARCH_HYBRID_COMPLETE;
    }
    changed_.notify_all();
}

bool Progressive::retrieval_finished() const noexcept {
    return std::none_of(lanes_.begin(), lanes_.begin() + retrieval_lanes, [](const Lane &lane) {
        return lane.health.state == PLANB_SEARCH_HYBRID_RUNNING || lane.size;
    });
}

void Progressive::start_reranker() {
    rerank_started_ = true;
    if (!ranker_)
        return;
    std::vector<std::string> passages;
    for (size_t slot = 0; slot < order_.size() && passages.size() < pairs_; ++slot) {
        const auto &row = order_[slot]->second;
        if (row.exact_filename)
            continue;
        const auto *text = row.semantic ? &row.semantic->passage : row.content ? &row.content->passage : nullptr;
        if (text && !text->empty()) {
            passages.push_back(*text);
            rerank_slots_.push_back(slot);
        }
    }
    auto &health = lanes_.back().health;
    if (passages.empty()) {
        health.state = PLANB_SEARCH_HYBRID_COMPLETE;
        return;
    }
    health.state = PLANB_SEARCH_HYBRID_RUNNING;
    workers_.back() = std::thread([this, passages = std::move(passages)] {
        Writer writer(*this, retrieval_lanes);
        planb_search_status result{};
        std::vector<float> scores;
        try {
            result = ranker_(passages, scores, writer);
            if (result.code == PLANB_SEARCH_OK && scores.size() != passages.size())
                result = status(PLANB_SEARCH_INTERNAL_ERROR);
        } catch (const std::bad_alloc &) {
            result = status(PLANB_SEARCH_OUT_OF_MEMORY);
        } catch (...) {
            result = status(PLANB_SEARCH_INTERNAL_ERROR);
        }
        {
            std::lock_guard lock(mutex_);
            lanes_.back().health = {result.code == PLANB_SEARCH_OK ?
                PLANB_SEARCH_HYBRID_COMPLETE : PLANB_SEARCH_HYBRID_FAILED,
                result.code == PLANB_SEARCH_OK ? static_cast<uint32_t>(scores.size()) : 0, result};
            if (result.code == PLANB_SEARCH_OK)
                scores_ = std::move(scores);
        }
        changed_.notify_all();
    });
}

void Progressive::finish_reranking() {
    rerank_applied_ = true;
    if (scores_.empty())
        return;
    std::vector<size_t> ranking(scores_.size());
    std::iota(ranking.begin(), ranking.end(), 0);
    std::stable_sort(ranking.begin(), ranking.end(), [&](size_t left, size_t right) {
        return scores_[left] > scores_[right];
    });
    auto desired = order_;
    for (size_t i = 0; i < ranking.size(); ++i)
        desired[rerank_slots_[i]] = order_[rerank_slots_[ranking[i]]];
    for (size_t i = 0; i < desired.size(); ++i) {
        if (order_[i] == desired[i])
            continue;
        const auto moved = std::find(order_.begin() + i + 1, order_.end(), desired[i]);
        const auto &row = desired[i]->second;
        planb_search_hybrid_event_info info{};
        info.size = PLANB_SEARCH_HYBRID_EVENT_INFO_V1_SIZE;
        info.query_id = query_id_;
        info.type = PLANB_SEARCH_HYBRID_REORDER;
        info.anchor = row.anchor;
        info.root_id = row.occurrence.root_id;
        info.generation = row.occurrence.generation;
        info.sources = row.sources() | rerank_source;
        info.kind = row.kind;
        info.exact_filename = row.exact_filename;
        info.previous_position = static_cast<uint32_t>(moved - order_.begin());
        info.position = static_cast<uint32_t>(i);
        reorders_.push_back(info);
        std::rotate(order_.begin() + i, moved, moved + 1);
    }
}

void Progressive::emit(const Merger::Update &update, planb_search_hybrid_event &event) {
    const auto &row = update.entry->second;
    const auto previous = static_cast<uint32_t>(std::ranges::find(order_, update.entry) - order_.begin());
    order_ = merger_.ordered();
    const auto current = static_cast<uint32_t>(std::ranges::find(order_, update.entry) - order_.begin());

    auto &info = event.info;
    info.type = update.inserted ? PLANB_SEARCH_HYBRID_INSERT : PLANB_SEARCH_HYBRID_ENRICH;
    info.anchor = row.anchor;
    info.root_id = row.occurrence.root_id;
    info.generation = row.occurrence.generation;
    info.sources = row.sources();
    info.kind = row.kind;
    info.position = update.inserted ? current : previous;
    info.previous_position = info.position;
    info.exact_filename = row.exact_filename;
    event.basename.assign(row.basename.begin(), row.basename.end());
    event.basename.push_back(0);
    event.path.assign(row.occurrence.path.begin(), row.occurrence.path.end());
    event.path.push_back(0);
    event.content = row.content;
    if (row.semantic) {
        event.semantic = row.semantic;
        event.semantic->current = {};
    }

    if (!update.inserted && previous != current) {
        auto &reorder = reorders_.emplace_back(info);
        reorder.type = PLANB_SEARCH_HYBRID_REORDER;
        reorder.position = current;
    }
}

planb_search_status Progressive::next(uint32_t timeout_ms,
    std::unique_ptr<planb_search_hybrid_event> &out) {
    std::unique_lock reader(reader_, std::try_to_lock);
    if (!reader.owns_lock())
        return status(PLANB_SEARCH_BUSY);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        std::unique_lock lock(mutex_);
        if (!changed_.wait_until(lock, deadline, [&] {
                return cancelled_.load() || sent_final_ || !reorders_.empty() ||
                    lanes_[0].size || lanes_[1].size || lanes_[2].size ||
                    (retrieval_finished() && (!rerank_started_ ||
                        lanes_.back().health.state != PLANB_SEARCH_HYBRID_RUNNING));
            }))
            return status(PLANB_SEARCH_TIMED_OUT);
        if (cancelled_.load())
            return status(PLANB_SEARCH_CANCELLED);
        if (sent_final_)
            return status(PLANB_SEARCH_OK);

        auto event = std::make_unique<planb_search_hybrid_event>();
        auto &info = event->info;
        info.size = PLANB_SEARCH_HYBRID_EVENT_INFO_V1_SIZE;
        info.query_id = query_id_;
        if (!reorders_.empty()) {
            info = reorders_.front();
            reorders_.pop_front();
        } else if (retrieval_finished()) {
            if (!rerank_started_) {
                start_reranker();
                continue;
            }
            if (!rerank_applied_) {
                finish_reranking();
                if (!reorders_.empty())
                    continue;
            }
            sent_final_ = true;
            info.type = PLANB_SEARCH_HYBRID_FINAL;
        } else {
            auto index = preferred_;
            while (!lanes_[index].size)
                index = (index + 1) % retrieval_lanes;
            auto &lane = lanes_[index];
            auto packet = std::exchange(lane.queue[lane.begin], Packet{});
            lane.begin = (lane.begin + 1) % lane.queue.size();
            --lane.size;
            preferred_ = (index + 1) % retrieval_lanes;
            lock.unlock();
            changed_.notify_all();
            if (packet.hit) {
                if (!permits(*packet.hit))
                    continue;
                const auto update = merger_.offer(std::move(*packet.hit), access_);
                if (!update)
                    continue;
                emit(*update, *event);
            } else {
                info.type = PLANB_SEARCH_HYBRID_ERROR;
                info.root_id = packet.root;
                static constexpr std::array provider_sources{filename_source, content_source, semantic_source};
                info.sources = provider_sources[index];
                info.status = packet.error;
            }
            lock.lock();
            if (cancelled_.load())
                return status(PLANB_SEARCH_CANCELLED);
        }
        info.filename_health = lanes_[0].health;
        info.content_health = lanes_[1].health;
        event->semantic_health = lanes_[2].health;
        event->rerank_health = lanes_.back().health;
        out = std::move(event);
        return status(PLANB_SEARCH_OK);
    }
}

} // namespace planb::hybrid
