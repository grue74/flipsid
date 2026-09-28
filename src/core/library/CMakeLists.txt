# core/library: the tune library (DESIGN §3): PSID/RSID headers and the HVSC MD5 that
# identifies tunes (§4.1), HVSC's song length database (§4.3), STIL.txt and BUGlist.txt,
# the collection's scan and its index cache, and the index with its folder tree, lookups
# and search (§5.4).
# No SDL, ImGui or libsidplayfp: the index reads 61k headers on a background thread, and
# the player isn't needed for that. Songlengths.md5, STIL.txt and BUGlist.txt each work on
# their own, without the rest of the collection (DESIGN §1 goal 6).

add_library(flipsid_library STATIC
    buglist.cpp
    catalog.cpp
    library_index.cpp
    md5.cpp
    scanner.cpp
    search.cpp
    song_lengths.cpp
    stil.cpp
    text_fold.cpp
    tune_info.cpp
)
add_library(flipsid::library ALIAS flipsid_library)

target_include_directories(flipsid_library PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")

find_package(Threads REQUIRED)
# common for fileio (the cache's atomic writes).
target_link_libraries(flipsid_library PRIVATE flipsid::common Threads::Threads)

flipsid_configure_target(flipsid_library)
