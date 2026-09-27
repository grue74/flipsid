# ui: ImGui panels, fonts and theme, and the frame scheduling of the event-driven UI.
# ImGui only: the SDL window, GL context and event loop live in the app.

include(flipsid_embed)

add_library(flipsid_ui STATIC
    context.cpp
    fonts.cpp
    frame_scheduler.cpp
    main_window.cpp
    theme.cpp
)
add_library(flipsid::ui ALIAS flipsid_ui)

target_include_directories(flipsid_ui PUBLIC include)
target_link_libraries(flipsid_ui PUBLIC ext::imgui)

# About 106 KB of font data in the binary (DESIGN §5.5).
set(fontDir "${PROJECT_SOURCE_DIR}/assets/fonts")
flipsid_embed_files(flipsid_ui
    NAMESPACE flipsid::ui::embedded
    HEADER flipsid/ui/embedded_fonts.h
    FILES
        interRegular=${fontDir}/Inter-Regular.ttf
        interSemiBold=${fontDir}/Inter-SemiBold.ttf
        jetBrainsMonoRegular=${fontDir}/JetBrainsMono-Regular.ttf
)

flipsid_configure_target(flipsid_ui)
