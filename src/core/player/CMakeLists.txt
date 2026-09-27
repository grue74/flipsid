# flipsid::player: plays tunes into an AudioOutput (DESIGN §3). The UI thread sends
# commands; a worker thread prepares libsidplayfp sessions and a render thread plays them
# into the output's ring.

add_library(flipsid_player STATIC
    session.cpp
    tune_files.cpp
)
add_library(flipsid::player ALIAS flipsid_player)

target_include_directories(flipsid_player PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(flipsid_player
    PUBLIC flipsid::common flipsid::output flipsid::engines
    PRIVATE ext::sidplayfp
)

flipsid_configure_target(flipsid_player)
