#include "hybrid_progress.hpp"

#include <algorithm>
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

void Progressive::start(Source filename, Source content) {
    const bool use_content = static_cast<bool>(content);
    lanes_[0].health.state = PLANB_SEARCH_HYBRID_RUNNING;
    if (use_content)
        lanes_[1].health.state = PLANB_SEARCH_HYBRID_RUNNING;
    workers_[0] = std::thread(&Progressive::run, this, 0, std::move(filename));
    if (use_content)
        workers_[1] = std::thread(&Progressive::run, this, 1, std::move(content));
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

bool Progressive::Writer::send(Hit hit) {
    return owner_.push(index_, Packet{std::move(hit)});
}

bool Progressive::Writer::error(uint64_t root, planb_search_status result) {
    if (first_error_.code == PLANB_SEARCH_OK)
        first_error_ = result;
    return owner_.push(index_, Packet{std::nullopt, root, result});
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

bool Progressive::finished() const noexcept {
    return std::ranges::none_of(lanes_, [](const Lane &lane) {
        return lane.health.state == PLANB_SEARCH_HYBRID_RUNNING || lane.size;
    });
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

    if (!update.inserted && previous != current) {
        reorder_ = info;
        reorder_->type = PLANB_SEARCH_HYBRID_REORDER;
        reorder_->position = current;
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
                return cancelled_.load() || sent_final_ || reorder_ ||
                    lanes_[0].size || lanes_[1].size || finished();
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
        if (reorder_) {
            info = *std::exchange(reorder_, std::nullopt);
        } else if (finished()) {
            sent_final_ = true;
            info.type = PLANB_SEARCH_HYBRID_FINAL;
        } else {
            const auto index = lanes_[preferred_].size ? preferred_ : 1 - preferred_;
            auto &lane = lanes_[index];
            auto packet = std::exchange(lane.queue[lane.begin], Packet{});
            lane.begin = (lane.begin + 1) % lane.queue.size();
            --lane.size;
            preferred_ = 1 - index;
            lock.unlock();
            changed_.notify_all();
            if (packet.hit) {
                const auto update = merger_.offer(std::move(*packet.hit));
                if (!update)
                    continue;
                emit(*update, *event);
            } else {
                info.type = PLANB_SEARCH_HYBRID_ERROR;
                info.root_id = packet.root;
                info.sources = index == 0 ? filename_source : content_source;
                info.status = packet.error;
            }
            lock.lock();
            if (cancelled_.load())
                return status(PLANB_SEARCH_CANCELLED);
        }
        info.filename_health = lanes_[0].health;
        info.content_health = lanes_[1].health;
        out = std::move(event);
        return status(PLANB_SEARCH_OK);
    }
}

} // namespace planb::hybrid
