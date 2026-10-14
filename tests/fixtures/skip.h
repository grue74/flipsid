// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Tests that can't run here (the "hvsc" suite without a local HVSC copy) skip themselves:
// they print why and call markSkipped() before returning. When every test that ran was
// skipped, the test binary exits with skipExitCode, which CTest reports as Skipped
// (SKIP_RETURN_CODE in tests/CMakeLists.txt). A failure anywhere still fails the run, and
// a test that did run still counts as passed.

#pragma once

namespace flipsid::test {

inline constexpr int skipExitCode = 77;

// Defined in test_main.cpp.
void markSkipped();

} // namespace flipsid::test
