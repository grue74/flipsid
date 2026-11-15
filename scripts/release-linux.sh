#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# The Linux release package, built in a container so that it runs on distributions from
# about 2020 on (DESIGN §2.2): scripts/release.sh run on the host links against the host's
# glibc and libstdc++ (on a rolling distribution, too new for most others).
#
#   scripts/release-linux.sh                 build, test and package HEAD
#   scripts/release-linux.sh --skip-tests    package without running the tests
#
# Podman (or Docker) builds the image from scripts/linux-build/Containerfile once (Ubuntu
# 20.04, GCC 13, CMake 3.31), then runs scripts/linux-build/build.sh in it with this repo
# mounted read-only: a clone of HEAD with the lib/ clones is built, tested and packaged
# there, and the zips land in build/dist-linux/. Commit first: uncommitted changes aren't in
# HEAD, so they aren't in the package either.
#
# Exit codes: 0 packaged, 1 the image, the build, a test or the packaging failed.

set -euo pipefail

cd "$(dirname "$0")/.."
engine="$(command -v podman || command -v docker || true)"
if [ -z "$engine" ]; then
    echo "release-linux: needs podman or docker" >&2
    exit 1
fi
image=flipsid-linux-build:20.04
"$engine" build -t "$image" -f scripts/linux-build/Containerfile scripts/linux-build
mkdir -p build/dist-linux
# CMAKE_BUILD_PARALLEL_LEVEL, when set, caps the container's build jobs (build.sh picks
# one per 1.2 GB of the container's memory otherwise).
"$engine" run --rm \
    ${CMAKE_BUILD_PARALLEL_LEVEL:+-e CMAKE_BUILD_PARALLEL_LEVEL="$CMAKE_BUILD_PARALLEL_LEVEL"} \
    -v "$PWD:/src:ro,Z" \
    -v "$PWD/build/dist-linux:/out:Z" \
    -v "$PWD/scripts/linux-build/build.sh:/build.sh:ro,Z" \
    "$image" /build.sh "$@"
echo "release-linux: the package is in build/dist-linux/"
