# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# doctest (MIT) from lib/doctest (v2.5.2), header-only. Include it as
# <doctest/doctest.h>; tests/test_main.cpp provides main().

add_library(ext_doctest INTERFACE)
add_library(ext::doctest ALIAS ext_doctest)

target_include_directories(ext_doctest SYSTEM INTERFACE "${FLIPSID_LIB_DIR}/doctest")
target_compile_features(ext_doctest INTERFACE cxx_std_11)
