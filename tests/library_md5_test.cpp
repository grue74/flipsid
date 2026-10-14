// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/library's MD5: RFC 1321's test suite, incremental hashing across block boundaries,
// and the hex form Songlengths.md5 uses. That it matches HVSC and libsidplayfp's
// createMD5New() is checked on the real collection in library_hvsc_test.cpp.

#include <flipsid/library/md5.h>

#include <doctest/doctest.h>

#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace flipsid {
namespace {

using library::Md5;
using library::Md5Hasher;

std::span<const std::uint8_t> bytesOf(std::string_view text)
{
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

std::string md5Hex(std::string_view text)
{
    return library::md5Of(bytesOf(text)).hex();
}

TEST_CASE("MD5 matches RFC 1321's test suite")
{
    CHECK(md5Hex("") == "d41d8cd98f00b204e9800998ecf8427e");
    CHECK(md5Hex("a") == "0cc175b9c0f1b6a831c399e269772661");
    CHECK(md5Hex("abc") == "900150983cd24fb0d6963f7d28e17f72");
    CHECK(md5Hex("message digest") == "f96b697d7cb7938d525a2f31aaf161d0");
    CHECK(md5Hex("abcdefghijklmnopqrstuvwxyz") == "c3fcd3d76192e4007dfb496cca67e13b");
    CHECK(md5Hex("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789") ==
          "d174ab98d277d9f5a5611c2c9f419d9f");
    CHECK(md5Hex("1234567890123456789012345678901234567890123456789012345678901234567890"
                 "1234567890") == "57edf4a22be3c955ac49da2e2107b67a");
}

TEST_CASE("MD5 pads lengths around the block size")
{
    // 55 bytes fits the length in the same block, 56 needs another one; 64 is a whole
    // block. Values from Python's hashlib.
    CHECK(md5Hex(std::string(55, 'a')) == "ef1772b6dff9a122358552954ad0df65");
    CHECK(md5Hex(std::string(56, 'a')) == "3b0c8ac703f828b04c6c197006d17218");
    CHECK(md5Hex(std::string(63, 'a')) == "b06521f39153d618550606be297466d5");
    CHECK(md5Hex(std::string(64, 'a')) == "014842d480b571495a4a0363793f7367");
    CHECK(md5Hex(std::string(65, 'a')) == "c743a45e0d2e6a95cb859adae0248435");
    CHECK(md5Hex(std::string(1000000, 'a')) == "7707d6ae4e027c70eea2a935c2296f21");
}

TEST_CASE("MD5 gives the same digest however the data is split")
{
    std::mt19937 random(1234);
    std::vector<std::uint8_t> data(1000);
    for (std::uint8_t& byte : data) {
        byte = static_cast<std::uint8_t>(random());
    }
    for (std::size_t size : {0u, 1u, 55u, 56u, 63u, 64u, 65u, 127u, 128u, 129u, 1000u}) {
        CAPTURE(size);
        const std::span<const std::uint8_t> whole(data.data(), size);
        const Md5 expected = library::md5Of(whole);
        for (int round = 0; round < 20; ++round) {
            Md5Hasher hasher;
            std::size_t done = 0;
            while (done < size) {
                const std::size_t piece = std::min<std::size_t>(size - done, random() % 70);
                hasher.update(whole.subspan(done, piece));
                done += piece;
            }
            CHECK(hasher.finish() == expected);
        }
    }

    Md5Hasher hasher;
    hasher.update(bytesOf("abc"));
    CHECK(hasher.finish().hex() == "900150983cd24fb0d6963f7d28e17f72");
    hasher.reset();
    hasher.update(bytesOf("a"));
    CHECK(hasher.finish().hex() == "0cc175b9c0f1b6a831c399e269772661");
}

TEST_CASE("MD5 hex form")
{
    const std::string hex = "6d019ecba831a9f853675aac29a61c10";
    const std::optional<Md5> md5 = Md5::fromHex(hex);
    REQUIRE(md5);
    CHECK(md5->bytes[0] == 0x6d);
    CHECK(md5->bytes[15] == 0x10);
    CHECK(md5->hex() == hex);

    SUBCASE("either case")
    {
        const std::optional<Md5> upper = Md5::fromHex("6D019ECBA831A9F853675AAC29A61C10");
        REQUIRE(upper);
        CHECK(*upper == *md5);
    }
    SUBCASE("nothing but 32 hex digits")
    {
        CHECK_FALSE(Md5::fromHex(""));
        CHECK_FALSE(Md5::fromHex(hex.substr(0, 31)));
        CHECK_FALSE(Md5::fromHex(hex + "0"));
        CHECK_FALSE(Md5::fromHex(" " + hex.substr(1)));
        CHECK_FALSE(Md5::fromHex("g" + hex.substr(1)));
        CHECK_FALSE(Md5::fromHex(hex.substr(0, 31) + "/"));
    }
    SUBCASE("ordered like the hex")
    {
        const Md5 low = *Md5::fromHex("00ffffffffffffffffffffffffffffff");
        const Md5 high = *Md5::fromHex("0100000000000000000000000000000f");
        CHECK(low < high);
        CHECK(low.hex() < high.hex());
    }
    SUBCASE("hashes")
    {
        std::unordered_set<Md5, library::Md5Hash> set;
        set.insert(*md5);
        set.insert(library::md5Of(bytesOf("abc")));
        set.insert(*md5);
        CHECK(set.size() == 2);
        CHECK(set.count(*md5) == 1);
    }
}

} // namespace
} // namespace flipsid
