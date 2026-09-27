# core/settings: the settings file (settings.json in the settings directory, DESIGN §4.5),
# thin helpers over yyjson, and atomic file replacement, which profiles and playlists will
# use too. No SDL: the app passes the directory in.

add_library(flipsid_settings STATIC
    file_io.cpp
    json.cpp
    settings.cpp
)
add_library(flipsid::settings ALIAS flipsid_settings)

target_include_directories(flipsid_settings PUBLIC include)
# json.h exposes yyjson's types; settings.h the engine settings.
target_link_libraries(flipsid_settings PUBLIC ext::yyjson flipsid::engines)

flipsid_configure_target(flipsid_settings)
