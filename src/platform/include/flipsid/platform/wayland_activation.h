// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Linux, Wayland (#559): bring a window to the front with an activation token a later
// launch was given (XDG_ACTIVATION_TOKEN, set by the file manager or launcher that
// started it). Wayland only raises a window for a client that can show the user asked
// for it; the running flipSID has no such proof, and SDL_RaiseWindow's own token request
// is refused while another app has the focus. The launch's token is that proof, and SDL
// only uses one for a window it is showing for the first time.
//
// No SDL type here: the caller passes the wl_display and wl_surface SDL has
// (SDL_PROP_WINDOW_WAYLAND_*). libwayland-client is looked up in the process at run time
// (SDL loads it itself), so there's no link or header dependency, and nothing happens
// without it.

#pragma once

#include <string>

namespace flipsid::platform {

// Asks the compositor to activate `surface` with `token`. False when it couldn't be asked:
// no libwayland-client in the process, or no xdg_activation_v1 global. Whether the
// compositor accepts the token isn't reported (the protocol doesn't say). Main thread,
// where SDL dispatches its events.
bool activateWaylandSurface(void* display, void* surface, const std::string& token);

} // namespace flipsid::platform
