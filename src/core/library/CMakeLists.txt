# core/library: the tune library (DESIGN §3), starting with the HVSC MD5 that identifies
# tunes (§4.1). No SDL, ImGui or libsidplayfp: the index works on 61k tunes on a
# background thread, and the player isn't needed for that.

add_library(flipsid_library STATIC
    md5.cpp
)
add_library(flipsid::library ALIAS flipsid_library)

target_include_directories(flipsid_library PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")

flipsid_configure_target(flipsid_library)
