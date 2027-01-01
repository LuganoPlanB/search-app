// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "models_internal.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <memory>
#include <span>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/evp.h>
#endif

namespace planb::llm::detail {
namespace {

using Digest = std::array<unsigned char, 32>;

[[noreturn]] void hash_error() {
    throw ModelError(ModelErrorCode::storage, "Cannot compute model SHA-256.");
}

#ifdef _WIN32

class Sha256 {
public:
    Sha256() {
        if (BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
            hash_error();
        if (BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0) < 0) {
            BCryptCloseAlgorithmProvider(algorithm_, 0);
            hash_error();
        }
    }

    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;
    ~Sha256() {
        BCryptDestroyHash(hash_);
        BCryptCloseAlgorithmProvider(algorithm_, 0);
    }

    void add(unsigned char* bytes, std::size_t length) {
        if (BCryptHashData(hash_, bytes, static_cast<ULONG>(length), 0) < 0)
            hash_error();
    }

    Digest finish() {
        Digest result{};
        if (BCryptFinishHash(hash_, result.data(), static_cast<ULONG>(result.size()), 0) < 0)
            hash_error();
        return result;
    }

private:
    BCRYPT_ALG_HANDLE algorithm_{};
    BCRYPT_HASH_HANDLE hash_{};
};

#else

class Sha256 {
public:
    Sha256() {
        if (!context_ || EVP_DigestInit_ex(context_.get(), EVP_sha256(), nullptr) != 1)
            hash_error();
    }

    void add(const unsigned char* bytes, std::size_t length) {
        if (EVP_DigestUpdate(context_.get(), bytes, length) != 1)
            hash_error();
    }

    Digest finish() {
        Digest result{};
        unsigned int length = 0;
        if (EVP_DigestFinal_ex(context_.get(), result.data(), &length) != 1 || length != result.size())
            hash_error();
        return result;
    }

private:
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context_{EVP_MD_CTX_new(), EVP_MD_CTX_free};
};

#endif

void read_and_verify(const std::filesystem::path& file, const ModelFile& expected, std::stop_token stop,
                     std::span<unsigned char> output) {
    check_stop(stop);
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error) || error ||
        std::filesystem::file_size(file, error) != expected.bytes || error)
        throw ModelError(ModelErrorCode::integrity, "Model file has an unexpected type or size.");

    std::ifstream input(file, std::ios::binary);
    if (!input)
        throw ModelError(ModelErrorCode::storage, "Cannot read model file.");

    Sha256 hash;
    std::array<unsigned char, 64 * 1024> buffer{};
    auto remaining = expected.bytes;
    while (remaining != 0) {
        check_stop(stop);
        const auto count = std::min<std::uint64_t>(remaining, buffer.size());
        auto* bytes = output.empty() ? buffer.data() : output.data() + (expected.bytes - remaining);
        if (!input.read(reinterpret_cast<char*>(bytes), static_cast<std::streamsize>(count)))
            throw ModelError(ModelErrorCode::integrity, "Model file ended before its pinned size.");
        hash.add(bytes, static_cast<std::size_t>(count));
        remaining -= count;
    }
    if (input.peek() != std::char_traits<char>::eof() || input.bad())
        throw ModelError(ModelErrorCode::integrity, "Model file changed size during verification.");
    const auto digest = hash.finish();
    constexpr char hex[] = "0123456789abcdef";
    for (std::size_t index = 0; index < digest.size(); ++index) {
        if (hex[digest[index] >> 4] != expected.sha256[2 * index] ||
            hex[digest[index] & 15] != expected.sha256[2 * index + 1])
            throw ModelError(ModelErrorCode::integrity, "Model file SHA-256 mismatch.");
    }
    check_stop(stop);
}

} // namespace

void verify_file(const std::filesystem::path& file, const ModelFile& expected, std::stop_token stop) {
    read_and_verify(file, expected, stop, {});
}

std::vector<unsigned char> read_verified_file(const std::filesystem::path& file,
                                              const ModelFile& expected, std::stop_token stop) {
    if (expected.bytes > std::vector<unsigned char>().max_size())
        throw ModelError(ModelErrorCode::storage, "Pinned model is too large to load.");
    check_stop(stop);
    std::vector<unsigned char> bytes(static_cast<std::size_t>(expected.bytes));
    read_and_verify(file, expected, stop, bytes);
    return bytes;
}

} // namespace planb::llm::detail
