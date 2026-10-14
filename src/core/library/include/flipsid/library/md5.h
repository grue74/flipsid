// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// MD5 (RFC 1321), for tune identity (DESIGN §4.1). HVSC's Songlengths.md5 has keyed tunes
// by the MD5 of the whole .sid file since HVSC #68 (libsidplayfp's
// SidTune::createMD5New()), so the index can identify a file without libsidplayfp. Our own
// small implementation: libsidplayfp's hashlib is private to it, and a scan hashes all of
// HVSC (350 MB for #85), so this has to be quick, not just correct.

#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace flipsid::library {

// A 128-bit MD5 digest. Ordered bytewise, which is also the order of its hex form, so a
// sorted list of them reads like a sorted Songlengths.md5.
struct Md5 {
    std::array<std::uint8_t, 16> bytes{};

    friend auto operator<=>(const Md5&, const Md5&) = default;

    // 32 lowercase hex digits, as Songlengths.md5 writes them.
    std::string hex() const;
    // Writes the 32 hex digits to out (no terminator).
    void hex(std::span<char, 32> out) const;
    // 32 hex digits in either case, nothing else; nullopt otherwise.
    static std::optional<Md5> fromHex(std::string_view hex);
};

// For unordered containers. MD5 is uniform enough that its first bytes are a good hash.
struct Md5Hash {
    std::size_t operator()(const Md5& md5) const noexcept;
};

// Incremental MD5: update() any number of times, then finish() once.
class Md5Hasher {
public:
    Md5Hasher();

    void update(std::span<const std::uint8_t> data);
    // The digest of everything passed to update(). The hasher can't be used afterwards
    // (until reset()).
    Md5 finish();
    void reset();

private:
    void processBlock(const std::uint8_t* block);

    std::array<std::uint32_t, 4> state_{};
    std::array<std::uint8_t, 64> buffer_{};
    std::uint64_t length_ = 0; // bytes hashed so far
};

Md5 md5Of(std::span<const std::uint8_t> data);

// The HVSC MD5 of a tune file: the one Songlengths.md5 uses (HVSC #68 and later) and the
// app identifies tunes by. It's the MD5 of the whole file, header included, which is what
// libsidplayfp's SidTune::createMD5New() computes for PSID and RSID files. (For other
// formats, e.g. a .mus, createMD5New() has no answer; this still hashes the file.)
inline Md5 hvscMd5(std::span<const std::uint8_t> file)
{
    return md5Of(file);
}

} // namespace flipsid::library
