// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/player/file_name_subtune.h>

namespace flipsid {
namespace {

bool isDigit(char c)
{
    return c >= '0' && c <= '9';
}

// ASCII only, so a UTF-8 name's other bytes never match.
char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

} // namespace

std::optional<std::uint32_t> subtuneFromFileName(std::string_view path)
{
    constexpr std::size_t maxDigits = 3;
    constexpr std::string_view extension = ".sid";

    if (const auto slash = path.find_last_of("/\\"); slash != std::string_view::npos) {
        path.remove_prefix(slash + 1);
    }
    if (path.size() < extension.size()) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < extension.size(); ++i) {
        if (lower(path[path.size() - extension.size() + i]) != extension[i]) {
            return std::nullopt;
        }
    }
    path.remove_suffix(extension.size());

    const auto dot = path.find_last_of('.');
    // dot == 0: nothing before the number (".3.sid").
    if (dot == std::string_view::npos || dot == 0) {
        return std::nullopt;
    }
    const std::string_view digits = path.substr(dot + 1);
    if (digits.empty() || digits.size() > maxDigits) {
        return std::nullopt;
    }
    std::uint32_t subtune = 0;
    for (const char c : digits) {
        if (!isDigit(c)) {
            return std::nullopt;
        }
        subtune = subtune * 10 + static_cast<std::uint32_t>(c - '0');
    }
    return subtune;
}

} // namespace flipsid
