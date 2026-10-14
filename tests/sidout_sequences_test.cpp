// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Our own silence and reset sequences for real SIDs (DESIGN §7.3): the registers they
// write and in which order, the gaps, the one settle wait, and what they must never
// touch. Lists only: how they sound is for the bring-up (#261).

#include <flipsid/sidout/sequences.h>

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace flipsid {
namespace {

using sidout::DeviceOp;
using sidout::OpSequence;
using sidout::SocketState;
using sidout::VolumeRegister;

using Image = std::array<std::uint8_t, sidout::sidRegisterCount>;

// What the tests expect of a write, without its delay.
struct Write {
    std::uint8_t socket, reg, value;
    bool operator==(const Write&) const = default;
};

std::vector<Write> writesOf(const OpSequence& sequence)
{
    std::vector<Write> writes;
    for (const DeviceOp& op : sequence) {
        writes.push_back({op.socket, op.reg, op.value});
    }
    return writes;
}

// When each op happens, in cycles from the start of the sequence.
std::vector<std::uint64_t> timesOf(const OpSequence& sequence)
{
    std::vector<std::uint64_t> times;
    std::uint64_t now = 0;
    for (const DeviceOp& op : sequence) {
        now += op.delay;
        times.push_back(now);
    }
    return times;
}

// The rules both sequences keep, whatever they are asked.
void checkRules(const OpSequence& sequence)
{
    REQUIRE(sequence.size <= sidout::maxSequenceOps);
    for (const DeviceOp& op : sequence) {
        CHECK(op.write);
        CHECK(sidout::isValid(op));
        CHECK(op.reg <= 0x18);
        CHECK(op.delay >= sidout::sequenceWriteGap);
    }
}

// A chip that sounds on all three voices, with something in every register.
Image soundingImage()
{
    Image image;
    for (std::size_t reg = 0; reg < image.size(); ++reg) {
        image[reg] = static_cast<std::uint8_t>(0xA0 + reg);
    }
    image[0x04] = 0x41;  // pulse, gate
    image[0x0B] = 0x11;  // triangle, gate
    image[0x12] = 0x89;  // noise, test, gate
    image[0x18] = 0x1F;
    return image;
}

void apply(Image& image, const OpSequence& sequence, std::uint8_t socket)
{
    for (const DeviceOp& op : sequence) {
        if (op.socket == socket) {
            image[op.reg] = op.value;
        }
    }
}

TEST_CASE("sidout: silence for one socket, write by write")
{
    const SocketState sockets[] = {{.socket = 2, .control = {0x41, 0x11, 0x89}}};
    const OpSequence silence = sidout::silenceSequence(sockets);
    checkRules(silence);
    REQUIRE(silence.size == sidout::silenceWritesPerSocket);

    // Rates to their fastest, then the gate bit alone cleared; after the wait frequency
    // and control to 0.
    const std::vector<Write> expected = {
        {2, 0x05, 0x00}, {2, 0x06, 0x00}, {2, 0x04, 0x40},
        {2, 0x0C, 0x00}, {2, 0x0D, 0x00}, {2, 0x0B, 0x10},
        {2, 0x13, 0x00}, {2, 0x14, 0x00}, {2, 0x12, 0x88},
        {2, 0x00, 0x00}, {2, 0x01, 0x00}, {2, 0x04, 0x00},
        {2, 0x07, 0x00}, {2, 0x08, 0x00}, {2, 0x0B, 0x00},
        {2, 0x0E, 0x00}, {2, 0x0F, 0x00}, {2, 0x12, 0x00},
    };
    CHECK(writesOf(silence) == expected);

    for (std::size_t i = 0; i < silence.size; ++i) {
        CAPTURE(i);
        CHECK(silence[i].delay == (i == 9 ? 40'000u : 8u));
    }
    CHECK(silence.cycles() == 40'000u + 17u * 8u);
}

TEST_CASE("sidout: silence waits once for all sockets")
{
    const SocketState sockets[] = {{.socket = 0, .control = {0x21, 0x21, 0x21}},
                                   {.socket = 1, .control = {0x41, 0x00, 0x15}},
                                   {.socket = 2},
                                   {.socket = 3, .control = {0x81, 0x81, 0x81}}};
    const OpSequence silence = sidout::silenceSequence(sockets);
    checkRules(silence);
    REQUIRE(silence.size == 4 * sidout::silenceWritesPerSocket);

    std::size_t waits = 0;
    for (const DeviceOp& op : silence) {
        if (op.delay != sidout::sequenceWriteGap) {
            CHECK(op.delay == sidout::silenceSettleCycles);
            ++waits;
        }
    }
    CHECK(waits == 1);
    // DESIGN: "the writes add about 0.6 ms on four sockets".
    CHECK(silence.cycles() == 40'000u + 71u * 8u);

    // The first half is every socket's release, in the order given; the second half
    // starts only after the wait.
    for (std::size_t i = 0; i < silence.size; ++i) {
        CAPTURE(i);
        CHECK(silence[i].socket == (i % 36) / 9);
    }
    CHECK(silence[36].delay == sidout::silenceSettleCycles);

    // An unknown control register (0) is written as 0, other bits are kept.
    CHECK(silence[9 + 2] == sidout::writeOp(8, 1, 0x04, 0x40));
    CHECK(silence[9 + 5] == sidout::writeOp(8, 1, 0x0B, 0x00));
    CHECK(silence[9 + 8] == sidout::writeOp(8, 1, 0x12, 0x14));
    CHECK(silence[18 + 2] == sidout::writeOp(8, 2, 0x04, 0x00));
}

TEST_CASE("sidout: every voice gets the settle time before its waveform goes")
{
    const SocketState sockets[] = {{.socket = 0}, {.socket = 1}, {.socket = 2}, {.socket = 3}};
    for (std::size_t count = 1; count <= 4; ++count) {
        CAPTURE(count);
        const OpSequence silence = sidout::silenceSequence({sockets, count});
        const std::vector<std::uint64_t> times = timesOf(silence);
        for (std::uint8_t socket = 0; socket < count; ++socket) {
            for (std::uint8_t voice = 0; voice < 3; ++voice) {
                const auto control = static_cast<std::uint8_t>(voice * 7 + 4);
                std::vector<std::uint64_t> controlTimes;
                std::uint64_t frequencyTime = 0;
                for (std::size_t i = 0; i < silence.size; ++i) {
                    if (silence[i].socket != socket) {
                        continue;
                    }
                    if (silence[i].reg == control) {
                        controlTimes.push_back(times[i]);
                    } else if (silence[i].reg == control - 4) {
                        frequencyTime = times[i];
                    }
                }
                // Gate off, then control 0: nothing else in between touches the voice
                // before the wait is over.
                REQUIRE(controlTimes.size() == 2);
                CHECK(frequencyTime >= controlTimes[0] + sidout::silenceSettleCycles);
                CHECK(controlTimes[1] > frequencyTime);
            }
        }
    }
}

TEST_CASE("sidout: the volume register is only written when asked")
{
    const SocketState sockets[] = {{.socket = 2, .control = {0x41, 0x41, 0x41}}, {.socket = 3}};

    for (const DeviceOp& op : sidout::silenceSequence(sockets)) {
        CHECK(op.reg != 0x18);
    }
    for (const DeviceOp& op : sidout::resetSequence(sockets)) {
        CHECK(op.reg != 0x18);
    }

    SUBCASE("silence on quit: last for each socket, after the settle wait")
    {
        const OpSequence silence = sidout::silenceSequence(sockets, VolumeRegister::Zero);
        checkRules(silence);
        REQUIRE(silence.size == 2 * (sidout::silenceWritesPerSocket + 1));
        CHECK(silence[18 + 9] == sidout::writeOp(8, 2, 0x18, 0x00));
        CHECK(silence[18 + 19] == sidout::writeOp(8, 3, 0x18, 0x00));
        std::size_t volumeWrites = 0;
        for (const DeviceOp& op : silence) {
            volumeWrites += op.reg == 0x18 ? 1 : 0;
        }
        CHECK(volumeWrites == 2);
    }

    SUBCASE("reset on open: once a socket, in the reset and not in its silence")
    {
        const OpSequence reset = sidout::resetSequence(sockets, VolumeRegister::Zero);
        checkRules(reset);
        REQUIRE(reset.size == 2 * (sidout::silenceWritesPerSocket + sidout::resetWritesPerSocket + 1));
        std::vector<std::size_t> at;
        for (std::size_t i = 0; i < reset.size; ++i) {
            if (reset[i].reg == 0x18) {
                CHECK(reset[i].value == 0);
                at.push_back(i);
            }
        }
        // After the 36 writes of the silence: $18 follows $17 in each socket's reset.
        CHECK(at == std::vector<std::size_t>{36 + 12, 36 + 16 + 12});
    }
}

TEST_CASE("sidout: reset of a silent socket, write by write")
{
    const SocketState sockets[] = {{.socket = 3, .silent = true}};
    const OpSequence reset = sidout::resetSequence(sockets);
    checkRules(reset);
    REQUIRE(reset.size == sidout::resetWritesPerSocket);

    // The test bit on each voice, pulse width and the filter to 0, then control 0. No
    // silence in front, and no wait anywhere.
    const std::vector<Write> expected = {
        {3, 0x04, 0x08}, {3, 0x0B, 0x08}, {3, 0x12, 0x08},
        {3, 0x02, 0x00}, {3, 0x03, 0x00},
        {3, 0x09, 0x00}, {3, 0x0A, 0x00},
        {3, 0x10, 0x00}, {3, 0x11, 0x00},
        {3, 0x15, 0x00}, {3, 0x16, 0x00}, {3, 0x17, 0x00},
        {3, 0x04, 0x00}, {3, 0x0B, 0x00}, {3, 0x12, 0x00},
    };
    CHECK(writesOf(reset) == expected);
    for (const DeviceOp& op : reset) {
        CHECK(op.delay == 8);
    }
    // Under 1 ms after a stop or a pause, even on four sockets.
    CHECK(reset.cycles() == 15u * 8u);

    // Each voice's test bit is held by the nine writes in between: 72 cycles or more.
    const std::vector<std::uint64_t> times = timesOf(reset);
    for (std::size_t voice = 0; voice < 3; ++voice) {
        CHECK(times[12 + voice] - times[voice] >= 72);
    }
}

TEST_CASE("sidout: reset runs the silence first for sockets that sound")
{
    SUBCASE("one sounding socket")
    {
        const SocketState sockets[] = {{.socket = 2, .control = {0x41, 0x11, 0x89}}};
        const OpSequence reset = sidout::resetSequence(sockets);
        checkRules(reset);
        REQUIRE(reset.size == sidout::silenceWritesPerSocket + sidout::resetWritesPerSocket);

        const OpSequence silence = sidout::silenceSequence(sockets);
        for (std::size_t i = 0; i < silence.size; ++i) {
            CAPTURE(i);
            CHECK(reset[i] == silence[i]);
        }
        // Straight on, with no second wait: about 41 ms from the hold.
        CHECK(reset[18] == sidout::writeOp(8, 2, 0x04, 0x08));
        CHECK(reset.cycles() == 40'000u + 32u * 8u);
    }

    SUBCASE("a silent and a sounding socket: one is silenced, both are reset")
    {
        const SocketState sockets[] = {{.socket = 2, .silent = true},
                                       {.socket = 3, .control = {0x21, 0x21, 0x21}}};
        const OpSequence reset = sidout::resetSequence(sockets);
        checkRules(reset);
        REQUIRE(reset.size == 18 + 2 * 15);
        for (std::size_t i = 0; i < 18; ++i) {
            CHECK(reset[i].socket == 3);
        }
        for (std::size_t i = 18; i < 33; ++i) {
            CHECK(reset[i].socket == 2);
        }
        for (std::size_t i = 33; i < 48; ++i) {
            CHECK(reset[i].socket == 3);
        }
    }

    SUBCASE("four silent sockets: 60 writes and no wait")
    {
        const SocketState sockets[] = {{.socket = 0, .silent = true},
                                       {.socket = 1, .silent = true},
                                       {.socket = 2, .silent = true},
                                       {.socket = 3, .silent = true}};
        const OpSequence reset = sidout::resetSequence(sockets);
        checkRules(reset);
        CHECK(reset.size == 60);
        CHECK(reset.cycles() == 60u * 8u);
    }

    SUBCASE("the largest: four sounding sockets, with the volume")
    {
        const SocketState sockets[] = {{.socket = 0}, {.socket = 1}, {.socket = 2}, {.socket = 3}};
        const OpSequence reset = sidout::resetSequence(sockets, VolumeRegister::Zero);
        checkRules(reset);
        CHECK(reset.size == sidout::maxSequenceOps);
        CHECK(reset.cycles() == 40'000u + 135u * 8u);
    }
}

TEST_CASE("sidout: what the sequences leave in the chip")
{
    const Image before = soundingImage();
    const SocketState state = sidout::socketStateFromImage(1, before);
    CHECK(state.socket == 1);
    CHECK(state.control == std::array<std::uint8_t, 3>{0x41, 0x11, 0x89});
    CHECK_FALSE(state.silent);

    SUBCASE("silence: frequency, control and the envelope rates at 0, the rest untouched")
    {
        Image image = before;
        apply(image, sidout::silenceSequence({&state, 1}), 1);
        for (std::size_t reg = 0; reg < image.size(); ++reg) {
            CAPTURE(reg);
            const std::size_t inVoice = reg % 7;
            const bool silenced = reg < 0x15 && inVoice != 2 && inVoice != 3;
            CHECK(image[reg] == (silenced ? 0 : before[reg]));
        }
        // The image now reads as silent, so a reset that follows skips the silence.
        const SocketState after = sidout::socketStateFromImage(1, image);
        CHECK(after.silent);
        CHECK(sidout::resetSequence({&after, 1}).size == sidout::resetWritesPerSocket);
    }

    SUBCASE("reset: everything at 0 but the volume register")
    {
        Image image = before;
        apply(image, sidout::resetSequence({&state, 1}), 1);
        for (std::size_t reg = 0; reg < 0x18; ++reg) {
            CAPTURE(reg);
            CHECK(image[reg] == 0);
        }
        CHECK(image[0x18] == before[0x18]);

        apply(image, sidout::resetSequence({&state, 1}, VolumeRegister::Zero), 1);
        CHECK(image[0x18] == 0);
    }

    SUBCASE("other sockets are left alone")
    {
        Image other = before;
        apply(other, sidout::resetSequence({&state, 1}, VolumeRegister::Zero), 0);
        CHECK(other == before);
    }
}

TEST_CASE("sidout: an image is silent only in the state the silence leaves")
{
    Image image{};
    CHECK(sidout::socketStateFromImage(0, image).silent);

    // Pulse width, the filter and the volume don't make a sound by themselves.
    image[0x02] = 0xFF;
    image[0x0A] = 0x0F;
    image[0x15] = 0x07;
    image[0x17] = 0xF7;
    image[0x18] = 0x1F;
    CHECK(sidout::socketStateFromImage(0, image).silent);

    for (const std::size_t reg : {0x00u, 0x01u, 0x04u, 0x05u, 0x06u, 0x07u, 0x0Bu, 0x0Du, 0x0Fu, 0x12u, 0x14u}) {
        CAPTURE(reg);
        Image sounding = image;
        sounding[reg] = 0x10;
        CHECK_FALSE(sidout::socketStateFromImage(0, sounding).silent);
    }
}

TEST_CASE("sidout: the test tone is one voice at full volume, and the silence ends it")
{
    const OpSequence tone = sidout::testToneSequence(3);
    checkRules(tone);
    const std::vector<Write> expected = {
        {3, 0x18, 0x0F}, {3, 0x00, 0xD6}, {3, 0x01, 0x1C}, {3, 0x02, 0x00},
        {3, 0x03, 0x08}, {3, 0x05, 0x00}, {3, 0x06, 0xF0}, {3, 0x04, 0x21},
    };
    CHECK(writesOf(tone) == expected);
    // A4 on a chip clocked at 1 MHz.
    CHECK(sidout::testToneFrequency * 1e6 / 16777216.0 == doctest::Approx(440.0).epsilon(0.0001));
    CHECK(sidout::testToneSequence(4).size == 0);

    // Followed by the silence for that control value: the gate alone goes first, then the
    // waveform, and $18 with it.
    SocketState state;
    state.socket = 3;
    state.control[0] = sidout::testToneControl;
    const OpSequence silence = sidout::silenceSequence(std::span<const SocketState>(&state, 1),
                                                       VolumeRegister::Zero);
    const std::vector<Write> writes = writesOf(silence);
    REQUIRE(writes.size() == sidout::silenceWritesPerSocket + 1);
    CHECK(writes[2] == Write{3, 0x04, 0x20});
    CHECK(writes[11] == Write{3, 0x04, 0x00});
    CHECK(writes.back() == Write{3, 0x18, 0x00});
}

TEST_CASE("sidout: bad and repeated sockets are skipped")
{
    CHECK(sidout::silenceSequence({}).size == 0);
    CHECK(sidout::resetSequence({}).size == 0);

    // Socket 7 with register $0E would be a delay command on a HardSID's wire.
    const SocketState sockets[] = {{.socket = 3}, {.socket = 7}, {.socket = 3, .silent = true},
                                   {.socket = 4}, {.socket = 1}, {.socket = 255}};
    const OpSequence silence = sidout::silenceSequence(sockets);
    checkRules(silence);
    REQUIRE(silence.size == 2 * sidout::silenceWritesPerSocket);
    CHECK(silence[0].socket == 3);
    CHECK(silence[9].socket == 1);

    // The repeat's `silent` doesn't count: the first entry for a socket decides.
    const OpSequence reset = sidout::resetSequence(sockets);
    checkRules(reset);
    CHECK(reset.size == 2 * (sidout::silenceWritesPerSocket + sidout::resetWritesPerSocket));

    // More entries than OpSequence could hold, were they not skipped.
    const std::vector<SocketState> many(64, SocketState{.socket = 2});
    CHECK(sidout::resetSequence(many, VolumeRegister::Zero).size == 18 + 16);
}

} // namespace
} // namespace flipsid
