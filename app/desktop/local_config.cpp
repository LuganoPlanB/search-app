// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "local_config.hpp"
#include "../neural_profiles.hpp"
#include "../source_file.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <charconv>
#include <iomanip>
#include <random>
#include <sstream>
#include <stdexcept>

#ifdef _WIN32
#include <shellapi.h>
#endif

namespace planb::app::desktop {
namespace {

bool local_absolute(const fs::path& path) {
    if (!path.is_absolute())
        return false;
#ifdef _WIN32
    const auto name = path.root_name().native();
    return name.size() == 2 && name[1] == L':' && ((name[0] >= L'A' && name[0] <= L'Z') ||
        (name[0] >= L'a' && name[0] <= L'z'));
#else
    return true;
#endif
}

bool linked(const fs::path& path) {
    if (fs::is_symlink(fs::symlink_status(path)))
        return true;
#ifdef _WIN32
    auto attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    return false;
#endif
}

bool plain_setting(std::string_view value) {
    return value.size() <= 8192 && valid_utf8(value) && std::ranges::none_of(value, [](unsigned char ch) {
        return ch < 32 || ch == 127;
    });
}

bool local_value(const std::string& value) {
    return value.empty() || (plain_setting(value) && local_absolute(native_path(value)));
}

bool present(const QualifiedArtifact& artifact) {
    return !artifact.path.empty() || !artifact.bytes.empty() || !artifact.digest.empty();
}

template<class Value, class Stream>
bool settings_fields(Stream& stream, Value& values) {
    const auto value = [&](auto& data) -> bool {
        if constexpr (std::is_base_of_v<std::istream, Stream>)
            return bool(stream >> std::quoted(data));
        else
            return bool(stream << std::quoted(data) << '\n');
    };
    const auto artifact = [&](auto& item) { return value(item.path) && value(item.bytes) && value(item.digest); };
    return value(values.recoll_bundle) && value(values.runtime) && value(values.embedding_directory) &&
        value(values.reranker_directory) && value(values.filter_model) && value(values.speech_model) &&
        artifact(values.providers[0]) && artifact(values.providers[1]) && artifact(values.transcribe) &&
        value(values.transcribe_version);
}

std::string suffix(const fs::path& path) {
    auto result = utf8(path.extension());
    for (auto& ch : result)
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
    return result;
}

bool previewable(const fs::path& path) {
    constexpr std::array allowed{".txt", ".md", ".pdf", ".docx", ".xlsx", ".pptx", ".odt", ".ods",
        ".odp", ".csv", ".jpg", ".jpeg", ".png", ".webp", ".tif", ".tiff", ".zip", ".epub"};
    return std::ranges::find(allowed, suffix(path)) != allowed.end() || supported_media(path);
}

} // namespace

std::optional<uint64_t> artifact_size(const QualifiedArtifact& artifact) {
    uint64_t bytes = 0;
    const auto first = artifact.bytes.data();
    const auto last = first + artifact.bytes.size();
    const auto parsed = std::from_chars(first, last, bytes);
    if (artifact.path.empty() || !local_value(artifact.path) || parsed.ec != std::errc{} ||
        parsed.ptr != last || !bytes || artifact.digest.size() != 64 ||
        artifact.digest.find_first_not_of("0123456789abcdef") != std::string::npos)
        return std::nullopt;
    return bytes;
}

std::string validate_settings(const LocalSettings& values) {
    for (const auto* path : {&values.recoll_bundle, &values.runtime, &values.embedding_directory,
            &values.reranker_directory, &values.filter_model, &values.speech_model,
            &values.openvino_runtime, &values.experimental_embedding_directory, &values.experimental_reranker_directory})
        if (!local_value(*path))
            return "Use an absolute local path for each configured input.";
    for (const auto& artifact : values.providers)
        if (present(artifact) && !artifact_size(artifact))
            return "A provider needs an absolute DLL path, byte count and lowercase SHA-256 from its manifest.";
    if ((present(values.transcribe) || !values.transcribe_version.empty() || values.speech != ModelChoice::off) &&
        (!artifact_size(values.transcribe) || values.transcribe_version.empty() ||
            values.transcribe_version.size() > 63 || !plain_setting(values.transcribe_version)))
        return "Transcription needs the approved CLI path, release version, bytes and SHA-256.";
    return {};
}

LocalSettings read_settings(const fs::path& private_base) {
    if (private_base.empty())
        return {};
    const auto path = private_base / "settings-v1.txt";
    if (!fs::exists(path))
        return {};
    if (linked(path) || !fs::is_regular_file(path) || fs::file_size(path) > 160 * 1024)
        throw std::runtime_error("Saved settings could not be read.");
    std::ifstream file(path, std::ios::binary);
    std::string version;
    std::array<int, 4> picks{};
    LocalSettings values;
    if (!(file >> version >> values.hardware >> picks[0] >> picks[1] >> picks[2] >> picks[3]) ||
        (version != "planb-settings-1" && version != "planb-settings-2") || !settings_fields(file, values))
        throw std::runtime_error("Saved settings could not be read.");
    if (version == "planb-settings-2" && !(file >> values.experimental_gpu >> std::quoted(values.openvino_runtime)
            >> std::quoted(values.experimental_embedding_directory) >> std::quoted(values.experimental_reranker_directory)))
        throw std::runtime_error("Saved accelerator settings could not be read.");
    for (size_t i = 0; i < picks.size(); ++i)
        if (picks[i] < 0 || picks[i] > (i != 2 && (version == "planb-settings-2" || i == 3) ? 3 : 2))
            throw std::runtime_error("Saved settings contain an unknown model option.");
    values.embedding = static_cast<ModelChoice>(picks[0]);
    values.reranking = static_cast<ModelChoice>(picks[1]);
    values.filters = static_cast<ModelChoice>(picks[2]);
    values.speech = static_cast<ModelChoice>(picks[3]);
    if (const auto invalid = validate_settings(values); !invalid.empty())
        throw std::runtime_error(invalid);
    return values;
}

void write_settings(const fs::path& private_base, const LocalSettings& values) {
    if (const auto invalid = validate_settings(values); !invalid.empty())
        throw std::runtime_error(invalid);
    if (private_base.empty() || !local_absolute(private_base) || linked(private_base))
        throw std::runtime_error("The private settings folder is unavailable.");
    fs::create_directories(private_base);
    const auto target = private_base / "settings-v1.txt";
    const auto stage = private_base / ("settings-" + std::to_string(std::random_device{}()));
    if (!fs::create_directory(stage))
        throw std::runtime_error("The private settings file is busy.");
    const auto pending = stage / "settings-v1.txt";
    try {
        std::ofstream file(pending, std::ios::binary);
        file << "planb-settings-2\n" << values.hardware << ' ' << static_cast<int>(values.embedding) << ' '
            << static_cast<int>(values.reranking) << ' ' << static_cast<int>(values.filters) << ' '
            << static_cast<int>(values.speech) << '\n';
        const auto written = settings_fields(file, values);
        file << values.experimental_gpu << '\n' << std::quoted(values.openvino_runtime) << '\n'
             << std::quoted(values.experimental_embedding_directory) << '\n'
             << std::quoted(values.experimental_reranker_directory) << '\n';
        file.close();
        if (!written || !file || linked(target))
            throw std::runtime_error("The private settings file could not be saved.");
#ifdef _WIN32
        if (!MoveFileExW(pending.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("The private settings file could not be saved.");
#else
        fs::rename(pending, target);
#endif
    } catch (...) {
        std::error_code error;
        fs::remove(pending, error);
        fs::remove(stage, error);
        throw;
    }
    std::error_code error;
    fs::remove(stage, error);
}

fs::path private_scope(const fs::path& base, const fs::path& root) {
    if (base.empty() || root.empty() || !local_absolute(root) || linked(base))
        throw std::runtime_error("A local private index folder is unavailable.");
    const auto private_base = fs::weakly_canonical(base);
    const auto canonical_root = fs::canonical(root);
    if (inside(canonical_root, private_base) || inside(private_base, canonical_root))
        throw std::runtime_error("Keep the private index outside the folder being searched.");
    const auto text = canonical_root.u16string();
    // Directory partition only. The exact native scope in scope.txt is checked
    // on every binding; an identifier collision never reuses a different index.
    uint64_t partition = 14695981039346656037ull;
    for (const auto unit : text) {
        partition ^= unit;
        partition *= 1099511628211ull;
    }
    const auto profiles = private_base / "profiles";
    const auto scope = profiles / std::to_string(partition);
    if (linked(profiles) || linked(scope))
        throw std::runtime_error("The private index folder is linked elsewhere.");
    fs::create_directories(profiles);
    const auto identity = scope / "scope.txt";
    const auto root_text = utf8(canonical_root);
    if (fs::create_directory(scope)) {
        std::ofstream marker(identity, std::ios::binary);
        marker << root_text;
        marker.close();
        if (!marker)
            throw std::runtime_error("Could not bind the private index to this folder.");
    }
    if (linked(identity) || !fs::is_regular_file(identity) || fs::file_size(identity) != root_text.size())
        throw std::runtime_error("The private index has an invalid folder identity.");
    std::ifstream marker(identity, std::ios::binary);
    const std::string stored((std::istreambuf_iterator<char>(marker)), std::istreambuf_iterator<char>());
    if (stored != root_text)
        throw std::runtime_error("The private index belongs to a different folder.");
    for (const auto* component : {"recoll", "semantic", "transcripts", semantic_store(PLANB_LLM_OPENVINO_NPU),
                                  semantic_store(PLANB_LLM_OPENVINO_GPU)})
        if (linked(scope / component))
            throw std::runtime_error("A private index store is linked elsewhere.");
    return scope;
}

std::optional<fs::path> selected_file(const fs::path& root, std::u16string_view locator) {
    try {
        if (!local_absolute(root) || locator.empty() || std::ranges::any_of(locator, [](char16_t ch) {
                return ch < 32 || ch == 127 || ch == u':';
            }))
            return std::nullopt;
#ifdef _WIN32
        fs::path relative(locator);
#else
        std::string bytes;
        for (size_t i = 0; i < locator.size(); ++i) {
            const auto code = static_cast<uint32_t>(locator[i]);
            if (code >= 0xd800 && code <= 0xdbff && i + 1 < locator.size() &&
                locator[i + 1] >= 0xdc00 && locator[i + 1] <= 0xdfff) {
                append_utf8(bytes, 0x10000 + ((code - 0xd800) << 10) + (locator[++i] - 0xdc00));
            } else if (code >= 0xdc80 && code <= 0xdcff) {
                bytes += static_cast<char>(code - 0xdc00);
            } else if (code >= 0xd800 && code <= 0xdfff) {
                return std::nullopt;
            } else {
                append_utf8(bytes, code);
            }
        }
        fs::path relative(bytes);
#endif
        if (relative.has_root_path())
            return std::nullopt;
        const auto canonical_root = fs::canonical(root);
        if (!inside(canonical_root, root) || !inside(root, canonical_root) || linked(root))
            return std::nullopt;
        auto candidate = canonical_root;
        for (const auto& part : relative) {
            if (part.empty() || part == "." || part == "..")
                return std::nullopt;
            candidate /= part;
            if (linked(candidate))
                return std::nullopt;
        }
        if (!fs::is_regular_file(candidate) || !std::ifstream(candidate, std::ios::binary))
            return std::nullopt;
        const auto canonical = fs::canonical(candidate);
        if (!inside(canonical_root, canonical) || !inside(canonical, candidate) || !inside(candidate, canonical))
            return std::nullopt;
        return canonical;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

FileLauncher system_launcher() {
    return [](const fs::path& path) {
#ifdef _WIN32
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr,
            SW_SHOWNORMAL)) > 32;
#else
        std::string url = "file://";
        constexpr char hex[] = "0123456789ABCDEF";
        for (const unsigned char ch : path.native()) {
            if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                ch == '/' || ch == '.' || ch == '-' || ch == '_') {
                url += static_cast<char>(ch);
            } else {
                url += '%';
                url += hex[ch >> 4];
                url += hex[ch & 15];
            }
        }
        return SDL_OpenURL(url.c_str());
#endif
    };
}

bool open_selected(const fs::path& root, std::u16string_view locator, const FileLauncher& launch) {
    const auto path = selected_file(root, locator);
    return path && previewable(*path) && launch && launch(*path);
}

bool supported_media(const fs::path& path) {
    constexpr std::array allowed{".aac", ".aiff", ".flac", ".m4a", ".mkv", ".mov", ".mp3", ".mp4",
        ".ogg", ".opus", ".wav", ".webm"};
    return std::ranges::find(allowed, suffix(path)) != allowed.end();
}

std::string safe_text(std::string_view input, size_t max_bytes) {
    std::string result;
    for (size_t i = 0; i < input.size() && i < max_bytes;) {
        const auto count = scalar_size(input, i);
        const auto ch = static_cast<unsigned char>(input[i]);
        if (!count) {
            result += "�";
            ++i;
        } else if (count > max_bytes - i) {
            break;
        } else {
            // Text never becomes markup or a link. Display control bytes without
            // allowing them to change line direction or hide the surrounding text.
            const auto scalar = input.substr(i, count);
            if (count == 1 && (ch < 32 || ch == 127) && ch != '\n') {
                result += ' ';
            } else if (scalar == "\u202a" || scalar == "\u202b" || scalar == "\u202c" || scalar == "\u202d" ||
                scalar == "\u202e" || scalar == "\u2066" || scalar == "\u2067" || scalar == "\u2068" || scalar == "\u2069") {
                result += "�";
            } else {
                result.append(scalar);
            }
            i += count;
        }
    }
    return result;
}

} // namespace planb::app::desktop
