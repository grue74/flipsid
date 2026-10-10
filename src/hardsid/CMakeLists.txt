# hardsid: the HardSID 4U driver (DESIGN §7.3). `protocol` is the wire format (constants,
# package encoder, status parser) with no I/O; `transport` is the thin USB seam, whose
# libusb side is transport_libusb.cpp, the only file that includes libusb.h; `device` is
# the open sequence, the fill rule and the failure rules over that seam. The provider for
# core/sidout lands here later.

add_library(flipsid_hardsid STATIC
    protocol.cpp
    transport.cpp
    transport_libusb.cpp
    device.cpp
)
add_library(flipsid::hardsid ALIAS flipsid_hardsid)

target_include_directories(flipsid_hardsid PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")

# protocol.h takes sidout's DeviceOp. libusb stays private: no libusb type is in a header,
# and a user of this library that never calls createUsbHost() links none of it.
target_link_libraries(flipsid_hardsid
    PUBLIC flipsid::sidout
    PRIVATE ext::libusb
)

flipsid_configure_target(flipsid_hardsid)
