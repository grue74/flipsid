# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# core/log: the app's log file (<pref dir>/logs/flipsid.log) plus stderr. No SDL: the app
# passes the path in.

add_library(flipsid_log STATIC
    log.cpp
)
add_library(flipsid::log ALIAS flipsid_log)

target_include_directories(flipsid_log PUBLIC include)
target_link_libraries(flipsid_log PRIVATE flipsid::version)

flipsid_configure_target(flipsid_log)
