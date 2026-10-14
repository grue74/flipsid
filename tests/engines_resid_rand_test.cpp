// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// lib/cmake/resid: the rand() flipSID gives reSID, which fills each chip's input-noise
// table in filter8580new.h with rand() % (1 << 19).

#include <resid/resid_rand.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <thread>
#include <vector>

namespace {

std::vector<int> draw(int count)
{
    std::vector<int> values(static_cast<std::size_t>(count));
    for (int& value : values) {
        value = reSID::rand();
    }
    return values;
}

TEST_CASE("reSID's rand() covers glibc's range, and the noise is uniform")
{
    reSID::seed_rand(42);
    const std::vector<int> values = draw(1 << 16);
    CHECK(*std::ranges::min_element(values) >= 0);
    // 31 bits, like glibc's and macOS's rand() (RAND_MAX 2^31 - 1); MSVC's has 15.
    CHECK(*std::ranges::max_element(values) >= (1 << 30));

    // What filter8580new.h makes of it: uniform over 0..2^19 - 1.
    double sum = 0.0;
    double squares = 0.0;
    for (const int value : values) {
        const double noise = value % (1 << 19);
        sum += noise;
        squares += noise * noise;
    }
    const double n = static_cast<double>(values.size());
    const double mean = sum / n;
    const double sd = std::sqrt(squares / n - mean * mean);
    CHECK(mean == doctest::Approx(1 << 18).epsilon(0.01));
    CHECK(sd == doctest::Approx((1 << 19) / std::sqrt(12.0)).epsilon(0.01));
}

TEST_CASE("reSID's rand() repeats per seed and per thread")
{
    reSID::seed_rand(0x9E3779B9u);
    const std::vector<int> first = draw(1024);
    reSID::seed_rand(0x9E3779B9u);
    CHECK(draw(1024) == first);

    // Another thread with the same seed gets the same values, and doesn't move this
    // thread's sequence.
    reSID::seed_rand(0x9E3779B9u);
    const int firstHere = reSID::rand();
    std::vector<int> elsewhere;
    std::thread([&elsewhere] {
        reSID::seed_rand(0x9E3779B9u);
        elsewhere = draw(1024);
    }).join();
    CHECK(elsewhere == first);
    CHECK(firstHere == first[0]);
    CHECK(reSID::rand() == first[1]);

    // Seed 0 is allowed: xorshift would stay at 0, so it starts somewhere else.
    reSID::seed_rand(0);
    const std::vector<int> fromZero = draw(16);
    CHECK(std::ranges::count(fromZero, 0) < 16);
}

} // namespace
