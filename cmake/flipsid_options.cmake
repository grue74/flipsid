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
function(flipsid_configure_app target)
    flipsid_configure_target(${target})
    set(optimized "$<NOT:$<CONFIG:Debug>>")
    set(shipping "$<CONFIG:Release,MinSizeRel>")
    if(MSVC)
        # Only for the shipping configs: RelWithDebInfo links /INCREMENTAL, which /OPT:ICF
        # overrides with a warning. Release links without /DEBUG, so it has no symbols to
        # strip (no PDB is written).
        target_link_options(${target} PRIVATE "$<${shipping}:/OPT:REF;/OPT:ICF>")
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
        # signature arm64 needs.
        target_link_options(${target} PRIVATE "$<${shipping}:-Wl,-x;-Wl,-S>")
    else()
        target_link_options(${target} PRIVATE
            "$<${optimized}:-Wl,--gc-sections;-Wl,--as-needed>"
            "$<${shipping}:-s>")
    endif()
endfunction()
