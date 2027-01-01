// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace planb::app {

namespace fs = std::filesystem;

inline fs::path native_path(std::string_view text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

inline std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

inline std::vector<uint16_t> utf16(std::string_view value) {
    const auto text = native_path(value).u16string();
    return {text.begin(), text.end()};
}

inline void append_utf8(std::string& output, uint32_t scalar) {
    if (scalar < 0x80) {
        output += static_cast<char>(scalar);
    } else if (scalar < 0x800) {
        output += static_cast<char>(0xc0 | (scalar >> 6));
        output += static_cast<char>(0x80 | (scalar & 0x3f));
    } else if (scalar < 0x10000) {
        output += static_cast<char>(0xe0 | (scalar >> 12));
        output += static_cast<char>(0x80 | ((scalar >> 6) & 0x3f));
        output += static_cast<char>(0x80 | (scalar & 0x3f));
    } else {
        output += static_cast<char>(0xf0 | (scalar >> 18));
        output += static_cast<char>(0x80 | ((scalar >> 12) & 0x3f));
        output += static_cast<char>(0x80 | ((scalar >> 6) & 0x3f));
        output += static_cast<char>(0x80 | (scalar & 0x3f));
    }
}

inline std::string display(const uint16_t* units, size_t count) {
    std::string output;
    for (size_t i = 0; i < count; ++i) {
        uint32_t scalar = units[i];
        if (scalar >= 0xd800 && scalar <= 0xdbff && i + 1 < count &&
            units[i + 1] >= 0xdc00 && units[i + 1] <= 0xdfff) {
            scalar = 0x10000 + ((scalar - 0xd800) << 10) + (units[++i] - 0xdc00);
        } else if (scalar >= 0xd800 && scalar <= 0xdfff) {
            scalar = 0xfffd;
        }
        append_utf8(output, scalar);
    }
    return output;
}

// Return the length of one valid UTF-8 scalar or zero for a malformed byte.
inline size_t scalar_size(std::string_view input, size_t position) {
    const auto first = static_cast<unsigned char>(input[position]);
    if (first < 0x80)
        return 1;
    const size_t count = first < 0xc2 ? 0 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : first < 0xf5 ? 4 : 0;
    if (!count || input.size() - position < count)
        return 0;
    const auto second = static_cast<unsigned char>(input[position + 1]);
    if ((first == 0xe0 && second < 0xa0) || (first == 0xed && second >= 0xa0) ||
        (first == 0xf0 && second < 0x90) || (first == 0xf4 && second >= 0x90))
        return 0;
    for (size_t i = 1; i < count; ++i)
        if ((static_cast<unsigned char>(input[position + i]) & 0xc0) != 0x80)
            return 0;
    return count;
}

inline bool valid_utf8(std::string_view value) {
    for (size_t i = 0; i < value.size();) {
        const auto count = scalar_size(value, i);
        if (!count || value[i] == '\0')
            return false;
        i += count;
    }
    return true;
}

inline std::string quote(std::string_view value) {
    const char hex[] = "0123456789abcdef";
    std::string json = "\"";
    for (size_t i = 0; i < value.size();) {
        const auto count = scalar_size(value, i);
        if (!count) {
            json += "\\ufffd";
            ++i;
            continue;
        }
        const auto byte = static_cast<unsigned char>(value[i]);
        if (byte < 0x20) {
            json += "\\u00";
            json += hex[byte >> 4];
            json += hex[byte & 15];
        } else {
            if (byte == '"' || byte == '\\')
                json += '\\';
            json.append(value.substr(i, count));
        }
        i += count;
    }
    return json + '"';
}

} // namespace planb::app
