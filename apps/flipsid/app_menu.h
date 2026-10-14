// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// macOS: SDL's own menu bar has Window > Close on Cmd+W, which closes the window and so
// quits flipSID, and which AppKit reads before the key reaches the window. Cmd+W closes a
// playlist tab instead (DESIGN §5.3, keys), so this takes the key off that item; the item
// stays and still closes the window. Call it after SDL_Init(SDL_INIT_VIDEO). Returns
// whether it found the item. Elsewhere there's no such menu: false.

#pragma once

namespace flipsid {

#ifdef __APPLE__
bool freeCloseWindowKey();
#else
inline bool freeCloseWindowKey()
{
    return false;
}
#endif

} // namespace flipsid
