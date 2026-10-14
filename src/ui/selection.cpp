// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/ui/selection.h>

namespace flipsid::ui {

std::optional<std::uint32_t> findSelectedTune(const library::LibraryIndex& index,
                                              const LibrarySelection& selection)
{
    if (!selection.md5) {
        return std::nullopt;
    }
    if (const auto byPath = index.findPath(selection.path);
        byPath && index.tune(*byPath).md5 == *selection.md5) {
        return byPath;
    }
    // Moved or renamed by an HVSC update: the MD5 still finds it (DESIGN §4.1).
    if (const auto byMd5 = index.findMd5(*selection.md5); !byMd5.empty()) {
        return byMd5.front();
    }
    return std::nullopt;
}

} // namespace flipsid::ui
