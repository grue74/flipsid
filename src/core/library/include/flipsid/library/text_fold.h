// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Text as the library's search compares it (search.h, DESIGN §5.4): case and accents
// don't matter, so "hruske" finds "Hruške" and "MORK" finds "Mörk", and a line break in a
// STIL comment is just a space. Folding is done once, when the index is built, for the
// 61k tunes' text; a query is folded the same way and then compared byte for byte.

#pragma once

#include <string>
#include <string_view>

namespace flipsid::library {

// Appends utf8 to out, folded:
//  - ASCII letters to lower case;
//  - Latin letters with diacritics (U+00C0-U+017F) to their base letters, and ligatures
//    and the like to two letters (Æ ae, Œ oe, ß ss, Þ th, Ĳ ij);
//  - combining diacritical marks (U+0300-U+036F) dropped, so decomposed text (NFD) folds
//    as the precomposed letters do;
//  - each run of whitespace and control characters, U+00A0 included, to one space;
//  - everything else unchanged, bytes that aren't valid UTF-8 too.
// The result has no bytes below 0x20 but the spaces, so a byte like '\x01' can separate
// fields that a folded query can never match across.
void appendFolded(std::string& out, std::string_view utf8);
std::string foldForSearch(std::string_view utf8);

} // namespace flipsid::library
