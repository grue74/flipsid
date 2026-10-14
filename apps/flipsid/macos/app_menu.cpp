// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Plain C++ through the Objective-C runtime's C API, like window_sheet.cpp.

#include "../app_menu.h"

#include <objc/message.h>
#include <objc/runtime.h>

#include <cstring>

namespace flipsid {
namespace {

template <typename R, typename... Args>
R send(id target, const char* selector, Args... args)
{
    using Send = R (*)(id, SEL, Args...);
    return reinterpret_cast<Send>(objc_msgSend)(target, sel_registerName(selector), args...);
}

id nsString(const char* text)
{
    return send<id>(reinterpret_cast<id>(objc_getClass("NSString")), "stringWithUTF8String:", text);
}

} // namespace

bool freeCloseWindowKey()
{
    const id app = send<id>(reinterpret_cast<id>(objc_getClass("NSApplication")), "sharedApplication");
    const id menuBar = app != nullptr ? send<id>(app, "mainMenu") : nullptr;
    if (menuBar == nullptr) {
        return false;
    }
    bool found = false;
    constexpr unsigned long commandOnly = 1UL << 20; // NSEventModifierFlagCommand
    const long menus = send<long>(menuBar, "numberOfItems");
    for (long m = 0; m < menus; ++m) {
        const id submenu = send<id>(send<id>(menuBar, "itemAtIndex:", m), "submenu");
        if (submenu == nullptr) {
            continue;
        }
        const long items = send<long>(submenu, "numberOfItems");
        for (long i = 0; i < items; ++i) {
            const id item = send<id>(submenu, "itemAtIndex:", i);
            const char* key = send<const char*>(send<id>(item, "keyEquivalent"), "UTF8String");
            const auto mask = send<unsigned long>(item, "keyEquivalentModifierMask");
            if (key != nullptr && std::strcmp(key, "w") == 0 && mask == commandOnly &&
                send<SEL>(item, "action") == sel_registerName("performClose:")) {
                send<void>(item, "setKeyEquivalent:", nsString(""));
                found = true;
            }
        }
    }
    return found;
}

} // namespace flipsid
