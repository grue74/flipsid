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
# The copy brought the host's working copies of lib/'s tracked files too. One of them,
# fetch_externals.cmd, is CRLF by .gitattributes but LF in many checkouts (a Mac's git
# leaves it so), and the container's git 2.25 counts that as a change, which fails
# release.sh's clean-tree check. Take them from the commit again.
git checkout -- lib/
# The compiler is killed when the container's memory can't hold every parallel job
# (tests/ui_test.cpp alone takes over 1 GB; Docker Desktop's default VM has 4 GB for 8
# CPUs): one job per 1.2 GB, up to the CPUs, unless the caller says.
if [ -z "${CMAKE_BUILD_PARALLEL_LEVEL:-}" ]; then
    memKb="$(awk '/MemTotal/ {print $2}' /proc/meminfo)"
    byMem=$(( memKb / (1200 * 1024) ))
    cpus="$(nproc)"
    jobs=$(( byMem < cpus ? byMem : cpus ))
    export CMAKE_BUILD_PARALLEL_LEVEL=$(( jobs < 1 ? 1 : jobs ))
    echo "build.sh: $CMAKE_BUILD_PARALLEL_LEVEL parallel jobs ($cpus CPUs, $(( memKb / 1024 )) MB)"
fi
# libstdc++ and libgcc inside the binary: GCC 13's libstdc++ is newer than 20.04's.
export LDFLAGS="-static-libstdc++ -static-libgcc"
scripts/release.sh "$@"
mkdir -p /out
cp -a build/dist/. /out/
