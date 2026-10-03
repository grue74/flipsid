# The flipSID player.
#
# macOS: an app bundle, flipSID.app. The bundle's Info.plist is what makes it a proper
# app: its name in the menu bar and Dock, Retina rendering, the integrated GPU on
# dual-GPU Macs (NSSupportsAutomaticGraphicsSwitching), and later file associations,
# microphone access for recording (§8) and a DMG. The executable inside,
# flipSID.app/Contents/MacOS/flipSID, still runs from a terminal with arguments.
# Windows: a GUI-subsystem exe (no console window); SDL_main supplies WinMain.
# Linux: a plain executable.

# What the app decides without a window or device (the command line, when to run the audio
# device, one file dialog at a time), on its own so the tests can link it.
add_library(flipsid_cli STATIC command_line.cpp device_policy.cpp file_dialogs.cpp)
add_library(flipsid::cli ALIAS flipsid_cli)
target_include_directories(flipsid_cli PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
flipsid_configure_target(flipsid_cli)

add_executable(flipsid
    app.cpp
    app_library.cpp
    app_profiles.cpp
    app_settings.cpp
    app_song_end.cpp
    main.cpp
    reveal.cpp
)

target_link_libraries(flipsid PRIVATE
    flipsid::cli
    flipsid::common
    flipsid::library
    flipsid::log
    flipsid::output
    flipsid::player
    flipsid::profiles
    flipsid::settings
    flipsid::ui
    flipsid::version
    ext::SDL3
    ext::imgui
)

if(APPLE)
    target_sources(flipsid PRIVATE macos/display_link.cpp macos/window_sheet.cpp)
    target_link_libraries(flipsid PRIVATE "-framework CoreVideo")
    set_target_properties(flipsid PROPERTIES
        MACOSX_BUNDLE TRUE
        OUTPUT_NAME flipSID
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/macos/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME flipSID
        MACOSX_BUNDLE_GUI_IDENTIFIER com.dahliazone.flipsid
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    )
elseif(WIN32)
    set_target_properties(flipsid PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

flipsid_configure_app(flipsid)
