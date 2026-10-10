# core/sidout: SID register writes for hardware that the host drives with cycle-stamped
# writes (DESIGN §7.3). For now only the device-independent pieces the bring-up probe
# needs: DeviceOp, and our own silence and reset sequences. The stream, the scheduler and
# the service land here later, and bring common, log and Threads with them. No
# libsidplayfp or USB type enters this module.

add_library(flipsid_sidout STATIC
    sequences.cpp
)
add_library(flipsid::sidout ALIAS flipsid_sidout)

target_include_directories(flipsid_sidout PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")

flipsid_configure_target(flipsid_sidout)
