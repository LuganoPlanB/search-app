// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "model_install_internal.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <memory>

namespace planb::llm::detail {
namespace {

using HttpHandle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;

[[noreturn]] void network_error(const char* message) {
    throw ModelError(ModelErrorCode::network, message);
}

void check_transfer(std::stop_token stop, TransferDeadline deadline) {
    check_stop(stop);
    if (std::chrono::steady_clock::now() >= deadline)
        network_error("Model download timed out.");
}

struct Address {
    std::wstring host;
    std::wstring path;
    INTERNET_PORT port;
    bool secure;
};

Address address(const std::wstring& url, std::optional<std::uint16_t> loopback) {
    if (url.empty() || url.size() > 32768 || url.find(L'#') != url.npos ||
        std::ranges::any_of(url, [](wchar_t ch) { return ch <= 32 || ch >= 127; }))
        network_error("Invalid model download address.");
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    parts.dwUserNameLength = static_cast<DWORD>(-1);
    parts.dwPasswordLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &parts) ||
        parts.dwHostNameLength == 0 || parts.dwUserNameLength || parts.dwPasswordLength)
        network_error("Invalid model download address.");

    Address result{std::wstring(parts.lpszHostName, parts.dwHostNameLength), L"/", parts.nPort,
                   parts.nScheme == INTERNET_SCHEME_HTTPS};
    if (loopback) {
        if (parts.nScheme != INTERNET_SCHEME_HTTP || result.host != L"127.0.0.1" || result.port != *loopback)
            network_error("Model loopback redirect left the fixture.");
    } else if (!result.secure || result.port != INTERNET_DEFAULT_HTTPS_PORT) {
        network_error("Model download requires HTTPS.");
    }

    if (parts.dwUrlPathLength != 0)
        result.path.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength != 0)
        result.path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    return result;
}

std::wstring redirect_url(HINTERNET request, const Address& previous) {
    DWORD bytes = 0;
    if (WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                            nullptr, &bytes, WINHTTP_NO_HEADER_INDEX) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes > 64 * 1024 || bytes < sizeof(wchar_t) ||
        bytes % sizeof(wchar_t) != 0)
        network_error("Model download redirect has no usable destination.");
    std::wstring redirect(bytes / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                             redirect.data(), &bytes, WINHTTP_NO_HEADER_INDEX) ||
        bytes % sizeof(wchar_t) != 0 || bytes / sizeof(wchar_t) > redirect.size())
        network_error("Cannot read the model download redirect.");
    redirect.resize(bytes / sizeof(wchar_t));
    if (!redirect.empty() && redirect.back() == L'\0')
        redirect.pop_back();
    if (redirect.starts_with(L"/") && !redirect.starts_with(L"//")) {
        const auto origin = previous.secure ? L"https://" : L"http://";
        return origin + previous.host + L":" + std::to_wstring(previous.port) + redirect;
    }
    return redirect;
}

bool requires_redirect(DWORD status) {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

} // namespace

void transfer_winhttp(const ModelManifest& manifest, const ModelFile& file, std::string_view token,
                      const ModelSink& sink, std::stop_token stop, TransferDeadline deadline,
                      std::optional<std::uint16_t> loopback_port) {
    check_transfer(stop, deadline);
    HttpHandle session(WinHttpOpen(L"PlanB-LLM/0.1", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                   WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0), WinHttpCloseHandle);
    if (!session || !WinHttpSetTimeouts(session.get(), 10000, 10000, 10000, 10000))
        network_error("Cannot initialize the model download transport.");

    const std::string path = "/" + manifest.repository + "/resolve/" + manifest.revision + "/" + file.name;
    const std::wstring origin = loopback_port ? L"http://127.0.0.1:" + std::to_wstring(*loopback_port) :
                                                L"https://huggingface.co";
    auto url = origin + std::wstring(path.begin(), path.end());
    for (int hop = 0; hop <= 8; ++hop) {
        check_transfer(stop, deadline);
        const auto destination = address(url, loopback_port);
        HttpHandle connection(WinHttpConnect(session.get(), destination.host.c_str(), destination.port, 0),
                              WinHttpCloseHandle);
        if (!connection)
            network_error("Cannot connect for model download.");
        HttpHandle request(WinHttpOpenRequest(connection.get(), L"GET", destination.path.c_str(), nullptr,
                                              WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                              destination.secure ? WINHTTP_FLAG_SECURE : 0), WinHttpCloseHandle);
        DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
        if (!request || !WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)))
            network_error("Cannot configure the model download request.");
        std::wstring authorization;
        if (!loopback_port && !token.empty() &&
            CompareStringOrdinal(destination.host.c_str(), -1, L"huggingface.co", -1, TRUE) == CSTR_EQUAL)
            authorization = L"Authorization: Bearer " + std::wstring(token.begin(), token.end()) + L"\r\n";

        if (!WinHttpSendRequest(request.get(), authorization.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS :
                                authorization.c_str(), static_cast<DWORD>(authorization.size()),
                                WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(request.get(), nullptr)) {
            check_transfer(stop, deadline);
            network_error("Model download request failed.");
        }
        DWORD status = 0;
        DWORD status_bytes = sizeof(status);
        if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_bytes, WINHTTP_NO_HEADER_INDEX))
            network_error("Cannot read model download status.");
        if (requires_redirect(status)) {
            url = redirect_url(request.get(), destination);
            continue;
        }
        if (status != 200)
            network_error("The model host refused the pinned file request.");

        std::array<char, 64 * 1024> buffer{};
        while (true) {
            check_transfer(stop, deadline);
            DWORD size = 0;
            if (!WinHttpReadData(request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &size)) {
                check_transfer(stop, deadline);
                network_error("Model download response was interrupted.");
            }
            if (size == 0)
                return;
            sink(std::span(buffer.data(), static_cast<std::size_t>(size)));
        }
    }
    network_error("Too many model download redirects.");
}

} // namespace planb::llm::detail
