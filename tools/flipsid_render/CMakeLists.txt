# flipsid-render: renders a tune to WAV offline through the player's sessions and measures
# its EBU R128 loudness (DESIGN §2.4: A/B listening). A developer tool: built by default
# so it keeps compiling, never installed or shipped.

add_executable(flipsid_render main.cpp)
set_target_properties(flipsid_render PROPERTIES OUTPUT_NAME flipsid-render)
target_link_libraries(flipsid_render PRIVATE flipsid::player flipsid::engines ext::sidplayfp ext::ebur128)
flipsid_configure_target(flipsid_render)
