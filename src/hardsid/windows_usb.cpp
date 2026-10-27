// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// windows_usb.h over CfgMgr32. Found on the user's Windows 11 machine, 2026-10-27, with
// a 4U and a Razer USB Sound Card on the same AMD xHCI root hub (the Linux machine of
// #421): libusb doesn't list a unit it can't open, so a 4U with no driver
// (CM_PROB_FAILED_INSTALL) and one that WinUSB couldn't start (CM_PROB_FAILED_START,
// STATUS_INSUFFICIENT_RESOURCES: the sound card had the bandwidth) both looked unplugged.
// Whichever of the two starts first keeps its bandwidth, and the other is refused: the
// sound card's open failed "Resource unavailable" while the 4U ran.

#include <flipsid/hardsid/windows_usb.h>

#include <flipsid/hardsid/protocol.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// The property keys are defined, not only declared, in this one file.
#include <initguid.h>
#include <devpkey.h>
#include <cfgmgr32.h>
#include <timeapi.h>

#include <algorithm>
#include <cwchar>
#include <optional>
#include <string_view>

namespace flipsid::hardsid {
namespace {

// What WinUSB's start failed with when the controller had no bandwidth left.
constexpr ULONG statusInsufficientResources = 0xC000009A;

// The present USB devices' instance ids ("USB\VID_6581&PID_8580\6&3365FBAF&0&8").
std::vector<std::wstring> presentUsbDevices()
{
    constexpr ULONG flags = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
    ULONG size = 0;
    if (CM_Get_Device_ID_List_SizeW(&size, L"USB", flags) != CR_SUCCESS || size == 0) {
        return {};
    }
    std::wstring list(size, L'\0');
    if (CM_Get_Device_ID_ListW(L"USB", list.data(), size, flags) != CR_SUCCESS) {
        return {};
    }
    std::vector<std::wstring> ids;
    for (const wchar_t* id = list.c_str(); *id != L'\0'; id += std::wcslen(id) + 1) {
        ids.emplace_back(id);
    }
    return ids;
}

std::optional<DEVINST> locate(const std::wstring& id)
{
    DEVINST node = 0;
    if (CM_Locate_DevNodeW(&node, const_cast<wchar_t*>(id.c_str()), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) {
        return std::nullopt;
    }
    return node;
}

std::wstring textProperty(DEVINST node, ULONG property)
{
    wchar_t text[256] = {};
    ULONG bytes = sizeof(text);
    if (CM_Get_DevNode_Registry_PropertyW(node, property, nullptr, text, &bytes, 0) != CR_SUCCESS) {
        return {};
    }
    return text;
}

std::wstring deviceId(DEVINST node)
{
    wchar_t id[MAX_DEVICE_ID_LEN] = {};
    if (CM_Get_Device_IDW(node, id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS) {
        return {};
    }
    return id;
}

// The HardSID's product id, for the device itself and not one of its interfaces.
std::optional<std::uint16_t> hardSidProduct(std::wstring_view id)
{
    constexpr std::wstring_view prefix = L"USB\\VID_6581&PID_";
    constexpr std::size_t digits = 4;
    if (id.size() <= prefix.size() + digits || _wcsnicmp(id.data(), prefix.data(), prefix.size()) != 0
        || id[prefix.size() + digits] != L'\\') {
        return std::nullopt;
    }
    const std::wstring hex(id.substr(prefix.size(), digits));
    const auto product = static_cast<std::uint16_t>(std::wcstoul(hex.c_str(), nullptr, 16));
    return modelOf(product) ? std::optional(product) : std::nullopt;
}

// The host controller a USB device hangs from: the first ancestor that isn't on USB
// itself (a PCI device). Its instance id, empty if the tree ends first.
std::wstring controllerOf(DEVINST node)
{
    for (DEVINST at = node;;) {
        DEVINST parent = 0;
        if (CM_Get_Parent(&parent, at, 0) != CR_SUCCESS) {
            return {};
        }
        std::wstring id = deviceId(parent);
        if (_wcsnicmp(id.c_str(), L"USB\\", 4) != 0) {
            return id;
        }
        at = parent;
    }
}

bool started(DEVINST node)
{
    ULONG status = 0;
    ULONG problem = 0;
    return CM_Get_DevNode_Status(&status, &problem, node, 0) == CR_SUCCESS && (status & DN_STARTED) != 0;
}

std::string narrow(const std::wstring& text)
{
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0,
                                         nullptr, nullptr);
    std::string out(static_cast<std::size_t>(size > 0 ? size : 0), '\0');
    if (size > 0) {
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), size, nullptr,
                            nullptr);
    }
    return out;
}

} // namespace

void beginFineTimer() noexcept
{
#if defined(PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION)
    // Once is enough, and a Windows without it (10 before 22H2's SDK says so) refuses it
    // harmlessly: the resolution is then kept as long as the window is visible.
    static const bool kept = [] {
        PROCESS_POWER_THROTTLING_STATE state{};
        state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        state.ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
        state.StateMask = 0; // never ignored
        return SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state))
               != 0;
    }();
    (void)kept;
#endif
    timeBeginPeriod(1);
}

void endFineTimer() noexcept
{
    timeEndPeriod(1);
}

std::vector<UnusableUnit> unusableUnits()
{
    std::vector<UnusableUnit> units;
    for (const std::wstring& id : presentUsbDevices()) {
        const std::optional<std::uint16_t> product = hardSidProduct(id);
        const std::optional<DEVINST> node = product ? locate(id) : std::nullopt;
        if (!node) {
            continue;
        }
        if (_wcsicmp(textProperty(*node, CM_DRP_SERVICE).c_str(), L"WinUSB") != 0) {
            units.push_back({*product, UnusableReason::NoDriver});
            continue;
        }
        ULONG status = 0;
        ULONG problem = 0;
        if (CM_Get_DevNode_Status(&status, &problem, *node, 0) != CR_SUCCESS || (status & DN_HAS_PROBLEM) == 0
            || problem != CM_PROB_FAILED_START) {
            continue; // started, or failed for another reason: libusb's to say
        }
        LONG why = 0; // an NTSTATUS
        DEVPROPTYPE type = 0;
        ULONG bytes = sizeof(why);
        if (CM_Get_DevNode_PropertyW(*node, &DEVPKEY_Device_ProblemStatus, &type,
                                     reinterpret_cast<PBYTE>(&why), &bytes, 0) == CR_SUCCESS
            && static_cast<ULONG>(why) == statusInsufficientResources) {
            units.push_back({*product, UnusableReason::NoBandwidth});
        }
    }
    return units;
}

std::vector<std::string> usbAudioBesideHardSid()
{
    const std::vector<std::wstring> ids = presentUsbDevices();
    std::vector<std::wstring> controllers;
    for (const std::wstring& id : ids) {
        const std::optional<DEVINST> node = hardSidProduct(id) ? locate(id) : std::nullopt;
        if (node && started(*node)) {
            controllers.push_back(controllerOf(*node));
        }
    }
    std::vector<std::string> names;
    if (controllers.empty()) {
        return names;
    }
    for (const std::wstring& id : ids) {
        const std::optional<DEVINST> node = locate(id);
        // The audio function of a sound card, which is the one that streams.
        if (!node || _wcsnicmp(textProperty(*node, CM_DRP_SERVICE).c_str(), L"usbaudio", 8) != 0) {
            continue;
        }
        const std::wstring controller = controllerOf(*node);
        bool shared = false;
        for (const std::wstring& c : controllers) {
            shared = shared || (!c.empty() && c == controller);
        }
        if (!shared) {
            continue;
        }
        std::wstring name = textProperty(*node, CM_DRP_FRIENDLYNAME);
        if (name.empty()) {
            name = textProperty(*node, CM_DRP_DEVICEDESC);
        }
        const std::string text = narrow(name);
        if (!text.empty() && std::find(names.begin(), names.end(), text) == names.end()) {
            names.push_back(text);
        }
    }
    return names;
}

} // namespace flipsid::hardsid
