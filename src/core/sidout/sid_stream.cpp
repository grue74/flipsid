// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/sidout/sid_stream.h>

namespace flipsid::sidout {

namespace {

// The Snapshot records of chip 0 whose arg is the tune's tag and its subtune.
constexpr unsigned tuneRegister = 1;
constexpr unsigned subtuneRegister = 2;

constexpr unsigned modelBits = 2;
constexpr std::uint8_t modelMask = (1U << modelBits) - 1;

std::uint8_t packModels(const StreamFormat& format) noexcept
{
    unsigned packed = 0;
    for (unsigned chip = 0; chip < format.chips; ++chip) {
        packed |= (static_cast<unsigned>(format.models[chip]) & modelMask) << (chip * modelBits);
    }
    return static_cast<std::uint8_t>(packed);
}

bool validChips(unsigned chips) noexcept
{
    return chips >= 1 && chips <= maxChips;
}

// A write goes in while at least streamMarkerReserve slots are free, itself included.
constexpr std::size_t writeHeadroom = streamMarkerReserve - 1;
static_assert(maxMarkerRecords <= writeHeadroom);

bool isMarkerHead(const SidRecord& record) noexcept
{
    return (record.kind == RecordKind::Begin || record.kind == RecordKind::Sync) &&
           validChips(record.chip);
}

} // namespace

std::size_t markerRecordCount(const SidRecord& head) noexcept
{
    return isMarkerHead(head) ? 1 + head.chip * std::size_t{sidRegisterCount} : 0;
}

bool readMarker(std::span<const SidRecord> records, Marker& out) noexcept
{
    if (records.empty()) {
        return false;
    }
    const SidRecord& head = records.front();
    const std::size_t count = markerRecordCount(head);
    if (count == 0 || records.size() < count) {
        return false;
    }

    Marker marker;
    marker.kind = head.kind;
    marker.epoch = head.arg;
    marker.cycle = head.cycle;
    marker.format.chips = head.chip;
    // The clock is in every Snapshot record but chip 0's $01 and $02, which carry the
    // tune and its subtune.
    marker.format.clockMilliHz = records[1].arg;
    marker.format.tune = records[1 + tuneRegister].arg;
    marker.format.subtune = records[1 + subtuneRegister].arg;
    for (unsigned chip = 0; chip < head.chip; ++chip) {
        const unsigned model = (head.reg >> (chip * modelBits)) & modelMask;
        if (model > static_cast<unsigned>(SidModel::Mos8580)) {
            return false;
        }
        marker.format.models[chip] = static_cast<SidModel>(model);
        for (unsigned reg = 0; reg < sidRegisterCount; ++reg) {
            const SidRecord& record = records[1 + chip * sidRegisterCount + reg];
            const bool tagged = chip == 0 && (reg == tuneRegister || reg == subtuneRegister);
            if (record.kind != RecordKind::Snapshot || record.chip != chip || record.reg != reg ||
                (!tagged && record.arg != marker.format.clockMilliHz)) {
                return false;
            }
            marker.registers[chip][reg] = record.value;
        }
    }
    out = marker;
    return true;
}

std::size_t SidStream::drain(std::span<SidRecord> out) noexcept
{
    std::size_t count = 0;
    while (count < out.size() && ring_.tryPop(out[count])) {
        ++count;
    }
    return count;
}

SidClock SidStream::latestClock() noexcept
{
    clock_.update();
    return clock_.read();
}

// Whether `count` records fit with `keepFree` slots left over. The count of free slots
// is kept on this side and only read from the ring (the reader's cache line) when it
// says no: the reader can only have freed more.
bool SidStreamWriter::reserve(std::size_t count, std::size_t keepFree) noexcept
{
    SidStream::WriterState& state = stream_->writer_;
    if (state.free < count + keepFree) {
        state.free = streamCapacity - stream_->ring_.sizeApprox();
    }
    return state.free >= count + keepFree;
}

void SidStreamWriter::push(const SidRecord& record) noexcept
{
    // reserve() has made sure of the room, so this can't fail; were it to, the record is
    // lost like any other.
    if (stream_->ring_.tryPush(record)) {
        --stream_->writer_.free;
    } else {
        stream_->writer_.free = 0;
        countLost(1);
        stream_->writer_.syncOwed = true;
    }
}

void SidStreamWriter::countLost(std::size_t count) noexcept
{
    // The only writer of lost_, so a load and a store do: no locked instruction.
    stream_->lost_.store(stream_->lost_.load(std::memory_order_relaxed) + count,
                         std::memory_order_relaxed);
}

bool SidStreamWriter::write(unsigned chip, std::uint64_t cycle, std::uint8_t reg,
                            std::uint8_t value) noexcept
{
    if (chip >= maxChips || reg > lastWriteRegister) {
        return false;
    }
    if (!reserve(1, writeHeadroom)) {
        countLost(1);
        stream_->writer_.syncOwed = true;
        return false;
    }
    push(SidRecord{cycle, RecordKind::Write, static_cast<std::uint8_t>(chip), reg, value,
                   stream_->writer_.epoch});
    return true;
}

bool SidStreamWriter::marker(RecordKind kind, std::uint64_t cycle, const StreamFormat& format,
                             std::span<const RegisterImage> snapshots) noexcept
{
    const std::size_t count = 1 + format.chips * std::size_t{sidRegisterCount};
    if (!reserve(count, 0)) {
        countLost(count);
        return false;
    }
    push(SidRecord{cycle, kind, format.chips, packModels(format), 0, stream_->writer_.epoch});
    for (unsigned chip = 0; chip < format.chips; ++chip) {
        for (unsigned reg = 0; reg < sidRegisterCount; ++reg) {
            const std::uint8_t value = chip < snapshots.size() ? snapshots[chip][reg] : 0;
            const std::uint32_t arg = chip != 0               ? format.clockMilliHz
                                      : reg == tuneRegister    ? format.tune
                                      : reg == subtuneRegister ? format.subtune
                                                               : format.clockMilliHz;
            push(SidRecord{cycle, RecordKind::Snapshot, static_cast<std::uint8_t>(chip),
                           static_cast<std::uint8_t>(reg), value, arg});
        }
    }
    return true;
}

bool SidStreamWriter::begin(std::uint64_t cycle, const StreamFormat& format,
                            std::span<const RegisterImage> snapshots) noexcept
{
    if (!validChips(format.chips)) {
        return false;
    }
    SidStream::WriterState& state = stream_->writer_;
    // Read before the marker goes in: a request made after this load gets its own Begin.
    const std::uint32_t generation = stream_->generation();
    ++state.epoch;
    if (!marker(RecordKind::Begin, cycle, format, snapshots)) {
        state.beginOwed = true;
        return false;
    }
    state.seenGeneration = generation;
    state.beginOwed = false;
    state.syncOwed = false;
    return true;
}

bool SidStreamWriter::sync(std::uint64_t cycle, const StreamFormat& format,
                           std::span<const RegisterImage> snapshots) noexcept
{
    if (!validChips(format.chips)) {
        return false;
    }
    if (!marker(RecordKind::Sync, cycle, format, snapshots)) {
        stream_->writer_.syncOwed = true;
        return false;
    }
    stream_->writer_.syncOwed = false;
    return true;
}

bool SidStreamWriter::end(std::uint64_t cycle) noexcept
{
    if (!reserve(1, 0)) {
        countLost(1);
        return false;
    }
    push(SidRecord{cycle, RecordKind::End, 0, 0, 0, stream_->writer_.epoch});
    return true;
}

bool SidStreamWriter::stop() noexcept
{
    if (!reserve(1, 0)) {
        countLost(1);
        return false;
    }
    push(SidRecord{0, RecordKind::Stop, 0, 0, 0, stream_->writer_.epoch});
    return true;
}

bool SidStreamWriter::clock(std::uint64_t cycle) noexcept
{
    if (!reserve(1, writeHeadroom)) {
        return false;
    }
    push(SidRecord{cycle, RecordKind::Clock, 0, 0, 0, stream_->writer_.epoch});
    return true;
}

void SidStreamWriter::publishClock(bool running, std::uint64_t cycle, std::int64_t hostNs) noexcept
{
    stream_->clock_.publish(SidClock{stream_->writer_.epoch, running, cycle, hostNs});
}

bool SidStreamWriter::beginOwed() const noexcept
{
    return stream_->writer_.beginOwed ||
           stream_->generation() != stream_->writer_.seenGeneration;
}

} // namespace flipsid::sidout
