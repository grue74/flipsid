# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# FreeType (FTL, GPL-compatible) from lib/freetype (VER-2-15-0): the font rasterizer
# behind ImGui's misc/freetype loader (#139, DESIGN §5.5). It hints the UI fonts, which
# ImGui's own stb_truetype rasterizer can't, so 15 px text on a 1080p screen at 100 %
# stops looking smudged.
#
# Not built by FreeType's own CMake: that one compiles every font driver (Type 1, CID,
# PFR, Windows FNT, PCF, BDF, HVF, SVG...) and FreeType has no module options there.
# Instead this is the documented customisation path (docs/CUSTOMIZE in the clone): our
# own source list, a module list (flipsid_ftmodule.h) and option overrides
# (flipsid_ftoption.h), both in this directory. What's in: the TrueType and CFF drivers
# (TTF and OTF: the UI fonts and whatever a theme brings), the sfnt, psnames, psaux and
# pshinter helpers they need, the auto-hinter (light hinting), and the smooth (gray) and
# raster (monochrome, for pixel fonts) renderers. No file streams: ImGui hands FreeType
# the font data in memory.
#
# Size: +354 KB in the macOS arm64 Release binary (DESIGN §2.2), with stb_truetype gone.
#
# Built on macOS (arm64); Windows and Linux are unverified.

set(ftDir "${FLIPSID_LIB_DIR}/freetype")

add_library(ext_freetype STATIC
    "${ftDir}/src/base/ftsystem.c"
    "${ftDir}/src/base/ftinit.c"
    "${ftDir}/src/base/ftdebug.c"
    "${ftDir}/src/base/ftbase.c"
    "${ftDir}/src/base/ftbbox.c"
    "${ftDir}/src/base/ftglyph.c"
    "${ftDir}/src/base/ftbitmap.c"
    "${ftDir}/src/base/ftsynth.c"
    "${ftDir}/src/autofit/autofit.c"
    "${ftDir}/src/truetype/truetype.c"
    "${ftDir}/src/cff/cff.c"
    "${ftDir}/src/sfnt/sfnt.c"
    "${ftDir}/src/psnames/psnames.c"
    "${ftDir}/src/psaux/psaux.c"
    "${ftDir}/src/pshinter/pshinter.c"
    "${ftDir}/src/smooth/smooth.c"
    "${ftDir}/src/raster/raster.c"
)
add_library(ext::freetype ALIAS ext_freetype)

target_include_directories(ext_freetype SYSTEM PUBLIC "${ftDir}/include")
# Our module and option headers. PUBLIC: ftconfig.h includes the options header, and
# every user of ft2build.h has to see the same configuration.
target_include_directories(ext_freetype PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(ext_freetype PUBLIC
    "FT_CONFIG_OPTIONS_H=<flipsid_ftoption.h>"
    "FT_CONFIG_MODULES_H=<flipsid_ftmodule.h>"
)
target_compile_definitions(ext_freetype PRIVATE FT2_BUILD_LIBRARY)
if(MSVC)
    target_compile_definitions(ext_freetype PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# Third-party warnings aren't ours to fix.
if(MSVC)
    target_compile_options(ext_freetype PRIVATE /w)
else()
    target_compile_options(ext_freetype PRIVATE -w)
endif()

flipsid_configure_third_party(ext_freetype)
