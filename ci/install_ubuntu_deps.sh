#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Installs what the Linux CI job needs on the Ubuntu 20.04 baseline (DESIGN §2.2: distros
# from ~2020, GCC 10). Runs as root in the job's ubuntu:20.04 container.
#
#   ci/install_ubuntu_deps.sh
#
# The package list is the one checked in Docker (2026-09) when the GCC 10 minimum was set,
# less software-properties-common, which only brings add-apt-repository. SDL needs the X11,
# Wayland and OpenGL/EGL headers: lib/cmake/SDL3 stops the configure without them, so a
# missing package fails early instead of producing a binary without a video backend.
#
# CMake comes from pip because 20.04's own is 3.16 and we need 3.25+. CMAKE_PIP_SPEC pins
# the version the checks used, so a CMake release can't change the build unannounced; newer
# ones publish manylinux2014 wheels that 20.04's pip 20.0 installs as well.

set -euo pipefail

export DEBIAN_FRONTEND=noninteractive

echo ">>> apt: compilers, git and SDL's development packages"
apt-get update -q
apt-get install -y -q --no-install-recommends -o Acquire::Retries=3 \
    ca-certificates git ninja-build python3-pip pkg-config file make \
    gcc-10 g++-10 \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev \
    libxss-dev libxtst-dev libxkbcommon-dev \
    libwayland-dev wayland-protocols libegl1-mesa-dev libgl1-mesa-dev libgles2-mesa-dev \
    libdrm-dev libgbm-dev \
    libdbus-1-dev libudev-dev libasound2-dev libpulse-dev
rm -rf /var/lib/apt/lists/*

echo ">>> pip: ${CMAKE_PIP_SPEC:=cmake==4.0.3}"
pip3 install --no-cache-dir --disable-pip-version-check "$CMAKE_PIP_SPEC"

echo ">>> tools"
cmake --version | head -n 1
echo "ninja $(ninja --version)"
gcc-10 --version | head -n 1
git --version
