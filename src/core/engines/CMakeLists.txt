# core/engines: the SID emulation engines (DESIGN §2.4). EngineSettings, the factory that
# turns them into a libsidplayfp builder and SidConfig, and our builder for classic reSID
# 1.0, which libsidplayfp 3.x no longer has, and for Lankila's original resid-fp
# (libsidplayfp 0.1.1).

# The reSID builder is a libsidplayfp sidbuilder, so it needs libsidplayfp's private
# headers (sidemu.h, Event.h), and with them config.h's PACKAGE/VERSION macros, plus reSID's
# own headers and their likely()/unlikely() macros. Its own object library keeps all of
# that out of the rest of the module.
add_library(flipsid_engines_resid OBJECT
    resid_builder.cpp
    resid_emu.cpp
)
target_include_directories(flipsid_engines_resid PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(flipsid_engines_resid
    PUBLIC ext::sidplayfp
    PRIVATE ext::sidplayfp_internal ext::resid
)
flipsid_configure_target(flipsid_engines_resid)

# The same for the Lankila builder, with resid-fp's headers (and its RESID_INLINE, M_PI...
# macros) in place of reSID's.
add_library(flipsid_engines_lankila OBJECT
    lankila_builder.cpp
    lankila_emu.cpp
)
target_include_directories(flipsid_engines_lankila PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(flipsid_engines_lankila
    PUBLIC ext::sidplayfp
    PRIVATE ext::sidplayfp_internal ext::residfp2011
)
flipsid_configure_target(flipsid_engines_lankila)

add_library(flipsid_engines STATIC
    chip_presets.cpp
    engine_factory.cpp
    lankila_presets.cpp
    sid_sound.cpp
)
add_library(flipsid::engines ALIAS flipsid_engines)

target_include_directories(flipsid_engines PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
# ext::resid's and ext::residfp2011's archives have to reach the final link along with the
# object libraries' code.
target_link_libraries(flipsid_engines
    PUBLIC ext::sidplayfp
    PRIVATE flipsid_engines_resid ext::resid flipsid_engines_lankila ext::residfp2011
)
flipsid_configure_target(flipsid_engines)
