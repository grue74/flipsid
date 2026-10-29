// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Ctrl-C ends a recording cleanly: every wait in sid_record looks at stopRequested(), so
// the file is closed with its sizes and a player that was started gets stopped.

#pragma once

#include <chrono>

namespace flipsid::record {

bool stopRequested() noexcept;
void installStopHandler() noexcept;

// Sleeps up to `duration`, in short steps; false when a stop was asked for.
bool sleepUnlessStopped(std::chrono::milliseconds duration);

} // namespace flipsid::record
