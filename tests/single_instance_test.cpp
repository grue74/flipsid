// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// SingleInstance (#475): the first claim of a directory listens, a later one hands its
// message over and is told so, and the listener gets it; another directory is another
// instance. In one process, which the endpoint doesn't mind: it's by name.

#include "fixtures/temp_dir.h"

#include <flipsid/platform/single_instance.h>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <cstring>
#include <filesystem>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace flipsid::platform {
namespace {

using Role = SingleInstance::Role;
using test::TempDir;

std::vector<std::string> waitForMessages(SingleInstance& primary, std::size_t count)
{
    std::vector<std::string> all;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (all.size() < count && std::chrono::steady_clock::now() < deadline) {
        for (std::string& m : primary.takeMessages()) {
            all.push_back(std::move(m));
        }
        if (all.size() < count) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    return all;
}

} // namespace

TEST_CASE("single instance: the first claim listens, later ones are forwarded to it (#475)")
{
    const TempDir dir;
    std::atomic<int> woken{0};
    auto primary = SingleInstance::claim(dir.path(), "open\tfirst.sid\t0", [&] { ++woken; });
    REQUIRE(primary != nullptr);
    REQUIRE(primary->role() == Role::Primary);
    CHECK(primary->takeMessages().empty()); // its own message isn't a message to itself

    auto second = SingleInstance::claim(dir.path(), "open\t/tmp/Tune.sid\t3", {});
    CHECK(second->role() == Role::Forwarded);
    auto third = SingleInstance::claim(dir.path(), "", {}); // a hello
    CHECK(third->role() == Role::Forwarded);

    const std::vector<std::string> got = waitForMessages(*primary, 2);
    REQUIRE(got.size() == 2);
    CHECK(got[0] == "open\t/tmp/Tune.sid\t3");
    CHECK(got[1].empty());
    // The listener wakes after the acknowledgement, so the messages can be here first.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (woken.load() < 2 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(woken.load() == 2);
    CHECK(primary->takeMessages().empty()); // taken once

    SUBCASE("another directory is another instance")
    {
        const TempDir other;
        auto elsewhere = SingleInstance::claim(other.path(), "x", {});
        CHECK(elsewhere->role() == Role::Primary);
        CHECK(SingleInstance::endpointName(other.path()) != SingleInstance::endpointName(dir.path()));
    }
    SUBCASE("once the first is gone, the next claim is the one")
    {
        primary.reset();
        auto next = SingleInstance::claim(dir.path(), "", {});
        CHECK(next->role() == Role::Primary);
    }
}

TEST_CASE("single instance: launches at the same moment all reach the first (#475)")
{
    // On Windows each client takes a pipe instance while it's served: the others wait for
    // one, and a launch between two instances mustn't make the pipe anew.
    const TempDir dir;
    auto primary = SingleInstance::claim(dir.path(), "", {});
    REQUIRE(primary->role() == Role::Primary);
    constexpr int launches = 8;
    std::atomic<int> forwarded{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < launches; ++i) {
        threads.emplace_back([&, i] {
            auto later = SingleInstance::claim(dir.path(), "launch " + std::to_string(i), {});
            if (later->role() == Role::Forwarded) {
                ++forwarded;
            }
        });
    }
    for (std::thread& t : threads) {
        t.join();
    }
    CHECK(forwarded.load() == launches);
    CHECK(waitForMessages(*primary, launches).size() == launches);
}

#ifndef _WIN32
TEST_CASE("single instance: a stale socket file from a crash is taken over (#475)")
{
    const TempDir dir;
    // A listener that died without cleaning up leaves its socket file; nothing answers
    // there. (A Windows pipe goes with its process, so this can't happen there.)
    const std::string path = SingleInstance::endpointName(dir.path());
    {
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        REQUIRE(path.size() < sizeof(address.sun_path));
        std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
        const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        REQUIRE(fd >= 0);
        REQUIRE(::bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0);
        ::close(fd); // no listen, no unlink: the file stays
    }
    REQUIRE(std::filesystem::exists(path));
    auto next = SingleInstance::claim(dir.path(), "", {});
    CHECK(next->role() == Role::Primary);
    // And it works: a later launch reaches it.
    auto later = SingleInstance::claim(dir.path(), "hello", {});
    CHECK(later->role() == Role::Forwarded);
    CHECK(waitForMessages(*next, 1) == std::vector<std::string>{"hello"});
}
#endif

} // namespace flipsid::platform
