# player_probe: a manual check of the Player on a real device (plays a tune, seeks, switches
# engines, prints snapshots) and a benchmark of seeks on real tunes (--bench). Not a CTest
# entry, since it needs tunes and makes sound. Built together with the tests so it keeps
# compiling; never installed or shipped.

add_executable(player_probe main.cpp)
target_link_libraries(player_probe PRIVATE flipsid::player ext::sidplayfp)
flipsid_configure_target(player_probe)
