// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/library/text_fold.h>

#include <cstdint>

namespace flipsid::library {
namespace {

// U+00C0-U+00FF; nullptr keeps the character (× and ÷).
constexpr const char* latin1Folds[64] = {
    "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",
    "d", "n", "o", "o", "o", "o", "o", nullptr, "o", "u", "u", "u", "u", "y", "th", "ss",
    "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",
    "d", "n", "o", "o", "o", "o", "o", nullptr, "o", "u", "u", "u", "u", "y", "th", "y",
};

// U+0100-U+017F (Latin Extended-A), mostly upper and lower case in pairs. '#' marks the
// two-letter ones: Ĳ ĳ (U+0132, U+0133) and Œ œ (U+0152, U+0153).
constexpr std::string_view latinExtendedAFolds =
    "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiii##jjkkkllllllllllnnnnnnnnnoooooo##"
    "rrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
static_assert(latinExtendedAFolds.size() == 128);

bool isContinuation(unsigned char c)
{
    return (c & 0xC0) == 0x80;
}

} // namespace

void appendFolded(std::string& out, std::string_view utf8)
{
    bool lastWasSpace = !out.empty() && out.back() == ' ';
    const auto space = [&] {
        if (!lastWasSpace) {
            out.push_back(' ');
            lastWasSpace = true;
        }
    };
    for (std::size_t i = 0; i < utf8.size();) {
        const auto c = static_cast<unsigned char>(utf8[i]);
        if (c < 0x80) {
            if (c <= 0x20 || c == 0x7F) {
                space();
            } else {
                out.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a')
                                                   : static_cast<char>(c));
                lastWasSpace = false;
            }
            ++i;
            continue;
        }
        // Two-byte sequences cover everything folded here (U+0080-U+07FF).
        if ((c & 0xE0) == 0xC0 && i + 1 < utf8.size() &&
            isContinuation(static_cast<unsigned char>(utf8[i + 1]))) {
            const auto code = static_cast<std::uint32_t>(
                ((c & 0x1F) << 6) | (static_cast<unsigned char>(utf8[i + 1]) & 0x3F));
            const char* fold = nullptr;
            if (code >= 0x300 && code < 0x370) {
                // A combining accent, as in names written decomposed (NFD: "o" + U+0308
                // for "ö"), which HFS+ and many macOS tools do: it goes, as the precomposed
                // letter's accent does.
                i += 2;
                continue;
            }
            if (code <= 0xA0) {
                // C1 controls, and the no-break space.
                space();
                i += 2;
                continue;
            }
            if (code >= 0xC0 && code < 0x100) {
                fold = latin1Folds[code - 0xC0];
            } else if (code >= 0x100 && code < 0x180) {
                const char letter = latinExtendedAFolds[code - 0x100];
                if (letter != '#') {
                    out.push_back(letter);
                    lastWasSpace = false;
                    i += 2;
                    continue;
                }
                fold = code < 0x140 ? "ij" : "oe";
            }
            if (fold != nullptr) {
                out += fold;
            } else {
                out.append(utf8.substr(i, 2));
            }
            lastWasSpace = false;
            i += 2;
            continue;
        }
        out.push_back(static_cast<char>(c));
        lastWasSpace = false;
        ++i;
    }
}

std::string foldForSearch(std::string_view utf8)
{
    std::string out;
    out.reserve(utf8.size());
    appendFolded(out, utf8);
    return out;
}

} // namespace flipsid::library
