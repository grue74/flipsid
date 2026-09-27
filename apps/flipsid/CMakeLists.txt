# The flipSID player.
#
# A console executable for now: the macOS app bundle (MACOSX_BUNDLE) and the Windows GUI
# subsystem (WIN32_EXECUTABLE) come with the real window (#131) and packaging.

add_executable(flipsid main.cpp)

target_link_libraries(flipsid PRIVATE
    flipsid::version
    ext::SDL3
    ext::imgui
    ext::miniaudio
    ext::yyjson
    ext::ebur128
    ext::sidplayfp
)

flipsid_configure_app(flipsid)
