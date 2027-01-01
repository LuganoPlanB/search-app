// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "content.hpp"

#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>

#include <array>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <string_view>

namespace planb::content {
namespace {

namespace fs = std::filesystem;
constexpr size_t output_limit = 2 * 1024 * 1024;

// Plan A f7f8622381577f6ac809ab5fb62dda60d2f840a0, Windows x64.
constexpr struct {
    const wchar_t *path;
    std::string_view sha256;
} core_files[] = {
    {L"runtime-inputs.json", "ea079e71e39d9f10b00dd9fed2c53706546916cb1862cafda83a65cfc6f76041"},
    {L"recollindex.exe", "6c95a9a88b9fa6c2917d166557556fc4b9d2a7b2c7bb5502aa3d49b8c7ccb03a"},
    {L"recollq.exe", "71595af590776b4145e827c2711bb15df8d7979b6ea6f89dabaeec05a2cdf480"},
    {L"iconv-2.dll", "318489c0469a4fb01a864f8810bd85e323a3f32fb35710bed09e4fdb749e8a12"},
    {L"libxml2.dll", "8a497208893062cb7fc7139095a7bab503be35471f2b6a3011ce57b4095c0a79"},
    {L"libxslt.dll", "c3e6fee12c12ee6ec06cd8967d5a20b3e4b7a970600fb40188260c65b8ba9fea"},
    {L"magic-1.dll", "d6352849bf9c0072f9c949d1cc87dcf4b8f944df5d3e42ee6537b56728bd2369"},
    {L"msvcp140.dll", "59d325227321d52b9a523ea401ce6787a5d59f78229a0ff3a6f124e5d3445685"},
    {L"tre.dll", "f9a2c9bfc9a22f904db53c216e4e97bf3b974f949e1b7a0d00beef8d3def6793"},
    {L"vcruntime140.dll", "eb1ee979bf02324712346e5bdbfc59c785388bc50d18cc2688aae4b0734915a0"},
    {L"vcruntime140_1.dll", "a14b4a42a2c6df04d6d53a8340816023d953406f7f3d94996c7cab30c414ff63"},
    {L"xapian-30.dll", "4de62ca6bbdeeb692a41656a71b733007f7a725547cf1736d9af6d2f112898f5"},
    {L"z.dll", "19347332b2baf75d7b1170071f6d72deeb379071cf72f29463a386420d9f6a17"},
    {L"Share/capabilities/bounded_process.py", "50c80baef70e2cd19e53799742fbeb9d8de2a3c045b6409f3093f929caa13d5e"},
    {L"Share/capabilities/capabilities.schema.json", "0437fb5fec09e7d7f0edf9b3a63f7c398b39410c896c85feecc00632683c164c"},
    {L"Share/capabilities/catalog.json", "680cd41d5c21ce205c6750c0521961a07a3562d4f52421c65099bae071dbd7b3"},
    {L"Share/capabilities/recoll_capabilities.py", "4376ff7baaf9255008c3c7a4211463ec884a2d1f69d510b72ee136b8e609c8b9"},
    {L"Share/capabilities/runtime_support.py", "0816723bed776570410bedc2a7a2f85ff4e8beeebffa583346ff9f204b1a86ca"},
    {L"Share/examples/recoll.conf", "762e15ce943c06aeab5108c25765320f752d95a21f024df038e2491a6238d267"},
    {L"Share/examples/windows/mimeconf", "9f723bc6bfeb14198a5047e383dd5f7b5d5bc5eb655ba44309a7e661c35e3297"},
    {L"Share/filters/conftree.py", "1c94f725eac929003370eb8f4f2efc1c1ed5eb92ca15b47a303f64ec49f67bb7"},
    {L"Share/filters/python/python.exe", "5f7b89a612c9b8af1d6456cdfcd1dbe5ca630849e79aebced9bee9a6694952ec"},
    {L"Share/filters/python/python311._pth", "1fe6d1f5b6dedd1f7d1d41b8e72b73247336fdc0742983db12dac7ce70bc07bc"},
    {L"Share/filters/python/python311.dll", "0817a2a657a24c0d5fbb60df56960f42fc66b3039d522ec952dab83e2d869364"},
    {L"Share/filters/python/python311.zip", "197d242243962155b439bb3a2df534e14fdcdc0e5849ec99e7f30c7e1217808e"},
    {L"Share/filters/python/vcruntime140.dll", "eb1ee979bf02324712346e5bdbfc59c785388bc50d18cc2688aae4b0734915a0"},
    {L"Share/magic.mgc", "9a1b15bbee7697f0bb5fc0396954e24c8c3a2b307ac8665ce1dfb4ace050ef13"},
};

planb_search_status recoll_error(planb_search_code code, int32_t detail) noexcept {
    return status(code, PLANB_SEARCH_DOMAIN_RECOLL, detail);
}

planb_search_status win_error(DWORD error = GetLastError()) noexcept {
    auto code = PLANB_SEARCH_IO_ERROR;
    if (error == ERROR_ACCESS_DENIED)
        code = PLANB_SEARCH_ACCESS_DENIED;
    else if (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION)
        code = PLANB_SEARCH_BUSY;
    return status(code, PLANB_SEARCH_DOMAIN_WIN32, static_cast<int32_t>(error));
}

Handle adopt(HANDLE handle) noexcept {
    return Handle(handle == INVALID_HANDLE_VALUE ? nullptr : handle);
}

struct Sha256 {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    ~Sha256() { if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0); }
};

struct Hash {
    BCRYPT_HASH_HANDLE handle = nullptr;
    ~Hash() { if (handle) BCryptDestroyHash(handle); }
};

bool check_digest(HANDLE file, BCRYPT_ALG_HANDLE algorithm, std::string_view expected) {
    LARGE_INTEGER start{};
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart > 32 * 1024 * 1024 ||
        !SetFilePointerEx(file, start, nullptr, FILE_BEGIN))
        return false;
    Hash hash;
    if (BCryptCreateHash(algorithm, &hash.handle, nullptr, 0, nullptr, 0, 0) < 0)
        return false;
    std::array<unsigned char, 65536> block;
    for (DWORD bytes; ReadFile(file, block.data(), static_cast<DWORD>(block.size()), &bytes, nullptr);) {
        if (bytes == 0) {
            std::array<unsigned char, 32> digest;
            if (BCryptFinishHash(hash.handle, digest.data(), static_cast<ULONG>(digest.size()), 0) < 0)
                return false;
            constexpr std::string_view hex = "0123456789abcdef";
            for (size_t i = 0; i < digest.size(); ++i)
                if (expected[i * 2] != hex[digest[i] >> 4] || expected[i * 2 + 1] != hex[digest[i] & 15])
                    return false;
            return true;
        }
        if (BCryptHashData(hash.handle, block.data(), bytes, 0) < 0)
            return false;
    }
    return false;
}

WORD pe_machine(HANDLE file) noexcept {
    DWORD read = 0;
    IMAGE_DOS_HEADER header{};
    if (!ReadFile(file, &header, sizeof(header), &read, nullptr) || read != sizeof(header) ||
        header.e_magic != IMAGE_DOS_SIGNATURE || header.e_lfanew < static_cast<LONG>(sizeof(header)))
        return 0;
    LARGE_INTEGER position{};
    position.QuadPart = header.e_lfanew;
    struct {
        DWORD signature;
        IMAGE_FILE_HEADER coff;
    } pe{};
    if (!SetFilePointerEx(file, position, nullptr, FILE_BEGIN) ||
        !ReadFile(file, &pe, sizeof(pe), &read, nullptr) || read != sizeof(pe) ||
        pe.signature != IMAGE_NT_SIGNATURE)
        return 0;
    return pe.coff.Machine;
}

bool is_inside(const fs::path &parent, const fs::path &child) {
    auto part = child.begin();
    for (const auto &prefix : parent) {
        if (part == child.end() || CompareStringOrdinal(prefix.c_str(), -1, part->c_str(), -1, TRUE) != CSTR_EQUAL)
            return false;
        ++part;
    }
    return true;
}

fs::path canonical_directory(const fs::path &path) {
    auto directory = fs::weakly_canonical(path).lexically_normal();
    if (directory.has_relative_path() && !directory.has_filename())
        directory = directory.parent_path();
    return directory;
}

bool regular_entry(const fs::path &path, bool directory) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
           ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) == directory;
}

fs::path windows_path(const uint16_t *value, size_t units) {
    return fs::path(std::wstring(value, value + units));
}

planb_search_status create_profile(planb_search_content &content) {
    const auto &profile = content.profile;
    const auto marker = profile / L"planb-profile.lock";
    fs::create_directories(profile);
    if (!regular_entry(profile, true) ||
        (fs::exists(marker) ? !regular_entry(marker, false) : !fs::is_empty(profile)))
        return recoll_error(PLANB_SEARCH_INVALID_ARGUMENT, PLANB_SEARCH_RECOLL_PROFILE_INVALID);
    content.profile_lock = adopt(CreateFileW(marker.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!content.profile_lock)
        return win_error();

    for (const auto *name : {L"documents", L"cache", L"temp", L"home", L"appdata"}) {
        const auto directory = profile / name;
        fs::create_directory(directory);
        if (!regular_entry(directory, true))
            return recoll_error(PLANB_SEARCH_INVALID_ARGUMENT, PLANB_SEARCH_RECOLL_PROFILE_INVALID);
    }
    const auto config = profile / L"recoll.conf";
    const std::u8string text = u8"topdirs = \"" + (profile / L"documents").generic_u8string() +
        u8"\"\ncachedir = " + (profile / L"cache").generic_u8string() + u8"\ndbdir = xapiandb\n";
    if (!fs::exists(config)) {
        auto file = adopt(CreateFileW(config.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!file)
            return win_error();
        DWORD written = 0;
        if (!WriteFile(file.get(), text.data(), static_cast<DWORD>(text.size()), &written, nullptr) ||
            written != text.size()) {
            const auto failure = win_error();
            file.reset();
            DeleteFileW(config.c_str());
            return failure;
        }
    } else {
        if (!regular_entry(config, false) || fs::file_size(config) != text.size())
            return recoll_error(PLANB_SEARCH_INVALID_ARGUMENT, PLANB_SEARCH_RECOLL_PROFILE_INVALID);
        std::ifstream existing(config, std::ios::binary);
        std::u8string data(text.size(), u8'\0');
        if (!existing.read(reinterpret_cast<char *>(data.data()), data.size()) || data != text)
            return recoll_error(PLANB_SEARCH_INVALID_ARGUMENT, PLANB_SEARCH_RECOLL_PROFILE_INVALID);
    }
    return status(PLANB_SEARCH_OK);
}

std::wstring quote_argument(std::wstring_view argument) {
    // Encode one argument for the Windows C runtime's argv parser.
    std::wstring result(1, L'"');
    size_t slashes = 0;
    for (const auto ch : argument) {
        if (ch == L'\\') {
            ++slashes;
            continue;
        }
        result.append(ch == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        result.push_back(ch);
        slashes = 0;
    }
    result.append(2 * slashes, L'\\');
    result.push_back(L'"');
    return result;
}

struct Attributes {
    std::vector<std::byte> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    ~Attributes() { if (list) DeleteProcThreadAttributeList(list); }

    bool initialize() {
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        if (!bytes)
            return false;
        storage.resize(bytes);
        auto *candidate = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(candidate, 1, 0, &bytes))
            return false;
        list = candidate;
        return true;
    }
};

bool drain(HANDLE pipe, std::string *out, size_t &total) {
    DWORD available = 0;
    if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr))
        return GetLastError() == ERROR_BROKEN_PIPE;
    while (available > 0) {
        std::array<char, 8192> block;
        DWORD bytes = 0;
        const DWORD wanted = available < block.size() ? available : static_cast<DWORD>(block.size());
        if (!ReadFile(pipe, block.data(), wanted, &bytes, nullptr))
            return false;
        total += bytes;
        if (total > output_limit) {
            SetLastError(ERROR_BUFFER_OVERFLOW);
            return false;
        }
        if (out)
            out->append(block.data(), bytes);
        available -= bytes;
    }
    return true;
}

} // namespace

void CloseHandle::operator()(void *handle) const noexcept {
    ::CloseHandle(handle);
}

planb_search_status validate_bundle(const fs::path &bundle) {
    Sha256 sha;
    if (BCryptOpenAlgorithmProvider(&sha.algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        return status(PLANB_SEARCH_INTERNAL_ERROR);
    if (!fs::exists(bundle))
        return recoll_error(PLANB_SEARCH_UNSUPPORTED, PLANB_SEARCH_RECOLL_PACKAGE_MISSING);
    if (!regular_entry(bundle, true))
        return recoll_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_RECOLL_PACKAGE_INVALID);
    for (const auto &entry : core_files) {
        const auto file = bundle / entry.path;
        for (auto parent = file.parent_path(); parent != bundle; parent = parent.parent_path())
            if (!regular_entry(parent, true))
                return recoll_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_RECOLL_PACKAGE_INVALID);
        if (!fs::exists(file))
            return recoll_error(PLANB_SEARCH_UNSUPPORTED, PLANB_SEARCH_RECOLL_PACKAGE_MISSING);
        if (!regular_entry(file, false))
            return recoll_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_RECOLL_PACKAGE_INVALID);
        const auto handle = adopt(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
        if (!handle)
            return win_error();
        if (file.extension() == L".exe") {
            const auto machine = pe_machine(handle.get());
            if (!machine)
                return recoll_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_RECOLL_PACKAGE_INVALID);
#if defined(_M_X64) || defined(__x86_64__)
            constexpr WORD expected = IMAGE_FILE_MACHINE_AMD64;
#elif defined(_M_ARM64) || defined(__aarch64__)
            constexpr WORD expected = IMAGE_FILE_MACHINE_ARM64;
#else
            constexpr WORD expected = 0;
#endif
            if (machine != expected)
                return recoll_error(PLANB_SEARCH_UNSUPPORTED, PLANB_SEARCH_RECOLL_ARCHITECTURE_MISMATCH);
        }
        if (!check_digest(handle.get(), sha.algorithm, entry.sha256))
            return recoll_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_RECOLL_PACKAGE_INVALID);
    }
    return status(PLANB_SEARCH_OK);
}

planb_search_status open_windows(const planb_search_content_options &options,
                                 planb_search_content **out) {
    const auto bundle = windows_path(options.bundle_path, options.bundle_path_units);
    const auto profile = windows_path(options.profile_path, options.profile_path_units);
    if (!bundle.is_absolute() || !profile.is_absolute())
        return status(PLANB_SEARCH_INVALID_ARGUMENT);
    auto content = std::make_unique<planb_search_content>();
    content->bundle = canonical_directory(bundle);
    content->profile = canonical_directory(profile);
    if (is_inside(content->profile, content->bundle) || is_inside(content->bundle, content->profile))
        return recoll_error(PLANB_SEARCH_INVALID_ARGUMENT, PLANB_SEARCH_RECOLL_PROFILE_INVALID);
    auto result = validate_bundle(content->bundle);
    if (result.code == PLANB_SEARCH_OK)
        result = create_profile(*content);
    if (result.code == PLANB_SEARCH_OK)
        *out = content.release();
    return result;
}

planb_search_status index_windows(const planb_search_content &content,
    const planb_search_content_file *files, size_t count, const planb_search_content_run &run) {
    // Recoll's individual-file mode does not walk paths or purge the rest of
    // the profile. Force reinspection of the explicitly selected files.
    std::vector<std::wstring> arguments{L"-c", content.profile.native(), L"-i", L"-f", L"-Z", L"--"};
    arguments.reserve(arguments.size() + count);
    for (size_t i = 0; i < count; ++i) {
        const auto path = windows_path(files[i].path, files[i].path_units).lexically_normal();
        if (!path.is_absolute())
            return status(PLANB_SEARCH_INVALID_ARGUMENT);
        if (!fs::exists(path))
            return status(PLANB_SEARCH_IO_ERROR);
        if (!regular_entry(path, false))
            return status(PLANB_SEARCH_INVALID_ARGUMENT);
        arguments.push_back(path.native());
    }
    ProcessOutput output;
    const auto result = run_process(content, content.bundle / L"recollindex.exe", arguments, run, output);
    if (result.code != PLANB_SEARCH_OK || output.exit_code == 0)
        return result;
    return recoll_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_RECOLL_PROCESS_FAILED);
}

bool path_within(const fs::path &parent, const fs::path &child) {
    return is_inside(parent, child);
}

planb_search_status apply_sync_batch(const planb_search_content &content,
    const std::vector<fs::path> &paths, bool remove, const planb_search_content_run &run,
    std::vector<bool> &succeeded) {
    const auto diagnostics = content.profile / L"planb-index-diagnostics.txt";
    std::vector<std::wstring> arguments{L"-c", content.profile.native()};
    if (remove) {
        arguments.emplace_back(L"-e");
    } else {
        if (!DeleteFileW(diagnostics.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND)
            return win_error();
        arguments.insert(arguments.end(), {L"--diagsfile", diagnostics.native(), L"-i", L"-f", L"-Z"});
    }
    arguments.emplace_back(L"--");
    for (const auto &path : paths)
        arguments.push_back(path.native());
    ProcessOutput output;
    const auto result = run_process(content, content.bundle / L"recollindex.exe", arguments, run, output);
    if (result.code != PLANB_SEARCH_OK)
        return result;
    if (output.exit_code != 0)
        return recoll_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_RECOLL_PROCESS_FAILED);
    succeeded.assign(paths.size(), true);
    if (remove)
        return result;

    // The pinned CLI reports skipped and failed documents separately from its
    // process exit code. An unreadable or unattributable report invalidates the batch.
    std::ifstream input(diagnostics, std::ios::binary);
    if (!input)
        return recoll_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_RECOLL_PROTOCOL_ERROR);
    std::string line;
    size_t read = 0;
    while (std::getline(input, line)) {
        read += line.size() + 1;
        const auto start = line.find(' ');
        const auto end = line.find(" | ");
        if (read > output_limit || start == std::string::npos || end <= start ||
            end == std::string::npos)
            return recoll_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_RECOLL_PROTOCOL_ERROR);
        const auto source = fs::u8path(line.begin() + start + 1, line.begin() + end).make_preferred();
        const auto failed = std::find(paths.begin(), paths.end(), source);
        if (failed == paths.end())
            return recoll_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_RECOLL_PROTOCOL_ERROR);
        if (!line.starts_with("Ok "))
            succeeded[static_cast<std::size_t>(failed - paths.begin())] = false;
    }
    return input.eof() && !input.bad() ? result :
        recoll_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_RECOLL_PROTOCOL_ERROR);
}

planb_search_status query_windows(const planb_search_content &content, const std::string &text,
    const planb_search_content_query_options &options, const planb_search_content_run &run,
    ProcessOutput &output) {
    const auto utf8_bytes = static_cast<int>(text.size());
    const int units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), utf8_bytes, nullptr, 0);
    if (!units)
        return win_error();
    std::wstring query(units, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), utf8_bytes, query.data(), units))
        return win_error();
    const auto slice = std::to_wstring(options.offset) + L"-" + std::to_wstring(options.limit + 1);
    const auto *location = options.location_kind == PLANB_SEARCH_CONTENT_LOCATION_LINE ? L"-g" : L"-p";
    // -E gives an exact count. -F + -N emit tagged Base64 field rows.
    std::vector<std::wstring> arguments{L"-c", content.profile.native(), L"-E", L"-n", slice,
        L"-F", L"url ipath mtype title filename abstract", L"-N", location, L"1", L"-s", L""};
    if (options.mode == PLANB_SEARCH_CONTENT_LITERAL)
        arguments.push_back(L"-a");
    arguments.push_back(L"--");
    arguments.push_back(std::move(query));
    const auto result = run_process(content, content.bundle / L"recollq.exe", arguments, run, output);
    if (result.code != PLANB_SEARCH_OK || output.exit_code == 0)
        return result;
    return recoll_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_RECOLL_PROCESS_FAILED);
}

planb_search_status run_process(const planb_search_content &content, const fs::path &executable,
    const std::vector<std::wstring> &arguments, const planb_search_content_run &run, ProcessOutput &output) {
    using clock = std::chrono::steady_clock;
    const auto deadline = clock::now() + std::chrono::milliseconds(run.timeout_ms);
    std::wstring command = quote_argument(executable.native());
    for (const auto &argument : arguments) {
        command += L" " + quote_argument(argument);
        if (command.size() >= 32767)
            return status(PLANB_SEARCH_INVALID_ARGUMENT);
    }

    std::array<wchar_t, MAX_PATH> windows{};
    const auto length = GetWindowsDirectoryW(windows.data(), static_cast<UINT>(windows.size()));
    if (length == 0 || length >= windows.size())
        return win_error();
    const std::wstring system_root(windows.data(), length);
    const auto &profile = content.profile;
    std::wstring environment;
    const auto add = [&](std::wstring_view key, std::wstring_view value) {
        environment.append(key).append(value).push_back(L'\0');
    };
    add(L"APPDATA=", (profile / L"appdata").native());
    add(L"HOME=", (profile / L"home").native());
    add(L"LOCALAPPDATA=", (profile / L"appdata").native());
    add(L"PATH=", content.bundle.native() + L";" + system_root + L"\\System32");
    add(L"PYTHONDONTWRITEBYTECODE=", L"1");
    add(L"PYTHONNOUSERSITE=", L"1");
    add(L"SystemRoot=", system_root);
    add(L"TEMP=", (profile / L"temp").native());
    add(L"TMP=", (profile / L"temp").native());
    add(L"USERPROFILE=", (profile / L"home").native());
    add(L"WINDIR=", system_root);
    environment.push_back(L'\0');

    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    auto null_input = adopt(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!null_input)
        return win_error();
    HANDLE out_read_raw = nullptr;
    HANDLE out_write_raw = nullptr;
    if (!CreatePipe(&out_read_raw, &out_write_raw, &security, 0))
        return win_error();
    Handle out_read(out_read_raw), out_write(out_write_raw);
    HANDLE err_read_raw = nullptr;
    HANDLE err_write_raw = nullptr;
    if (!CreatePipe(&err_read_raw, &err_write_raw, &security, 0))
        return win_error();
    Handle err_read(err_read_raw), err_write(err_write_raw);
    if (!SetHandleInformation(out_read.get(), HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(err_read.get(), HANDLE_FLAG_INHERIT, 0))
        return win_error();
    Attributes attributes;
    HANDLE inherited[]{null_input.get(), out_write.get(), err_write.get()};
    if (!attributes.initialize() || !UpdateProcThreadAttribute(attributes.list, 0,
        PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof(inherited), nullptr, nullptr))
        return win_error();

    Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        return win_error();

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = null_input.get();
    startup.StartupInfo.hStdOutput = out_write.get();
    startup.StartupInfo.hStdError = err_write.get();
    startup.lpAttributeList = attributes.list;
    PROCESS_INFORMATION process_info{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
        environment.data(), profile.c_str(), &startup.StartupInfo, &process_info))
        return win_error();
    Handle process(process_info.hProcess), thread(process_info.hThread);
    out_write.reset();
    err_write.reset();
    if (!AssignProcessToJobObject(job.get(), process.get())) {
        const auto failure = win_error();
        TerminateProcess(process.get(), 1);
        WaitForSingleObject(process.get(), 5000);
        return failure;
    }
    if (ResumeThread(thread.get()) == static_cast<DWORD>(-1))
        return win_error();

    size_t bytes = 0;
    const auto read_pipes = [&] {
        return drain(out_read.get(), &output.text, bytes) && drain(err_read.get(), nullptr, bytes);
    };
    auto result = status(PLANB_SEARCH_OK);
    DWORD exit_code = 0;
    for (;;) {
        if (run.cancel && run.cancel(run.context)) {
            result = status(PLANB_SEARCH_CANCELLED);
            break;
        }
        if (clock::now() >= deadline) {
            result = status(PLANB_SEARCH_TIMED_OUT);
            break;
        }
        const auto wait = WaitForSingleObject(process.get(), 10);
        if (wait == WAIT_FAILED) {
            result = win_error();
            break;
        }
        if (!read_pipes()) {
            const auto error = GetLastError();
            result = error == ERROR_BUFFER_OVERFLOW ?
                recoll_error(PLANB_SEARCH_IO_ERROR, PLANB_SEARCH_RECOLL_OUTPUT_LIMIT) : win_error(error);
            break;
        }
        if (wait == WAIT_OBJECT_0) {
            if (!GetExitCodeProcess(process.get(), &exit_code))
                result = win_error();
            break;
        }
    }
    job.reset();
    WaitForSingleObject(process.get(), 5000);
    output.exit_code = exit_code;
    return result;
}

} // namespace planb::content
