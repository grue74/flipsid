# core/sidout: SID register writes for hardware that the host drives with cycle-stamped
# writes (DESIGN §7.3). For now the device-independent pieces the bring-up tools need:
# DeviceOp, our own silence and reset sequences, the clock adapter (tempo, pitch, the write
# gap) and the step from a tune's writes to device ops. The stream, the scheduler and
# the service land here later, and bring common, log and Threads with them. No
# libsidplayfp or USB type enters this module.

add_library(flipsid_sidout STATIC
    clock_adapter.cpp
    sequences.cpp
    write_ops.cpp
)
add_library(flipsid::sidout ALIAS flipsid_sidout)

target_include_directories(flipsid_sidout PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")

flipsid_configure_target(flipsid_sidout)
