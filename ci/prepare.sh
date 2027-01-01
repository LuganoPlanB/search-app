#!/usr/bin/env bash
# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail
mkdir -p build
revision=ce215845d1460da46f3935518f2fac97bb2a5c25
git init -q build/backend
git -C build/backend fetch --quiet --depth=1 https://github.com/LuganoPlanB/libffssw.git "$revision"
git -C build/backend -c core.autocrlf=false -c core.eol=lf -c tar.umask=0002 archive --format=tar --prefix=libffssw/ "$revision" > build/ffssw.tar
echo '7a492dcea40786c0e3a4bc1af825eda115eb6de7bc61abb060a97ac3255e0430  build/ffssw.tar' | sha256sum -c -
