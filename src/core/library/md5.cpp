// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/library/md5.h>

#include <algorithm>
#include <cstring>
#include <utility>

namespace flipsid::library {
namespace {

// RFC 1321 §3.4: T[i] = floor(2^32 * abs(sin(i + 1))), and the per-step rotations.
constexpr std::uint32_t sineTable[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613,
    0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193,
    0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d,
    0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed,
    0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122,
    0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa,
    0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244,
    0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb,
    0xeb86d391,
};
constexpr int rotations[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};

constexpr std::uint32_t initialState[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};

constexpr std::uint32_t rotl(std::uint32_t x, int n)
{
    return (x << n) | (x >> (32 - n));
}

// Byte by byte, so it's right on any endianness and alignment; compilers turn it into one
// load on little-endian machines.
inline std::uint32_t loadLe32(const std::uint8_t* p)
{
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

inline void storeLe32(std::uint8_t* p, std::uint32_t v)
{
    p[0] = static_cast<std::uint8_t>(v);
    p[1] = static_cast<std::uint8_t>(v >> 8);
    p[2] = static_cast<std::uint8_t>(v >> 16);
    p[3] = static_cast<std::uint8_t>(v >> 24);
}

// The four rounds of RFC 1321 §3.4, each 16 steps of the same shape with its own
// function and message word order. Written as templates so every step is unrolled with
// its constants: a loop with a switch hashed 180 MB/s, this about 3x that (measured on
// HVSC, Apple M2, Release).
template <int Round>
inline std::uint32_t roundFunction(std::uint32_t b, std::uint32_t c, std::uint32_t d)
{
    if constexpr (Round == 0) {
        return d ^ (b & (c ^ d)); // (b & c) | (~b & d)
    } else if constexpr (Round == 1) {
        return c ^ (d & (b ^ c)); // (b & d) | (c & ~d)
    } else if constexpr (Round == 2) {
        return b ^ c ^ d;
    } else {
        return c ^ (b | ~d);
    }
}

template <int I>
inline void step(std::uint32_t& a, std::uint32_t b, std::uint32_t c, std::uint32_t d,
                 const std::uint32_t* x)
{
    constexpr int r = I / 16;
    constexpr int word = r == 0   ? I
                         : r == 1 ? (5 * I + 1) & 15
                         : r == 2 ? (3 * I + 5) & 15
                                  : (7 * I) & 15;
    const std::uint32_t sum = a + roundFunction<r>(b, c, d) + sineTable[I] + x[word];
    a = b + rotl(sum, rotations[r][I & 3]);
}

// Each step updates the next of a, d, c, b in turn, the others shifting roles.
template <std::size_t... I>
inline void allSteps(std::uint32_t (&v)[4], const std::uint32_t* x, std::index_sequence<I...>)
{
    (step<static_cast<int>(I)>(v[(64 - I) % 4], v[(65 - I) % 4], v[(66 - I) % 4],
                               v[(67 - I) % 4], x),
     ...);
}

constexpr char hexDigits[] = "0123456789abcdef";

int hexValue(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

} // namespace

std::string Md5::hex() const
{
    std::string text(32, '\0');
    hex(std::span<char, 32>(text.data(), 32));
    return text;
}

void Md5::hex(std::span<char, 32> out) const
{
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        out[2 * i] = hexDigits[bytes[i] >> 4];
        out[2 * i + 1] = hexDigits[bytes[i] & 0x0F];
    }
}

std::optional<Md5> Md5::fromHex(std::string_view hex)
{
    if (hex.size() != 32) {
        return std::nullopt;
    }
    Md5 md5;
    for (std::size_t i = 0; i < md5.bytes.size(); ++i) {
        const int high = hexValue(hex[2 * i]);
        const int low = hexValue(hex[2 * i + 1]);
        if (high < 0 || low < 0) {
            return std::nullopt;
        }
        md5.bytes[i] = static_cast<std::uint8_t>((high << 4) | low);
    }
    return md5;
}

std::size_t Md5Hash::operator()(const Md5& md5) const noexcept
{
    std::uint64_t value = 0;
    std::memcpy(&value, md5.bytes.data(), sizeof(value));
    return static_cast<std::size_t>(value);
}

Md5Hasher::Md5Hasher()
{
    reset();
}

void Md5Hasher::reset()
{
    std::copy(std::begin(initialState), std::end(initialState), state_.begin());
    length_ = 0;
}

void Md5Hasher::processBlock(const std::uint8_t* block)
{
    std::uint32_t x[16];
    for (int i = 0; i < 16; ++i) {
        x[i] = loadLe32(block + 4 * i);
    }
    std::uint32_t v[4] = {state_[0], state_[1], state_[2], state_[3]};
    allSteps(v, x, std::make_index_sequence<64>());
    for (int i = 0; i < 4; ++i) {
        state_[i] += v[i];
    }
}

void Md5Hasher::update(std::span<const std::uint8_t> data)
{
    const std::uint8_t* p = data.data();
    std::size_t size = data.size();
    std::size_t buffered = static_cast<std::size_t>(length_ % 64);
    length_ += size;

    if (buffered > 0) {
        const std::size_t take = std::min(size, 64 - buffered);
        std::memcpy(buffer_.data() + buffered, p, take);
        p += take;
        size -= take;
        buffered += take;
        if (buffered < 64) {
            return;
        }
        processBlock(buffer_.data());
    }
    for (; size >= 64; p += 64, size -= 64) {
        processBlock(p);
    }
    if (size > 0) {
        std::memcpy(buffer_.data(), p, size);
    }
}

Md5 Md5Hasher::finish()
{
    // Padding: a 1 bit, zeros up to 56 mod 64, then the length in bits (little-endian).
    const std::uint64_t bitLength = length_ * 8;
    std::uint8_t padding[72] = {0x80};
    const std::size_t buffered = static_cast<std::size_t>(length_ % 64);
    const std::size_t padSize = (buffered < 56 ? 56 : 120) - buffered;
    for (int i = 0; i < 8; ++i) {
        padding[padSize + i] = static_cast<std::uint8_t>(bitLength >> (8 * i));
    }
    update(std::span<const std::uint8_t>(padding, padSize + 8));

    Md5 md5;
    for (int i = 0; i < 4; ++i) {
        storeLe32(md5.bytes.data() + 4 * i, state_[i]);
    }
    return md5;
}

Md5 md5Of(std::span<const std::uint8_t> data)
{
    Md5Hasher hasher;
    hasher.update(data);
    return hasher.finish();
}

} // namespace flipsid::library
