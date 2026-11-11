# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# load_test: busy threads at a chosen priority for the playback tests under load (DESIGN
# §2.1, #425); take.sh records a take with it. Built together with the tests so it keeps
# compiling; never installed or shipped.

add_executable(load_spin load_spin.cpp)
find_package(Threads REQUIRED)
target_link_libraries(load_spin PRIVATE Threads::Threads)
flipsid_configure_target(load_spin)
