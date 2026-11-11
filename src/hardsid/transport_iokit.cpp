// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The macOS side of the USB seam: IOKit's IOUSBLib directly, with no libusb.
//
// Why not libusb here: on macOS 26.6.2 libusb 1.0.30's interface claim panicked the kernel
// with a HardSID 4U (docs/hardsid-usb.md, "The claim panics macOS"). libusb lists every
// endpoint of an interface when it claims it, through GetPipePropertiesV3 and
// GetEndpointPropertiesV3, and the second call took IOUSBHostFamily down. This transport
// asks IOKit nothing about a pipe: the pipe numbers come from the order of the endpoint
// descriptors in the cached configuration descriptor (pipe 1 is the first endpoint), which
// held on the unit (docs/hardsid-bringup-log.md, run 3). Keep it that way: no
// GetPipeProperties, GetPipePropertiesV3, GetEndpointProperties or
// GetEndpointPropertiesV3 call may be added here.
//
// Transfers are asynchronous underneath (WritePipeAsyncTO, ReadPipeAsyncTO) and waited
// for on the calling thread's run loop in a private mode, because only the completion
// callback says how many bytes a transfer that timed out did move, which the partial-send
// rule needs. The kernel enforces the timeouts.

#include <flipsid/hardsid/transport.h>

#include <flipsid/hardsid/protocol.h>

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOMessage.h>
#include <IOKit/usb/IOUSBLib.h>

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace flipsid::hardsid {
namespace {

// A run loop mode of our own: waiting in it runs our sources and nobody else's.
const CFStringRef runLoopMode = CFSTR("org.flipsid.hardsid.usb");

// IOKit's default port. kIOMainPortDefault is the name for it from macOS 12 on and
// kIOMasterPortDefault is deprecated there; both are MACH_PORT_NULL, and we build for 11.
const mach_port_t defaultPort = MACH_PORT_NULL;

// How much longer than its own timeout a transfer is waited for before the pipe is
// aborted by hand; the kernel's timeout should always come first.
constexpr unsigned abortGraceMs = 1000;

// A crash trail for the bring-up: with FLIPSID_USB_JOURNAL set to a file path, every
// IOKit call that reaches the unit writes a line there before it is made and another
// after, each forced to the disk (F_FULLFSYNC; fsync() alone leaves it in the drive's
// cache on macOS). After a kernel panic the last "BEGIN" without an "END" names the call.
// Unset, which is the normal case, this does nothing: it must never run on a playing
// path, since a full sync takes milliseconds.
int journalFd() noexcept
{
    static const int fd = [] {
        const char* path = std::getenv("FLIPSID_USB_JOURNAL");
        return path && *path ? ::open(path, O_WRONLY | O_CREAT | O_APPEND, 0644) : -1;
    }();
    return fd;
}

__attribute__((format(printf, 1, 2))) void journal(const char* format, ...) noexcept
{
    const int fd = journalFd();
    if (fd < 0) {
        return;
    }
    char text[256];
    timespec now{};
    clock_gettime(CLOCK_REALTIME, &now);
    tm local{};
    localtime_r(&now.tv_sec, &local);
    int used = static_cast<int>(std::strftime(text, sizeof text, "%H:%M:%S", &local));
    used += std::snprintf(text + used, sizeof text - static_cast<std::size_t>(used), ".%03ld  ",
                          now.tv_nsec / 1000000);
    va_list args;
    va_start(args, format);
    used += std::vsnprintf(text + used, sizeof text - static_cast<std::size_t>(used) - 1, format, args);
    va_end(args);
    used = (std::min)(used, static_cast<int>(sizeof text) - 1);
    text[used++] = '\n';
    (void)!::write(fd, text, static_cast<std::size_t>(used));
    if (fcntl(fd, F_FULLFSYNC) != 0) {
        fsync(fd);
    }
}

UsbResult fromIoReturn(IOReturn result) noexcept
{
    switch (result) {
    case kIOReturnSuccess:
    case kIOReturnUnderrun:  // a short read is a read
        return UsbResult::Ok;
    case kIOUSBTransactionTimeout:
    case kIOReturnTimeout:
        return UsbResult::Timeout;
    case kIOReturnNoDevice:
    case kIOReturnNotAttached:
    case kIOReturnOffline:
        return UsbResult::Gone;
    case kIOReturnExclusiveAccess:
    case kIOReturnNotPermitted:
    case kIOReturnNotPrivileged:
        return UsbResult::Access;
    case kIOUSBPipeStalled:
        return UsbResult::Stall;
    case kIOUSBUnknownPipeErr:
        return UsbResult::NotFound;
    default:
        return UsbResult::Error;
    }
}

UsbSpeed fromIokitSpeed(UInt8 speed) noexcept
{
    switch (speed) {
    case kUSBDeviceSpeedLow: return UsbSpeed::Low;
    case kUSBDeviceSpeedFull: return UsbSpeed::Full;
    case kUSBDeviceSpeedHigh: return UsbSpeed::High;
    case kUSBDeviceSpeedSuper: return UsbSpeed::Super;
    case kUSBDeviceSpeedSuperPlus: return UsbSpeed::SuperPlus;
    default: return UsbSpeed::Unknown;
    }
}

// Every USB device. A dictionary with idVendor alone matches nothing: IOKit's USB matching
// takes the vendor id only together with a product id or a class, and we want the whole
// family, so the vendor is checked on each service instead (isHardSid()).
io_iterator_t matchUsbDevices()
{
    CFMutableDictionaryRef match = IOServiceMatching("IOUSBHostDevice");
    if (!match) {
        return IO_OBJECT_NULL;
    }
    io_iterator_t iterator = IO_OBJECT_NULL;
    // Consumes `match`.
    if (IOServiceGetMatchingServices(defaultPort, match, &iterator) != kIOReturnSuccess) {
        return IO_OBJECT_NULL;
    }
    return iterator;
}

IOUSBDeviceInterface182** deviceInterface(io_service_t service)
{
    IOCFPlugInInterface** plugin = nullptr;
    SInt32 score = 0;
    if (IOCreatePlugInInterfaceForService(service, kIOUSBDeviceUserClientTypeID,
                                          kIOCFPlugInInterfaceID, &plugin, &score)
            != kIOReturnSuccess
        || !plugin) {
        return nullptr;
    }
    IOUSBDeviceInterface182** device = nullptr;
    (*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID182),
                              reinterpret_cast<LPVOID*>(&device));
    (*plugin)->Release(plugin);
    return device;
}

bool registryNumber(io_service_t service, CFStringRef key, SInt32& value)
{
    CFTypeRef property = IORegistryEntryCreateCFProperty(service, key, kCFAllocatorDefault, 0);
    if (!property) {
        return false;
    }
    const bool ok = CFGetTypeID(property) == CFNumberGetTypeID()
                    && CFNumberGetValue(static_cast<CFNumberRef>(property), kCFNumberSInt32Type,
                                        &value);
    CFRelease(property);
    return ok;
}

// Who has the device open, as the registry entry says ("pid 71004, flipSID"); empty when
// nobody has, or the property isn't there. A registry read: nothing goes to the device.
// Seen for another flipSID holding the unit (bring-up run 23); other holders weren't.
std::string registryOwner(io_service_t service)
{
    std::string owner;
    CFTypeRef property = IORegistryEntryCreateCFProperty(service, CFSTR("UsbExclusiveOwner"),
                                                         kCFAllocatorDefault, 0);
    if (!property) {
        return owner;
    }
    if (CFGetTypeID(property) == CFStringGetTypeID()) {
        char buffer[128] = {};
        if (CFStringGetCString(static_cast<CFStringRef>(property), buffer, sizeof(buffer),
                               kCFStringEncodingUTF8)) {
            owner = buffer;
        }
    }
    CFRelease(property);
    return owner;
}

// From the registry, so that no plug-in is made for the other devices on the bus.
bool isHardSid(io_service_t service)
{
    SInt32 vendor = 0;
    return registryNumber(service, CFSTR("idVendor"), vendor) && vendor == vendorId;
}

void setLocation(UsbDeviceInfo& info, UInt32 location)
{
    info.bus = static_cast<std::uint8_t>(location >> 24);
    info.portCount = 0;
    for (int shift = 20; shift >= 0 && info.portCount < info.ports.size(); shift -= 4) {
        const std::uint8_t port = (location >> shift) & 0x0F;
        if (port == 0) {
            break;
        }
        info.ports[info.portCount++] = port;
    }
}

// A location id (the registry's "locationID") as UsbDeviceInfo::location() words it.
std::string locationText(UInt32 location)
{
    UsbDeviceInfo info;
    setLocation(info, location);
    return info.location();
}

// Fills `info` from what IOKit already holds: registry properties and the cached
// configuration descriptor. No open and no request to the device.
bool describe(io_service_t service, IOUSBDeviceInterface182** device, UsbDeviceInfo& info)
{
    info = UsbDeviceInfo{};
    UInt16 vendor = 0;
    UInt16 product = 0;
    UInt16 release = 0;
    if ((*device)->GetDeviceVendor(device, &vendor) != kIOReturnSuccess
        || (*device)->GetDeviceProduct(device, &product) != kIOReturnSuccess || vendor != vendorId) {
        return false;
    }
    (*device)->GetDeviceReleaseNumber(device, &release);
    info.vendorId = vendor;
    info.productId = product;
    info.bcdDevice = release;
    SInt32 number = 0;
    if (registryNumber(service, CFSTR("bcdUSB"), number)) {
        info.bcdUsb = static_cast<std::uint16_t>(number);
    }
    UInt8 byte = 0;
    if ((*device)->GetDeviceClass(device, &byte) == kIOReturnSuccess) {
        info.deviceClass = byte;
    }
    if ((*device)->GetDeviceSubClass(device, &byte) == kIOReturnSuccess) {
        info.deviceSubClass = byte;
    }
    if ((*device)->GetDeviceProtocol(device, &byte) == kIOReturnSuccess) {
        info.deviceProtocol = byte;
    }
    if ((*device)->GetNumberOfConfigurations(device, &byte) == kIOReturnSuccess) {
        info.configurations = byte;
    }
    if ((*device)->GetDeviceSpeed(device, &byte) == kIOReturnSuccess) {
        info.speed = fromIokitSpeed(byte);
    }
    USBDeviceAddress address = 0;
    if ((*device)->GetDeviceAddress(device, &address) == kIOReturnSuccess) {
        info.address = static_cast<std::uint8_t>(address);
    }
    // The location id is the bus in its top byte and one hub port per nibble below it,
    // root first: 0x00120000 is bus 0, port 1, then port 2 of the hub there.
    UInt32 location = 0;
    if ((*device)->GetLocationID(device, &location) == kIOReturnSuccess) {
        setLocation(info, location);
    }

    IOUSBConfigurationDescriptorPtr config = nullptr;
    if ((*device)->GetConfigurationDescriptorPtr(device, 0, &config) != kIOReturnSuccess || !config) {
        return true;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(config);
    const std::size_t total = static_cast<std::size_t>(bytes[2] | (bytes[3] << 8));
    info.hasConfiguration = true;
    info.interfaces = bytes[4];
    info.configurationValue = bytes[5];
    info.selfPowered = (bytes[7] & 0x40) != 0;
    info.maxPowerMa = static_cast<std::uint16_t>(bytes[8] * 2);
    bool inFirstInterface = false;
    bool seenInterface = false;
    for (std::size_t at = 0; at + 2 <= total && bytes[at] >= 2; at += bytes[at]) {
        const std::uint8_t type = bytes[at + 1];
        if (type == kUSBInterfaceDesc && at + 9 <= total) {
            // Only the first interface descriptor (interface 0, alternate 0).
            inFirstInterface = !seenInterface;
            if (inFirstInterface) {
                info.interfaceClass = bytes[at + 5];
                info.interfaceSubClass = bytes[at + 6];
                info.interfaceProtocol = bytes[at + 7];
            }
            seenInterface = true;
        } else if (type == kUSBEndpointDesc && at + 7 <= total && inFirstInterface
                   && info.endpointCount < info.endpoints.size()) {
            UsbEndpointInfo& endpoint = info.endpoints[info.endpointCount++];
            endpoint.address = bytes[at + 2];
            endpoint.attributes = bytes[at + 3];
            endpoint.maxPacketSize = static_cast<std::uint16_t>(bytes[at + 4] | (bytes[at + 5] << 8));
        }
    }
    return true;
}

// What a completion callback leaves for the waiting thread.
struct Completion {
    bool done = false;
    IOReturn result = kIOReturnSuccess;
    std::size_t transferred = 0;
};

void onTransferDone(void* context, IOReturn result, void* transferred)
{
    auto* completion = static_cast<Completion*>(context);
    completion->result = result;
    completion->transferred = static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(transferred));
    completion->done = true;
    CFRunLoopStop(CFRunLoopGetCurrent());
}

class IokitTransport final : public UsbTransport {
public:
    explicit IokitTransport(std::string location) : location_(std::move(location)) {}
    ~IokitTransport() override { close(); }
    IokitTransport(const IokitTransport&) = delete;
    IokitTransport& operator=(const IokitTransport&) = delete;

    std::string exclusiveOwner() const override { return owner_; }

    // From registry properties alone (vendor, product, location, owner): no plug-in is
    // made and nothing is asked of the device, so this is safe every 2 s beside another
    // program's stream. That the owner property goes when its holder closes the device
    // wasn't watched (it is there while the holder has it: bring-up run 23).
    UsbHolder holder() const override
    {
        UsbHolder out;
        out.hold = UsbHold::Absent;
        const io_iterator_t iterator = matchUsbDevices();
        if (iterator == IO_OBJECT_NULL) {
            return out;
        }
        bool found = false;
        for (io_service_t service = IOIteratorNext(iterator); service != IO_OBJECT_NULL;
             service = IOIteratorNext(iterator)) {
            SInt32 product = 0;
            SInt32 location = 0;
            if (!found && isHardSid(service) && registryNumber(service, CFSTR("idProduct"), product)
                && isSupportedProduct(static_cast<std::uint16_t>(product))
                && (location_.empty()
                    || (registryNumber(service, CFSTR("locationID"), location)
                        && locationText(static_cast<UInt32>(location)) == location_))) {
                found = true;
                out.owner = registryOwner(service);
                out.hold = out.owner.empty() ? UsbHold::Free : UsbHold::Held;
            }
            IOObjectRelease(service);
        }
        IOObjectRelease(iterator);
        return out;
    }

    UsbResult open() override
    {
        close();
        owner_.clear();
        const io_iterator_t iterator = matchUsbDevices();
        if (iterator == IO_OBJECT_NULL) {
            return UsbResult::NotFound;
        }
        UsbResult result = UsbResult::NotFound;
        for (io_service_t service = IOIteratorNext(iterator); service != IO_OBJECT_NULL;
             service = IOIteratorNext(iterator)) {
            IOUSBDeviceInterface182** device = isHardSid(service) ? deviceInterface(service) : nullptr;
            UsbDeviceInfo info;
            const bool wanted = device && describe(service, device, info)
                                && isSupportedProduct(info.productId)
                                && (location_.empty() || info.location() == location_);
            // Before the open, which makes us the owner: who has it now, for a refusal.
            std::string owner = wanted ? registryOwner(service) : std::string();
            IOObjectRelease(service);
            if (!wanted) {
                if (device) {
                    (*device)->Release(device);
                }
                continue;
            }
            // Succeeds while other programs hold device user clients (browsers do, for
            // every device): only another open is refused.
            journal("BEGIN USBDeviceOpen (%s)", info.location().c_str());
            const IOReturn kr = (*device)->USBDeviceOpen(device);
            journal("END   USBDeviceOpen -> 0x%08x", kr);
            result = fromIoReturn(kr);
            if (result == UsbResult::Ok) {
                device_ = device;
                info_ = info;
            } else {
                (*device)->Release(device);
                owner_ = std::move(owner);
            }
            break;
        }
        IOObjectRelease(iterator);
        return result;
    }

    UsbResult configuration(int& value) override
    {
        if (!device_) {
            return UsbResult::Gone;
        }
        UInt8 current = 0;
        journal("BEGIN GetConfiguration");
        const IOReturn kr = (*device_)->GetConfiguration(device_, &current);
        journal("END   GetConfiguration -> 0x%08x, value %u", kr, current);
        value = current;
        return fromIoReturn(kr);
    }

    UsbResult setConfiguration(int value) override
    {
        if (!device_) {
            return UsbResult::Gone;
        }
        journal("BEGIN SetConfiguration(%d)", value);
        const IOReturn kr = (*device_)->SetConfiguration(device_, static_cast<UInt8>(value));
        journal("END   SetConfiguration -> 0x%08x", kr);
        return fromIoReturn(kr);
    }

    UsbResult claim(int interfaceNumber) override
    {
        if (!device_) {
            return UsbResult::Gone;
        }
        releaseInterface();

        IOUSBFindInterfaceRequest request;
        request.bInterfaceClass = kIOUSBFindInterfaceDontCare;
        request.bInterfaceSubClass = kIOUSBFindInterfaceDontCare;
        request.bInterfaceProtocol = kIOUSBFindInterfaceDontCare;
        request.bAlternateSetting = kIOUSBFindInterfaceDontCare;
        io_iterator_t iterator = IO_OBJECT_NULL;
        journal("BEGIN claim(%d): CreateInterfaceIterator, plug-in, GetInterfaceNumber", interfaceNumber);
        IOReturn kr = (*device_)->CreateInterfaceIterator(device_, &request, &iterator);
        if (kr != kIOReturnSuccess) {
            journal("END   CreateInterfaceIterator -> 0x%08x", kr);
            return fromIoReturn(kr);
        }
        IOUSBInterfaceInterface190** found = nullptr;
        for (io_service_t service = IOIteratorNext(iterator); service != IO_OBJECT_NULL && !found;
             service = IOIteratorNext(iterator)) {
            IOCFPlugInInterface** plugin = nullptr;
            SInt32 score = 0;
            kr = IOCreatePlugInInterfaceForService(service, kIOUSBInterfaceUserClientTypeID,
                                                   kIOCFPlugInInterfaceID, &plugin, &score);
            IOObjectRelease(service);
            if (kr != kIOReturnSuccess || !plugin) {
                continue;
            }
            IOUSBInterfaceInterface190** candidate = nullptr;
            (*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(kIOUSBInterfaceInterfaceID190),
                                      reinterpret_cast<LPVOID*>(&candidate));
            (*plugin)->Release(plugin);
            if (!candidate) {
                continue;
            }
            UInt8 number = 0xFF;
            if ((*candidate)->GetInterfaceNumber(candidate, &number) == kIOReturnSuccess
                && number == interfaceNumber) {
                found = candidate;
            } else {
                (*candidate)->Release(candidate);
            }
        }
        IOObjectRelease(iterator);
        journal("END   interface %s", found ? "found" : "not found");
        if (!found) {
            // An unconfigured unit has no interface yet.
            return UsbResult::NotFound;
        }

        journal("BEGIN USBInterfaceOpen");
        kr = (*found)->USBInterfaceOpen(found);
        journal("END   USBInterfaceOpen -> 0x%08x", kr);
        if (kr != kIOReturnSuccess) {
            (*found)->Release(found);
            return fromIoReturn(kr);
        }
        interface_ = found;

        // The completion callbacks arrive through this source, on the thread that claimed.
        journal("BEGIN CreateInterfaceAsyncEventSource");
        kr = (*interface_)->CreateInterfaceAsyncEventSource(interface_, &source_);
        journal("END   CreateInterfaceAsyncEventSource -> 0x%08x", kr);
        if (kr != kIOReturnSuccess || !source_) {
            releaseInterface();
            return fromIoReturn(kr == kIOReturnSuccess ? kIOReturnError : kr);
        }
        runLoop_ = CFRunLoopGetCurrent();
        CFRetain(runLoop_);
        CFRunLoopAddSource(runLoop_, source_, runLoopMode);

        // Pipe n is the n-th endpoint descriptor of the interface. Asking IOKit instead is
        // what panicked the kernel: see the top of the file.
        pipes_ = {};
        for (std::size_t i = 0; i < info_.endpointCount; ++i) {
            pipes_[i] = info_.endpoints[i].address;
        }
        pipeCount_ = info_.endpointCount;
        return UsbResult::Ok;
    }

    UsbTransfer bulkOut(std::uint8_t endpoint, std::span<const std::uint8_t> data,
                        unsigned timeoutMs) override
    {
        return transfer(endpoint, const_cast<std::uint8_t*>(data.data()), data.size(), timeoutMs, false);
    }

    UsbTransfer bulkIn(std::uint8_t endpoint, std::span<std::uint8_t> data, unsigned timeoutMs) override
    {
        return transfer(endpoint, data.data(), data.size(), timeoutMs, true);
    }

    void close() noexcept override
    {
        releaseInterface();
        if (device_) {
            journal("BEGIN USBDeviceClose");
            (*device_)->USBDeviceClose(device_);
            journal("END   USBDeviceClose");
            (*device_)->Release(device_);
            device_ = nullptr;
        }
    }

private:
    void releaseInterface() noexcept
    {
        if (source_) {
            if (runLoop_) {
                CFRunLoopRemoveSource(runLoop_, source_, runLoopMode);
            }
            // Owned by the interface: not ours to release.
            source_ = nullptr;
        }
        if (runLoop_) {
            CFRelease(runLoop_);
            runLoop_ = nullptr;
        }
        if (interface_) {
            journal("BEGIN USBInterfaceClose");
            (*interface_)->USBInterfaceClose(interface_);
            journal("END   USBInterfaceClose");
            (*interface_)->Release(interface_);
            interface_ = nullptr;
        }
        pipeCount_ = 0;
    }

    UInt8 pipeFor(std::uint8_t endpoint) const noexcept
    {
        for (std::size_t i = 0; i < pipeCount_; ++i) {
            if (pipes_[i] == endpoint) {
                return static_cast<UInt8>(i + 1);
            }
        }
        return 0;
    }

    UsbTransfer transfer(std::uint8_t endpoint, std::uint8_t* data, std::size_t size, unsigned timeoutMs,
                         bool in)
    {
        if (!interface_) {
            return {UsbResult::Gone, 0};
        }
        const UInt8 pipe = pipeFor(endpoint);
        if (pipe == 0) {
            return {UsbResult::NotFound, 0};
        }
        // 0 would mean "no timeout" to IOKit, which nothing here may ask for.
        const UInt32 timeout = (std::max)(timeoutMs, 1u);
        Completion completion;
        journal("BEGIN %s pipe %u, %zu bytes, %u ms", in ? "ReadPipeAsyncTO" : "WritePipeAsyncTO", pipe, size,
                static_cast<unsigned>(timeout));
        const IOReturn kr =
            in ? (*interface_)->ReadPipeAsyncTO(interface_, pipe, data, static_cast<UInt32>(size), timeout,
                                                timeout, onTransferDone, &completion)
               : (*interface_)->WritePipeAsyncTO(interface_, pipe, data, static_cast<UInt32>(size), timeout,
                                                 timeout, onTransferDone, &completion);
        if (kr != kIOReturnSuccess) {
            journal("END   submit -> 0x%08x", kr);
            return {fromIoReturn(kr), 0};
        }
        // `completion` is on this stack, so this can't return before the callback ran.
        const CFAbsoluteTime giveUp = CFAbsoluteTimeGetCurrent() + (timeout + abortGraceMs) / 1000.0;
        bool aborted = false;
        while (!completion.done) {
            CFRunLoopRunInMode(runLoopMode, 0.25, true);
            if (!completion.done && !aborted && CFAbsoluteTimeGetCurrent() > giveUp) {
                journal("      AbortPipe(%u): the kernel's timeout never came", pipe);
                (*interface_)->AbortPipe(interface_, pipe);
                aborted = true;
            }
        }
        journal("END   completion 0x%08x, %zu bytes%s", completion.result, completion.transferred,
                aborted ? " (aborted by hand)" : "");
        UsbResult result = fromIoReturn(completion.result);
        if (aborted && completion.result == kIOReturnAborted) {
            result = UsbResult::Timeout;
        }
        return {result, completion.transferred};
    }

    std::string location_;
    std::string owner_;  // of the last open() that was refused
    UsbDeviceInfo info_;
    IOUSBDeviceInterface182** device_ = nullptr;
    IOUSBInterfaceInterface190** interface_ = nullptr;
    CFRunLoopSourceRef source_ = nullptr;
    CFRunLoopRef runLoop_ = nullptr;
    std::array<std::uint8_t, 8> pipes_{};
    std::size_t pipeCount_ = 0;
};

class IokitHost final : public UsbHost {
public:
    IokitHost() = default;
    ~IokitHost() override
    {
        if (tick_) {
            CFRunLoopTimerInvalidate(tick_);
            CFRelease(tick_);
        }
        if (port_) {
            if (runLoop_) {
                CFRunLoopRemoveSource(runLoop_, IONotificationPortGetRunLoopSource(port_), runLoopMode);
            }
            if (arrivals_ != IO_OBJECT_NULL) {
                IOObjectRelease(arrivals_);
            }
            if (departures_ != IO_OBJECT_NULL) {
                IOObjectRelease(departures_);
            }
            IONotificationPortDestroy(port_);
        }
        if (CFRunLoopRef loop = runLoop_.load()) {
            CFRelease(loop);
        }
    }
    IokitHost(const IokitHost&) = delete;
    IokitHost& operator=(const IokitHost&) = delete;

    UsbResult list(std::vector<UsbDeviceInfo>& out) override
    {
        out.clear();
        const io_iterator_t iterator = matchUsbDevices();
        if (iterator == IO_OBJECT_NULL) {
            return UsbResult::Ok;
        }
        for (io_service_t service = IOIteratorNext(iterator); service != IO_OBJECT_NULL;
             service = IOIteratorNext(iterator)) {
            if (IOUSBDeviceInterface182** device = isHardSid(service) ? deviceInterface(service) : nullptr) {
                UsbDeviceInfo info;
                if (describe(service, device, info)) {
                    out.push_back(info);
                }
                (*device)->Release(device);
            }
            IOObjectRelease(service);
        }
        IOObjectRelease(iterator);
        return UsbResult::Ok;
    }

    std::unique_ptr<UsbTransport> transport(std::string_view location) override
    {
        return std::make_unique<IokitTransport>(std::string(location));
    }

    bool hotplugSupported() const noexcept override { return true; }

    HotplugEvents pollHotplug(unsigned timeoutMs) override
    {
        if (!port_) {
            startNotifications();
        }
        if (port_) {
            // The run loop's own timeout is a dispatch timer, whose handler wakes this thread
            // from a time-sharing worker of libdispatch's: 32 busy threads, as they started,
            // kept that one waiting 170 ms while this thread was real time and its 2 ms tick
            // had long passed (DESIGN §2.1). A run loop timer in our mode is a kernel timer
            // port, which wakes this thread itself. The timeout stays, for a timer that
            // couldn't be made.
            if (tick_ && timeoutMs > 0) {
                CFRunLoopTimerSetNextFireDate(tick_, CFAbsoluteTimeGetCurrent() + timeoutMs / 1000.0);
            }
            CFRunLoopRunInMode(runLoopMode, timeoutMs / 1000.0, true);
            if (tick_) {
                // Not in a transfer's wait, which runs the same mode.
                CFRunLoopTimerSetNextFireDate(tick_, neverFires);
            }
        }
        HotplugEvents events;
        events.arrived = arrived_;
        events.left = left_;
        arrived_ = false;
        left_ = false;
        return events;
    }

    void wake() noexcept override
    {
        if (CFRunLoopRef loop = runLoop_.load()) {
            CFRunLoopStop(loop);
        }
    }

private:
    // The notifications are delivered on the run loop of the thread that polls first; the
    // callbacks only empty the iterator (which re-arms it) and set a flag, because they
    // can fire while that same thread waits for a transfer.
    static void onArrived(void* context, io_iterator_t iterator)
    {
        if (drain(iterator)) {
            static_cast<IokitHost*>(context)->arrived_ = true;
        }
    }
    static void onLeft(void* context, io_iterator_t iterator)
    {
        if (drain(iterator)) {
            static_cast<IokitHost*>(context)->left_ = true;
        }
    }
    static void onTick(CFRunLoopTimerRef, void*) { CFRunLoopStop(CFRunLoopGetCurrent()); }
    static bool drain(io_iterator_t iterator)
    {
        bool any = false;
        for (io_service_t service = IOIteratorNext(iterator); service != IO_OBJECT_NULL;
             service = IOIteratorNext(iterator)) {
            any = any || isHardSid(service);
            IOObjectRelease(service);
        }
        return any;
    }

    // All USB devices, for the reason at matchUsbDevices(); drain() picks the HardSIDs.
    static CFMutableDictionaryRef vendorMatch() { return IOServiceMatching("IOUSBHostDevice"); }

    void startNotifications()
    {
        port_ = IONotificationPortCreate(defaultPort);
        if (!port_) {
            return;
        }
        CFRunLoopRef loop = CFRunLoopGetCurrent();
        CFRetain(loop);
        runLoop_.store(loop);
        CFRunLoopAddSource(loop, IONotificationPortGetRunLoopSource(port_), runLoopMode);
        // Repeating, so a firing doesn't invalidate it: pollHotplug() sets each date.
        tick_ = CFRunLoopTimerCreate(kCFAllocatorDefault, neverFires, neverFires, 0, 0, onTick, nullptr);
        if (tick_) {
            CFRunLoopAddTimer(loop, tick_, runLoopMode);
        }
        // Each call consumes its dictionary. Emptying the iterators arms them; what is
        // there already is not news.
        if (IOServiceAddMatchingNotification(port_, kIOFirstMatchNotification, vendorMatch(), onArrived, this,
                                             &arrivals_)
            == kIOReturnSuccess) {
            drain(arrivals_);
        }
        if (IOServiceAddMatchingNotification(port_, kIOTerminatedNotification, vendorMatch(), onLeft, this,
                                             &departures_)
            == kIOReturnSuccess) {
            drain(departures_);
        }
    }

    // A date and an interval far enough out to mean never (about 3000 years).
    static constexpr CFTimeInterval neverFires = 1e11;

    IONotificationPortRef port_ = nullptr;
    CFRunLoopTimerRef tick_ = nullptr;
    io_iterator_t arrivals_ = IO_OBJECT_NULL;
    io_iterator_t departures_ = IO_OBJECT_NULL;
    std::atomic<CFRunLoopRef> runLoop_{nullptr};
    bool arrived_ = false;
    bool left_ = false;
};

} // namespace

std::unique_ptr<UsbHost> createUsbHost(std::string& error)
{
    error.clear();
    return std::make_unique<IokitHost>();
}

} // namespace flipsid::hardsid
