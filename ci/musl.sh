#!/usr/bin/env bash
# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail
: "${CC:?}" "${CXX:?}" "${VERSION:?}"
[[ $("$CC" -dumpmachine) == x86_64-linux-musl && $("$CXX" -dumpmachine) == x86_64-linux-musl ]]
root=$(cd "$(dirname "$CC")/../../x86_64-linux-musl" && pwd)
test -s "$root/lib/libcrypto.a"
test -s "$root/include/openssl/evp.h"
# Keep glibc pkg-config metadata out of the musl link.
export PKG_CONFIG_LIBDIR="$root/lib/pkgconfig" PKG_CONFIG_PATH=
common=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=x86_64
    "-DPLANB_VERSION=$VERSION" -DPLANB_LINUX_STATIC=ON -DBUILD_TESTING=OFF
    -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON -DOPENSSL_USE_STATIC_LIBS=TRUE
    "-DOPENSSL_INCLUDE_DIR=$root/include" "-DOPENSSL_CRYPTO_LIBRARY=$root/lib/libcrypto.a"
    -DCMAKE_EXE_LINKER_FLAGS=-static -DCMAKE_INSTALL_LIBDIR=lib)
cmake -S . -B build/musl "${common[@]}" "-DPLANB_FFSSW_ARCHIVE=$PWD/build/ffssw.tar"
cmake --build build/musl --parallel 3
cmake --install build/musl --prefix "$PWD/build/musl-sdk"
cmake -S app -B build/musl-cli "${common[@]}" -DPLANB_BUILD_DESKTOP=OFF "-DCMAKE_PREFIX_PATH=$PWD/build/musl-sdk"
cmake --build build/musl-cli --parallel 3
cmake --install build/musl-cli --prefix "$PWD/build/musl-app"
exe=build/musl-app/bin/planb-search-app
readelf -lW "$exe" > build/segments.txt
if grep -Eq 'INTERP|DYNAMIC' build/segments.txt; then echo 'Expected a static CLI' >&2; exit 1; fi
"$exe" capabilities
mkdir -p build/assets
cpack --config build/musl/CPackConfig.cmake -G ZIP -B build/packages
mv "build/packages/planb-search-sdk-$VERSION-linux-x64.zip" build/assets/planb-search-sdk-linux-musl-x64.zip
tar -C build/musl-app -cJf build/assets/planb-search-app-linux-musl-x64.tar.xz .

[[ ${NIGHTLY:-false} == true ]] || exit 0

# Link an external media fixture through the installed static SDK. Exercise
# both successful transcription and cancellation without downloading weights.
"$CXX" -std=c++20 -static tests/search_media_cli.cpp -o build/media-fixture
"$CXX" -std=c++20 -static -Ibuild/musl-sdk/include -Isrc tests/search_media_integration.cpp \
    -Lbuild/musl-sdk/lib -lplanb-search -lffssw -lplanb-llm "$root/lib/libcrypto.a" -o build/media-test
for mode in integration failures; do
    cmake "-Ddriver=$PWD/build/media-test" "-Dfixture=$PWD/build/media-fixture" "-Dmode=$mode" \
        "-Dscratch=$PWD/build/musl-media-$mode" -P tests/search_media_integration.cmake
done
