// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// macOS: whether a window has a sheet attached, i.e. whether the file dialog SDL was asked
// to show on it is showing. SDL opens its file dialogs as sheets
// (beginSheetModalForWindow:), which attach before the call returns; when AppKit can't show
// the panel, nothing attaches and no result ever comes (FileDialogGate). Elsewhere there's
// no such check, and the answer is std::nullopt.

#pragma once

#include <SDL3/SDL.h>

#include <optional>

namespace flipsid {

#ifdef __APPLE__
std::optional<bool> windowHasSheet(SDL_Window* window);
#else
inline std::optional<bool> windowHasSheet(SDL_Window*)
{
    return std::nullopt;
}
#endif

} // namespace flipsid
