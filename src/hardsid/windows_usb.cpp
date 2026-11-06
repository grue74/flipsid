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
#include <cstddef>
#include <cstdint>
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

// What NtQuerySystemInformation(SystemProcessInformation) returns, as Process Hacker's
// headers have it (winternl.h hides most of it, and MinGW's differs): one record per
// process, its threads right after it.
struct SystemThreadInformation {
    LARGE_INTEGER kernelTime;
    LARGE_INTEGER userTime;
    LARGE_INTEGER createTime;
    ULONG waitTime;
    PVOID startAddress;
    HANDLE uniqueProcess;
    HANDLE uniqueThread;
    LONG priority;
    LONG basePriority;
    ULONG contextSwitches;
    ULONG threadState;
    ULONG waitReason;
};

struct SystemProcessInformation {
    ULONG nextEntryOffset;
    ULONG numberOfThreads;
    LARGE_INTEGER workingSetPrivateSize;
    ULONG hardFaultCount;
    ULONG numberOfThreadsHighWatermark;
    ULONGLONG cycleTime;
    LARGE_INTEGER createTime;
    LARGE_INTEGER userTime;
    LARGE_INTEGER kernelTime;
    USHORT imageNameLength;
    USHORT imageNameMaximumLength;
    PWSTR imageNameBuffer;
    LONG basePriority;
    HANDLE uniqueProcessId;
    HANDLE inheritedFromUniqueProcessId;
    ULONG handleCount;
    ULONG sessionId;
    ULONG_PTR uniqueProcessKey;
    SIZE_T peakVirtualSize;
    SIZE_T virtualSize;
    ULONG pageFaultCount;
    SIZE_T peakWorkingSetSize;
    SIZE_T workingSetSize;
    SIZE_T quotaPeakPagedPoolUsage;
    SIZE_T quotaPagedPoolUsage;
    SIZE_T quotaPeakNonPagedPoolUsage;
    SIZE_T quotaNonPagedPoolUsage;
    SIZE_T pagefileUsage;
    SIZE_T peakPagefileUsage;
    SIZE_T privatePageCount;
    LARGE_INTEGER ioCounters[6];
};

static_assert(sizeof(SystemThreadInformation) == (sizeof(void*) == 8 ? 0x50 : 0x40));
static_assert(sizeof(SystemProcessInformation) == (sizeof(void*) == 8 ? 0x100 : 0xb8));

constexpr ULONG systemProcessInformationClass = 5;
constexpr LONG statusInfoLengthMismatch = static_cast<LONG>(0xC0000004);
constexpr ULONG threadStateWaiting = 5;
constexpr ULONG waitReasonWrQueue = 15;  // a wait on a kernel queue: an I/O completion port

struct ThreadWait {
    unsigned long id = 0;
    bool onCompletionPort = false;
};

// The system's thread-pool workers idle on a completion port too, and one may start while
// libusb does; they start in ntdll (TppWorkerThread), and libusb's thread starts in the C
// runtime, as every _beginthreadex thread does. SystemProcessInformation leaves the start
// address out, so it is asked of the thread (ThreadQuerySetWin32StartAddress).
bool startsInNtdll(HANDLE thread)
{
    using Query = LONG(WINAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    static const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    static const auto query = reinterpret_cast<Query>(
        reinterpret_cast<void*>(GetProcAddress(ntdll, "NtQueryInformationThread")));
    constexpr ULONG threadQuerySetWin32StartAddress = 9;
    void* start = nullptr;
    if (query == nullptr
        || query(thread, threadQuerySetWin32StartAddress, &start, sizeof(start), nullptr) < 0
        || start == nullptr) {
        return false;
    }
    MEMORY_BASIC_INFORMATION info{};
    return VirtualQuery(start, &info, sizeof(info)) != 0 && info.AllocationBase == ntdll;
}

std::vector<ThreadWait> threadsOfThisProcess()
{
    using Query = LONG(WINAPI*)(ULONG, PVOID, ULONG, PULONG);
    static const auto query = reinterpret_cast<Query>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation")));
    std::vector<ThreadWait> threads;
    if (query == nullptr) {
        return threads;
    }
    // Every process on the system, a few hundred KB: grown until it fits.
    std::vector<std::uint64_t> buffer(64 * 1024);
    LONG status = 0;
    for (int tries = 0; tries < 8; ++tries) {
        ULONG needed = 0;
        const auto bytes = static_cast<ULONG>(buffer.size() * sizeof(buffer[0]));
        status = query(systemProcessInformationClass, buffer.data(), bytes, &needed);
        if (status != statusInfoLengthMismatch) {
            break;
        }
        buffer.resize(std::max<std::size_t>(buffer.size() * 2, needed / sizeof(buffer[0]) + 4096));
    }
    if (status < 0) {
        return threads;
    }
    const auto* base = reinterpret_cast<const unsigned char*>(buffer.data());
    const auto self = static_cast<ULONG_PTR>(GetCurrentProcessId());
    for (std::size_t offset = 0;;) {
        const auto* process = reinterpret_cast<const SystemProcessInformation*>(base + offset);
        if (reinterpret_cast<ULONG_PTR>(process->uniqueProcessId) == self) {
            const auto* thread = reinterpret_cast<const SystemThreadInformation*>(process + 1);
            for (ULONG i = 0; i < process->numberOfThreads; ++i, ++thread) {
                threads.push_back(
                    {static_cast<unsigned long>(reinterpret_cast<ULONG_PTR>(thread->uniqueThread)),
                     thread->threadState == threadStateWaiting && thread->waitReason == waitReasonWrQueue});
            }
            break;
        }
        if (process->nextEntryOffset == 0) {
            break;
        }
        offset += process->nextEntryOffset;
    }
    return threads;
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

std::vector<unsigned long> processThreadIds()
{
    std::vector<unsigned long> ids;
    for (const ThreadWait& thread : threadsOfThisProcess()) {
        ids.push_back(thread.id);
    }
    return ids;
}

int raiseNewCompletionPortThreads(const std::vector<unsigned long>& before, int patienceMs)
{
    // The thread may not have reached GetQueuedCompletionStatus() yet when init returns.
    for (int waited = 0;; waited += 5) {
        int raised = 0;
        for (const ThreadWait& thread : threadsOfThisProcess()) {
            if (!thread.onCompletionPort
                || std::find(before.begin(), before.end(), thread.id) != before.end()) {
                continue;
            }
            HANDLE handle = OpenThread(THREAD_SET_INFORMATION | THREAD_QUERY_INFORMATION, FALSE, thread.id);
            if (handle == nullptr) {
                continue;
            }
            if (!startsInNtdll(handle)) {
                raised += SetThreadPriority(handle, THREAD_PRIORITY_TIME_CRITICAL) != 0;
            }
            CloseHandle(handle);
        }
        if (raised > 0 || waited >= patienceMs) {
            return raised;
        }
        Sleep(5);
    }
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
