# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# platform: what the operating system has to be asked for by name. The power side
# (DESIGN §7.3, "Failures as built"): a notice before the computer sleeps and after it
# woke, and a hold against App Nap and idle sleep while SID hardware plays. macOS has an
# implementation (IOKit, and NSProcessInfo through the Objective-C runtime's C API);
# elsewhere both are stubs that do nothing. And the raised priority of the render and
# SID-out threads (DESIGN §2.1): MMCSS on Windows (avrt), QoS on macOS. No UI and no SDL
# type is here. SingleInstance (#475): one flipSID per settings directory, a Unix socket
# on macOS and Linux, a named pipe on Windows. claimSidFiles() (#163): the SID file
# association, Launch Services / xdg-mime / the registry.

# xdg_mime.cpp: Linux's answer to who opens SID files, plain files only, so it's built and
# tested everywhere.
add_library(flipsid_platform STATIC thread_priority.cpp xdg_mime.cpp)
if(WIN32)
    target_sources(flipsid_platform PRIVATE single_instance_windows.cpp file_associations_windows.cpp)
else()
    target_sources(flipsid_platform PRIVATE single_instance_posix.cpp)
endif()
if(APPLE)
    target_sources(flipsid_platform PRIVATE power_macos.cpp file_associations_macos.cpp)
    target_link_libraries(flipsid_platform PRIVATE
        "-framework IOKit" "-framework CoreFoundation" "-framework CoreServices" "-framework Foundation")
elseif(WIN32)
    target_sources(flipsid_platform PRIVATE power_stub.cpp)
else()
    # wayland_activation_linux.cpp (#559): libwayland-client through dlsym, so libdl.
    target_sources(flipsid_platform PRIVATE power_stub.cpp file_associations_linux.cpp
                                            wayland_activation_linux.cpp)
    target_link_libraries(flipsid_platform PRIVATE ${CMAKE_DL_LIBS})
endif()
if(WIN32)
    # avrt: MMCSS; shell32: the file associations' SHChangeNotify and ShellExecute;
    # shlwapi: their AssocQueryString; user32: SingleInstance's AllowSetForegroundWindow.
    target_link_libraries(flipsid_platform PRIVATE avrt shell32 shlwapi user32)
endif()
# Linux tries SCHED_FIFO once on a thread of its own (priorityLimits()).
find_package(Threads REQUIRED)
target_link_libraries(flipsid_platform PRIVATE Threads::Threads)
add_library(flipsid::platform ALIAS flipsid_platform)

target_include_directories(flipsid_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")

flipsid_configure_target(flipsid_platform)
