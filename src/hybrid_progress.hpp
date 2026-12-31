#pragma once

#include "hybrid_merge.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

struct planb_search_hybrid_event {
    planb_search_hybrid_event_info info{};
    std::vector<uint16_t> basename;
    std::vector<uint16_t> path;
    std::optional<planb::hybrid::ContentMatch> content;
};

namespace planb::hybrid {

class Progressive {
public:
    class Writer {
    public:
        [[nodiscard]] bool send(Hit hit);
        [[nodiscard]] bool error(uint64_t root, planb_search_status result);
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

    Progressive(uint64_t query_id, size_t capacity, std::u16string term, uint32_t filename_flags);
    ~Progressive();
    void start(Source filename, Source content);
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
    [[nodiscard]] bool finished() const noexcept;
    void set_interrupt(size_t lane, void (*cancel)(void *) noexcept, void *context);
    void emit(const Merger::Update &update, planb_search_hybrid_event &event);

    uint64_t query_id_;
    Merger merger_;
    std::vector<const Merger::Entry *> order_;
    std::optional<planb_search_hybrid_event_info> reorder_;
    bool sent_final_ = false;
    std::mutex reader_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::atomic<bool> cancelled_ = false;
    std::array<Lane, 2> lanes_;
    size_t preferred_ = 0;
    std::array<std::thread, 2> workers_;
};

} // namespace planb::hybrid
