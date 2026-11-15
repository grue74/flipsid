// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// One flipSID per settings directory (#475, DESIGN §4.5): a second launch hands what it
// was given to the running one and quits, instead of opening a second audio device and
// claiming the SID hardware again. A debug build with FLIPSID_PREF_DIR has a directory of
// its own, so it's an instance of its own.
//
//     std::string message = "open\t" + path + "\t3";
//     auto instance = platform::SingleInstance::claim(prefDir, message, [&] { app.wake(); });
//     if (instance->role() == Role::Forwarded) return 0;   // the running one has it
//     ... later, on each wake: for (auto& m : instance->takeMessages()) handle(m);
//
// How: a local endpoint named after a hash of the directory (a Unix socket under the
// temporary directory on macOS and Linux, since a socket path has 104 bytes at most and
// a settings path can be longer; a named pipe on Windows). The first to bind it listens
// on a thread of its own; another process that finds it connected sends its message as
// one line, waits for a byte back (so a stale endpoint, or a listener that's gone, isn't
// taken for a delivery) and is Forwarded. Nothing of SDL's here.

#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace flipsid::platform {

class SingleInstance {
public:
    enum class Role {
        Primary,   // this process is the one; takeMessages() has what later launches send
        Forwarded, // another process has the message; this one should quit
        Alone,     // couldn't tell (no endpoint could be made): run as if alone
    };

    // `message`: what to hand a running instance (one line, no newline; empty = only say
    // hello, which raises its window). `wake` is called from the listening thread when a
    // message arrived, and must only nudge the main thread (it may be empty).
    static std::unique_ptr<SingleInstance> claim(const std::filesystem::path& directory,
                                                 const std::string& message,
                                                 std::function<void()> wake);
    ~SingleInstance();
    SingleInstance(const SingleInstance&) = delete;
    SingleInstance& operator=(const SingleInstance&) = delete;

    Role role() const noexcept { return role_; }
    // Primary: the messages received since the last call, oldest first (an empty string
    // for a hello).
    std::vector<std::string> takeMessages();

    // The endpoint's name for `directory`, for the log and the tests.
    static std::string endpointName(const std::filesystem::path& directory);

private:
    SingleInstance() = default;
    struct Impl;
    std::unique_ptr<Impl> impl_;
    Role role_ = Role::Alone;
};

} // namespace flipsid::platform
