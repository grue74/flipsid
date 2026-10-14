// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/sidout/clock_adapter.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace flipsid::sidout {

namespace {

// A voice's registers, from its base ($00, $07, $0E).
constexpr std::uint8_t voiceStride = 7;
constexpr std::uint8_t regFreqLo = 0;
constexpr std::uint8_t regFreqHi = 1;

// The ratio's numerator stays under 2^36 (2 MHz in millihertz, times 18), so a step of
// this many C64 cycles can be multiplied by it in 64 bits. Longer stretches go in pieces.
constexpr std::uint64_t maxStepCycles = std::uint64_t{1} << 27;

// "No write yet": the first write of a timeline needn't wait for a gap.
constexpr std::uint64_t longAgo = std::uint64_t{1} << 62;

} // namespace

ClockAdapter::ClockAdapter() noexcept
{
    configure(C64Clock::Pal, defaultDeviceHz, PitchMode::Corrected);
}

bool ClockAdapter::configure(C64Clock clock, double deviceHz, PitchMode pitch) noexcept
{
    if (!(deviceHz >= minDeviceHz && deviceHz <= maxDeviceHz)) {
        return false;
    }
    clock_ = clock;
    pitch_ = pitch;
    deviceMilliHz_ = static_cast<std::uint64_t>(std::llround(deviceHz * 1000.0));
    // deviceHz / clockHz, with both in millihertz over the clock's own denominator.
    const ClockRational c64 = c64ClockHz(clock);
    ratioNum_ = deviceMilliHz_ * c64.denominator;
    ratioDen_ = c64.numerator * 1000;
    start(0);
    return true;
}

void ClockAdapter::start(std::int64_t c64Cycle) noexcept
{
    lastCycle_ = c64Cycle;
    remainder_ = 0;
    ideal_ = 0;
    emitted_ = 0;
    sinceWrite_ = longAgo;
    behind_ = 0;
    worstBehind_ = 0;
    for (auto& chip : tuneFrequency_) {
        chip.fill(0);
    }
    for (auto& chip : chipFrequency_) {
        chip.fill(0);
    }
}

std::uint16_t ClockAdapter::scaleFrequency(std::uint16_t fn) const noexcept
{
    if (pitch_ == PitchMode::Raw) {
        return fn;
    }
    // fn x clockHz / deviceHz, rounded to nearest: the inverse of the delay ratio.
    const std::uint64_t scaled = (2 * fn * ratioDen_ + ratioNum_) / (2 * ratioNum_);
    return static_cast<std::uint16_t>(std::min<std::uint64_t>(scaled, 0xFFFF));
}

void ClockAdapter::advanceTo(std::int64_t c64Cycle) noexcept
{
    if (c64Cycle < lastCycle_) {
        ++behind_;
        worstBehind_ = std::max(worstBehind_, lastCycle_ - c64Cycle);
        return;
    }
    auto delta = static_cast<std::uint64_t>(c64Cycle - lastCycle_);
    lastCycle_ = c64Cycle;
    while (delta != 0) {
        const std::uint64_t step = std::min(delta, maxStepCycles);
        const std::uint64_t scaled = step * ratioNum_ + remainder_;
        ideal_ += scaled / ratioDen_;
        remainder_ = scaled % ratioDen_;
        delta -= step;
    }
}

// The next write, at the ideal time reached: after whatever is missing up to there, and
// never closer than the gap to the write before. What the gap adds leaves emitted_ ahead
// of ideal_, and the delays that follow come out that much shorter: the repayment.
DeviceOp ClockAdapter::emit(std::uint8_t socket, std::uint8_t reg, std::uint8_t value) noexcept
{
    std::uint64_t delay = ideal_ > emitted_ ? ideal_ - emitted_ : 0;
    if (sinceWrite_ < minWriteGap) {
        delay = std::max<std::uint64_t>(delay, minWriteGap - sinceWrite_);
    }
    // A HardSID takes a delay under the gap for the gap: its driver would round it up and
    // keep a debt of its own. Rounded here, there is one account.
    if (delay != 0 && delay < minWriteGap) {
        delay = minWriteGap;
    }
    // An op holds 32 bits; what is cut off is still missing, so the next op gets it.
    delay = std::min<std::uint64_t>(delay, std::numeric_limits<std::uint32_t>::max());
    emitted_ += delay;
    sinceWrite_ = 0;
    return writeOp(static_cast<std::uint32_t>(delay), socket, reg, value);
}

std::size_t ClockAdapter::write(std::int64_t c64Cycle, unsigned chip, std::uint8_t socket,
                                std::uint8_t reg, std::uint8_t value,
                                std::span<DeviceOp, maxOpsPerWrite> out) noexcept
{
    if (chip >= maxChips || reg > lastWriteRegister) {
        return 0;
    }
    advanceTo(c64Cycle);

    const unsigned voice = reg / voiceStride;
    const std::uint8_t voiceReg = static_cast<std::uint8_t>(reg % voiceStride);
    const bool frequency = voice < voicesPerChip && (voiceReg == regFreqLo || voiceReg == regFreqHi);
    if (!frequency || pitch_ == PitchMode::Raw) {
        out[0] = emit(socket, reg, value);
        return 1;
    }

    std::uint16_t& tune = tuneFrequency_[chip][voice];
    std::uint16_t& held = chipFrequency_[chip][voice];
    tune = voiceReg == regFreqLo ? static_cast<std::uint16_t>((tune & 0xFF00) | value)
                                 : static_cast<std::uint16_t>((tune & 0x00FF) | (value << 8));
    const std::uint16_t scaled = scaleFrequency(tune);
    const auto high = static_cast<std::uint8_t>(scaled >> 8);
    const auto low = static_cast<std::uint8_t>(scaled & 0xFF);
    const auto base = static_cast<std::uint8_t>(voice * voiceStride);
    // The register the tune wrote always goes out, so the chip gets a write where the tune
    // made one; the other byte only when scaling changed it. High first, the write gap apart
    // (DESIGN §7.3); the pitch between the two is wrong for that long.
    const bool sendHigh = voiceReg == regFreqHi || high != (held >> 8);
    const bool sendLow = voiceReg == regFreqLo || low != (held & 0xFF);
    held = scaled;
    std::size_t count = 0;
    if (sendHigh) {
        out[count++] = emit(socket, static_cast<std::uint8_t>(base + regFreqHi), high);
    }
    if (sendLow) {
        out[count++] = emit(socket, static_cast<std::uint8_t>(base + regFreqLo), low);
    }
    return count;
}

bool ClockAdapter::fill(std::int64_t c64Cycle, DeviceOp& out) noexcept
{
    advanceTo(c64Cycle);
    if (ideal_ < emitted_ + minWriteGap) {
        return false;
    }
    const std::uint64_t delay =
        std::min<std::uint64_t>(ideal_ - emitted_, std::numeric_limits<std::uint32_t>::max());
    emitted_ += delay;
    sinceWrite_ = std::min(sinceWrite_ + delay, longAgo);
    out = delayOp(static_cast<std::uint32_t>(delay));
    return true;
}

} // namespace flipsid::sidout
