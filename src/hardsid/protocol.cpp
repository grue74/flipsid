// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/hardsid/protocol.h>

#include <algorithm>
#include <cassert>

namespace flipsid::hardsid {

namespace {

// The largest EF word: 0xFF00 cycles. Taking these off a delay above one pair always
// leaves 256 or more, so the remainder never needs the floor.
constexpr std::uint64_t maxHighDelay = 0xFF00;

// What a delay word waits, in cycles; 0 for a write.
constexpr std::uint64_t delayCycles(std::uint8_t data, std::uint8_t command) noexcept
{
    if (command == commandDelayLow) {
        return data;
    }
    if (command == commandDelayHigh) {
        return static_cast<std::uint64_t>(data) << 8;
    }
    return 0;
}

// How many more words a delay word can become, each of 4 cycles or more.
constexpr std::size_t splitRoom(std::uint8_t data, std::uint8_t command) noexcept
{
    const std::uint64_t cycles = delayCycles(data, command);
    return cycles < 2 * minDelay ? 0 : static_cast<std::size_t>(cycles / minDelay) - 1;
}

constexpr std::uint16_t le16(std::span<const std::uint8_t> bytes, std::size_t at) noexcept
{
    return static_cast<std::uint16_t>(bytes[at] | (bytes[at + 1] << 8));
}

} // namespace

PackageEncoder::PackageEncoder(PackageShape shape, Model model) noexcept
    : shape_(shape), nextShape_(shape), model_(model)
{
}

void PackageEncoder::setShape(PackageShape shape) noexcept
{
    nextShape_ = shape;
    if (words_ == 0) {
        shape_ = shape;
    }
}

std::size_t PackageEncoder::capacity() const noexcept
{
    // Shape A stops at 254 words (DESIGN §7.3): room for the FF FF, and one zero word.
    return shape_ == PackageShape::A ? shapeAMaxWords : wordsPerPackage;
}

void PackageEncoder::put(std::uint8_t data, std::uint8_t command) noexcept
{
    assert(words_ < wordsPerPackage);
    buffer_[2 * words_] = data;
    buffer_[2 * words_ + 1] = command;
    ++words_;
}

// Emits the held delay into the open package as far as it fits. True when all of it went.
bool PackageEncoder::emitCarry() noexcept
{
    while (carry_ > 0) {
        const std::size_t room = capacity() - words_;
        if (room == 0) {
            return false;
        }
        if (carry_ > maxPairDelay) {
            put(0xFF, commandDelayHigh);
            cycles_ += maxHighDelay;
            carry_ -= maxHighDelay;
            continue;
        }
        const auto high = static_cast<std::uint8_t>(carry_ >> 8);
        const auto low = static_cast<std::uint8_t>(carry_ & 0xFF);
        if (high != 0 && low != 0 && room < 2) {
            // A pair would straddle. One EE word here instead, sized so that the rest
            // is still 4 cycles or more; it is encoded afresh in the next package.
            const auto part = static_cast<std::uint8_t>(std::min<std::uint64_t>(0xFF, carry_ - minDelay));
            put(part, commandDelayLow);
            cycles_ += part;
            carry_ -= part;
            continue;
        }
        if (high != 0) {
            put(high, commandDelayHigh);
            cycles_ += static_cast<std::uint64_t>(high) << 8;
        }
        if (low != 0) {
            // The floor: 1-3 cycles go out as 4, and the difference is owed.
            const std::uint8_t sent = std::max<std::uint8_t>(low, minDelay);
            put(sent, commandDelayLow);
            cycles_ += sent;
            debt_ += static_cast<std::uint64_t>(sent - low);
        }
        carry_ = 0;
    }
    return true;
}

// Moves what is held (the rest of a delay, then the write it belongs to) into the open
// package, and marks the package full when something stays behind.
void PackageEncoder::advance() noexcept
{
    if (!emitCarry()) {
        full_ = true;
        return;
    }
    if (hasHeldWrite_) {
        if (words_ == capacity()) {
            full_ = true;
            return;
        }
        put(heldData_, heldCommand_);
        ++writes_;
        hasHeldWrite_ = false;
    }
}

bool PackageEncoder::add(const sidout::DeviceOp& op) noexcept
{
    if (full_) {
        return false;
    }
    std::uint64_t delay = op.delay;
    const std::uint64_t floor = op.write ? minWriteDelay : minDelay;
    if (delay != 0 && delay < floor) {
        // The unit would take the floor's time for it; sent as that, it is on the books.
        // (1-3 cycles with no write get their floor in emitCarry().)
        if (op.write) {
            debt_ += floor - delay;
            delay = floor;
        }
    } else if (debt_ > 0 && delay > floor) {
        // Repay from what this delay has above the floor.
        const std::uint64_t paid = std::min<std::uint64_t>(debt_, delay - floor);
        delay -= paid;
        debt_ -= paid;
    }
    carry_ = delay;
    if (op.write) {
        if (op.control ? model_ != Model::FourU
                       : sidout::isValid(op) && op.socket < socketCount(model_)) {
            hasHeldWrite_ = true;
            heldData_ = op.value;
            heldCommand_ = op.control ? op.reg : writeCommand(model_, op.socket, op.reg);
        } else {
            ++rejected_;
        }
    }
    advance();
    return true;
}

std::size_t PackageEncoder::add(std::span<const sidout::DeviceOp> ops) noexcept
{
    std::size_t taken = 0;
    while (taken < ops.size() && add(ops[taken])) {
        ++taken;
    }
    return taken;
}

// Shape B, and the vendor's shape at 255 words: brings a part-filled package to 256 words
// without changing what it does. The
// delay words are split from the last one backwards, so the package's front, and with it
// a throwaway first delay, stays as it was written; the usual case is a trailing filler
// delay that takes all of it.
void PackageEncoder::fillToCapacity() noexcept
{
    std::size_t need = wordsPerPackage - words_;
    // Backwards: every delay word after `first` gives all its room, `first` gives the rest.
    std::size_t first = words_;
    std::size_t firstExtra = 0;
    for (std::size_t i = words_; need > 0 && i-- > 0;) {
        const std::size_t room = splitRoom(buffer_[2 * i], buffer_[2 * i + 1]);
        if (room == 0) {
            continue;
        }
        firstExtra = std::min(need, room);
        need -= firstExtra;
        first = i;
    }

    const Package old = buffer_;
    const std::size_t oldWords = words_;
    words_ = first;
    for (std::size_t i = first; i < oldWords; ++i) {
        const std::uint8_t data = old[2 * i];
        const std::uint8_t command = old[2 * i + 1];
        const std::size_t extra = i == first ? firstExtra : splitRoom(data, command);
        if (extra == 0) {
            put(data, command);
            continue;
        }
        // One word's delay as extra + 1 words: the largest word that leaves 4 cycles for
        // each one after it, every time. For a single word's value (4-255, or a multiple
        // of 256) that comes out exact for any count from 2 up.
        std::uint64_t rest = delayCycles(data, command);
        for (std::size_t after = extra + 1; after-- > 0;) {
            const std::uint64_t budget = rest - minDelay * after;
            if (budget >= 256) {
                const auto high = static_cast<std::uint8_t>(std::min<std::uint64_t>(budget >> 8, 0xFF));
                put(high, commandDelayHigh);
                rest -= static_cast<std::uint64_t>(high) << 8;
            } else {
                put(static_cast<std::uint8_t>(budget), commandDelayLow);
                rest -= budget;
            }
        }
        assert(rest == 0);
    }

    // Too little delay in the package to split: 4-cycle words on credit, after everything
    // else, repaid from the next packages' delays like any padding.
    for (; need > 0; --need) {
        put(static_cast<std::uint8_t>(minDelay), commandDelayLow);
        cycles_ += minDelay;
        debt_ += minDelay;
    }
    assert(words_ == wordsPerPackage);
}

std::optional<PackageInfo> PackageEncoder::take(Package& out) noexcept
{
    if (words_ == 0) {
        return std::nullopt;
    }
    if (shape_ == PackageShape::B || words_ == wordsPerPackage - 1) {
        // 255 words happen in the vendor's shape only (A stops at 254): the marker would
        // be the package's last word with nothing after it, and whether FF FF swallows the
        // word that follows, across packages too, is unverified. One more delay word
        // instead, as shape B does, and no marker.
        if (words_ < wordsPerPackage) {
            fillToCapacity();
        }
    } else if (words_ < wordsPerPackage) {
        // The rest of the buffer is zero since the package was opened.
        buffer_[2 * words_] = 0xFF;
        buffer_[2 * words_ + 1] = commandEnd;
    }
    out = buffer_;
    const PackageInfo info{static_cast<std::uint16_t>(words_), writes_, cycles_};

    buffer_.fill(0);
    words_ = 0;
    writes_ = 0;
    cycles_ = 0;
    full_ = false;
    shape_ = nextShape_;
    advance();
    return info;
}

void PackageEncoder::reset() noexcept
{
    buffer_.fill(0);
    words_ = 0;
    writes_ = 0;
    cycles_ = 0;
    carry_ = 0;
    debt_ = 0;
    hasHeldWrite_ = false;
    full_ = false;
    shape_ = nextShape_;
}

Package modeBlock() noexcept
{
    Package block{};
    block[0] = 0xFF;
    block[1] = commandEnd;
    block[2] = 0x01;
    block[3] = 0x00;
    return block;
}

Package abortBlock() noexcept
{
    Package block{};
    block[0] = 0xFF;
    block[1] = commandEnd;
    block[2] = 0xFF;
    block[3] = 0xFF;
    return block;
}

std::uint16_t Status::word(std::size_t offset) const noexcept
{
    return offset < raw.size() - 1 ? le16(raw, offset) : 0;
}

std::optional<Status> parseStatus(std::span<const std::uint8_t> bytes) noexcept
{
    if (bytes.size() != statusSize) {
        return std::nullopt;
    }
    Status status;
    std::copy(bytes.begin(), bytes.end(), status.raw.begin());
    status.pkgCount = le16(bytes, statusOffsetPkgCount);
    status.playCursor = le16(bytes, statusOffsetPlayCursor);
    status.circBuffCursor = le16(bytes, statusOffsetCircBuffCursor);
    status.sysMode = le16(bytes, statusOffsetSysMode);
    return status;
}

// --- The UPlay's and the Uno's control words ---------------------------------------------
//
// The reference's sequences, word for word. Its first "wait 4" is no real wait but an
// opening delay word, as our prime's throwaway one is.

namespace {

using sidout::controlOp;
using sidout::delayOp;

constexpr std::uint8_t powerWord(bool off, bool resetReleased, bool muted) noexcept
{
    return static_cast<std::uint8_t>((off ? powerOffBit : 0) | (resetReleased ? resetReleasedBit : 0)
                                     | (muted ? muteBit : 0));
}

// 5 V on with the reset held, then the reset let go and the output unmuted, and the
// reference's "security" wait of 10 cycles.
std::size_t appendPowerOn(std::span<sidout::DeviceOp, maxControlOps> out, std::size_t count,
                          std::uint32_t lead) noexcept
{
    out[count++] = controlOp(lead, commandPower, powerWord(false, false, true));
    out[count++] = controlOp(powerSettleCycles, commandPower, powerWord(false, true, false));
    out[count++] = delayOp(10);
    return count;
}

} // namespace

std::size_t powerOnOps(std::span<sidout::DeviceOp, maxControlOps> out) noexcept
{
    out[0] = delayOp(minDelay);
    return appendPowerOn(out, 1, powerLeadCycles);
}

std::size_t powerOffOps(std::span<sidout::DeviceOp, maxControlOps> out) noexcept
{
    out[0] = controlOp(powerLeadCycles, commandPower, powerWord(false, true, true));
    out[1] = controlOp(powerSettleCycles, commandPower, powerWord(true, true, true));
    return 2;
}

std::size_t relayOps(std::uint8_t socket, std::span<sidout::DeviceOp, maxControlOps> out) noexcept
{
    if (socket > 1) {
        return 0;
    }
    std::size_t count = 0;
    out[count++] = delayOp(minDelay);
    out[count++] = controlOp(0, commandPower, powerWord(false, true, true));
    out[count++] = controlOp(powerSettleCycles, commandPower, powerWord(true, true, true));
    out[count++] = controlOp(relaySettleCycles, socket == 0 ? commandRelaySid1 : commandRelaySid2, 0);
    out[count++] = controlOp(relaySettleCycles, commandRelayRelease, 0);
    count = appendPowerOn(out, count, relaySettleCycles);
    // What is left of the interval, so that a second switch can't follow sooner.
    const std::uint64_t used = sidout::totalDelay(std::span<const sidout::DeviceOp>(out.data(), count));
    out[count++] = delayOp(static_cast<std::uint32_t>(relayIntervalCycles - used));
    return count;
}

} // namespace flipsid::hardsid
