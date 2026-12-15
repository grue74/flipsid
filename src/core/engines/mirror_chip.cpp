// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Dual SID (DESIGN §2.4, "Dual SID"): MirrorBuilder wraps two other sidbuilders, and each
// of its chips, a MirrorEmu, stands in front of a chip of each. Built like the write tee
// (write_tee.cpp), whose comments explain the buffer positions and the reset.

#include <flipsid/engines/engine_settings.h>
#include <flipsid/engines/mirror_chip.h>
#include <flipsid/engines/sid_write_sink.h>

#include <sidplayfp/SidConfig.h>
#include <sidplayfp/sidbuilder.h>

#include <sidemu.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <new>
#include <utility>

namespace flipsid {
namespace {

using libsidplayfp::sidemu;

// Of a chunk the second chip made too long, this many samples carry over to the next; the
// rest are dropped. Enough for the ±1 of two resamplers' rounding.
constexpr int maxCarry = 2;

// As in write_tee.cpp: c64sid::reset(volume) is protected.
struct ResetAccess : libsidplayfp::c64sid {
    static void call(libsidplayfp::c64sid& chip, std::uint8_t volume)
    {
        void (libsidplayfp::c64sid::*member)(std::uint8_t) = &ResetAccess::reset;
        (chip.*member)(volume);
    }
};

SidConfig::sid_model_t otherModel(SidConfig::sid_model_t model)
{
    return model == SidConfig::MOS8580 ? SidConfig::MOS6581 : SidConfig::MOS8580;
}

class MirrorBuilder final : public sidbuilder
{
public:
    MirrorBuilder(std::unique_ptr<sidbuilder> first, std::unique_ptr<sidbuilder> second,
                  ChipModel secondModel, Sampling secondSampling, bool secondDigiBoost)
        : sidbuilder(first->name()), m_first(std::move(first)), m_second(std::move(second)),
          m_secondModel(secondModel), m_secondSampling(secondSampling),
          m_secondDigiBoost(secondDigiBoost)
    {
    }

    ~MirrorBuilder() override
    {
        // Each chip hands its two back to their builders, which are still alive.
        remove();
    }

    MirrorBuilder(const MirrorBuilder&) = delete;
    MirrorBuilder& operator=(const MirrorBuilder&) = delete;

    sidbuilder& first() const noexcept { return *m_first; }
    sidbuilder& second() const noexcept { return *m_second; }
    // The second chip's model when the first is `first`.
    SidConfig::sid_model_t secondModelFor(SidConfig::sid_model_t first) const noexcept
    {
        switch (m_secondModel) {
        case ChipModel::Mos6581:
            return SidConfig::MOS6581;
        case ChipModel::Mos8580:
            return SidConfig::MOS8580;
        case ChipModel::Auto:
            break;
        }
        return otherModel(first);
    }
    SidConfig::sampling_method_t secondSampling() const noexcept
    {
        return m_secondSampling == Sampling::Interpolate ? SidConfig::INTERPOLATE
                                                         : SidConfig::RESAMPLE_INTERPOLATE;
    }
    bool secondDigiBoost() const noexcept { return m_secondDigiBoost; }

    bool healthy() const noexcept;
    const char* failure() const noexcept;
    const short* secondBuffer() const noexcept;
    ChipModel secondModel() const noexcept;

protected:
    sidemu* create() override;
    const char* getCredits() const override { return m_first->credits(); }

private:
    std::unique_ptr<sidbuilder> m_first;
    std::unique_ptr<sidbuilder> m_second;
    const ChipModel m_secondModel;
    const Sampling m_secondSampling;
    const bool m_secondDigiBoost;
};

// clock(), read() and write() run on the render path: they don't allocate, lock or throw.
//
// The first chip works at this chip's buffer position, the one libsidplayfp reads and
// rewinds (sidemu::bufferpos() isn't virtual, so the rewind can't be seen when it happens).
// The second keeps its own, m_secondPos. libsidplayfp ends every chunk with clock() and
// then rewinds this chip's position to 0; clock() fills the second chip's chunk up to the
// first one's length, and the next access starts the second chip's next chunk.
class MirrorEmu final : public sidemu
{
public:
    explicit MirrorEmu(MirrorBuilder& mirror) : sidemu(&mirror), m_mirror(mirror) {}

    ~MirrorEmu() override { releaseInner(); }

    MirrorEmu(const MirrorEmu&) = delete;
    MirrorEmu& operator=(const MirrorEmu&) = delete;

    bool complete() const noexcept { return m_first != nullptr && m_second != nullptr; }
    const short* secondBuffer() const noexcept
    {
        return m_second != nullptr ? m_second->buffer() : nullptr;
    }
    ChipModel secondModel() const noexcept { return m_secondModel; }

    // c64sid
    std::uint8_t read(uint_least8_t addr) override
    {
        if (!complete()) {
            return 0;
        }
        startAccess();
        // The second chip is clocked to the same cycle; what it would answer is dropped.
        m_second->bufferpos(m_secondPos);
        m_second->clock();
        m_secondPos = m_second->bufferpos();
        m_first->bufferpos(m_bufferpos);
        const std::uint8_t value = m_first->peek(addr);
        m_bufferpos = m_first->bufferpos();
        return value;
    }

    // sidemu::writeReg() has applied the voice mutes and the filter switch on this chip,
    // so both get the masked data.
    void write(uint_least8_t addr, std::uint8_t data) override
    {
        if (!complete()) {
            return;
        }
        startAccess();
        m_second->bufferpos(m_secondPos);
        m_second->poke(addr, data);
        m_secondPos = m_second->bufferpos();
        m_first->bufferpos(m_bufferpos);
        m_first->poke(addr, data);
        m_bufferpos = m_first->bufferpos();
    }

    void reset(std::uint8_t volume) override
    {
        m_accessClk = 0;
        m_secondPos = 0;
        m_chunkEnded = false;
        if (m_first != nullptr) {
            ResetAccess::call(*m_first, volume);
        }
        if (m_second != nullptr) {
            ResetAccess::call(*m_second, volume);
        }
    }

    // sidemu
    void clock() override
    {
        if (!complete()) {
            return;
        }
        startAccess();
        m_second->bufferpos(m_secondPos);
        m_second->clock();
        m_secondPos = m_second->bufferpos();
        m_first->bufferpos(m_bufferpos);
        m_first->clock();
        m_bufferpos = m_first->bufferpos();
        // The chunk ends here: the second chip's has to be as long as the first one's.
        m_chunkFrames = m_bufferpos;
        if (m_secondPos < m_chunkFrames) {
            short* const buffer = m_second->buffer();
            const short last = m_secondPos > 0 ? buffer[m_secondPos - 1] : 0;
            std::fill(buffer + m_secondPos, buffer + m_chunkFrames, last);
        }
        m_chunkEnded = true;
    }

    void sampling(float systemClock, float frequency, SidConfig::sampling_method_t method) override
    {
        if (!complete()) {
            return;
        }
        m_first->sampling(systemClock, frequency, method);
        m_second->sampling(systemClock, frequency, m_mirror.secondSampling());
        m_buffer = m_first->buffer();
        m_bufferpos = m_first->bufferpos();
        m_secondPos = 0;
        m_chunkEnded = false;
    }

    // As the tee's: only here is the model known, and the wrapped builders' lock() wants it.
    void model(SidConfig::sid_model_t model, bool digiBoost) override
    {
        const SidConfig::sid_model_t second = m_mirror.secondModelFor(model);
        m_secondModel = second == SidConfig::MOS8580 ? ChipModel::Mos8580 : ChipModel::Mos6581;
        if (complete()) {
            m_first->model(model, digiBoost);
            m_second->model(second, m_mirror.secondDigiBoost());
            return;
        }
        if (m_first == nullptr) {
            m_first = m_mirror.first().lock(eventScheduler, model, digiBoost);
        }
        if (m_first != nullptr && m_second == nullptr) {
            m_second = m_mirror.second().lock(eventScheduler, second, m_mirror.secondDigiBoost());
        }
        if (!complete()) {
            // Nobody reads these two from here; mirrorHealthy() is how the owner finds out.
            m_status = false;
            m_error = (m_first == nullptr ? m_mirror.first() : m_mirror.second()).error();
        }
    }

    void unlock() override
    {
        releaseInner();
        sidemu::unlock();
    }

private:
    // After a chunk's end, the second chip starts its next chunk with what it made past the
    // first one's length, at most maxCarry samples.
    void startAccess() noexcept
    {
        if (!m_chunkEnded) {
            return;
        }
        m_chunkEnded = false;
        const int carry = std::clamp(m_secondPos - m_chunkFrames, 0, maxCarry);
        if (carry > 0) {
            short* const buffer = m_second->buffer();
            std::copy(buffer + m_chunkFrames, buffer + m_chunkFrames + carry, buffer);
        }
        m_secondPos = carry;
    }

    void releaseInner()
    {
        if (m_second != nullptr) {
            m_mirror.second().unlock(m_second);
            m_second = nullptr;
        }
        if (m_first != nullptr) {
            m_mirror.first().unlock(m_first);
            m_first = nullptr;
        }
        m_buffer = nullptr;
        m_bufferpos = 0;
        m_secondPos = 0;
        m_chunkEnded = false;
    }

    MirrorBuilder& m_mirror;
    sidemu* m_first = nullptr;  // owned by m_mirror.first(); the model libsidplayfp asked for
    sidemu* m_second = nullptr; // owned by m_mirror.second()
    ChipModel m_secondModel = ChipModel::Auto;
    int m_secondPos = 0;
    int m_chunkFrames = 0;
    bool m_chunkEnded = false;
};

sidemu* MirrorBuilder::create()
{
    try {
        return new MirrorEmu(*this);
    } catch (const std::bad_alloc&) {
        m_errorBuffer.assign(name()).append(" ERROR: Unable to create dual SID object");
        return nullptr;
    }
}

bool MirrorBuilder::healthy() const noexcept
{
    for (const sidemu* chip : sidobjs) {
        if (!static_cast<const MirrorEmu*>(chip)->complete()) {
            return false;
        }
    }
    return true;
}

const char* MirrorBuilder::failure() const noexcept
{
    for (const sidemu* chip : sidobjs) {
        if (!static_cast<const MirrorEmu*>(chip)->complete()) {
            return chip->error();
        }
    }
    return nullptr;
}

// The session mirrors 1-SID tunes only, so the mirror has one chip.
const short* MirrorBuilder::secondBuffer() const noexcept
{
    return sidobjs.empty() ? nullptr
                           : static_cast<const MirrorEmu*>(*sidobjs.begin())->secondBuffer();
}

ChipModel MirrorBuilder::secondModel() const noexcept
{
    return sidobjs.empty() ? ChipModel::Auto
                           : static_cast<const MirrorEmu*>(*sidobjs.begin())->secondModel();
}

const MirrorBuilder* asMirror(const sidbuilder& b) noexcept
{
    return dynamic_cast<const MirrorBuilder*>(&b);
}

} // namespace

std::unique_ptr<sidbuilder> wrapWithMirror(std::unique_ptr<sidbuilder> first,
                                           std::unique_ptr<sidbuilder> second,
                                           ChipModel secondModel, Sampling secondSampling,
                                           bool secondDigiBoost)
{
    if (first == nullptr || second == nullptr) {
        return nullptr;
    }
    return std::make_unique<MirrorBuilder>(std::move(first), std::move(second), secondModel,
                                           secondSampling, secondDigiBoost);
}

sidbuilder& engineBuilder(sidbuilder& b) noexcept
{
    sidbuilder& outer = innerBuilder(b);
    const MirrorBuilder* mirror = asMirror(outer);
    return mirror != nullptr ? mirror->first() : outer;
}

const sidbuilder* findMirror(const sidbuilder& b) noexcept
{
    // innerBuilder() only looks at the type, so it may see b as non-const.
    const sidbuilder& outer = innerBuilder(const_cast<sidbuilder&>(b));
    return asMirror(outer);
}

sidbuilder* mirrorSecondBuilder(const sidbuilder& mirror) noexcept
{
    const MirrorBuilder* builder = asMirror(mirror);
    return builder != nullptr ? &builder->second() : nullptr;
}

bool mirrorHealthy(const sidbuilder& mirror) noexcept
{
    const MirrorBuilder* builder = asMirror(mirror);
    return builder == nullptr || builder->healthy();
}

const char* mirrorError(const sidbuilder& mirror) noexcept
{
    const MirrorBuilder* builder = asMirror(mirror);
    return builder != nullptr ? builder->failure() : nullptr;
}

const short* mirrorSecondBuffer(const sidbuilder& mirror) noexcept
{
    const MirrorBuilder* builder = asMirror(mirror);
    return builder != nullptr ? builder->secondBuffer() : nullptr;
}

ChipModel mirrorSecondModel(const sidbuilder& mirror) noexcept
{
    const MirrorBuilder* builder = asMirror(mirror);
    return builder != nullptr ? builder->secondModel() : ChipModel::Auto;
}

} // namespace flipsid
