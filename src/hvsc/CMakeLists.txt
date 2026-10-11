# hvsc: getting HVSC onto the disk (DESIGN §8.1). So far `unpack`: a release's 7z archive
# into a folder, through libarchive's 7z reader. The download and the replacing of an
# installed collection come next.

add_library(flipsid_hvsc STATIC
    unpack.cpp
)
add_library(flipsid::hvsc ALIAS flipsid_hvsc)

target_include_directories(flipsid_hvsc PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")

# libarchive stays private: no libarchive type is in a header.
target_link_libraries(flipsid_hvsc
    PUBLIC flipsid::common
    PRIVATE ext::archive ext::lzma
)

flipsid_configure_target(flipsid_hvsc)
