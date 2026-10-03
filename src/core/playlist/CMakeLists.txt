# core/playlist: Liked Songs now (liked_songs.h, DESIGN §4.4); the playlist model and its
# JSON format come with #149, whose entries Liked Songs' entries already match. No SDL:
# the app passes the directory in.

add_library(flipsid_playlist STATIC
    liked_songs.cpp
)
add_library(flipsid::playlist ALIAS flipsid_playlist)

target_include_directories(flipsid_playlist PUBLIC include)
# Tunes are known by library::Md5; the file handling and JSON are core/settings'.
target_link_libraries(flipsid_playlist PUBLIC flipsid::library flipsid::settings flipsid::common)

flipsid_configure_target(flipsid_playlist)
