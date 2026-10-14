// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// A temporary directory of the test's own, removed with everything in it when the test
// ends, failed checks included. The name is unique per process and per instance, so test
// runs going on at the same time (Debug and Release, several checkouts) can't delete or
// truncate each other's files.

#pragma once

#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace flipsid::test {

class TempDir {
public:
    explicit TempDir(const std::string& prefix = "flipsid-test")
    {
        static std::atomic<int> counter{0};
#ifdef _WIN32
        const long pid = _getpid();
#else
        const long pid = static_cast<long>(getpid());
#endif
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir_ = std::filesystem::temp_directory_path() /
               (prefix + "-" + std::to_string(pid) + "-" + std::to_string(stamp) + "-" +
                std::to_string(++counter));
        std::filesystem::create_directories(dir_);
    }

    ~TempDir()
    {
        std::error_code error;
        std::filesystem::remove_all(dir_, error);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    const std::filesystem::path& path() const { return dir_; }
    std::filesystem::path operator/(const std::string& name) const { return dir_ / name; }

private:
    std::filesystem::path dir_;
};

} // namespace flipsid::test
