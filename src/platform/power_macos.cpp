// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Plain C++: IOKit's C API for the power notices, and NSProcessInfo through the
// Objective-C runtime's C API (as apps/flipsid/macos/ does), so the build needs no
// Objective-C compiler.

#include <flipsid/platform/power.h>

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/IOPMLib.h>

#include <objc/message.h>
#include <objc/runtime.h>

#include <cstdint>
#include <utility>

namespace flipsid::platform {

struct SystemPower::Impl {
    Handlers handlers;
    io_connect_t root = IO_OBJECT_NULL;
    IONotificationPortRef port = nullptr;
    io_object_t notifier = IO_OBJECT_NULL;

    static void onPower(void* context, io_service_t, natural_t type, void* argument)
    {
        auto* self = static_cast<Impl*>(context);
        const auto id = reinterpret_cast<long>(argument);
        switch (type) {
        case kIOMessageCanSystemSleep:
            // An idle sleep asks first. Never refused: the activity hold is what keeps the
            // computer awake while a tune plays, and it ends with the tune.
            IOAllowPowerChange(self->root, id);
            break;
        case kIOMessageSystemWillSleep:
            if (self->handlers.willSleep) {
                self->handlers.willSleep();
            }
            // The system sleeps once every client has said this, or after 30 s.
            IOAllowPowerChange(self->root, id);
            break;
        case kIOMessageSystemHasPoweredOn:
            if (self->handlers.didWake) {
                self->handlers.didWake();
            }
            break;
        default:
            break;
        }
    }
};

SystemPower::SystemPower(Handlers handlers) : impl_(std::make_unique<Impl>())
{
    impl_->handlers = std::move(handlers);
    impl_->root = IORegisterForSystemPower(impl_.get(), &impl_->port, Impl::onPower,
                                           &impl_->notifier);
    if (impl_->root == IO_OBJECT_NULL) {
        impl_->port = nullptr;
        return;
    }
    // Common modes: a modal panel or a menu being tracked must not hold the notice back.
    CFRunLoopAddSource(CFRunLoopGetMain(), IONotificationPortGetRunLoopSource(impl_->port),
                       kCFRunLoopCommonModes);
}

SystemPower::~SystemPower()
{
    if (impl_->root == IO_OBJECT_NULL) {
        return;
    }
    CFRunLoopRemoveSource(CFRunLoopGetMain(), IONotificationPortGetRunLoopSource(impl_->port),
                          kCFRunLoopCommonModes);
    IODeregisterForSystemPower(&impl_->notifier);
    IOServiceClose(impl_->root);
    IONotificationPortDestroy(impl_->port);
}

bool SystemPower::watching() const noexcept
{
    return impl_->root != IO_OBJECT_NULL;
}

namespace {

// NSActivityOptions (NSProcessInfo.h).
constexpr std::uint64_t activityUserInitiated = 0x00FFFFFFULL;   // includes "no idle system sleep"
constexpr std::uint64_t activityLatencyCritical = 0xFF00000000ULL;

id processInfo()
{
    const Class type = objc_getClass("NSProcessInfo");
    if (!type) {
        return nullptr;
    }
    using Send = id (*)(Class, SEL);
    return reinterpret_cast<Send>(objc_msgSend)(type, sel_registerName("processInfo"));
}

} // namespace

ActivityHold::~ActivityHold()
{
    set(false, nullptr);
}

bool ActivityHold::set(bool on, const char* reason)
{
    if (on == held()) {
        return false;
    }
    const id info = processInfo();
    if (!info) {
        return false;
    }
    if (on) {
        const CFStringRef text = CFStringCreateWithCString(
            kCFAllocatorDefault, reason ? reason : "Playing", kCFStringEncodingUTF8);
        if (!text) {
            return false;
        }
        using Begin = id (*)(id, SEL, std::uint64_t, id);
        // A CFString is an NSString (toll-free bridging).
        const id token = reinterpret_cast<Begin>(objc_msgSend)(
            info, sel_registerName("beginActivityWithOptions:reason:"),
            activityUserInitiated | activityLatencyCritical,
            reinterpret_cast<id>(const_cast<void*>(static_cast<const void*>(text))));
        CFRelease(text);
        if (!token) {
            return false;
        }
        // It comes autoreleased; the hold lasts as long as the object is kept.
        token_ = const_cast<void*>(CFRetain(reinterpret_cast<CFTypeRef>(token)));
        return true;
    }
    using End = void (*)(id, SEL, id);
    reinterpret_cast<End>(objc_msgSend)(info, sel_registerName("endActivity:"),
                                        static_cast<id>(token_));
    CFRelease(static_cast<CFTypeRef>(token_));
    token_ = nullptr;
    return true;
}

} // namespace flipsid::platform
