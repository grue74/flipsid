# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Build settings shared by flipSID's own targets, and the size discipline for shipped
# executables (DESIGN §2: under 5 MB per platform, excluding HVSC).

# flipsid_enable_section_gc(<target>)
#
# Outside Debug, puts each function and data object in its own section so the linker can
# drop the unused ones. Most of what we link from SDL, ImGui or miniaudio is code we never
# call, so this matters most for third-party targets. Apple needs no compile flag: ld64
# already splits objects at symbol boundaries (subsections-via-symbols).
#
# Not -fdata-sections on MinGW: GCC then puts zero-initialised globals in .data$<name>
# sections, which take their full size in the file, instead of .bss. reSID's 17 MB of
# filter tables made a 21.6 MB flipsid.exe that way (4.2 MB without; measured 2026-09,
# MinGW-w64 GCC 12).
function(flipsid_enable_section_gc target)
    if(MSVC)
        target_compile_options(${target} PRIVATE "$<$<NOT:$<CONFIG:Debug>>:/Gy;/Gw>")
    elseif(MINGW)
        target_compile_options(${target} PRIVATE "$<$<NOT:$<CONFIG:Debug>>:-ffunction-sections>")
    elseif(NOT APPLE)
        target_compile_options(${target} PRIVATE
            "$<$<NOT:$<CONFIG:Debug>>:-ffunction-sections;-fdata-sections>")
    endif()
endfunction()

# flipsid_configure_third_party(<target>)
#
# For every compiled target a lib/cmake/<lib> wrapper defines. Keep it to settings that
# don't change the library's behaviour; its warnings stay its own business.
function(flipsid_configure_third_party target)
    if(MSVC)
        # Their sources are UTF-8 too. Without it cl reads them in the build machine's ANSI
        # code page: on a Japanese Windows (932) libusb's strerror.c fails with "newline in
        # constant", and elsewhere non-ASCII literals would silently come out wrong.
        target_compile_options(${target} PRIVATE /utf-8)
    endif()
    flipsid_enable_section_gc(${target})
endfunction()

# flipsid_configure_target(<target>)
#
# For every compiled flipSID target (module libraries, apps, tests): C++20 without
# compiler extensions, our warnings, and section GC.
function(flipsid_configure_target target)
    get_target_property(type ${target} TYPE)
    if(type STREQUAL "EXECUTABLE")
        target_compile_features(${target} PRIVATE cxx_std_20)
    else()
        # Our headers are C++20 too, so users of a library need the same standard.
        target_compile_features(${target} PUBLIC cxx_std_20)
    endif()
    set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(${target} PRIVATE flipsid::warnings)
    if(MSVC)
        # /utf-8: sources and literals are UTF-8 (composer names, STIL text).
        # /Zc:__cplusplus: report the real standard instead of 199711L.
        # /Zc:preprocessor: the standard preprocessor, as on the other compilers. With the
        # traditional one, trompeloeil v49 takes __VA_OPT__ for granted once __cplusplus
        # says C++20 and IN_SEQUENCE() doesn't compile.
        target_compile_options(${target} PRIVATE /utf-8 /Zc:__cplusplus /Zc:preprocessor)
    endif()
    flipsid_enable_section_gc(${target})
endfunction()

# flipsid_configure_app(<target>)
#
# For executables we ship. Outside Debug the linker drops unreferenced code and data and
# unused shared-library references; Release and MinSizeRel also strip symbols.
# RelWithDebInfo keeps its symbols for profiling and crash analysis.
#
# Release is compiled with debug info (CMakeLists.txt), and its symbols go to a file beside
# the app instead, which the release package keeps next to its zip (DESIGN §2.2): macOS
# flipSID.app.dSYM, Windows flipsid.pdb, elsewhere flipsid.debug. The app itself is as
# stripped as before.
function(flipsid_configure_app target)
    flipsid_configure_target(${target})
    set(optimized "$<NOT:$<CONFIG:Debug>>")
    set(shipping "$<CONFIG:Release,MinSizeRel>")
    set(splitSymbols FALSE)
    if(CMAKE_BUILD_TYPE STREQUAL "Release")
        set(splitSymbols TRUE)
    endif()
    if(MSVC)
        # Only for the shipping configs: RelWithDebInfo links /INCREMENTAL, which /OPT:ICF
        # overrides with a warning. /DEBUG writes the PDB beside the exe; /OPT:REF and
        # /OPT:ICF keep the exe what it was without it, and /PDBALTPATH keeps the build
        # machine's path out of it.
        target_link_options(${target} PRIVATE "$<${shipping}:/OPT:REF;/OPT:ICF>"
            "$<$<CONFIG:Release>:/DEBUG;/PDBALTPATH:%_PDB%>")
    elseif(APPLE)
        # An executable exports every default-visibility global, and ld64 keeps exported
        # symbols as dead-strip roots, so the empty export list is what lets -dead_strip
        # drop unused library code: 65 KB (3%) per arm64 slice, measured 2026-09 with the
        # placeholder app. Nothing looks symbols up in our executable (no plugins).
        # -no_exported_symbols does the same, but only from Xcode 14's ld64.
        target_link_options(${target} PRIVATE
            "$<${optimized}:-Wl,-dead_strip;-Wl,-dead_strip_dylibs;-Wl,-exported_symbols_list,/dev/null>")
        # -x drops the (now all local) symbols and -S any debug info, so the linker's
        # output needs no separate strip, which would also have to redo the ad-hoc
        # signature arm64 needs. Release keeps the debug map (-S after dsymutil instead).
        target_link_options(${target} PRIVATE "$<${shipping}:-Wl,-x>" "$<$<CONFIG:MinSizeRel>:-Wl,-S>")
        if(splitSymbols)
            get_target_property(bundle ${target} MACOSX_BUNDLE)
            if(bundle)
                set(dsym "$<TARGET_BUNDLE_DIR:${target}>.dSYM")
            else()
                set(dsym "$<TARGET_FILE:${target}>.dSYM")
            endif()
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND dsymutil "$<TARGET_FILE:${target}>" -o "${dsym}"
                COMMAND strip -S "$<TARGET_FILE:${target}>"
                COMMAND codesign --force --sign - "$<TARGET_FILE:${target}>"
                COMMENT "Symbols of ${target} to its .dSYM"
                VERBATIM)
        else()
            target_link_options(${target} PRIVATE "$<$<CONFIG:Release>:-Wl,-S>")
        endif()
    else()
        target_link_options(${target} PRIVATE
            "$<${optimized}:-Wl,--gc-sections;-Wl,--as-needed>"
            "$<$<CONFIG:MinSizeRel>:-s>")
        if(splitSymbols AND CMAKE_OBJCOPY AND CMAKE_STRIP)
            # The debug link names the .debug file, for gdb to find it beside the app.
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND "${CMAKE_OBJCOPY}" --only-keep-debug "$<TARGET_FILE_NAME:${target}>"
                        "$<TARGET_FILE_BASE_NAME:${target}>.debug"
                COMMAND "${CMAKE_STRIP}" --strip-all "$<TARGET_FILE_NAME:${target}>"
                COMMAND "${CMAKE_OBJCOPY}" "--add-gnu-debuglink=$<TARGET_FILE_BASE_NAME:${target}>.debug"
                        "$<TARGET_FILE_NAME:${target}>"
                WORKING_DIRECTORY "$<TARGET_FILE_DIR:${target}>"
                COMMENT "Symbols of ${target} to its .debug file"
                VERBATIM)
        else()
            target_link_options(${target} PRIVATE "$<$<CONFIG:Release>:-s>")
        endif()
    endif()
endfunction()
