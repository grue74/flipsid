# core/profiles: SID profiles, the built-in defaults and profiles.json (DESIGN §4.2, §4.5).
# resolve.h picks a tune's profile and clock (#150). No SDL: the app passes the directory in.

add_library(flipsid_profiles STATIC
    profile.cpp
    profile_store.cpp
    resolve.cpp
)
add_library(flipsid::profiles ALIAS flipsid_profiles)

target_include_directories(flipsid_profiles PUBLIC include)
# The engine settings' JSON and the file handling are core/settings'.
target_link_libraries(flipsid_profiles PUBLIC flipsid::settings flipsid::engines flipsid::common)

flipsid_configure_target(flipsid_profiles)
