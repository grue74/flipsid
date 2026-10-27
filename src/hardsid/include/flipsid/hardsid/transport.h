// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The thin USB seam under the HardSID driver (DESIGN §7.3, "Modules and data flow" and
// "libusb and per-platform setup"). HardSidDevice talks to a UsbTransport and nothing
// else, so the whole open sequence and every failure rule is tested with a mock; the one
// real implementation is in transport_libusb.cpp, the only file that includes libusb.h.
// No libusb type appears here.
//
// One thread uses a host and its transports (the SID-out service thread, or the probe's
// main thread). The exception is UsbHost::wake().

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::hardsid {

enum class UsbResult : std::uint8_t {
    Ok,
    Timeout,   // the time ran out; a transfer says how far it got
    Gone,      // unplugged
    Access,    // at the claim: another program has the unit. At the open: no permission
    Busy,      // the interface is claimed already (Linux says this where others say Access)
    NotFound,  // no such unit, configuration or interface
    Stall,     // the endpoint halted
    Error      // anything else
};

const char* usbResultName(UsbResult result) noexcept;

// What a bulk transfer did. `transferred` counts even when the result isn't Ok: on Darwin
// a transfer that times out reports the bytes it did send, which the partial-send rule
// relies on.
struct UsbTransfer {
    UsbResult result = UsbResult::Ok;
    std::size_t transferred = 0;
    bool operator==(const UsbTransfer&) const = default;
};

// Whether another program has a unit open, as far as the system tells without an open.
enum class UsbHold : std::uint8_t { Unknown, Free, Held, Absent };

struct UsbHolder {
    UsbHold hold = UsbHold::Unknown;
    std::string owner;  // Held: the registry's text, as exclusiveOwner() gives it
    bool operator==(const UsbHolder&) const = default;
};

// One unit, by where it is plugged in. Reusable: after close() (or a failure, which ends
// in close()) open() starts again, so "reopen with the whole open sequence" needs no new
// object.
//
// Timeouts: the two transfers take one and never block longer. configuration(),
// setConfiguration() and claim() have none to give: libusb's calls for them take no
// timeout, and they are bounded by the operating system only (on Darwin the configuration
// is a cached value and the claim is an IOKit open; unverified how long those can take
// against a wedged unit).
class UsbTransport {
public:
    virtual ~UsbTransport() = default;

    // Finds the unit and opens it. NotFound when it isn't there. "Opened" doesn't mean
    // "available": another program's hold shows at the claim.
    virtual UsbResult open() = 0;
    // The active configuration, 0 when the unit is unconfigured.
    virtual UsbResult configuration(int& value) = 0;
    virtual UsbResult setConfiguration(int value) = 0;
    // Never detaches a kernel driver.
    virtual UsbResult claim(int interfaceNumber) = 0;
    virtual UsbTransfer bulkOut(std::uint8_t endpoint, std::span<const std::uint8_t> data,
                                unsigned timeoutMs) = 0;
    virtual UsbTransfer bulkIn(std::uint8_t endpoint, std::span<std::uint8_t> data,
                               unsigned timeoutMs) = 0;
    // Releases the interface and closes the unit. Safe when nothing is open.
    virtual void close() noexcept = 0;
    // After an open() that was refused: who has the unit, as the system names it (macOS:
    // the registry's "UsbExclusiveOwner", e.g. "pid 71004, flipSID"). Empty when the
    // system doesn't say, and after an open() that worked.
    virtual std::string exclusiveOwner() const { return {}; }
    // Who has the unit now, without opening it or sending it anything (macOS: registry
    // properties alone). Unknown where the system doesn't say: only an open tells then.
    virtual UsbHolder holder() const { return {}; }
};

// "flipSID (pid 71004)" from the registry's "pid 71004, flipSID"; any other text as it
// is, without control characters and cut at 64 bytes; empty for nothing.
std::string exclusiveOwnerText(std::string_view registryValue);

// --- Enumeration ------------------------------------------------------------------------

enum class UsbSpeed : std::uint8_t { Unknown, Low, Full, High, Super, SuperPlus };

const char* usbSpeedName(UsbSpeed speed) noexcept;

struct UsbEndpointInfo {
    std::uint8_t address = 0;     // bit 7: IN
    std::uint8_t attributes = 0;  // bits 0-1: 0 control, 1 isochronous, 2 bulk, 3 interrupt
    std::uint16_t maxPacketSize = 0;
    bool operator==(const UsbEndpointInfo&) const = default;
};

// A device of the HardSID family (VID 0x6581) as the operating system lists it. Read from
// the descriptors the system and libusb already hold: listing claims nothing and sends no
// string, BOS or MS OS request (a BOS request would stall on a full-speed 2.00 device).
// That isn't "no contact" on macOS: creating the host (and every hotplug arrival) makes
// libusb open each device on the bus for a moment and ask for its device descriptor; see
// transport_libusb.cpp.
struct UsbDeviceInfo {
    std::uint16_t vendorId = 0;
    std::uint16_t productId = 0;
    std::uint16_t bcdDevice = 0;
    std::uint16_t bcdUsb = 0;
    std::uint8_t deviceClass = 0;
    std::uint8_t deviceSubClass = 0;
    std::uint8_t deviceProtocol = 0;
    std::uint8_t configurations = 0;
    UsbSpeed speed = UsbSpeed::Unknown;

    // Where it is: the bus and the chain of hub ports down to it. The 4U has no serial
    // string, so this is all that tells two units apart.
    std::uint8_t bus = 0;
    std::uint8_t address = 0;
    std::array<std::uint8_t, 7> ports{};
    std::uint8_t portCount = 0;

    // The first interface of the active configuration (of configuration index 0 when the
    // unit is unconfigured). False when the system had no descriptor to give.
    bool hasConfiguration = false;
    std::uint8_t configurationValue = 0;
    std::uint8_t interfaces = 0;
    std::uint8_t interfaceClass = 0;
    std::uint8_t interfaceSubClass = 0;
    std::uint8_t interfaceProtocol = 0;
    bool selfPowered = false;
    std::uint16_t maxPowerMa = 0;
    std::array<UsbEndpointInfo, 8> endpoints{};
    std::uint8_t endpointCount = 0;

    // "1-2.3": bus 1, port 2 of the root hub, port 3 of the hub there. "1" alone when the
    // system gave no port path.
    std::string location() const;
    bool operator==(const UsbDeviceInfo&) const = default;
};

// "HardSID 4U", "HardSID UPlay", "HardSID Uno", or nullptr for another product id.
const char* productName(std::uint16_t productId) noexcept;
// One of the family's three models (#304).
bool isSupportedProduct(std::uint16_t productId) noexcept;

// --- The host ---------------------------------------------------------------------------

struct HotplugEvents {
    bool arrived = false;
    bool left = false;
};

// The USB library, initialised. Made only once a HardSID entry exists (or by the probe):
// on macOS libusb starts a thread of its own at init, and reads the device descriptor of
// every device on the bus.
class UsbHost {
public:
    virtual ~UsbHost() = default;

    // Every device with the HardSID vendor id, the unsupported products included.
    virtual UsbResult list(std::vector<UsbDeviceInfo>& out) = 0;
    // A transport for the 4U at `location` (UsbDeviceInfo::location()), or for the first
    // 4U found when it is empty. Nothing is opened yet. It must not outlive the host.
    virtual std::unique_ptr<UsbTransport> transport(std::string_view location) = 0;
    // The product ids of the HardSID units the system has plugged in but list() can't
    // see, for want of a driver to open them with. Only Windows has such units: libusb
    // lists nothing there without WinUSB on the unit.
    virtual std::vector<std::uint16_t> driverless() { return {}; }

    // False where libusb can't watch for devices; pollHotplug() then only waits, and the
    // caller finds a unit by list().
    virtual bool hotplugSupported() const noexcept = 0;
    // Lets libusb handle its events for up to `timeoutMs`, then says what happened to a
    // HardSID since the last call. The callback behind it only sets these two flags: it
    // can fire inside a bulk transfer on this same thread, so it mustn't do more.
    virtual HotplugEvents pollHotplug(unsigned timeoutMs) = 0;
    // Ends a pollHotplug() that is waiting. The one call that is safe from another thread.
    virtual void wake() noexcept = 0;
};

// Initialises libusb. Null with a reason in `error` when that fails.
std::unique_ptr<UsbHost> createUsbHost(std::string& error);

} // namespace flipsid::hardsid
