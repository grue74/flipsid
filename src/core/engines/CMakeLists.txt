# core/engines: the SID emulation engines (DESIGN §2.4). EngineSettings, the factory that
# turns them into a libsidplayfp builder and SidConfig, and our builder for classic reSID
# 1.0, which libsidplayfp 3.x no longer has.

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

add_library(flipsid_engines STATIC
    chip_presets.cpp
    engine_factory.cpp
)
add_library(flipsid::engines ALIAS flipsid_engines)

target_include_directories(flipsid_engines PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
# ext::resid's archive has to reach the final link along with the object library's code.
target_link_libraries(flipsid_engines
    PUBLIC ext::sidplayfp
    PRIVATE flipsid_engines_resid ext::resid
)
flipsid_configure_target(flipsid_engines)
