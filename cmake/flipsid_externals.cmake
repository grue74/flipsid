# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Checks for the external libraries that lib/fetch_externals.sh clones under lib/.
#
# The clones are git-ignored, so a fresh checkout has none of them. Failing early with
# one message that names every missing library beats a wall of "file not found" errors
# from the wrappers in lib/cmake/.

# flipsid_require_externals(<dir/sentinel-file>...)
#
# Each argument is a file path relative to FLIPSID_LIB_DIR that proves a clone is
# present and complete, e.g. "SDL3/CMakeLists.txt". Checking a file rather than the
# directory also catches an empty directory left by an interrupted clone. Present clones
# then have their pins checked (flipsid_check_external_pins).
function(flipsid_require_externals)
    set(missing "")
    set(dirs "")
    foreach(sentinel IN LISTS ARGN)
        string(REGEX REPLACE "/.*" "" dir "${sentinel}")
        list(APPEND dirs "${dir}")
        if(NOT EXISTS "${FLIPSID_LIB_DIR}/${sentinel}")
            list(APPEND missing "lib/${dir}")
        endif()
    endforeach()
    if(missing)
        list(REMOVE_DUPLICATES missing)
        list(JOIN missing ", " missingText)
        message(FATAL_ERROR
            "flipSID: missing external libraries: ${missingText}\n"
            "Run lib/fetch_externals.sh (lib\\fetch_externals.cmd on Windows) to fetch "
            "them, then configure again.")
    endif()
    list(REMOVE_DUPLICATES dirs)
    flipsid_check_external_pins(${dirs})
endfunction()

# flipsid_check_external_pins(<dir>...)
#
# Compares each clone's checked-out commit with its pin in lib/fetch_externals.sh, without
# network access. Otherwise, after a pin bump, a clone nobody re-fetched would go on
# building the old version without a word. Skips clones without a .git (e.g. unpacked
# from an archive) and does nothing without git.
function(flipsid_check_external_pins)
    set(script "${FLIPSID_LIB_DIR}/fetch_externals.sh")
    find_package(Git QUIET)
    if(NOT Git_FOUND OR NOT EXISTS "${script}")
        return()
    endif()
    # Configure again when a pin changes or a clone moves to another commit (the script
    # leaves clones on a detached HEAD, so .git/HEAD holds the commit).
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${script}")

    # Rows look like: "SDL3|https://github.com/libsdl-org/SDL.git|release-3.4.16"
    set(rowPattern "^[ \t]*\"([^|\"]+)[|]([^|\"]+)[|]([^|\"]+)\"")
    file(STRINGS "${script}" rows REGEX "${rowPattern}")
    set(problems "")
    foreach(row IN LISTS rows)
        string(REGEX MATCH "${rowPattern}" _ "${row}")
        set(dir "${CMAKE_MATCH_1}")
        set(ref "${CMAKE_MATCH_3}")
        set(clone "${FLIPSID_LIB_DIR}/${dir}")
        if(NOT dir IN_LIST ARGN OR NOT EXISTS "${clone}/.git")
            continue()
        endif()
        if(IS_DIRECTORY "${clone}/.git")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${clone}/.git/HEAD")
        endif()
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" -C "${clone}" rev-parse --verify --quiet "${ref}^{commit}"
            OUTPUT_VARIABLE pinned
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE result)
        if(NOT result EQUAL 0)
            list(APPEND problems "  lib/${dir}: the pinned ${ref} isn't in the clone")
            continue()
        endif()
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" -C "${clone}" rev-parse --verify --quiet HEAD
            OUTPUT_VARIABLE head
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
        if(NOT head STREQUAL pinned)
            execute_process(
                COMMAND "${GIT_EXECUTABLE}" -C "${clone}" describe --tags --always HEAD
                OUTPUT_VARIABLE described
                OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET)
            list(APPEND problems "  lib/${dir}: at ${described}, pinned to ${ref}")
        endif()
    endforeach()

    if(problems)
        list(JOIN problems "\n" problemsText)
        set(text
            "flipSID: external libraries aren't at their pins in lib/fetch_externals.sh:\n"
            "${problemsText}\n"
            "Run lib/fetch_externals.sh (lib\\fetch_externals.cmd on Windows) to move them. "
            "To build with them anyway (e.g. while trying a new version), configure with "
            "-DFLIPSID_ALLOW_UNPINNED_EXTERNALS=ON.")
        if(FLIPSID_ALLOW_UNPINNED_EXTERNALS)
            message(WARNING ${text})
        else()
            message(FATAL_ERROR ${text})
        endif()
    endif()
endfunction()
