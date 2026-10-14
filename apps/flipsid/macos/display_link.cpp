// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Plain C++: the Objective-C runtime and CoreVideo both have C APIs, which spares the
// build an Objective-C++ language setup for one lookup.

#include "../display_link.h"

#include <CoreVideo/CoreVideo.h>
#include <objc/runtime.h>

#include <cstdint>

namespace flipsid {

DisplayLinkControl::DisplayLinkControl(SDL_GLContext context)
{
    if (!context) {
        return;
    }
    // On macOS an SDL_GLContext is an instance of SDL's NSOpenGLContext subclass.
    const id object = static_cast<id>(static_cast<void*>(context));
    const Ivar ivar = class_getInstanceVariable(object_getClass(object), "displayLink");
    const char* type = ivar ? ivar_getTypeEncoding(ivar) : nullptr;
    // A pointer, i.e. still a CVDisplayLinkRef.
    if (!type || type[0] != '^') {
        return;
    }
    auto* base = reinterpret_cast<std::uint8_t*>(object);
    link_ = *reinterpret_cast<CVDisplayLinkRef*>(base + ivar_getOffset(ivar));
}

DisplayLinkControl::~DisplayLinkControl()
{
    // SDL stops and releases the link with the context; leave it running as SDL left it.
    resume();
}

void DisplayLinkControl::pause()
{
    if (link_ && !paused_) {
        CVDisplayLinkStop(static_cast<CVDisplayLinkRef>(link_));
        paused_ = true;
    }
}

void DisplayLinkControl::resume()
{
    if (link_ && paused_) {
        CVDisplayLinkStart(static_cast<CVDisplayLinkRef>(link_));
        paused_ = false;
    }
}

} // namespace flipsid
