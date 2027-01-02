#!/usr/bin/env bash
# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail
profile="${1:?Supply the PlanB AI package profile or sources}"
case "$profile" in
    windows-x64|linux-native-x64|linux-musl-x64)
        assets=("planb-ai-sdk-$profile.zip" planb-ai-sdk-source.tar.gz) ;;
    sources)
        assets=(planb-ai-sdk-source.tar.gz sentencepiece-0.2.1.tar.gz llama.cpp-b12169.tar.gz) ;;
    *) printf 'Unsupported PlanB AI profile: %s\n' "$profile" >&2; exit 2 ;;
esac
dir="${PLANB_AI_SDK_DIR:?Set the AI input directory}"
base=https://github.com/LuganoPlanB/ai-sdk/releases/download/v0.1.0
mkdir -p "$dir"
for asset in "${assets[@]}"; do
    curl --disable --fail --location --silent --show-error --retry 3 --max-time 600 \
        --output "$dir/$asset.part" "$base/$asset"
    mv -f "$dir/$asset.part" "$dir/$asset"
done
# CMake verifies build inputs before extraction. Release verification checks
# the source archives against the component pins before publication.
