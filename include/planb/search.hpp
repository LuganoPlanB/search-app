// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PLANB_SEARCH_HPP
#define PLANB_SEARCH_HPP

#include <planb/search.h>

#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace planb::search {

class error : public std::runtime_error {
public:
    explicit error(planb_search_status result)
        : std::runtime_error("PlanB Search status " + std::to_string(result.code)), result_(result) {}

    [[nodiscard]] planb_search_status result() const noexcept { return result_; }

private:
    planb_search_status result_;
};

namespace detail {

inline void check(planb_search_status result) {
    if (result.code != PLANB_SEARCH_OK)
        throw error(result);
}

} // namespace detail

class engine {
public:
    [[nodiscard]] static engine open(uint64_t required_capabilities = 0) {
        const planb_search_engine_options options{PLANB_SEARCH_ENGINE_OPTIONS_V1_SIZE,
            PLANB_SEARCH_ABI_VERSION, required_capabilities, 0};
        planb_search_engine *result = nullptr;
        detail::check(planb_search_engine_open(&options, &result));
        return engine(result);
    }

    [[nodiscard]] planb_search_engine *get() const noexcept { return handle_.get(); }
    void shutdown() const noexcept { planb_search_engine_shutdown(get()); }

private:
    explicit engine(planb_search_engine *handle) : handle_(handle, planb_search_engine_release) {}
    std::unique_ptr<planb_search_engine, decltype(&planb_search_engine_release)> handle_;
};

class root {
public:
    [[nodiscard]] static root open(const engine &owner, const planb_search_root_options &options) {
        planb_search_root *result = nullptr;
        const auto status = planb_search_root_open(owner.get(), &options, &result);
        if (status.code != PLANB_SEARCH_PARTIAL)
            detail::check(status);
        return root(result, status.code == PLANB_SEARCH_PARTIAL);
    }

    [[nodiscard]] planb_search_root *get() const noexcept { return handle_.get(); }
    [[nodiscard]] bool partial() const noexcept { return partial_; }

private:
    root(planb_search_root *handle, bool partial)
        : handle_(handle, planb_search_root_release), partial_(partial) {}
    std::unique_ptr<planb_search_root, decltype(&planb_search_root_release)> handle_;
    bool partial_;
};

class query {
public:
    [[nodiscard]] static query open(const root &source, const planb_search_query_options &options) {
        planb_search_query *result = nullptr;
        detail::check(planb_search_query_open(source.get(), &options, &result));
        return query(result);
    }

    [[nodiscard]] planb_search_query *get() const noexcept { return handle_.get(); }
    void cancel() const noexcept { planb_search_query_cancel(get()); }

    [[nodiscard]] planb_search_query_info info() const {
        planb_search_query_info result{};
        result.size = PLANB_SEARCH_QUERY_INFO_V1_SIZE;
        detail::check(planb_search_query_get_info(get(), &result));
        return result;
    }

    [[nodiscard]] std::span<planb_search_hit> next(std::span<planb_search_hit> buffer,
        planb_search_cancel_fn cancel = nullptr, void *context = nullptr) const {
        size_t count = 0;
        detail::check(planb_search_query_next(get(), buffer.data(), buffer.size(), &count,
            cancel, context));
        return buffer.first(count);
    }

    [[nodiscard]] std::u16string name(planb_search_entry_id id) const {
        return text(planb_search_hit_name, id);
    }

    [[nodiscard]] std::u16string path(planb_search_entry_id id) const {
        return text(planb_search_hit_path, id);
    }

private:
    explicit query(planb_search_query *handle) : handle_(handle, planb_search_query_release) {}

    std::u16string text(decltype(&planb_search_hit_name) copy, planb_search_entry_id id) const {
        size_t required = 0;
        const auto measurement = copy(get(), id, nullptr, 0, &required);
        if (measurement.code != PLANB_SEARCH_BUFFER_TOO_SMALL)
            detail::check(measurement);
        std::vector<uint16_t> buffer(required);
        detail::check(copy(get(), id, buffer.data(), buffer.size(), &required));
        return {buffer.begin(), buffer.end() - 1};
    }

    std::unique_ptr<planb_search_query, decltype(&planb_search_query_release)> handle_;
};

class hybrid_event {
public:
    [[nodiscard]] explicit operator bool() const noexcept { return bool(handle_); }

    [[nodiscard]] planb_search_hybrid_event_info info() const {
        planb_search_hybrid_event_info result{};
        result.size = PLANB_SEARCH_HYBRID_EVENT_INFO_V1_SIZE;
        detail::check(planb_search_hybrid_event_get(handle_.get(), &result));
        return result;
    }

private:
    friend class hybrid_query;
    explicit hybrid_event(planb_search_hybrid_event *handle)
        : handle_(handle, planb_search_hybrid_event_release) {}
    std::unique_ptr<planb_search_hybrid_event, decltype(&planb_search_hybrid_event_release)> handle_;
};

class hybrid_query {
public:
    [[nodiscard]] static hybrid_query open(const planb_search_hybrid_options &options) {
        planb_search_hybrid_query *result = nullptr;
        detail::check(planb_search_hybrid_open(&options, &result));
        return hybrid_query(result);
    }

    [[nodiscard]] planb_search_hybrid_query *get() const noexcept { return handle_.get(); }
    void cancel() const noexcept { planb_search_hybrid_cancel(get()); }

    [[nodiscard]] hybrid_event next(uint32_t timeout_ms) const {
        planb_search_hybrid_event *result = nullptr;
        detail::check(planb_search_hybrid_next(get(), timeout_ms, &result));
        return hybrid_event(result);
    }

private:
    explicit hybrid_query(planb_search_hybrid_query *handle)
        : handle_(handle, planb_search_hybrid_release) {}
    std::unique_ptr<planb_search_hybrid_query, decltype(&planb_search_hybrid_release)> handle_;
};

} // namespace planb::search

#endif
