// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Plain C++ through the Objective-C runtime's C API, like display_link.cpp. A CFURL is
// an NSURL (toll-free bridged), so CoreFoundation makes the URL.

#include "../trash.h"

#include <CoreFoundation/CoreFoundation.h>
#include <objc/message.h>
#include <objc/runtime.h>

namespace flipsid {

bool moveToTrash(const std::filesystem::path& file, std::string& error)
{
    std::error_code ec;
    const std::string path = std::filesystem::absolute(file, ec).string();
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
        nullptr, reinterpret_cast<const UInt8*>(path.data()), static_cast<CFIndex>(path.size()), false);
    if (url == nullptr) {
        error = "not a path the system takes";
        return false;
    }
    const id manager = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(
        reinterpret_cast<id>(objc_getClass("NSFileManager")), sel_registerName("defaultManager"));
    id failure = nullptr;
    // -[NSFileManager trashItemAtURL:resultingItemURL:error:], macOS 10.8 on.
    using Trash = BOOL (*)(id, SEL, id, id*, id*);
    const BOOL moved = reinterpret_cast<Trash>(objc_msgSend)(
        manager, sel_registerName("trashItemAtURL:resultingItemURL:error:"), (id)url, nullptr, &failure);
    CFRelease(url);
    if (!moved) {
        error = "the Trash refused it";
        if (failure != nullptr) {
            const id text = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(failure,
                                                                            sel_registerName("localizedDescription"));
            if (text != nullptr) {
                error = reinterpret_cast<const char* (*)(id, SEL)>(objc_msgSend)(text, sel_registerName("UTF8String"));
            }
        }
        return false;
    }
    return true;
}

} // namespace flipsid
