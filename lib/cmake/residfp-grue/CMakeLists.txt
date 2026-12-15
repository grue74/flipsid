# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# reSIDfp-grue (GPL-2.0-or-later): libresidfp 1.3.0a from VICE's tree (vice/src/lib/
# libresidfp) with Grue's 6581 and 8580 work, split out of the VICE fork (vice-gsync) into
# its own repository, from lib/residfp-grue. It's Engine::Grue (DESIGN §2.4); our builder
# for libsidplayfp 3.x lives in src/core/engines (grue_builder.h).
#
# Upstream builds with autotools. This mirrors src_libresidfp_la_SOURCES in its Makefile.am,
# minus version.cc and residfp/residfp.cpp (below).
#
# Next to the stock libresidfp (ext::residfp), in the same binary:
# - Namespace: every source and every user is compiled with reSIDfp defined as
#   reSIDfpGrue (a PUBLIC compile definition), so the two copies' classes, singletons and
#   inline functions never meet (no ODR clash). The sources name the namespace only as
#   `namespace reSIDfp` and `reSIDfp::State`, which the macro covers. The one name outside
#   it is array.h's `template class matrix`, the same text in both trees (checked
#   2026-12-15, dumpbin /symbols): if a bump changes array.h, rename it here too.
# - version.cc and residfp/residfp.cpp are left out: the first defines the extern "C"
#   residfp_version_string the stock copy defines too, and the second is the C++ wrapper
#   (class residfp) that libsidplayfp's own builder uses; ours talks to SID directly.
# - Headers: both trees have SID.h, Filter.h, siddefs-fp.h with the same include guards, so
#   no file may include both. Only grue_emu.cpp includes these, through <residfp_grue/...>.
# - No resampler patches, unlike ext::residfp: Grue's copy already keeps the step's
#   fraction in a 32-bit accumulator (SincResampler, ZeroOrderResampler), exact to well
#   under 0.001 ppm.
#
# The generated headers (siddefs-fp.h, residfp/sidversion.h) are written at configure time
# from the clone's .in templates, with the values configure would give them.

if(NOT DEFINED FLIPSID_LIB_DIR)
    set(FLIPSID_LIB_DIR "${CMAKE_CURRENT_LIST_DIR}/../..")
endif()
set(grueDir "${FLIPSID_LIB_DIR}/residfp-grue")

if(NOT EXISTS "${grueDir}/configure.ac")
    message(FATAL_ERROR
        "residfp-grue: sources not found in ${grueDir}.\n"
        "Run lib/fetch_externals.sh (lib\\fetch_externals.cmd on Windows), then configure again.")
endif()

# configure.ac's version: "1.3.0a". The level may carry a letter, which sidversion.h's
# numeric LIBRESIDFP_VERSION_LEV can't, so that gets the digits only.
file(READ "${grueDir}/configure.ac" grueConfigureAc)
foreach(part major minor level)
    string(REGEX MATCH "m4_define\\(\\[lib_${part}\\], \\[([0-9A-Za-z]+)\\]\\)" _ "${grueConfigureAc}")
    if(NOT CMAKE_MATCH_1)
        message(FATAL_ERROR "residfp-grue: no lib_${part} in ${grueDir}/configure.ac")
    endif()
    set(grue_${part} "${CMAKE_MATCH_1}")
endforeach()
set(PACKAGE_VERSION "${grue_major}.${grue_minor}.${grue_level}")
set(LIB_MAJOR "${grue_major}")
set(LIB_MINOR "${grue_minor}")
string(REGEX MATCH "^[0-9]+" LIB_LEVEL "${grue_level}")
set(RESIDFP_BRANCH_HINTS 1)
set(RESIDFP_INLINING 1)
set(RESIDFP_INLINE inline)
if(MSVC)
    set(HAVE_BUILTIN_EXPECT 0)
else()
    set(HAVE_BUILTIN_EXPECT 1)
endif()

set(grueGenerated "${CMAKE_CURRENT_BINARY_DIR}/generated")
configure_file("${grueDir}/src/siddefs-fp.h.in" "${grueGenerated}/siddefs-fp.h" @ONLY)
configure_file("${grueDir}/src/residfp/sidversion.h.in" "${grueGenerated}/residfp/sidversion.h" @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${grueDir}/configure.ac"
    "${grueDir}/Makefile.am"
)

set(grueSources
    src/Dac.cpp
    src/EnvelopeGenerator.cpp
    src/ExternalFilter.cpp
    src/Filter.cpp
    src/Filter6581.cpp
    src/Filter8580.cpp
    src/FilterModelConfig.cpp
    src/FilterModelConfig6581.cpp
    src/FilterModelConfig8580.cpp
    src/Integrator6581.cpp
    src/Integrator8580.cpp
    src/OpAmp.cpp
    src/SID.cpp
    src/Spline.cpp
    src/State.cpp
    src/WaveformCalculator.cpp
    src/WaveformGenerator.cpp
    src/resample/SincResampler.cpp
)
list(TRANSFORM grueSources PREPEND "${grueDir}/")

add_library(ext_residfp_grue STATIC ${grueSources})
add_library(ext::residfp_grue ALIAS ext_residfp_grue)

target_compile_features(ext_residfp_grue PUBLIC cxx_std_20)
set_target_properties(ext_residfp_grue PROPERTIES
    OUTPUT_NAME residfp_grue
    CXX_EXTENSIONS OFF
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)
# PUBLIC: users must see the same namespace as the library. The version for the credits,
# since residfp_version_string (version.cc) is left out.
target_compile_definitions(ext_residfp_grue
    PUBLIC reSIDfp=reSIDfpGrue
    INTERFACE "FLIPSID_RESIDFP_GRUE_VERSION=\"${PACKAGE_VERSION}\""
)

# The generated headers first, then the clone's src/ (privately: users go through the
# forwarding headers below).
target_include_directories(ext_residfp_grue PRIVATE
    "${grueGenerated}"
    "${grueDir}/src"
)

# Users include <residfp_grue/SID.h>; it includes its neighbours by plain name, so the two
# directories go on users' paths too, as SYSTEM, after flipSID's own. Their header names
# don't clash with libsidplayfp's private headers (checked 2026-12-15), the only other
# third-party tree on grue_emu.cpp's path.
set(grueInclude "${CMAKE_CURRENT_BINARY_DIR}/include")
file(CONFIGURE OUTPUT "${grueInclude}/residfp_grue/SID.h" CONTENT [=[
// Written by lib/cmake/residfp-grue/CMakeLists.txt.
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include "@grueDir@/src/SID.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
]=] @ONLY)
target_include_directories(ext_residfp_grue SYSTEM INTERFACE
    "${grueInclude}"
    "${grueGenerated}"
    "${grueDir}/src"
)

find_package(Threads REQUIRED)
target_link_libraries(ext_residfp_grue PRIVATE Threads::Threads)

if(MSVC)
    # The same as ext::residfp: /Zc:__cplusplus for siddefs-fp.h's standard checks, /utf-8
    # for non-ASCII comments, /w for third-party warnings.
    target_compile_options(ext_residfp_grue PRIVATE /Zc:__cplusplus /utf-8 /w)
    # Users see siddefs-fp.h too.
    target_compile_options(ext_residfp_grue INTERFACE /Zc:__cplusplus)
else()
    # configure's RESIDFP_CXXFLAGS, as for ext::residfp.
    target_compile_options(ext_residfp_grue PRIVATE -ffast-math -fno-unsafe-math-optimizations -w)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(ext_residfp_grue PRIVATE -ftree-loop-vectorize)
    endif()
endif()

if(COMMAND flipsid_configure_third_party)
    flipsid_configure_third_party(ext_residfp_grue)
endif()
