#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Runs inside the Linux build container (scripts/release-linux.sh starts it): clones the
# repo mounted at /src at its HEAD into /work, copies the lib/ clones beside it, runs
# scripts/release.sh there and copies build/dist/ to /out. The host's build/ is never
# touched. Arguments go to release.sh (--skip-tests, for example).

set -euo pipefail

git config --global --add safe.directory '*'
git clone --quiet --no-hardlinks /src /work
# The clones are git-ignored, so the clone above lacks them; tracked files in lib/ are the
# same commit's.
cp -a /src/lib/. /work/lib/
cd /work
# libstdc++ and libgcc inside the binary: GCC 13's libstdc++ is newer than 20.04's.
export LDFLAGS="-static-libstdc++ -static-libgcc"
scripts/release.sh "$@"
mkdir -p /out
cp -a build/dist/. /out/
