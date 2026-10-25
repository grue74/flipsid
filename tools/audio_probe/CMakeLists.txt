# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# audio_probe: a manual check of AudioOutput on a real device (lists devices, plays a sine,
# reports frames played, underruns and device events). Not a CTest entry, since it needs a
# sound device and makes sound. Built together with the tests so it keeps compiling; never
# installed or shipped.

add_executable(audio_probe main.cpp)
target_link_libraries(audio_probe PRIVATE flipsid::output)
flipsid_configure_target(audio_probe)
