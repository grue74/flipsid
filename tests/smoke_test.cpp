// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Checks that the test setup and the non-UI third-party wrappers work, before any module
// has tests of its own.

#include <flipsid/version.h>

#include <doctest/doctest.h>
#include <doctest/trompeloeil.hpp>
#include <ebur128.h>
#include <yyjson.h>

#include <cmath>
#include <cstddef>
#include <cstring>
#include <numbers>
#include <string>
#include <vector>

namespace flipsid {
namespace {

TEST_CASE("version string matches its parts")
{
    const std::string expected = std::to_string(FLIPSID_VERSION_MAJOR) + "." +
                                 std::to_string(FLIPSID_VERSION_MINOR) + "." +
                                 std::to_string(FLIPSID_VERSION_PATCH);
    CHECK(versionString == expected);
}

TEST_CASE("yyjson reads a document")
{
    static constexpr char text[] = R"({"schema": 1, "name": "Commando"})";
    yyjson_doc* doc = yyjson_read(text, sizeof(text) - 1, 0);
    REQUIRE(doc != nullptr);
    yyjson_val* root = yyjson_doc_get_root(doc);
    CHECK(yyjson_get_int(yyjson_obj_get(root, "schema")) == 1);
    CHECK(std::strcmp(yyjson_get_str(yyjson_obj_get(root, "name")), "Commando") == 0);
    yyjson_doc_free(doc);
}

TEST_CASE("libebur128 measures a full-scale sine at -3 LUFS")
{
    // EBU Tech 3341: a 997 Hz sine at 0 dBFS in one front channel reads -3.01 LUFS.
    constexpr unsigned long rate = 48000;
    std::vector<float> samples(rate * 2);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<float>(
            std::sin(2.0 * std::numbers::pi * 997.0 * static_cast<double>(i) / rate));
    }

    ebur128_state* state = ebur128_init(1, rate, EBUR128_MODE_I);
    REQUIRE(state != nullptr);
    REQUIRE(ebur128_add_frames_float(state, samples.data(), samples.size()) == EBUR128_SUCCESS);
    double loudness = 0.0;
    REQUIRE(ebur128_loudness_global(state, &loudness) == EBUR128_SUCCESS);
    CHECK(loudness == doctest::Approx(-3.01).epsilon(0.01));
    ebur128_destroy(&state);
}

// Compile-time check that trompeloeil works with our doctest setup.
class Clock {
public:
    virtual ~Clock() = default;
    virtual int now() const = 0;
};

class MockClock : public Clock {
public:
    MAKE_CONST_MOCK0(now, int(), override);
};

TEST_CASE("trompeloeil mocks report through doctest")
{
    MockClock clock;
    REQUIRE_CALL(clock, now()).RETURN(42);
    const Clock& base = clock;
    CHECK(base.now() == 42);
}

} // namespace
} // namespace flipsid
