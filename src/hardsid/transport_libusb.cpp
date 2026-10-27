// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// UsbHost and UsbTransport over libusb 1.0.30: the only file that includes libusb.h
// (DESIGN §7.3, "libusb and per-platform setup"). Synchronous transfers on the caller's
// thread, each with a timeout.
//
// Not run on a device yet: the bring-up probe (#261) is the first to. What the comments
// say about libusb's behaviour was read in its source, not measured.

#include <flipsid/hardsid/transport.h>

#include <flipsid/hardsid/protocol.h>

// libusb.h includes <windows.h>, whose min and max macros would break std::max and
// numeric_limits below (which are also written in parentheses, for a <windows.h> that got
// in first). Not WIN32_LEAN_AND_MEAN as elsewhere in flipSID: timeval, which pollHotplug()
// needs, comes from the winsock.h that only the full <windows.h> includes.
#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include <libusb.h>
#if defined(_WIN32)
#include <cfgmgr32.h>
#endif

#include <algorithm>
#include <atomic>
#include <cwchar>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::hardsid {

namespace {

UsbResult fromLibusb(int code) noexcept
{
    switch (code) {
    case LIBUSB_SUCCESS: return UsbResult::Ok;
    case LIBUSB_ERROR_TIMEOUT: return UsbResult::Timeout;
    case LIBUSB_ERROR_NO_DEVICE: return UsbResult::Gone;
    case LIBUSB_ERROR_ACCESS: return UsbResult::Access;
    case LIBUSB_ERROR_BUSY: return UsbResult::Busy;
    case LIBUSB_ERROR_NOT_FOUND: return UsbResult::NotFound;
    case LIBUSB_ERROR_PIPE: return UsbResult::Stall;
    default: return UsbResult::Error;
    }
}

UsbSpeed fromLibusbSpeed(int speed) noexcept
{
    switch (speed) {
    case LIBUSB_SPEED_LOW: return UsbSpeed::Low;
    case LIBUSB_SPEED_FULL: return UsbSpeed::Full;
    case LIBUSB_SPEED_HIGH: return UsbSpeed::High;
    case LIBUSB_SPEED_SUPER: return UsbSpeed::Super;
    case LIBUSB_SPEED_SUPER_PLUS: return UsbSpeed::SuperPlus;
    default: return UsbSpeed::Unknown;
    }
}

// libusb reads 0 as "no timeout", which nothing here may ask for.
unsigned boundedTimeout(unsigned timeoutMs) noexcept
{
    return (std::max)(timeoutMs, 1u);
}

// Whether a device is of the HardSID family, from the copy of the device descriptor that
// libusb made when it found the device. Everything else on the bus is left alone: nothing
// more is read of it.
bool isHardSid(libusb_device* device, libusb_device_descriptor& descriptor)
{
    return libusb_get_device_descriptor(device, &descriptor) == LIBUSB_SUCCESS
           && descriptor.idVendor == vendorId;
}

// The configuration descriptor comes from the operating system's cache (Darwin: IOKit's
// pointer; Linux: sysfs), so nothing in here sends a request to the device. No string
// descriptor is read (that needs the device open) and no BOS descriptor ever.
//
// libusb itself did more before this, on Darwin: when it finds a device (at
// libusb_init_context() and on every hotplug arrival) darwin_cache_device_descriptor()
// opens it (USBDeviceOpenSeize), asks for its device descriptor with a control request
// (one retry, and an unsuspend if that fails), and closes it; a descriptor with no
// configurations or no bcdUSB also gets SetConfiguration(1). That is every device on the
// bus, a HardSID included. Whether IOKit puts the request on the wire or answers from its
// cache is unverified.
bool describe(libusb_device* device, UsbDeviceInfo& info)
{
    libusb_device_descriptor descriptor{};
    if (!isHardSid(device, descriptor)) {
        return false;
    }
    info = UsbDeviceInfo{};
    info.vendorId = descriptor.idVendor;
    info.productId = descriptor.idProduct;
    info.bcdDevice = descriptor.bcdDevice;
    info.bcdUsb = descriptor.bcdUSB;
    info.deviceClass = descriptor.bDeviceClass;
    info.deviceSubClass = descriptor.bDeviceSubClass;
    info.deviceProtocol = descriptor.bDeviceProtocol;
    info.configurations = descriptor.bNumConfigurations;
    info.speed = fromLibusbSpeed(libusb_get_device_speed(device));
    info.bus = libusb_get_bus_number(device);
    info.address = libusb_get_device_address(device);
    const int ports = libusb_get_port_numbers(device, info.ports.data(),
                                              static_cast<int>(info.ports.size()));
    info.portCount = ports > 0 ? static_cast<std::uint8_t>(ports) : 0;

    libusb_config_descriptor* config = nullptr;
    if (libusb_get_active_config_descriptor(device, &config) != LIBUSB_SUCCESS) {
        // Unconfigured: the first configuration says what it will look like.
        config = nullptr;
        if (libusb_get_config_descriptor(device, 0, &config) != LIBUSB_SUCCESS) {
            config = nullptr;
        }
    }
    if (config) {
        info.hasConfiguration = true;
        info.configurationValue = config->bConfigurationValue;
        info.interfaces = config->bNumInterfaces;
        info.selfPowered = (config->bmAttributes & 0x40) != 0;
        // In 2 mA units below super speed, which is all a HardSID is.
        info.maxPowerMa = static_cast<std::uint16_t>(config->MaxPower * 2);
        if (config->bNumInterfaces > 0 && config->interface[0].num_altsetting > 0) {
            const libusb_interface_descriptor& first = config->interface[0].altsetting[0];
            info.interfaceClass = first.bInterfaceClass;
            info.interfaceSubClass = first.bInterfaceSubClass;
            info.interfaceProtocol = first.bInterfaceProtocol;
            const std::size_t count =
                std::min<std::size_t>(first.bNumEndpoints, info.endpoints.size());
            for (std::size_t i = 0; i < count; ++i) {
                info.endpoints[i].address = first.endpoint[i].bEndpointAddress;
                info.endpoints[i].attributes = first.endpoint[i].bmAttributes;
                info.endpoints[i].maxPacketSize = first.endpoint[i].wMaxPacketSize;
            }
            info.endpointCount = static_cast<std::uint8_t>(count);
        }
        libusb_free_config_descriptor(config);
    }
    return true;
}

#if defined(_WIN32)
// libusb lists a device only if it can open it, so a 4U with no driver, or with the
// vendor's, isn't there at all (seen on Windows 11, 2026-10-27: Device Manager had it
// with CM_PROB_FAILED_INSTALL). The configuration manager has every device plugged in,
// and the driver service on it.
std::vector<std::uint16_t> driverlessUnits()
{
    constexpr ULONG flags = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
    ULONG size = 0;
    if (CM_Get_Device_ID_List_SizeW(&size, L"USB", flags) != CR_SUCCESS || size == 0) {
        return {};
    }
    std::wstring ids(size, L'\0');
    if (CM_Get_Device_ID_ListW(L"USB", ids.data(), size, flags) != CR_SUCCESS) {
        return {};
    }
    // "USB\VID_6581&PID_8580\6&3365FBAF&0&8": the device itself, not one of its interfaces.
    constexpr std::wstring_view prefix = L"USB\\VID_6581&PID_";
    constexpr std::size_t pidDigits = 4;
    std::vector<std::uint16_t> units;
    for (const wchar_t* id = ids.c_str(); *id != L'\0'; id += std::wcslen(id) + 1) {
        const std::wstring_view text(id);
        if (text.size() <= prefix.size() + pidDigits || _wcsnicmp(id, prefix.data(), prefix.size()) != 0
            || text[prefix.size() + pidDigits] != L'\\') {
            continue;
        }
        const std::uint16_t productId =
            static_cast<std::uint16_t>(std::wcstoul(std::wstring(text.substr(prefix.size(), pidDigits)).c_str(),
                                                    nullptr, 16));
        DEVINST node = 0;
        if (CM_Locate_DevNodeW(&node, const_cast<wchar_t*>(id), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) {
            continue;
        }
        wchar_t service[64] = {};
        ULONG bytes = sizeof(service);
        if (CM_Get_DevNode_Registry_PropertyW(node, CM_DRP_SERVICE, nullptr, service, &bytes, 0) == CR_SUCCESS
            && _wcsicmp(service, L"WinUSB") == 0) {
            continue; // libusb's to list
        }
        units.push_back(productId);
    }
    return units;
}
#endif

class LibusbHost;

class LibusbTransport final : public UsbTransport {
public:
    LibusbTransport(libusb_context* context, std::string_view location)
        : context_(context), location_(location)
    {
    }

    ~LibusbTransport() override { close(); }

    LibusbTransport(const LibusbTransport&) = delete;
    LibusbTransport& operator=(const LibusbTransport&) = delete;

    UsbResult open() override
    {
        close();
        libusb_device** devices = nullptr;
        const ssize_t count = libusb_get_device_list(context_, &devices);
        if (count < 0) {
            return fromLibusb(static_cast<int>(count));
        }
        UsbResult result = UsbResult::NotFound;
        for (ssize_t i = 0; i < count; ++i) {
            UsbDeviceInfo info;
            if (!describe(devices[i], info) || !isSupportedProduct(info.productId)) {
                continue;
            }
            if (!location_.empty() && info.location() != location_) {
                continue;
            }
            // Succeeds while another program holds the unit: that shows at the claim.
            // Never followed by a kernel-driver detach.
            result = fromLibusb(libusb_open(devices[i], &handle_));
            if (result != UsbResult::Ok) {
                handle_ = nullptr;
            }
            break;
        }
        libusb_free_device_list(devices, 1);
        return result;
    }

    UsbResult configuration(int& value) override
    {
        if (!handle_) {
            return UsbResult::Gone;
        }
        return fromLibusb(libusb_get_configuration(handle_, &value));
    }

    UsbResult setConfiguration(int value) override
    {
        if (!handle_) {
            return UsbResult::Gone;
        }
        return fromLibusb(libusb_set_configuration(handle_, value));
    }

    UsbResult claim(int interfaceNumber) override
    {
        if (!handle_) {
            return UsbResult::Gone;
        }
        const UsbResult result = fromLibusb(libusb_claim_interface(handle_, interfaceNumber));
        if (result == UsbResult::Ok) {
            claimed_ = interfaceNumber;
        }
        return result;
    }

    UsbTransfer bulkOut(std::uint8_t endpoint, std::span<const std::uint8_t> data,
                        unsigned timeoutMs) override
    {
        // libusb's buffer parameter isn't const, but an OUT transfer only reads it.
        return transfer(endpoint, const_cast<unsigned char*>(data.data()), data.size(), timeoutMs);
    }

    UsbTransfer bulkIn(std::uint8_t endpoint, std::span<std::uint8_t> data,
                       unsigned timeoutMs) override
    {
        return transfer(endpoint, data.data(), data.size(), timeoutMs);
    }

    void close() noexcept override
    {
        if (!handle_) {
            return;
        }
        if (claimed_ >= 0) {
            // Fails when the unit is gone, which changes nothing here.
            libusb_release_interface(handle_, claimed_);
            claimed_ = -1;
        }
        libusb_close(handle_);
        handle_ = nullptr;
    }

private:
    UsbTransfer transfer(std::uint8_t endpoint, unsigned char* data, std::size_t size,
                         unsigned timeoutMs)
    {
        if (!handle_) {
            return {UsbResult::Gone, 0};
        }
        if (size > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
            return {UsbResult::Error, 0};
        }
        int transferred = 0;
        const int code = libusb_bulk_transfer(handle_, endpoint, data, static_cast<int>(size),
                                              &transferred, boundedTimeout(timeoutMs));
        return {fromLibusb(code), transferred > 0 ? static_cast<std::size_t>(transferred) : 0};
    }

    libusb_context* context_;
    std::string location_;
    libusb_device_handle* handle_ = nullptr;
    int claimed_ = -1;
};

class LibusbHost final : public UsbHost {
public:
    explicit LibusbHost(libusb_context* context) : context_(context)
    {
        if (libusb_has_capability(LIBUSB_CAP_HAS_HOTPLUG) == 0) {
            return;
        }
        // Without LIBUSB_HOTPLUG_ENUMERATE: units already there are found by list().
        const int code = libusb_hotplug_register_callback(
            context_, LIBUSB_HOTPLUG_EVENT_DEVICE_ARRIVED | LIBUSB_HOTPLUG_EVENT_DEVICE_LEFT, 0,
            vendorId, LIBUSB_HOTPLUG_MATCH_ANY, LIBUSB_HOTPLUG_MATCH_ANY, &LibusbHost::onHotplug,
            this, &hotplug_);
        hotplugRegistered_ = code == LIBUSB_SUCCESS;
    }

    ~LibusbHost() override
    {
        if (hotplugRegistered_) {
            libusb_hotplug_deregister_callback(context_, hotplug_);
        }
        libusb_exit(context_);
    }

    LibusbHost(const LibusbHost&) = delete;
    LibusbHost& operator=(const LibusbHost&) = delete;

    UsbResult list(std::vector<UsbDeviceInfo>& out) override
    {
        out.clear();
        libusb_device** devices = nullptr;
        const ssize_t count = libusb_get_device_list(context_, &devices);
        if (count < 0) {
            return fromLibusb(static_cast<int>(count));
        }
        for (ssize_t i = 0; i < count; ++i) {
            UsbDeviceInfo info;
            if (describe(devices[i], info)) {
                out.push_back(info);
            }
        }
        libusb_free_device_list(devices, 1);
        return UsbResult::Ok;
    }

    std::unique_ptr<UsbTransport> transport(std::string_view location) override
    {
        return std::make_unique<LibusbTransport>(context_, location);
    }

#if defined(_WIN32)
    std::vector<std::uint16_t> driverless() override { return driverlessUnits(); }
#endif

    bool hotplugSupported() const noexcept override { return hotplugRegistered_; }

    HotplugEvents pollHotplug(unsigned timeoutMs) override
    {
        timeval wait{};
        wait.tv_sec = static_cast<decltype(wait.tv_sec)>(timeoutMs / 1000);
        wait.tv_usec = static_cast<decltype(wait.tv_usec)>((timeoutMs % 1000) * 1000);
        // The callback runs in here (and inside any synchronous transfer).
        libusb_handle_events_timeout_completed(context_, &wait, nullptr);
        HotplugEvents events;
        events.arrived = arrived_.exchange(false, std::memory_order_acq_rel);
        events.left = left_.exchange(false, std::memory_order_acq_rel);
        return events;
    }

    void wake() noexcept override { libusb_interrupt_event_handler(context_); }

private:
    // Only sets a flag: this can run inside a bulk transfer of the thread that owns the
    // device, where any libusb call on that device would be re-entrant.
    static int LIBUSB_CALL onHotplug(libusb_context*, libusb_device*, libusb_hotplug_event event,
                                     void* user)
    {
        auto* self = static_cast<LibusbHost*>(user);
        if (event == LIBUSB_HOTPLUG_EVENT_DEVICE_ARRIVED) {
            self->arrived_.store(true, std::memory_order_release);
        } else if (event == LIBUSB_HOTPLUG_EVENT_DEVICE_LEFT) {
            self->left_.store(true, std::memory_order_release);
        }
        return 0;  // stay registered
    }

    libusb_context* context_;
    libusb_hotplug_callback_handle hotplug_ = 0;
    bool hotplugRegistered_ = false;
    std::atomic<bool> arrived_{false};
    std::atomic<bool> left_{false};
};

} // namespace

std::unique_ptr<UsbHost> createUsbHost(std::string& error)
{
    libusb_context* context = nullptr;
    // No options: logging is compiled out of our libusb, and device discovery stays on.
    const int code = libusb_init_context(&context, nullptr, 0);
    if (code != LIBUSB_SUCCESS) {
        error = std::string("libusb: ") + libusb_error_name(code);
        return nullptr;
    }
    return std::make_unique<LibusbHost>(context);
}

} // namespace flipsid::hardsid
