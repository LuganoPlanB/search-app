#!/usr/bin/env bash
# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail
profile="${1:?Supply the PlanB AI package profile or sources}"
case "$profile" in
    windows-x64|linux-native-x64|linux-musl-x64)
        asset="planb-ai-sdk-$profile.zip" ;;
    sources)
        asset=llama.cpp-b12169.tar.gz ;;
    *) printf 'Unsupported PlanB AI profile: %s\n' "$profile" >&2; exit 2 ;;
esac
dir="${PLANB_AI_SDK_DIR:?Set the AI input directory}"
base=https://github.com/LuganoPlanB/ai-sdk/releases/download/v0.2.0
mkdir -p "$dir"
curl --disable --fail --location --silent --show-error --retry 3 --max-time 600 \
    --output "$dir/$asset.part" "$base/$asset"
mv -f "$dir/$asset.part" "$dir/$asset"
