#include "recoll_response.hpp"

#include <algorithm>
#include <charconv>

namespace planb::content {
namespace {

bool utf8_next(std::string_view text, size_t &offset, uint32_t &codepoint) noexcept {
    const auto first = static_cast<unsigned char>(text[offset++]);
    if (first < 0x80) {
        codepoint = first;
        return first != 0;
    }
    if (first < 0xc2 || first > 0xf4)
        return false;
    const size_t extra = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
    if (text.size() - offset < extra)
        return false;
    codepoint = first & (0x7f >> (extra + 1));
    for (size_t i = 0; i < extra; ++i) {
        const auto next = static_cast<unsigned char>(text[offset++]);
        if ((next & 0xc0) != 0x80)
            return false;
        codepoint = (codepoint << 6) | (next & 0x3f);
    }
    return (extra != 2 || codepoint >= 0x800) && (extra != 3 || codepoint >= 0x10000) &&
           (codepoint < 0xd800 || codepoint > 0xdfff) && codepoint <= 0x10ffff;
}

constexpr std::string_view base64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

bool decode_field(std::string_view encoded, std::string &value) {
    if (encoded.empty() || encoded.size() % 4)
        return false;
    value.reserve(encoded.size() / 4 * 3);
    for (size_t i = 0; i < encoded.size(); i += 4) {
        const auto a = base64.find(encoded[i]);
        const auto b = base64.find(encoded[i + 1]);
        if (a == std::string_view::npos || b == std::string_view::npos)
            return false;
        value.push_back(static_cast<char>((a << 2) | (b >> 4)));
        if (encoded[i + 2] == '=')
            return i + 4 == encoded.size() && encoded[i + 3] == '=' && (b & 15) == 0 && valid_utf8(value);
        const auto c = base64.find(encoded[i + 2]);
        if (c == std::string_view::npos)
            return false;
        value.push_back(static_cast<char>(((b & 15) << 4) | (c >> 2)));
        if (encoded[i + 3] == '=')
            return i + 4 == encoded.size() && (c & 3) == 0 && valid_utf8(value);
        const auto d = base64.find(encoded[i + 3]);
        if (d == std::string_view::npos)
            return false;
        value.push_back(static_cast<char>(((c & 3) << 6) | d));
    }
    return valid_utf8(value);
}

std::string_view take_word(std::string_view &row) noexcept {
    const auto start = row.find_first_not_of(' ');
    if (start == std::string_view::npos) {
        row = {};
        return {};
    }
    row.remove_prefix(start);
    const auto end = row.find(' ');
    const auto word = row.substr(0, end);
    row.remove_prefix(word.size());
    return word;
}

void decode_passage(ContentHit &hit) {
    auto encoded = std::move(hit.passage);
    hit.passage.clear();
    std::string_view text(encoded);
    const auto separator = text.find(" : ");
    if (separator != std::string_view::npos) {
        int32_t location = 0;
        const auto end = text.data() + separator;
        const auto result = std::from_chars(text.data(), end, location);
        if (result.ec == std::errc{} && result.ptr == end) {
            if (location > 0)
                hit.location = static_cast<uint32_t>(location);
            text.remove_prefix(separator + 3);
        }
    }
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n'))
        text.remove_suffix(1);

    // Recoll's plaintext highlighter escapes '<' and '&' once. Convert once
    // back to plain text and neutralize controls that can affect nearby text.
    for (size_t pos = 0; pos < text.size();) {
        const auto rest = text.substr(pos);
        if (rest.starts_with("&lt;")) {
            hit.passage.push_back('<');
            pos += 4;
        } else if (rest.starts_with("&amp;")) {
            hit.passage.push_back('&');
            pos += 5;
        } else {
            const auto start = pos;
            uint32_t cp = 0;
            if (!utf8_next(text, pos, cp))
                return; // The row decoder already validates the UTF-8.
            if (cp < 0x20 || (cp >= 0x7f && cp <= 0x9f) ||
                (cp >= 0x2028 && cp <= 0x202e) || (cp >= 0x2066 && cp <= 0x2069))
                hit.passage.push_back(' ');
            else
                hit.passage.append(text.substr(start, pos - start));
        }
    }
}

bool parse_row(std::string_view row, ContentHit &hit) {
    constexpr struct {
        std::string_view name;
        std::string ContentHit::*value;
    } fields[] = {{"url", &ContentHit::url}, {"ipath", &ContentHit::ipath},
        {"mtype", &ContentHit::mime_type}, {"title", &ContentHit::title},
        {"filename", &ContentHit::filename}, {"abstract", &ContentHit::passage}};
    for (;;) {
        const auto key = take_word(row);
        if (key.empty())
            break;
        std::string *field = nullptr;
        for (const auto &candidate : fields) {
            if (key == candidate.name) {
                field = &(hit.*candidate.value);
                break;
            }
        }
        if (!field || !field->empty() || !decode_field(take_word(row), *field))
            return false;
    }
    if (!hit.url.starts_with("file://") || hit.url.size() <= 7 || hit.mime_type.empty())
        return false;
    decode_passage(hit);
    return true;
}

std::string_view take_line(std::string_view &output) noexcept {
    const auto end = output.find('\n');
    if (end == std::string_view::npos)
        return {};
    auto line = output.substr(0, end);
    output.remove_prefix(end + 1);
    if (line.ends_with('\r'))
        line.remove_suffix(1);
    return line;
}

bool count_rows(std::string_view header, uint32_t offset, uint32_t limit, size_t &count) {
    const std::string_view prefix = "Printing at most ";
    if (offset > 0) {
        if (!header.starts_with(prefix))
            return false;
        header.remove_prefix(prefix.size());
    }
    if (header.empty())
        return false;
    const auto end = header.data() + header.size();
    int32_t number = 0;
    const auto parsed = std::from_chars(header.data(), end, number);
    if (parsed.ec != std::errc{})
        return false;
    header.remove_prefix(static_cast<size_t>(parsed.ptr - header.data()));
    if (offset > 0) {
        // Pinned recollq prints total - (offset + limit) in offset slices.
        if (header != " results from first " + std::to_string(offset) ||
            static_cast<int64_t>(number) + offset + limit < 0)
            return false;
        count = static_cast<size_t>(std::clamp<int64_t>(static_cast<int64_t>(number) + limit, 0, limit));
    } else {
        if (number < 0)
            return false;
        const auto total = static_cast<uint32_t>(number);
        if (total <= limit ? header != " results" : header != " results (printing  " + std::to_string(limit) + " max):")
            return false;
        count = std::min(total, limit);
    }
    return true;
}

} // namespace

bool valid_utf8(std::string_view text) noexcept {
    size_t i = 0;
    uint32_t codepoint = 0;
    while (i < text.size()) {
        if (!utf8_next(text, i, codepoint))
            return false;
    }
    return true;
}

std::string literal_terms(std::string_view text) {
    std::string terms;
    terms.reserve(text.size());
    bool separator = false;
    for (const unsigned char ch : text) {
        if (ch >= 0x80 || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
            (ch >= '0' && ch <= '9')) {
            if (separator)
                terms.push_back(' ');
            terms.push_back(static_cast<char>(ch));
            separator = false;
        } else {
            separator = !terms.empty();
        }
    }
    return terms;
}

bool parse_recoll_output(std::string_view output, uint32_t offset, uint32_t max_hits,
                         std::vector<ContentHit> &hits) {
    const auto query = take_line(output);
    if (!query.starts_with("Recoll query: "))
        return false;
    size_t count = 0;
    if (!count_rows(take_line(output), offset, max_hits, count))
        return false;
    hits.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        ContentHit hit;
        if (!parse_row(take_line(output), hit))
            return false;
        hits.push_back(std::move(hit));
    }
    return output.empty();
}

} // namespace planb::content
