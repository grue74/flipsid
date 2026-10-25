# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Stops early on a toolchain too old for our C++20, rather than with missing-header
# errors halfway through the build. CMake accepts cxx_std_20 on GCC 9 (-std=c++2a), but
# <span> and <numbers> first shipped in libstdc++ 10.
#
# Minimums: GCC 10, and MSVC 19.29.30036.3 (Visual Studio 2019 16.10), the first for
# which CMake uses /external:I, which keeps third-party headers out of our /W4. Clang has
# no single minimum because it uses the platform's standard library: Ubuntu 20.04's Clang
# pairs with libstdc++ 9. The probe below catches that, and any toolchain not listed.

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 10)
    message(FATAL_ERROR
        "flipSID needs GCC 10 or newer (found ${CMAKE_CXX_COMPILER_VERSION}). On Ubuntu "
        "20.04: apt install g++-10, then configure a new build directory with "
        "-DCMAKE_C_COMPILER=gcc-10 -DCMAKE_CXX_COMPILER=g++-10.")
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 19.29.30036.3)
    message(FATAL_ERROR
        "flipSID needs Visual Studio 2019 16.10 or newer "
        "(MSVC 19.29.30036.3; found ${CMAKE_CXX_COMPILER_VERSION}).")
endif()

include(CheckCXXSourceCompiles)

function(flipsid_check_cxx20_library)
    # Only in this function's scope: our targets ask for C++20 themselves.
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    set(CMAKE_REQUIRED_QUIET ON)
    check_cxx_source_compiles([=[
#include <numbers>
#include <span>
#include <string>
int main()
{
    const double values[] = {std::numbers::pi};
    const std::span<const double> view(values);
    return std::string("flipSID").starts_with("flip") && view.size() == 1 ? 0 : 1;
}
]=] FLIPSID_HAVE_CXX20_LIBRARY)
    if(NOT FLIPSID_HAVE_CXX20_LIBRARY)
        # The result is cached, failures too; drop it so the next configure checks again.
        unset(FLIPSID_HAVE_CXX20_LIBRARY CACHE)
        message(FATAL_ERROR
            "flipSID: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION} and its standard "
            "library can't compile C++20's <span>, <numbers> and std::string::starts_with. "
            "Use GCC 10+, Clang with libstdc++ 10+ or libc++, Visual Studio 2019 16.10+ or a "
            "current Xcode.")
    endif()
endfunction()
flipsid_check_cxx20_library()
