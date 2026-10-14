// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Plain C++ through the Objective-C runtime's C API, like display_link.cpp.

#include "../window_sheet.h"

#include <objc/message.h>
#include <objc/runtime.h>

namespace flipsid {

std::optional<bool> windowHasSheet(SDL_Window* window)
{
    if (!window) {
        return std::nullopt;
    }
    void* nswindow = SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                            SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
    if (!nswindow) {
        return std::nullopt;
    }
    using Send = id (*)(id, SEL);
    const id sheet = reinterpret_cast<Send>(objc_msgSend)(static_cast<id>(nswindow),
                                                          sel_registerName("attachedSheet"));
    return sheet != nullptr;
}

} // namespace flipsid
