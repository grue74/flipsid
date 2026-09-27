# flipsid::common: lock-free building blocks shared by the modules (DESIGN §3): SpscQueue,
# AudioRing and TripleBuffer. No dependencies beyond the standard library.

add_library(flipsid_common STATIC
    audio_ring.cpp
)
add_library(flipsid::common ALIAS flipsid_common)

target_include_directories(flipsid_common PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

flipsid_configure_target(flipsid_common)
