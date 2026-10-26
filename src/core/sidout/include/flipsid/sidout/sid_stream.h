// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The SID record stream (DESIGN §7.3, "Stream and markers"): how a tune's register writes
// get from the render thread to the SID-out service thread, with the markers that tell the
// scheduler where a tune starts, changes and ends, and the clock that says what is audible.
//
// - SidStream is the shared object: a ring of 16,384 records, the latest SidClock, and
//   three counters. It has the service thread's side as its own members.
// - SidStreamWriter is the render thread's side.
//
// Everything here is wait-free: atomics and plain copies, no allocation after the stream's
// constructor, no lock, I/O or logging.
//
//     SidStream stream;                       // owned by the app, outlives both sides
//
//     SidStreamWriter writer(stream);         // render thread
//     writer.begin(cycle, format, images);    // a tune starts: a new epoch
//     writer.write(chip, cycle, reg, value);  // from the write tee's sink
//     writer.clock(cycle);                    // after each rendered chunk
//     writer.publishClock(running, audibleCycle, hostNs);  // once a loop
//     if (writer.beginOwed()) { ... writer.begin(...); }
//     else if (writer.syncOwed()) { ... writer.sync(...); }
//
//     std::array<SidRecord, 512> records;     // service thread
//     const std::size_t count = stream.drain(records);
//     const SidClock clock = stream.latestClock();
//
// This header has no libsidplayfp type and doesn't know core/engines: the adapter from the
// tee's SidWriteSink (which stamps writes with the engine's own cycle) to write() belongs to
// core/player, which also knows the cycle at frame 0.

#pragma once

#include <flipsid/common/cache_line.h>
#include <flipsid/common/spsc_queue.h>
#include <flipsid/common/triple_buffer.h>
#include <flipsid/sidout/clock_adapter.h>
#include <flipsid/sidout/device_op.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace flipsid::sidout {

enum class RecordKind : std::uint8_t {
    Write,     // a register write of the tune
    Clock,     // the emulation has rendered up to `cycle`
    Begin,     // a new epoch starts; its snapshot follows
    Snapshot,  // one register of a Begin's or a Sync's snapshot
    Sync,      // the registers as they are now, in the running epoch; its snapshot follows
    End,       // the tune ends at `cycle`
    Stop       // the epoch is over
};

// One slot of the ring. Cycles are absolute within a session (stream cycle = the engine's
// cycle minus its cycle at frame 0), so a dropped record can't shift the timeline.
//
// What the small fields carry, by kind ("-" is zero):
//
//   kind      cycle           chip    reg       value   arg
//   Write     of the write    0-2     $00-$18   data    epoch
//   Clock     rendered up to  -       -         -       epoch
//   Begin     of the snapshot chips   models    -       epoch (the new one)
//   Sync      of the snapshot chips   models    -       epoch
//   Snapshot  as its marker's 0-2     $00-$18   data    the format's clockMilliHz; chip
//                                                       0's $01 and $02 the tune and
//                                                       subtune instead (#315)
//   End       the end         -       -         -       epoch
//   Stop      -               -       -         -       epoch
//
// A Begin or Sync is a marker: the record itself, then sidRegisterCount Snapshot records
// for each chip, chip 0 first and registers in order. "chips" is 1-3 and "models" has two
// bits a chip, chip 0 lowest. The writer puts a marker into the ring whole or not at all,
// so a reader never has to give up on one: when its tail isn't there yet, it is on its way.
// readMarker() undoes the packing.
//
// The epoch is in every record a reader acts on by itself; a Snapshot record means nothing
// away from its marker, which leaves its `arg` free for the fields of the format that
// don't fit the marker's own record.
struct SidRecord {
    std::uint64_t cycle = 0;
    RecordKind kind = RecordKind::Write;
    std::uint8_t chip = 0;
    std::uint8_t reg = 0;
    std::uint8_t value = 0;
    std::uint32_t arg = 0;
    bool operator==(const SidRecord&) const = default;
};
static_assert(sizeof(SidRecord) == 16);

// The model a tune asks of one of its chips, already resolved (never "auto"). Our own
// type: core/engines has a ChipModel, and this module doesn't see it.
enum class SidModel : std::uint8_t { Unknown, Mos6581, Mos8580 };

// What a marker says about the tune: enough to plan the sockets and set up the clock
// adapter.
struct StreamFormat {
    std::uint32_t clockMilliHz = 0;  // the C64's CPU clock: PAL is 985,248,611
    std::uint8_t chips = 0;          // 1-3
    std::array<SidModel, maxChips> models{};
    // Which tune it is (#315): tuneTag() of its HVSC MD5, and the subtune (1-based), so a
    // choice of SIDs made for it applies from its first note. 0 for a tune with no MD5.
    std::uint32_t tune = 0;
    std::uint32_t subtune = 0;
    bool operator==(const StreamFormat&) const = default;
};

// A tune's tag in the stream: FNV-1a of its MD5's 32 hex digits, never 0.
constexpr std::uint32_t tuneTag(std::string_view md5Hex) noexcept
{
    if (md5Hex.empty()) {
        return 0;
    }
    std::uint32_t hash = 2166136261u;
    for (const char c : md5Hex) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 16777619u;
    }
    return hash != 0 ? hash : 1;
}

// What the render thread publishes once a loop: where the audible sound is.
struct SidClock {
    std::uint32_t epoch = 0;  // 0: no Begin yet
    // False while the output is paused or held, and until the read position has passed
    // the segment's start by the device latency.
    bool running = false;
    std::uint64_t cycle = 0;   // the audible stream cycle
    std::int64_t hostNs = 0;   // the host's monotonic clock when `cycle` was taken
    bool operator==(const SidClock&) const = default;
};

// The write registers of one chip, $00-$18: a snapshot's unit.
using RegisterImage = std::array<std::uint8_t, sidRegisterCount>;

inline constexpr std::size_t streamCapacity = 16'384;
// Writes are refused while fewer slots than this are free, which keeps room for a marker.
inline constexpr std::size_t streamMarkerReserve = 128;
// The longest marker: its own record and three chips' snapshots.
inline constexpr std::size_t maxMarkerRecords = 1 + maxChips * sidRegisterCount;
static_assert(maxMarkerRecords <= streamMarkerReserve);

// A marker, unpacked.
struct Marker {
    RecordKind kind = RecordKind::Begin;  // Begin or Sync
    std::uint32_t epoch = 0;
    std::uint64_t cycle = 0;
    StreamFormat format;
    std::array<RegisterImage, maxChips> registers{};  // the first format.chips are set
    bool operator==(const Marker&) const = default;
};

// How many records the marker that starts with `head` takes, itself included. 0 when
// `head` isn't a well-formed Begin or Sync.
std::size_t markerRecordCount(const SidRecord& head) noexcept;

// Unpacks the marker at the front of `records`. False, with `out` untouched, when the
// front isn't a Begin or Sync, when fewer than markerRecordCount() records are there, or
// when its snapshot isn't what the writer makes.
bool readMarker(std::span<const SidRecord> records, Marker& out) noexcept;

FLIPSID_BEGIN_CACHE_ALIGNED

// The shared half. Three threads meet here, each with its own members:
//
// - the render thread, through a SidStreamWriter;
// - the service thread: drain(), latestClock(), requestBegin(), and it reads the counters;
// - the player's worker thread: requestReset() only.
//
// The counters only ever go up and wrap; a reader keeps the value it last acted on and
// compares. None of them is acknowledged through the stream.
class SidStream {
public:
    SidStream() = default;
    SidStream(const SidStream&) = delete;
    SidStream& operator=(const SidStream&) = delete;

    // Service thread. Moves up to out.size() records out of the ring, oldest first, and
    // returns how many.
    std::size_t drain(std::span<SidRecord> out) noexcept;

    // Service thread. The newest clock the render thread has published; all zero before
    // the first. Its epoch can be ahead of the records drained so far.
    SidClock latestClock() noexcept;

    // Service thread: asks the render thread for a Begin with a snapshot, because the
    // device now holds nothing of the tune (a unit connected again, an entry ticked).
    // The writer's beginOwed() turns true; any Begin that arrives after the call will do,
    // since each carries the whole state.
    void requestBegin() noexcept { generation_.fetch_add(1, std::memory_order_release); }
    // Any thread.
    std::uint32_t generation() const noexcept
    {
        return generation_.load(std::memory_order_acquire);
    }

    // Worker thread: a subtune is about to play from its start (load, stop, subtune
    // change, restart, the advance at a song end), so the chips should be reset while it
    // loads. The scheduler acts when resetRequests() differs from what it last saw.
    void requestReset() noexcept { resetRequests_.fetch_add(1, std::memory_order_release); }
    // Any thread.
    std::uint32_t resetRequests() const noexcept
    {
        return resetRequests_.load(std::memory_order_acquire);
    }

    // Any thread. Records the writer couldn't put into the ring: refused writes, and the
    // records of markers, Ends and Stops that found no room. Dropped Clock records aren't
    // counted: the next one says more.
    std::uint64_t lostRecords() const noexcept { return lost_.load(std::memory_order_relaxed); }

    // Any thread; a snapshot while the other side keeps going.
    std::size_t sizeApprox() const noexcept { return ring_.sizeApprox(); }

private:
    friend class SidStreamWriter;

    // The render thread's state lives here and not in the writer, so that the epoch
    // survives a writer: two epochs must never share a number.
    struct WriterState {
        std::size_t free = 0;  // slots known to be free; the reader may have freed more
        std::uint32_t epoch = 0;
        std::uint32_t seenGeneration = 0;
        bool beginOwed = false;
        bool syncOwed = false;
    };

    SpscQueue<SidRecord, streamCapacity> ring_;
    TripleBuffer<SidClock> clock_;
    alignas(cacheLineSize) std::atomic<std::uint32_t> generation_{0};     // service writes
    alignas(cacheLineSize) std::atomic<std::uint32_t> resetRequests_{0};  // worker writes
    alignas(cacheLineSize) std::atomic<std::uint64_t> lost_{0};           // render writes
    alignas(cacheLineSize) WriterState writer_;
};

FLIPSID_END_CACHE_ALIGNED

// The render thread's side of a stream. A handle: all its state is in the stream, so a new
// writer on the same stream carries on where the last one stopped. One at a time, and one
// thread at a time (the stream changes hands under park, like the audio ring).
//
// When the ring is full nothing blocks:
// - write() and clock() are refused while fewer than streamMarkerReserve slots are free;
// - a marker, an End or a Stop may use those slots, and is refused only when even they
//   don't hold it (a reader that stopped draining).
// A refused write or Sync leaves syncOwed() set, and a refused Begin leaves beginOwed()
// set: the render loop sends the owed marker when it next comes round, and its snapshot
// makes up for whatever was lost. A refused End or Stop is the caller's to send again; no
// snapshot stands in for those.
class SidStreamWriter {
public:
    explicit SidStreamWriter(SidStream& stream) noexcept : stream_(&stream) {}

    // A register write of the tune. False when it wasn't queued: no room (counted, and a
    // Sync is owed), or a chip or register out of range (dropped, nothing owed).
    bool write(unsigned chip, std::uint64_t cycle, std::uint8_t reg, std::uint8_t value) noexcept;

    // Starts a new epoch at `cycle` with the chips' registers as they are there:
    // `snapshots[i]` is chip i's, and chips without one count as all zero. The epoch
    // changes whether or not the marker fits, so that a lost Begin still shows in
    // SidClock; a marker that didn't fit stays owed. False, with nothing done, for a
    // format without 1-3 chips.
    bool begin(std::uint64_t cycle, const StreamFormat& format,
               std::span<const RegisterImage> snapshots) noexcept;
    // The same within the running epoch: after an engine switch, a lost record, a revoked
    // End.
    bool sync(std::uint64_t cycle, const StreamFormat& format,
              std::span<const RegisterImage> snapshots) noexcept;
    // The tune ends at `cycle`: records after it don't play. False when the ring had no
    // slot at all (counted).
    bool end(std::uint64_t cycle) noexcept;
    // The epoch is over. False as for end().
    bool stop() noexcept;
    // The emulation has rendered up to `cycle`. False when dropped, which costs nothing
    // but lead: the next one covers it.
    bool clock(std::uint64_t cycle) noexcept;

    // Publishes the audible position with the running epoch. `hostNs` is the caller's
    // reading of the monotonic clock for `cycle`.
    void publishClock(bool running, std::uint64_t cycle, std::int64_t hostNs) noexcept;

    // 0 before the first begin().
    std::uint32_t epoch() const noexcept { return stream_->writer_.epoch; }

    // A Begin is wanted: the service asked for one (SidStream::requestBegin()), or the
    // last one didn't fit. A begin() that fits clears it.
    bool beginOwed() const noexcept;
    // A Sync is wanted: something of this epoch was lost. A sync() or a begin() that fits
    // clears it; clearSyncOwed() is for an owner that has nothing to sync (no session).
    bool syncOwed() const noexcept { return stream_->writer_.syncOwed; }
    void clearSyncOwed() noexcept { stream_->writer_.syncOwed = false; }

    // The stream's lostRecords().
    std::uint64_t lostRecords() const noexcept { return stream_->lostRecords(); }

private:
    bool reserve(std::size_t count, std::size_t keepFree) noexcept;
    void push(const SidRecord& record) noexcept;
    void countLost(std::size_t count) noexcept;
    bool marker(RecordKind kind, std::uint64_t cycle, const StreamFormat& format,
                std::span<const RegisterImage> snapshots) noexcept;

    SidStream* stream_;
};

} // namespace flipsid::sidout
