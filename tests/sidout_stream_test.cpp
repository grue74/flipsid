// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/sidout: the record stream (sid_stream.h). The ring and its order, the 128 slots
// kept for markers, what a full ring costs and how it is counted, the markers and their
// packing, epochs, the published clock, the two request counters, and a writer thread
// against a reader thread.

#include <flipsid/sidout/sid_stream.h>

#include <doctest/doctest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace flipsid {
namespace {

using sidout::Marker;
using sidout::RecordKind;
using sidout::RegisterImage;
using sidout::SidClock;
using sidout::SidModel;
using sidout::SidRecord;
using sidout::SidStream;
using sidout::SidStreamWriter;
using sidout::StreamFormat;
using sidout::maxMarkerRecords;
using sidout::sidRegisterCount;
using sidout::streamCapacity;
using sidout::streamMarkerReserve;

constexpr std::uint32_t palMilliHz = 985'248'611;
constexpr std::uint32_t ntscMilliHz = 1'022'727'143;

StreamFormat monoFormat(SidModel model = SidModel::Mos6581)
{
    return StreamFormat{palMilliHz, 1, {model, SidModel::Unknown, SidModel::Unknown}};
}

StreamFormat stereoFormat()
{
    return StreamFormat{palMilliHz, 2, {SidModel::Mos6581, SidModel::Mos8580, SidModel::Unknown}};
}

StreamFormat tripleFormat(std::uint32_t clockMilliHz = palMilliHz)
{
    return StreamFormat{clockMilliHz, 3,
                        {SidModel::Mos8580, SidModel::Mos6581, SidModel::Mos8580}};
}

// Chip `chip`'s image with a value in every register that tells chip and register apart.
RegisterImage imageOf(unsigned chip)
{
    RegisterImage image{};
    for (unsigned reg = 0; reg < sidRegisterCount; ++reg) {
        image[reg] = static_cast<std::uint8_t>(0x10 + chip * 0x40 + reg);
    }
    return image;
}

std::vector<SidRecord> drainAll(SidStream& stream)
{
    std::vector<SidRecord> records;
    std::array<SidRecord, 100> chunk;
    for (;;) {
        const std::size_t count = stream.drain(chunk);
        records.insert(records.end(), chunk.begin(),
                       chunk.begin() + static_cast<std::ptrdiff_t>(count));
        if (count < chunk.size()) {
            return records;
        }
    }
}

// Writes until one is refused; returns how many went in.
std::size_t fillWithWrites(SidStreamWriter& writer, std::uint64_t firstCycle = 0)
{
    std::size_t written = 0;
    while (writer.write(0, firstCycle + written, 0x18, 0x0F)) {
        ++written;
    }
    return written;
}

TEST_CASE("a record is 16 bytes with the cycle first")
{
    CHECK(sizeof(SidRecord) == 16);
    CHECK(alignof(SidRecord) == 8);
    CHECK(offsetof(SidRecord, cycle) == 0);
    CHECK(offsetof(SidRecord, kind) == 8);
    CHECK(offsetof(SidRecord, chip) == 9);
    CHECK(offsetof(SidRecord, reg) == 10);
    CHECK(offsetof(SidRecord, value) == 11);
    CHECK(offsetof(SidRecord, arg) == 12);
    CHECK(std::is_trivially_copyable_v<SidRecord>);
    CHECK(std::is_trivially_copyable_v<SidClock>);
    CHECK(sizeof(RecordKind) == 1);
    CHECK(streamCapacity == 16'384);
    CHECK(streamMarkerReserve == 128);
    CHECK(maxMarkerRecords == 76);
}

TEST_CASE("writes come out in the order they went in, with the epoch")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    const RegisterImage image{};
    REQUIRE(writer.begin(0, monoFormat(), std::span(&image, 1)));

    CHECK(writer.write(0, 100, 0x00, 0x11));
    CHECK(writer.write(2, 100, 0x18, 0x1F));
    CHECK(writer.write(1, 0x1'0000'0005ULL, 0x04, 0x41)); // past 32 bits
    CHECK(writer.clock(0x1'0000'0100ULL));
    CHECK(stream.sizeApprox() == 26 + 4);

    std::vector<SidRecord> records = drainAll(stream);
    REQUIRE(records.size() == 26 + 4);
    records.erase(records.begin(), records.begin() + 26);
    CHECK(records[0] == SidRecord{100, RecordKind::Write, 0, 0x00, 0x11, 1});
    CHECK(records[1] == SidRecord{100, RecordKind::Write, 2, 0x18, 0x1F, 1});
    CHECK(records[2] == SidRecord{0x1'0000'0005ULL, RecordKind::Write, 1, 0x04, 0x41, 1});
    CHECK(records[3] == SidRecord{0x1'0000'0100ULL, RecordKind::Clock, 0, 0, 0, 1});
    CHECK(stream.lostRecords() == 0);
    CHECK(stream.sizeApprox() == 0);
    CHECK(drainAll(stream).empty());
}

TEST_CASE("a drain takes what the span holds and leaves the rest")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    for (std::uint64_t cycle = 0; cycle < 10; ++cycle) {
        REQUIRE(writer.write(0, cycle, 0x01, static_cast<std::uint8_t>(cycle)));
    }
    std::array<SidRecord, 4> few;
    CHECK(stream.drain(std::span<SidRecord>{}) == 0);
    REQUIRE(stream.drain(few) == 4);
    CHECK(few[0].cycle == 0);
    CHECK(few[3].cycle == 3);
    REQUIRE(stream.drain(few) == 4);
    CHECK(few[0].cycle == 4);
    REQUIRE(stream.drain(few) == 2);
    CHECK(few[1].cycle == 9);
    CHECK(stream.drain(few) == 0);
}

TEST_CASE("a write to a chip or register that doesn't exist is dropped and owes nothing")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    CHECK_FALSE(writer.write(3, 0, 0x00, 0));
    CHECK_FALSE(writer.write(0, 0, 0x19, 0));
    CHECK(writer.write(2, 0, 0x18, 0));
    CHECK(stream.lostRecords() == 0);
    CHECK_FALSE(writer.syncOwed());
    CHECK(drainAll(stream).size() == 1);
}

TEST_CASE("writes are refused while fewer than 128 slots are free, and counted")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    CHECK_FALSE(writer.syncOwed());

    CHECK(fillWithWrites(writer) == streamCapacity - streamMarkerReserve + 1);
    CHECK(stream.sizeApprox() == streamCapacity - streamMarkerReserve + 1);
    CHECK(stream.lostRecords() == 1);
    CHECK(writer.lostRecords() == 1);
    CHECK(writer.syncOwed());

    CHECK_FALSE(writer.write(0, 1, 0x00, 0));
    CHECK_FALSE(writer.write(0, 2, 0x00, 0));
    CHECK(stream.lostRecords() == 3);
    // A Clock record keeps out of the reserve too, but isn't a loss.
    CHECK_FALSE(writer.clock(3));
    CHECK(stream.lostRecords() == 3);

    // One slot freed is one write's worth.
    std::array<SidRecord, 1> one;
    REQUIRE(stream.drain(one) == 1);
    CHECK(one[0].cycle == 0);
    CHECK(writer.write(0, 4, 0x00, 0));
    CHECK_FALSE(writer.write(0, 5, 0x00, 0));
    CHECK(stream.lostRecords() == 4);
}

TEST_CASE("a marker fits a ring that refuses writes, and a Sync settles the debt")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    const std::array<RegisterImage, 3> images = {imageOf(0), imageOf(1), imageOf(2)};
    const StreamFormat format = tripleFormat();
    REQUIRE(writer.begin(0, format, images));
    const std::size_t written = fillWithWrites(writer, 1);
    CHECK(written == streamCapacity - streamMarkerReserve + 1 - maxMarkerRecords);
    REQUIRE(writer.syncOwed());
    CHECK(stream.lostRecords() == 1);

    // The longest marker, then an End and a Stop: all from the reserve.
    CHECK(writer.sync(20'000, format, images));
    CHECK_FALSE(writer.syncOwed());
    CHECK(writer.end(20'001));
    CHECK(writer.stop());
    CHECK(stream.lostRecords() == 1);
    CHECK(stream.sizeApprox() == streamCapacity - streamMarkerReserve + 1 + maxMarkerRecords + 2);

    // Writes stay out until the reader has made room.
    CHECK_FALSE(writer.write(0, 20'002, 0x00, 0));
    CHECK(writer.syncOwed());
    CHECK(stream.lostRecords() == 2);

    const std::vector<SidRecord> records = drainAll(stream);
    REQUIRE(records.size() == streamCapacity - streamMarkerReserve + 1 + maxMarkerRecords + 2);
    const std::span<const SidRecord> tail = std::span(records).last(maxMarkerRecords + 2);
    Marker marker;
    REQUIRE(readMarker(tail, marker));
    CHECK(marker.kind == RecordKind::Sync);
    CHECK(marker.cycle == 20'000);
    CHECK(marker.registers == images);
    CHECK(tail[maxMarkerRecords].kind == RecordKind::End);
    CHECK(tail[maxMarkerRecords + 1].kind == RecordKind::Stop);

    CHECK(writer.write(0, 20'003, 0x00, 0));
}

TEST_CASE("a marker carries the tune's tag and subtune (#315)")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    const std::array<RegisterImage, 3> images = {imageOf(0), imageOf(1), imageOf(2)};
    StreamFormat format = tripleFormat();
    format.tune = sidout::tuneTag("0123456789abcdef0123456789abcdef");
    format.subtune = 7;
    REQUIRE(writer.begin(500, format, images));
    const std::vector<SidRecord> records = drainAll(stream);
    Marker marker;
    REQUIRE(readMarker(records, marker));
    CHECK(marker.format == format);
    CHECK(marker.registers == images);

    CHECK(sidout::tuneTag("") == 0);
    CHECK(sidout::tuneTag("0123456789abcdef0123456789abcdef") != 0);
    CHECK(sidout::tuneTag("0123456789abcdef0123456789abcdef")
          != sidout::tuneTag("0123456789abcdef0123456789abcdee"));
}

TEST_CASE("a marker that finds no room goes in whole or not at all, and stays owed")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    const std::array<RegisterImage, 3> images = {imageOf(0), imageOf(1), imageOf(2)};
    const StreamFormat format = tripleFormat();
    fillWithWrites(writer);
    REQUIRE(stream.lostRecords() == 1);
    // 127 slots are free: one marker fits, a second one doesn't (51 left for 76).
    REQUIRE(writer.sync(0, format, images));
    const std::size_t before = stream.sizeApprox();
    CHECK(streamCapacity - before == streamMarkerReserve - 1 - maxMarkerRecords);

    CHECK_FALSE(writer.sync(1, format, images));
    CHECK(writer.syncOwed());
    CHECK(stream.sizeApprox() == before);
    CHECK(stream.lostRecords() == 1 + maxMarkerRecords);

    // A Begin that doesn't fit still starts its epoch: the clock tells the reader.
    CHECK(writer.epoch() == 0);
    CHECK_FALSE(writer.begin(2, format, images));
    CHECK(writer.epoch() == 1);
    CHECK(writer.beginOwed());
    CHECK(stream.sizeApprox() == before);
    CHECK(stream.lostRecords() == 1 + 2 * maxMarkerRecords);
    writer.publishClock(false, 2, 0);
    CHECK(stream.latestClock().epoch == 1);

    // A one-chip marker is short enough.
    CHECK(writer.sync(3, monoFormat(), std::span(images).first(1)));
    CHECK_FALSE(writer.syncOwed());
    CHECK(writer.beginOwed());

    // Fill the last slots: then even an End and a Stop are refused, and counted.
    while (stream.sizeApprox() < streamCapacity) {
        REQUIRE(writer.end(4));
    }
    const std::uint64_t lost = stream.lostRecords();
    CHECK_FALSE(writer.end(5));
    CHECK_FALSE(writer.stop());
    CHECK(stream.lostRecords() == lost + 2);
    CHECK_FALSE(writer.syncOwed());

    // With room again the owed Begin goes out, as another epoch.
    drainAll(stream);
    CHECK(writer.begin(6, format, images));
    CHECK(writer.epoch() == 2);
    CHECK_FALSE(writer.beginOwed());
    const std::vector<SidRecord> records = drainAll(stream);
    Marker marker;
    REQUIRE(readMarker(records, marker));
    CHECK(marker.kind == RecordKind::Begin);
    CHECK(marker.epoch == 2);
}

TEST_CASE("a Begin carries its format and every chip's registers")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    const std::array<RegisterImage, 3> images = {imageOf(0), imageOf(1), imageOf(2)};
    const StreamFormat format = tripleFormat(ntscMilliHz);
    REQUIRE(writer.begin(123'456'789'012ULL, format, images));

    const std::vector<SidRecord> records = drainAll(stream);
    REQUIRE(records.size() == maxMarkerRecords);

    // The packing, as sid_stream.h documents it.
    const SidRecord& head = records[0];
    CHECK(head.kind == RecordKind::Begin);
    CHECK(head.cycle == 123'456'789'012ULL);
    CHECK(head.chip == 3);
    CHECK(head.reg == (2U | (1U << 2) | (2U << 4)));
    CHECK(head.value == 0);
    CHECK(head.arg == 1);
    for (unsigned chip = 0; chip < 3; ++chip) {
        for (unsigned reg = 0; reg < sidRegisterCount; ++reg) {
            const SidRecord& record = records[1 + chip * sidRegisterCount + reg];
            CAPTURE(chip);
            CAPTURE(reg);
            // Chip 0's $01 and $02 carry the tune and its subtune (#315), none here.
            const std::uint32_t arg = chip == 0 && (reg == 1 || reg == 2) ? 0 : ntscMilliHz;
            CHECK(record == SidRecord{123'456'789'012ULL, RecordKind::Snapshot,
                                      static_cast<std::uint8_t>(chip),
                                      static_cast<std::uint8_t>(reg), images[chip][reg], arg});
        }
    }

    CHECK(markerRecordCount(head) == maxMarkerRecords);
    Marker marker;
    REQUIRE(readMarker(records, marker));
    CHECK(marker.kind == RecordKind::Begin);
    CHECK(marker.epoch == 1);
    CHECK(marker.cycle == 123'456'789'012ULL);
    CHECK(marker.format == format);
    CHECK(marker.registers == images);
}

TEST_CASE("a marker of one or two chips is as long as its chips")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    const std::array<RegisterImage, 2> images = {imageOf(0), imageOf(1)};
    REQUIRE(writer.begin(0, monoFormat(SidModel::Mos8580), std::span(images).first(1)));
    const StreamFormat stereo = stereoFormat();
    REQUIRE(writer.sync(700, stereo, images));
    // An image that isn't given counts as zeros.
    REQUIRE(writer.sync(800, stereo, std::span(images).first(1)));

    const std::vector<SidRecord> records = drainAll(stream);
    REQUIRE(records.size() == 26 + 51 + 51);
    const std::span<const SidRecord> all(records);

    Marker marker;
    CHECK(markerRecordCount(all[0]) == 26);
    REQUIRE(readMarker(all, marker));
    CHECK(marker.kind == RecordKind::Begin);
    CHECK(marker.format == monoFormat(SidModel::Mos8580));
    CHECK(marker.registers[0] == images[0]);
    CHECK(marker.registers[1] == RegisterImage{});

    CHECK(markerRecordCount(all[26]) == 51);
    REQUIRE(readMarker(all.subspan(26), marker));
    CHECK(marker.kind == RecordKind::Sync);
    CHECK(marker.epoch == 1);
    CHECK(marker.cycle == 700);
    CHECK(marker.format == stereo);
    CHECK(marker.registers[0] == images[0]);
    CHECK(marker.registers[1] == images[1]);
    CHECK(marker.registers[2] == RegisterImage{});

    REQUIRE(readMarker(all.subspan(26 + 51), marker));
    CHECK(marker.cycle == 800);
    CHECK(marker.registers[0] == images[0]);
    CHECK(marker.registers[1] == RegisterImage{});
}

TEST_CASE("readMarker turns down what isn't a whole marker")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    const std::array<RegisterImage, 2> images = {imageOf(0), imageOf(1)};
    const StreamFormat stereo = stereoFormat();
    REQUIRE(writer.begin(5, stereo, images));
    REQUIRE(writer.write(0, 6, 0x00, 1));
    std::vector<SidRecord> records = drainAll(stream);
    REQUIRE(records.size() == 52);

    Marker marker;
    marker.cycle = 99;
    const std::span<const SidRecord> all(records);
    CHECK_FALSE(readMarker(std::span<const SidRecord>{}, marker));
    CHECK_FALSE(readMarker(all.first(1), marker));   // the tail is still on its way
    CHECK_FALSE(readMarker(all.first(50), marker));
    CHECK_FALSE(readMarker(all.subspan(1), marker)); // a Snapshot record
    CHECK_FALSE(readMarker(all.subspan(51), marker)); // a Write
    CHECK(marker.cycle == 99);
    CHECK(markerRecordCount(all[1]) == 0);
    CHECK(markerRecordCount(all[51]) == 0);
    CHECK(readMarker(all.first(51), marker));

    // A record out of place.
    std::vector<SidRecord> broken = records;
    broken[30].kind = RecordKind::Write;
    CHECK_FALSE(readMarker(broken, marker));
    broken = records;
    broken[30].reg = 0;
    CHECK_FALSE(readMarker(broken, marker));
    broken = records;
    broken[30].arg = ntscMilliHz;
    CHECK_FALSE(readMarker(broken, marker));
    // A head no writer makes: no chips, four chips, a model that doesn't exist.
    broken = records;
    broken[0].chip = 0;
    CHECK(markerRecordCount(broken[0]) == 0);
    CHECK_FALSE(readMarker(broken, marker));
    broken[0].chip = 4;
    CHECK(markerRecordCount(broken[0]) == 0);
    broken = records;
    broken[0].reg = 0x03;
    CHECK_FALSE(readMarker(broken, marker));
}

TEST_CASE("a format without one to three chips makes no marker and no epoch")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    const std::array<RegisterImage, 3> images{};
    StreamFormat format = monoFormat();
    format.chips = 0;
    CHECK_FALSE(writer.begin(0, format, images));
    CHECK_FALSE(writer.sync(0, format, images));
    format.chips = 4;
    CHECK_FALSE(writer.begin(0, format, images));
    CHECK_FALSE(writer.sync(0, format, images));
    CHECK(writer.epoch() == 0);
    CHECK_FALSE(writer.beginOwed());
    CHECK_FALSE(writer.syncOwed());
    CHECK(stream.lostRecords() == 0);
    CHECK(stream.sizeApprox() == 0);
}

TEST_CASE("every Begin starts an epoch, and the records after it carry its number")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    const RegisterImage image = imageOf(0);
    const std::span<const RegisterImage> images(&image, 1);

    CHECK(writer.epoch() == 0);
    REQUIRE(writer.write(0, 1, 0x00, 0)); // before any Begin: epoch 0
    REQUIRE(writer.begin(10, monoFormat(), images));
    CHECK(writer.epoch() == 1);
    REQUIRE(writer.write(0, 11, 0x00, 0));
    REQUIRE(writer.sync(12, monoFormat(), images));
    CHECK(writer.epoch() == 1);
    REQUIRE(writer.clock(13));
    REQUIRE(writer.end(14));
    REQUIRE(writer.stop());
    REQUIRE(writer.begin(0, monoFormat(), images));
    CHECK(writer.epoch() == 2);
    REQUIRE(writer.write(0, 1, 0x00, 0));

    // A new writer on the stream goes on from the same epoch.
    SidStreamWriter second(stream);
    CHECK(second.epoch() == 2);
    REQUIRE(second.begin(0, monoFormat(), images));
    CHECK(second.epoch() == 3);
    CHECK(writer.epoch() == 3);

    const std::vector<SidRecord> records = drainAll(stream);
    std::vector<std::pair<RecordKind, std::uint32_t>> seen;
    for (const SidRecord& record : records) {
        if (record.kind != RecordKind::Snapshot) {
            seen.emplace_back(record.kind, record.arg);
        }
    }
    const std::vector<std::pair<RecordKind, std::uint32_t>> expected = {
        {RecordKind::Write, 0}, {RecordKind::Begin, 1}, {RecordKind::Write, 1},
        {RecordKind::Sync, 1},  {RecordKind::Clock, 1}, {RecordKind::End, 1},
        {RecordKind::Stop, 1},  {RecordKind::Begin, 2}, {RecordKind::Write, 2},
        {RecordKind::Begin, 3},
    };
    CHECK(seen == expected);
    // End keeps its cycle; Stop has none.
    CHECK(records[1 + 26 + 1 + 26 + 1].cycle == 14);
    CHECK(records[1 + 26 + 1 + 26 + 2] == SidRecord{0, RecordKind::Stop, 0, 0, 0, 1});
}

TEST_CASE("the published clock is read whole, the newest one, with the epoch")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    CHECK(stream.latestClock() == SidClock{});

    writer.publishClock(false, 0, 1'000);
    CHECK(stream.latestClock() == SidClock{0, false, 0, 1'000});

    const RegisterImage image{};
    REQUIRE(writer.begin(0, monoFormat(), std::span(&image, 1)));
    // Not until the render thread publishes.
    CHECK(stream.latestClock().epoch == 0);
    writer.publishClock(true, 19'656, 2'000);
    writer.publishClock(true, 39'312, 3'000);
    CHECK(stream.latestClock() == SidClock{1, true, 39'312, 3'000});
    // Read again without a publish: the same one.
    CHECK(stream.latestClock() == SidClock{1, true, 39'312, 3'000});

    writer.publishClock(false, 0x2'0000'0000ULL, -5);
    CHECK(stream.latestClock() == SidClock{1, false, 0x2'0000'0000ULL, -5});
}

TEST_CASE("the service asks for a Begin through the generation")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    const RegisterImage image{};
    const std::span<const RegisterImage> images(&image, 1);
    CHECK(stream.generation() == 0);
    CHECK_FALSE(writer.beginOwed());

    stream.requestBegin();
    CHECK(stream.generation() == 1);
    CHECK(writer.beginOwed());
    // A Sync isn't what was asked for.
    REQUIRE(writer.sync(0, monoFormat(), images));
    CHECK(writer.beginOwed());
    REQUIRE(writer.begin(0, monoFormat(), images));
    CHECK_FALSE(writer.beginOwed());
    CHECK(stream.generation() == 1);

    // Two requests before the render thread looks need one Begin.
    stream.requestBegin();
    stream.requestBegin();
    CHECK(stream.generation() == 3);
    CHECK(writer.beginOwed());
    REQUIRE(writer.begin(0, monoFormat(), images));
    CHECK_FALSE(writer.beginOwed());

    // A Begin of the render thread's own answers a request too, and a new writer knows.
    stream.requestBegin();
    SidStreamWriter second(stream);
    CHECK(second.beginOwed());
    REQUIRE(second.begin(0, monoFormat(), images));
    CHECK_FALSE(writer.beginOwed());
}

TEST_CASE("the worker's reset requests are counted for the scheduler")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    CHECK(stream.resetRequests() == 0);
    stream.requestReset();
    stream.requestReset();
    CHECK(stream.resetRequests() == 2);
    // Nothing of it reaches the render side or the ring.
    CHECK_FALSE(writer.beginOwed());
    CHECK_FALSE(writer.syncOwed());
    CHECK(stream.generation() == 0);
    CHECK(stream.sizeApprox() == 0);
}

TEST_CASE("syncOwed can be cleared by an owner with nothing to sync")
{
    SidStream stream;
    SidStreamWriter writer(stream);
    fillWithWrites(writer);
    REQUIRE(writer.syncOwed());
    writer.clearSyncOwed();
    CHECK_FALSE(writer.syncOwed());

    // A Begin that fits settles a Sync too: it carries the whole state.
    CHECK_FALSE(writer.write(0, 0, 0x00, 0));
    REQUIRE(writer.syncOwed());
    const RegisterImage image{};
    REQUIRE(writer.begin(0, monoFormat(), std::span(&image, 1)));
    CHECK_FALSE(writer.syncOwed());
}

// A render thread that writes as fast as it can against a service thread that drains in
// bursts, so the ring overflows again and again. Whatever happens, the reader must see
// the writes in order, each either arrived or counted as lost, every marker whole, and
// clocks that are never torn. Run under TSan too (the tsan preset).
TEST_CASE("two threads: every write arrives in order or is counted as lost")
{
    constexpr std::uint64_t writeCount = 1'500'000;
    constexpr std::uint32_t clockEvery = 64;

    SidStream stream;
    std::atomic<bool> writerDone{false};
    std::uint64_t writerSyncs = 0;
    std::uint64_t writerRefused = 0;

    std::thread writerThread([&] {
        SidStreamWriter writer(stream);
        const std::array<RegisterImage, 3> images = {imageOf(0), imageOf(1), imageOf(2)};
        const StreamFormat format = tripleFormat();
        while (!writer.begin(0, format, images)) {
        }
        for (std::uint64_t cycle = 1; cycle <= writeCount; ++cycle) {
            if (!writer.write(static_cast<unsigned>(cycle % 3), cycle,
                              static_cast<std::uint8_t>(cycle % sidRegisterCount),
                              static_cast<std::uint8_t>(cycle))) {
                ++writerRefused;
            }
            if (cycle % clockEvery == 0) {
                // A torn clock would break the tie between the two fields.
                writer.publishClock(true, cycle, static_cast<std::int64_t>(cycle) * 3);
                if (writer.beginOwed()) {
                    writer.begin(cycle, format, images);
                } else if (writer.syncOwed() && writer.sync(cycle, format, images)) {
                    ++writerSyncs;
                }
            }
        }
        writer.publishClock(false, writeCount, static_cast<std::int64_t>(writeCount) * 3);
        writerDone.store(true, std::memory_order_release);
    });

    std::vector<SidRecord> backlog;
    backlog.reserve(streamCapacity * 2);
    std::array<SidRecord, 1024> chunk;
    std::uint64_t received = 0;
    std::uint64_t lastCycle = 0;
    std::uint64_t markers = 0;
    std::uint64_t badRecords = 0;
    std::uint64_t badClocks = 0;
    std::uint64_t requests = 0;
    std::uint32_t epoch = 0;
    SidClock lastClock;

    const auto consume = [&] {
        std::size_t at = 0;
        while (at < backlog.size()) {
            const SidRecord& record = backlog[at];
            if (record.kind == RecordKind::Write) {
                const bool matches =
                    record.cycle > lastCycle && record.cycle <= writeCount &&
                    record.chip == record.cycle % 3 &&
                    record.reg == record.cycle % sidRegisterCount &&
                    record.value == static_cast<std::uint8_t>(record.cycle) &&
                    record.arg >= epoch; // above it after a Begin that found no room
                badRecords += matches ? 0 : 1;
                lastCycle = record.cycle;
                ++received;
                ++at;
                continue;
            }
            const std::size_t count = markerRecordCount(record);
            if (count == 0) {
                ++badRecords; // only writes and markers are sent
                ++at;
                continue;
            }
            if (backlog.size() - at < count) {
                break; // the marker's tail comes with the next drain
            }
            Marker marker;
            if (!readMarker(std::span(backlog).subspan(at), marker) || marker.epoch < epoch ||
                marker.format.clockMilliHz != palMilliHz || marker.registers[2] != imageOf(2) ||
                marker.cycle < lastCycle) {
                ++badRecords;
            }
            epoch = marker.epoch;
            ++markers;
            at += count;
        }
        backlog.erase(backlog.begin(), backlog.begin() + static_cast<std::ptrdiff_t>(at));
    };

    for (std::uint64_t round = 1;; ++round) {
        // Read the flag first: a drain that then finds nothing has seen everything.
        const bool done = writerDone.load(std::memory_order_acquire);
        const std::size_t count = stream.drain(chunk);
        backlog.insert(backlog.end(), chunk.begin(),
                       chunk.begin() + static_cast<std::ptrdiff_t>(count));
        consume();
        const SidClock clock = stream.latestClock();
        if (clock.hostNs != static_cast<std::int64_t>(clock.cycle) * 3 ||
            clock.cycle < lastClock.cycle || clock.epoch < lastClock.epoch) {
            ++badClocks;
        }
        lastClock = clock;
        if (done && count == 0) {
            break;
        }
        // Now and then: a "unit reconnected", and a pause that lets the ring fill up.
        if (round % 32 == 0 && !done) {
            stream.requestBegin();
            stream.requestReset();
            ++requests;
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    }
    writerThread.join();

    CHECK(backlog.empty());
    CHECK(badRecords == 0);
    CHECK(badClocks == 0);
    CHECK(received + writerRefused == writeCount);
    // Lost records are the refused writes and whole markers that found no room.
    CHECK(stream.lostRecords() >= writerRefused);
    CHECK((stream.lostRecords() - writerRefused) % maxMarkerRecords == 0);
    CHECK(markers >= 1);
    CHECK(requests >= 1);
    CHECK(lastClock.epoch >= epoch);
    CHECK_FALSE(lastClock.running);
    CHECK(lastClock.cycle == writeCount);
    CHECK(stream.generation() == requests);
    CHECK(stream.resetRequests() == requests);
    MESSAGE("writes received ", received, ", refused ", writerRefused, ", markers ", markers,
            " (", writerSyncs, " Syncs), epoch ", epoch, ", requests ", requests);
}

} // namespace
} // namespace flipsid
