// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// sid_record run: a whole recording session from a session file (README.md).

#pragma once

#include <string>
#include <vector>

namespace flipsid::record {

int runSession(const std::vector<std::string>& args);

} // namespace flipsid::record
