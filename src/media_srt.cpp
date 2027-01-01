// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "media.hpp"

#include <charconv>
#include <limits>

namespace planb::media {
namespace {

bool decimal(std::string_view text, uint64_t& value) {
    const auto* end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

bool timestamp(std::string_view text, uint64_t& value) {
    const auto colon = text.find(':');
    if (colon < 2 || colon == text.npos || text.size() - colon != 10 ||
        text[colon + 3] != ':' || text[colon + 6] != ',')
        return false;
    uint64_t hours, minutes, seconds, millis;
    if (!decimal(text.substr(0, colon), hours) || !decimal(text.substr(colon + 1, 2), minutes) ||
        !decimal(text.substr(colon + 4, 2), seconds) || !decimal(text.substr(colon + 7, 3), millis) ||
        minutes >= 60 || seconds >= 60 || hours > (std::numeric_limits<uint64_t>::max() - 3599999) / 3600000)
        return false;
    value = hours * 3600000 + minutes * 60000 + seconds * 1000 + millis;
    return true;
}

std::optional<std::string_view> line(std::string_view& input) {
    const auto newline = input.find('\n');
    if (newline == input.npos)
        return {};
    auto value = input.substr(0, newline);
    input.remove_prefix(newline + 1);
    if (value.ends_with('\r'))
        value.remove_suffix(1);
    return value;
}

} // namespace

std::optional<std::vector<Cue>> parse_srt(std::string_view input) {
    if (input.size() > transcript_limit)
        return {};
    std::vector<Cue> cues;
    uint64_t previous_end = 0;
    while (!input.empty()) {
        const auto number = line(input);
        const auto times = line(input);
        uint64_t position;
        if (!number || !times || !decimal(*number, position) || position != cues.size() + 1)
            return {};
        const auto separator = times->find(" --> ");
        Cue cue{};
        if (separator == times->npos || !timestamp(times->substr(0, separator), cue.start_ms) ||
            !timestamp(times->substr(separator + 5), cue.end_ms) ||
            cue.start_ms < previous_end || cue.end_ms <= cue.start_ms)
            return {};
        auto body = line(input);
        while (body && !body->empty()) {
            if (!cue.text.empty())
                cue.text.push_back('\n');
            cue.text.append(*body);
            body = line(input);
        }
        if (!body || !valid_utf8(cue.text))
            return {};
        previous_end = cue.end_ms;
        cues.push_back(std::move(cue));
    }
    return cues;
}

} // namespace planb::media
