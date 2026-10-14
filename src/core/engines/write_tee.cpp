// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The write tee (DESIGN §7.3): WriteTeeBuilder wraps another sidbuilder, and each of its
// chips, a WriteTeeEmu, stands in front of one chip of that builder. libsidplayfp talks to
// the tee's chips only; they pass everything on, so the emulation runs exactly as it would
// without the tee, and they report the register writes on the way.

#include <flipsid/engines/sid_write_sink.h>

#include <sidplayfp/SidConfig.h>
#include <sidplayfp/sidbuilder.h>

#include <EventScheduler.h>
#include <sidemu.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <span>
#include <utility>

namespace flipsid {
namespace {

using libsidplayfp::sidemu;

constexpr std::uint8_t volumeRegister = 0x18;

// c64sid::reset(volume) is protected, and a WriteTeeEmu may call it on itself only, not on
// the chip it wraps. The public reset() would do while libsidplayfp passes nothing but its
// own volume, 15, but it would hide any other. A class derived from c64sid may name the
// member through itself, and the pointer to it is a pointer to c64sid's member, so the call
// is virtual. In a member function rather than through a using-declaration: MSVC 19.44
// can't pick the overload from a using-declared name (C2440).
struct ResetAccess : libsidplayfp::c64sid {
    static void call(libsidplayfp::c64sid& chip, std::uint8_t volume)
    {
        void (libsidplayfp::c64sid::*member)(std::uint8_t) = &ResetAccess::reset;
        (chip.*member)(volume);
    }
};

void resetChip(sidemu& chip, std::uint8_t volume)
{
    ResetAccess::call(chip, volume);
}

class WriteTeeEmu;

class WriteTeeBuilder final : public sidbuilder
{
public:
    // name() is the wrapped builder's: sidbuilder keeps the pointer, and inner lives as
    // long as this.
    WriteTeeBuilder(std::unique_ptr<sidbuilder> inner, SidWriteSink& sink)
        : sidbuilder(inner->name()), m_inner(std::move(inner)), m_sink(sink)
    {
    }

    ~WriteTeeBuilder() override
    {
        // sidbuilder's destructor doesn't delete the chips; every 3.x builder does it here.
        // Each one hands its chip back to m_inner, which is still alive: members go after
        // this body.
        remove();
    }

    WriteTeeBuilder(const WriteTeeBuilder&) = delete;
    WriteTeeBuilder& operator=(const WriteTeeBuilder&) = delete;

    sidbuilder& inner() const noexcept { return *m_inner; }
    SidWriteSink& sink() const noexcept { return m_sink; }

    // Relaxed: the flag stands alone. What the sink's owner does around switching it (a
    // snapshot, a marker) happens on the engine's thread.
    bool live() const noexcept { return m_live.load(std::memory_order_relaxed); }
    void setLive(bool live) noexcept { m_live.store(live, std::memory_order_relaxed); }

    bool healthy() const noexcept;
    std::int64_t cycle() const noexcept;
    bool shadow(unsigned chip, std::span<std::uint8_t, sidWriteRegisters> out) const noexcept;

protected:
    sidemu* create() override;
    const char* getCredits() const override { return m_inner->credits(); }

private:
    std::unique_ptr<sidbuilder> m_inner;
    SidWriteSink& m_sink;
    std::atomic<bool> m_live{false};
};

// One chip of the tee, in front of one chip of the wrapped builder.
//
// clock(), read() and write() run on the render path: they don't allocate, lock or throw.
class WriteTeeEmu final : public sidemu
{
public:
    WriteTeeEmu(WriteTeeBuilder& tee, unsigned chip) : sidemu(&tee), m_tee(tee), m_chip(chip) {}

    ~WriteTeeEmu() override
    {
        // sidbuilder::remove() deletes chips without unlocking them.
        releaseInner();
    }

    WriteTeeEmu(const WriteTeeEmu&) = delete;
    WriteTeeEmu& operator=(const WriteTeeEmu&) = delete;

    unsigned chip() const noexcept { return m_chip; }
    bool hasInner() const noexcept { return m_inner != nullptr; }
    // The scheduler is set while the chip is locked, which is as long as a tune is loaded.
    std::int64_t cycle() const noexcept
    {
        return eventScheduler != nullptr
                   ? eventScheduler->getTime(libsidplayfp::EVENT_CLOCK_PHI1)
                   : -1;
    }
    const std::array<std::uint8_t, sidWriteRegisters>& shadow() const noexcept { return m_shadow; }

    // c64sid
    std::uint8_t read(uint_least8_t addr) override
    {
        if (m_inner == nullptr) {
            return 0;
        }
        // The wrapped chip's registers, so OSC3 and ENV3 come from the emulation.
        m_inner->bufferpos(m_bufferpos);
        const std::uint8_t value = m_inner->peek(addr);
        m_bufferpos = m_inner->bufferpos();
        return value;
    }

    // sidemu::writeReg() has already applied the voice mutes and the filter switch to
    // data: they're set on this chip, never on the wrapped one, whose own writeReg() so
    // finds nothing to mask.
    void write(uint_least8_t addr, std::uint8_t data) override
    {
        if (addr < sidWriteRegisters) {
            m_shadow[addr] = data;
            if (m_tee.live()) {
                m_tee.sink().onWrite(m_chip,
                                     eventScheduler->getTime(libsidplayfp::EVENT_CLOCK_PHI1),
                                     static_cast<std::uint8_t>(addr), data);
            }
        }
        if (m_inner == nullptr) {
            return;
        }
        m_inner->bufferpos(m_bufferpos);
        m_inner->poke(addr, data);
        m_bufferpos = m_inner->bufferpos();
    }

    void reset(std::uint8_t volume) override
    {
        m_accessClk = 0;
        // libsidplayfp sets the volume inside the chip, past write(), so no sink hears of
        // it: the shadow has to.
        m_shadow.fill(0);
        m_shadow[volumeRegister] = volume;
        if (m_inner != nullptr) {
            resetChip(*m_inner, volume);
        }
    }

    // sidemu
    //
    // Every access to the wrapped chip carries the buffer position in and out: its
    // clock(), and the read() and write() that clock it first, append samples at its own
    // position, while libsidplayfp reads and rewinds only this chip's.
    void clock() override
    {
        if (m_inner == nullptr) {
            return;
        }
        m_inner->bufferpos(m_bufferpos);
        m_inner->clock();
        m_bufferpos = m_inner->bufferpos();
    }

    void sampling(float systemClock, float frequency, SidConfig::sampling_method_t method) override
    {
        if (m_inner == nullptr) {
            return;
        }
        m_inner->sampling(systemClock, frequency, method);
        // The wrapped chip (re)allocates its buffer here; the mixer reads it through ours.
        m_buffer = m_inner->buffer();
        m_bufferpos = m_inner->bufferpos();
    }

    // sidbuilder::lock() calls this once, right after lock(), so with the scheduler set.
    // Only here is the chip's model known, and the wrapped builder's lock() wants it: a
    // placeholder model in lock() would make reSIDfp build its tables twice.
    void model(SidConfig::sid_model_t model, bool digiBoost) override
    {
        if (m_inner != nullptr) {
            m_inner->model(model, digiBoost);
            return;
        }
        m_inner = m_tee.inner().lock(eventScheduler, model, digiBoost);
        if (m_inner == nullptr) {
            // Nobody reads these two from here; teeHealthy() is how the owner finds out.
            m_status = false;
            m_error = m_tee.inner().error();
        }
    }

    void unlock() override
    {
        releaseInner();
        sidemu::unlock();
    }

private:
    void releaseInner()
    {
        if (m_inner == nullptr) {
            return;
        }
        // Unlocks and deletes it, and takes it off the wrapped builder's list.
        m_tee.inner().unlock(m_inner);
        m_inner = nullptr;
        m_buffer = nullptr;
        m_bufferpos = 0;
    }

    WriteTeeBuilder& m_tee;
    const unsigned m_chip;
    sidemu* m_inner = nullptr; // owned by m_tee.inner()
    std::array<std::uint8_t, sidWriteRegisters> m_shadow{};
};

sidemu* WriteTeeBuilder::create()
{
    // lock() calls this once per SID the tune uses, before it adds the chip to sidobjs, so
    // the count numbers them from 0 on every load, as ReSIDBuilder's does. The wrapped
    // builder has as many chips as this one then, so its own count stays what it would be
    // without the tee.
    const unsigned chip = usedDevices();
    try {
        return new WriteTeeEmu(*this, chip);
    } catch (const std::bad_alloc&) {
        m_errorBuffer.assign(name()).append(" ERROR: Unable to create write tee object");
        return nullptr;
    }
}

bool WriteTeeBuilder::healthy() const noexcept
{
    for (const sidemu* chip : sidobjs) {
        if (!static_cast<const WriteTeeEmu*>(chip)->hasInner()) {
            return false;
        }
    }
    return true;
}

std::int64_t WriteTeeBuilder::cycle() const noexcept
{
    // Every chip of an engine is on the one scheduler.
    return sidobjs.empty() ? -1 : static_cast<const WriteTeeEmu*>(*sidobjs.begin())->cycle();
}

bool WriteTeeBuilder::shadow(unsigned chip,
                             std::span<std::uint8_t, sidWriteRegisters> out) const noexcept
{
    // sidobjs is ordered by address, not by chip number.
    for (const sidemu* candidate : sidobjs) {
        const auto* emu = static_cast<const WriteTeeEmu*>(candidate);
        if (emu->chip() == chip) {
            const auto& values = emu->shadow();
            for (std::size_t i = 0; i < values.size(); ++i) {
                out[i] = values[i];
            }
            return true;
        }
    }
    return false;
}

} // namespace

std::unique_ptr<sidbuilder> wrapWithWriteTee(std::unique_ptr<sidbuilder> inner, SidWriteSink& sink)
{
    if (inner == nullptr) {
        return nullptr;
    }
    return std::make_unique<WriteTeeBuilder>(std::move(inner), sink);
}

sidbuilder& innerBuilder(sidbuilder& maybeTee) noexcept
{
    const auto* tee = dynamic_cast<const WriteTeeBuilder*>(&maybeTee);
    return tee != nullptr ? tee->inner() : maybeTee;
}

bool teeHealthy(const sidbuilder& tee) noexcept
{
    const auto* builder = dynamic_cast<const WriteTeeBuilder*>(&tee);
    return builder == nullptr || builder->healthy();
}

void setTeeLive(sidbuilder& tee, bool live) noexcept
{
    if (auto* builder = dynamic_cast<WriteTeeBuilder*>(&tee)) {
        builder->setLive(live);
    }
}

bool teeLive(const sidbuilder& tee) noexcept
{
    const auto* builder = dynamic_cast<const WriteTeeBuilder*>(&tee);
    return builder != nullptr && builder->live();
}

bool teeShadow(const sidbuilder& tee, unsigned chip,
               std::span<std::uint8_t, sidWriteRegisters> out) noexcept
{
    const auto* builder = dynamic_cast<const WriteTeeBuilder*>(&tee);
    return builder != nullptr && builder->shadow(chip, out);
}

std::int64_t teeCycle(const sidbuilder& tee) noexcept
{
    const auto* builder = dynamic_cast<const WriteTeeBuilder*>(&tee);
    return builder != nullptr ? builder->cycle() : -1;
}

} // namespace flipsid
