// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "sync_state.hpp"

#include <algorithm>
#include <bit>
#include <istream>
#include <ostream>

namespace planb::content {
namespace {

constexpr std::string_view signature = "PLANBIDX\x02";
constexpr std::string_view legacy_signature = "PLANBIDX\x01";
constexpr uint64_t max_path_units = 32766;

void write_integer(std::ostream &out, uint64_t value, unsigned bytes = 8) {
    for (unsigned i = 0; i < bytes; ++i) {
        out.put(static_cast<char>(value & 0xff));
        value >>= 8;
    }
}

uint64_t read_integer(std::istream &in, unsigned bytes = 8) {
    uint64_t value = 0;
    for (unsigned i = 0; i < bytes; ++i)
        value |= uint64_t(static_cast<unsigned char>(in.get())) << (8 * i);
    return value;
}

void write_text(std::ostream &out, const std::u16string &text) {
    write_integer(out, text.size(), 2);
    for (const auto unit : text)
        write_integer(out, unit, 2);
}

std::u16string read_text(std::istream &in) {
    const auto count = read_integer(in, 2);
    if (!in || count == 0 || count > max_path_units) {
        in.setstate(std::ios::failbit);
        return {};
    }
    std::u16string text;
    text.reserve(static_cast<size_t>(count));
    for (uint64_t i = 0; i < count && in; ++i)
        text.push_back(static_cast<char16_t>(read_integer(in, 2)));
    return text;
}

FileIdentity read_identity(std::istream &in) {
    FileIdentity identity{};
    for (auto &id : identity)
        id = read_integer(in);
    return identity;
}

void write_identity(std::ostream &out, const FileIdentity &identity) {
    for (const auto id : identity)
        write_integer(out, id);
}

} // namespace

bool valid_source_part(std::u16string_view part) {
    return !part.empty() && part.back() != u'.' && part.back() != u' ' &&
        std::none_of(part.begin(), part.end(), [](char16_t ch) {
            return ch < 32 || std::u16string_view(u"\\/:\"<>|?*").find(ch) != std::u16string_view::npos;
        });
}

bool valid_relative_path(std::u16string_view path) {
    if (path.size() > max_path_units)
        return false;
    while (!path.empty()) {
        const auto end = path.find(u'\\');
        if (!valid_source_part(path.substr(0, end)))
            return false;
        if (end == std::u16string_view::npos)
            return true;
        path.remove_prefix(end + 1);
    }
    return false;
}

bool eligible_source(std::u16string_view path) {
    if (!valid_relative_path(path) || path.front() == u'.' || path.find(u"\\.") != path.npos)
        return false;
    const auto dot = path.rfind(u'.');
    const auto slash = path.rfind(u'\\');
    if (dot == path.npos || (slash != path.npos && dot < slash))
        return false;
    std::u16string extension(path.substr(dot + 1));
    for (auto &ch : extension)
        if (ch >= u'A' && ch <= u'Z')
            ch += u'a' - u'A';
    constexpr std::u16string_view types[] = {
        u"csv", u"docx", u"eml", u"epub", u"htm", u"html", u"md", u"odf", u"odp",
        u"ods", u"odt", u"pdf", u"pptx", u"rtf", u"txt", u"xlsx", u"xml", u"zip"
    };
    return std::find(std::begin(types), std::end(types), extension) != std::end(types);
}

bool journal_discontinuity(const JournalPosition &previous, const JournalPosition &current) {
    return previous.id != 0 &&
        (current.id != previous.id || previous.volume != current.volume || current.next < previous.next);
}

std::optional<SyncState> read_sync_state(std::istream &input) {
    std::string header(signature.size(), '\0');
    if (!input.read(header.data(), header.size()) || (header != signature && header != legacy_signature))
        return std::nullopt;
    const bool extended = header == signature;
    SyncState state;
    state.root = read_text(input);
    state.root_identity = read_identity(input);
    state.processed_generation = read_integer(input);
    state.index_commits = read_integer(input);
    if (extended) {
        state.coverage = static_cast<uint32_t>(read_integer(input, 4));
        state.journal.volume = read_integer(input);
        state.journal.id = read_integer(input);
        state.journal.next = std::bit_cast<int64_t>(read_integer(input));
    }
    const auto entries = read_integer(input);
    if (!input || state.coverage > 3 || state.root.find(u'\0') != state.root.npos)
        return std::nullopt;
    for (uint64_t i = 0; i < entries; ++i) {
        auto path = read_text(input);
        IndexedSource source;
        source.version.identity = read_identity(input);
        source.version.size = read_integer(input);
        source.version.written = read_integer(input);
        source.version.changed = read_integer(input);
        input.read(reinterpret_cast<char *>(source.fingerprint.data()), source.fingerprint.size());
        const auto source_state = read_integer(input, 1);
        const auto attempts = extended ? read_integer(input, 1) : 0;
        source.state = static_cast<SourceState>(source_state);
        source.attempts = static_cast<uint8_t>(attempts);
        if (!input || source_state > static_cast<uint8_t>(extended ? SourceState::pending_removal : SourceState::indexed) ||
            attempts > sync_attempt_limit || !eligible_source(path) ||
            !state.sources.emplace(std::move(path), source).second)
            return std::nullopt;
    }
    if (input.peek() != std::char_traits<char>::eof() || input.bad())
        return std::nullopt;
    return state;
}

bool write_sync_state(std::ostream &output, const SyncState &state) {
    output.write(signature.data(), signature.size());
    write_text(output, state.root);
    write_identity(output, state.root_identity);
    write_integer(output, state.processed_generation);
    write_integer(output, state.index_commits);
    write_integer(output, state.coverage, 4);
    write_integer(output, state.journal.volume);
    write_integer(output, state.journal.id);
    write_integer(output, std::bit_cast<uint64_t>(state.journal.next));
    write_integer(output, state.sources.size());
    for (const auto &[path, source] : state.sources) {
        write_text(output, path);
        write_identity(output, source.version.identity);
        write_integer(output, source.version.size);
        write_integer(output, source.version.written);
        write_integer(output, source.version.changed);
        output.write(reinterpret_cast<const char *>(source.fingerprint.data()), source.fingerprint.size());
        write_integer(output, static_cast<uint8_t>(source.state), 1);
        write_integer(output, source.attempts, 1);
    }
    return output.good();
}

} // namespace planb::content
