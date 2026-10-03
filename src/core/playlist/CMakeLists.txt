# core/playlist: the playlist and the order it plays in (playlist.h), and Liked Songs
# (liked_songs.h), DESIGN §4.4. No SDL: the app passes the directory in.

add_library(flipsid_playlist STATIC
    liked_songs.cpp
    playlist.cpp
)
add_library(flipsid::playlist ALIAS flipsid_playlist)

target_include_directories(flipsid_playlist PUBLIC include)
# Tunes are known by library::Md5; the file handling and JSON are core/settings'.
target_link_libraries(flipsid_playlist PUBLIC flipsid::library flipsid::settings flipsid::common)

flipsid_configure_target(flipsid_playlist)
