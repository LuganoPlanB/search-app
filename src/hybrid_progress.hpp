// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "hybrid_merge.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

struct planb_search_hybrid_event {
    planb_search_hybrid_event_info info{};
    std::vector<uint16_t> basename;
    std::vector<uint16_t> path;
    std::optional<planb::hybrid::ContentMatch> content;
    std::optional<planb::hybrid::SemanticMatch> semantic;
    planb_search_hybrid_health semantic_health{};
    planb_search_hybrid_health rerank_health{};
};

namespace planb::hybrid {

class Progressive {
public:
    class Writer {
    public:
        [[nodiscard]] bool send(Hit hit, bool *admitted = nullptr);
        [[nodiscard]] bool permits(const Hit &hit) const;
        [[nodiscard]] bool error(uint64_t root, planb_search_status result);
        void scored(uint32_t pairs, planb_search_status result);
        [[nodiscard]] bool cancelled() const noexcept;
        void limited() noexcept { limited_ = true; }

        class Interrupt {
        public:
            Interrupt(Writer &writer, void (*cancel)(void *) noexcept, void *context);
            ~Interrupt();
            Interrupt(const Interrupt &) = delete;
            Interrupt &operator=(const Interrupt &) = delete;

        private:
            Writer &writer_;
        };

    private:
        friend class Progressive;
        Writer(Progressive &owner, size_t index) : owner_(owner), index_(index) {}
        Progressive &owner_;
        size_t index_;
        bool limited_ = false;
        planb_search_status first_error_{};
    };

    using Source = std::function<void(Writer &)>;
    using Ranker = std::function<planb_search_status(const std::vector<std::string> &,
        std::vector<float> &, Writer &)>;

    Progressive(uint64_t query_id, size_t capacity, std::u16string term, uint32_t filename_flags);
    ~Progressive();
    void start(Source filename, Source content, Source semantic = {}, Ranker ranker = {}, size_t pairs = 0,
        OccurrenceAccess access = {});
    void cancel();
    [[nodiscard]] planb_search_status next(uint32_t timeout_ms,
        std::unique_ptr<planb_search_hybrid_event> &out);

private:
    struct Packet {
        std::optional<Hit> hit;
        uint64_t root = 0;
        planb_search_status error{};
    };

    struct Lane {
        std::vector<Packet> queue;
        size_t begin = 0;
        size_t size = 0;
        planb_search_hybrid_health health{};
        void (*interrupt)(void *) noexcept = nullptr;
        void *context = nullptr;
    };

    bool push(size_t lane, Packet packet);
    void run(size_t lane, Source source);
    [[nodiscard]] bool retrieval_finished() const noexcept;
    [[nodiscard]] bool permits(const Hit &hit) const;
    void start_reranker();
    void finish_reranking();
    void set_interrupt(size_t lane, void (*cancel)(void *) noexcept, void *context);
    void emit(const Merger::Update &update, planb_search_hybrid_event &event);

    uint64_t query_id_;
    Merger merger_;
    std::vector<const Merger::Entry *> order_;
    std::deque<planb_search_hybrid_event_info> reorders_;
    Ranker ranker_;
    OccurrenceAccess access_;
    size_t pairs_ = 0;
    std::vector<size_t> rerank_slots_;
    std::vector<float> scores_;
    bool rerank_started_ = false;
    bool rerank_applied_ = false;
    bool sent_final_ = false;
    std::mutex reader_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::atomic<bool> cancelled_ = false;
    static constexpr size_t retrieval_lanes = 3;
    std::array<Lane, retrieval_lanes + 1> lanes_;
    size_t preferred_ = 0;
    std::array<std::thread, retrieval_lanes + 1> workers_;
};

} // namespace planb::hybrid
