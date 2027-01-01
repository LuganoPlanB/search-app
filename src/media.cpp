// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "media.hpp"

#include "content.hpp"
#include "models_internal.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <array>

namespace planb::media {

using content::status;

namespace {
planb_search_status cli_error(planb_search_code code, int32_t detail) {
    return status(code, PLANB_SEARCH_DOMAIN_MEDIA, detail);
}

bool production_help(std::string_view text) {
    constexpr std::array<std::string_view, 6> required{
        "Production transcription with whisper.cpp", "--format {srt,txt}",
        "--offline ", "--model MODEL ", "--output-dir OUTPUT_DIR", "--device DEVICE "};
    return std::all_of(required.begin(), required.end(), [text](std::string_view item) {
        return text.find(item) != text.npos;
    });
}

} // namespace

bool valid_utf8(std::string_view value) {
    std::size_t offset = 0;
    uint32_t codepoint = 0;
    while (offset < value.size())
        if (!text::utf8_next(value, offset, codepoint))
            return false;
    return !value.empty();
}

planb_search_status verify_cli(const planb_search_media_cli& cli, std::stop_token stop,
                               fs::path& executable) {
    constexpr uint64_t executable_limit = 128 * 1024 * 1024;
    if (cli.reserved || !cli.path || !cli.release_version || !cli.sha256 ||
        !cli.bytes || cli.bytes > executable_limit)
        return status(PLANB_SEARCH_INVALID_ARGUMENT);

    const std::string_view version(cli.release_version);
    const std::string_view digest(cli.sha256);
    if (version.empty() || version.size() >= PLANB_SEARCH_MEDIA_VERSION_CAPACITY ||
        version.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz.+-") != version.npos ||
        digest.size() != 64 || digest.find_first_not_of("0123456789abcdef") != digest.npos ||
        !valid_utf8(cli.path))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);

    const auto path = llm::detail::utf8_path(cli.path);
    if (!local_path(path))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    if (!fs::exists(path))
        return cli_error(PLANB_SEARCH_UNSUPPORTED, PLANB_SEARCH_MEDIA_CLI_MISSING);
    executable = fs::canonical(path);
    if (!local_path(executable) || !fs::is_regular_file(executable))
        return cli_error(PLANB_SEARCH_ACCESS_DENIED, PLANB_SEARCH_MEDIA_CLI_IDENTITY);
    try {
        llm::detail::verify_file(executable, {"", cli.bytes, cli.sha256}, stop);
    } catch (const llm::ModelError& error) {
        if (error.code() == llm::ModelErrorCode::cancelled)
            return status(PLANB_SEARCH_CANCELLED);
        return cli_error(PLANB_SEARCH_ACCESS_DENIED, PLANB_SEARCH_MEDIA_CLI_IDENTITY);
    }
    return status(PLANB_SEARCH_OK);
}

namespace {
planb_search_status probe(const planb_search_media_cli& cli, planb_search_media_capability& out) {
    fs::path executable;
    const auto identity = verify_cli(cli, {}, executable);
    if (identity.code != PLANB_SEARCH_OK)
        return identity;
    ProcessOutput help;
    const auto result = run_process(executable, {fs::path("--help").native()}, executable.parent_path(),
                                    std::chrono::seconds(5), {}, help);
    if (result.code != PLANB_SEARCH_OK)
        return result;
    if (help.exit_code || !production_help(help.text))
        return cli_error(PLANB_SEARCH_UNSUPPORTED, PLANB_SEARCH_MEDIA_CLI_INCOMPATIBLE);

    out.flags = PLANB_SEARCH_MEDIA_OFFLINE_GGML_SRT;
    const std::string_view version(cli.release_version);
    std::copy(version.begin(), version.end(), out.release_version);
    return status(PLANB_SEARCH_OK);
}

} // namespace
} // namespace planb::media

planb_search_status planb_search_media_probe(const planb_search_media_cli *cli,
                                           planb_search_media_capability *out) {
    using namespace planb::content;
    planb_search_media_cli input;
    if (!out || out->size < sizeof(*out))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    *out = {sizeof(*out), 0, 0, {}};
    if (!read_options(cli, input))
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    return boundary([&] { return planb::media::probe(input, *out); });
}
