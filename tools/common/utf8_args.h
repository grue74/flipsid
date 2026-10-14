// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The command line as UTF-8 on every platform, for the developer tools. On Windows a plain
// main() gets its arguments in the ANSI code page, which can't name every file, and which
// the player's UTF-8 paths (tune_files.h) then reject; there they're taken from the wide
// command line instead. Elsewhere they're used as they are.

#pragma once

#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace flipsid::tools {

class Utf8Args {
public:
    Utf8Args(int argc, char** argv)
    {
#ifdef _WIN32
        int count = 0;
        if (LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
            for (int i = 0; i < count; ++i) {
                const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
                std::string arg(static_cast<std::size_t>(bytes > 0 ? bytes - 1 : 0), '\0');
                if (bytes > 1) {
                    WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, arg.data(), bytes, nullptr, nullptr);
                }
                args_.push_back(std::move(arg));
            }
            LocalFree(wide);
        }
#endif
        if (args_.empty()) {
            args_.assign(argv, argv + argc);
        }
        for (std::string& arg : args_) {
            pointers_.push_back(arg.data());
        }
        pointers_.push_back(nullptr);
    }

    int argc() const { return static_cast<int>(args_.size()); }
    char** argv() { return pointers_.data(); }

private:
    std::vector<std::string> args_;
    std::vector<char*> pointers_;
};

} // namespace flipsid::tools
