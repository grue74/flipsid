// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// macOS: SDL's OpenGL context runs a CVDisplayLink for its whole life, which SDL uses to
// pace vsync'd buffer swaps. Its thread wakes at the display's refresh rate, 60 to 120
// times a second, even while flipSID draws nothing: about 0.1-0.3 % CPU and 60+ idle
// wake-ups a second in an otherwise sleeping app (measured with SDL 3.4.16 on an M2,
// 2026-09). The app pauses the link while it idles and resumes it before drawing.
//
// SDL has no API for this, so DisplayLinkControl (macos/display_link.cpp) finds the link
// in SDL's context object (its "displayLink" instance variable). If a future SDL renames
// or drops it, the lookup fails and pause()/resume() do nothing. Elsewhere there's no
// such thread and both are no-ops.
//
// Resume before every SDL_GL_SwapWindow(): with vsync on, SDL waits in the swap for the
// next display-link tick, so a swap with the link paused would never return.

#pragma once

#include <SDL3/SDL.h>

namespace flipsid {

#ifdef __APPLE__

class DisplayLinkControl {
public:
    explicit DisplayLinkControl(SDL_GLContext context);
    DisplayLinkControl(const DisplayLinkControl&) = delete;
    DisplayLinkControl& operator=(const DisplayLinkControl&) = delete;
    ~DisplayLinkControl();

    bool found() const { return link_ != nullptr; }
    void pause();
    void resume();

private:
    void* link_ = nullptr; // CVDisplayLinkRef, owned by SDL
    bool paused_ = false;
};

#else

class DisplayLinkControl {
public:
    explicit DisplayLinkControl(SDL_GLContext) {}
    bool found() const { return false; }
    void pause() {}
    void resume() {}
};

#endif

} // namespace flipsid
