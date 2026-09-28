# flipsid::warnings: the strict warning set for flipSID's own targets.
#
# Link it PRIVATE (flipsid_configure_target() does) and never to third-party targets:
# their code isn't ours to fix, and their headers reach us as SYSTEM includes so their
# warnings don't show up in our builds either.
#
# -Wconversion is left out for now: DSP code converts between float, double and integer
# samples on nearly every line, so it would mostly produce noise. Worth trying per module.

add_library(flipsid_warnings INTERFACE)
add_library(flipsid::warnings ALIAS flipsid_warnings)

if(MSVC)
    target_compile_options(flipsid_warnings INTERFACE
        /W4
        "$<$<COMPILE_LANGUAGE:CXX>:/permissive->"
    )
    if(FLIPSID_WARNINGS_AS_ERRORS)
        target_compile_options(flipsid_warnings INTERFACE /WX)
    endif()
else()
    target_compile_options(flipsid_warnings INTERFACE
        -Wall
        -Wextra
        -Wpedantic
        -Wshadow
        -Wformat=2
        -Wimplicit-fallthrough
        "$<$<COMPILE_LANGUAGE:CXX>:-Wnon-virtual-dtor;-Woverloaded-virtual>"
    )
    # GCC 12's -Wrestrict misfires inside libstdc++'s inlined string code: "literal" +
    # std::string and string::insert(pos, "x") get flagged (GCC bug 105329). It failed the
    # MinGW-w64 GCC 12.2 build in five of our files. Other versions keep the warning.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 12
       AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 13)
        target_compile_options(flipsid_warnings INTERFACE -Wno-restrict)
    endif()
    if(FLIPSID_WARNINGS_AS_ERRORS)
        target_compile_options(flipsid_warnings INTERFACE -Werror)
    endif()
endif()
