// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/engines: the write tee (DESIGN §7.3, sid_write_sink.h). Around any engine's builder
// it leaves the rendered samples bit for bit as they are, and hands the sink the tune's
// register writes, on hand-made PSIDs (tests/fixtures/psid_fixture.h).

#include "fixtures/engine_fixture.h"
#include "fixtures/psid_fixture.h"

#include <flipsid/engines/engine_factory.h>
#include <flipsid/engines/engine_settings.h>
#include <flipsid/engines/sid_write_sink.h>

#include <doctest/doctest.h>
#include <sidplayfp/SidConfig.h>
#include <sidplayfp/SidTune.h>
#include <sidplayfp/sidbuilder.h>
#include <sidplayfp/sidplayfp.h>

// libresidfp's private headers (ext::residfp_internal), for resetResidfpNoise().
#include <FilterModelConfig.h>
#include <FilterModelConfig6581.h>
#include <FilterModelConfig8580.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace flipsid {
namespace {

using namespace test;

// reSIDfp dithers with noise from a table whose index all its chips of one model share,
// process-wide (tests/sanitizers/tsan.supp), so a render depends on how many samples were
// rendered before it and two identical ones differ. The index is private, with no way to
// set it. An explicit instantiation may name private members, though, which is what this
// uses to hand out a function that reaches the index: with it back at 0 before each
// render, reSIDfp repeats itself bit for bit, and can be compared with and without the tee.
// Through a static member rather than the usual friend function returning auto, which MSVC
// 19.44 won't call (C3779, "cannot be used before it is defined").
void (*resetNoiseIndex)(reSIDfp::FilterModelConfig&) = nullptr;
template <auto noise, auto index>
struct ExposeNoiseIndex {
    static void reset(reSIDfp::FilterModelConfig& model) { (model.*noise).*index = 0; }
    static inline const bool exposed = (resetNoiseIndex = &reset, true);
};
template struct ExposeNoiseIndex<&reSIDfp::FilterModelConfig::rnd,
                                 &reSIDfp::FilterModelConfig::Randomnoise::index>;

void resetResidfpNoise()
{
    reSIDfp::FilterModelConfig* const models[] = {
        reSIDfp::FilterModelConfig6581::getInstance(),
        reSIDfp::FilterModelConfig8580::getInstance(),
    };
    for (reSIDfp::FilterModelConfig* model : models) {
        resetNoiseIndex(*model);
    }
}

struct Write {
    unsigned chip;
    std::int64_t cycle;
    std::uint8_t reg;
    std::uint8_t value;

    bool operator==(const Write&) const = default;
};

struct RegValue {
    std::uint8_t reg;
    std::uint8_t value;

    bool operator==(const RegValue&) const = default;
};

class RecordingSink final : public SidWriteSink
{
public:
    // Room for every test here, so that onWrite() doesn't allocate, as a real sink mustn't.
    RecordingSink() { writes.reserve(1u << 16); }

    void onWrite(unsigned chip, std::int64_t cycle, std::uint8_t reg,
                 std::uint8_t value) noexcept override
    {
        writes.push_back({chip, cycle, reg, value});
    }

    std::vector<RegValue> of(unsigned chip) const
    {
        std::vector<RegValue> result;
        for (const Write& write : writes) {
            if (write.chip == chip) {
                result.push_back({write.reg, write.value});
            }
        }
        return result;
    }

    std::vector<Write> writes;
};

using Shadow = std::array<std::uint8_t, sidWriteRegisters>;

// A shadow after a reset to full volume, then the writes.
Shadow shadowOf(std::span<const RegValue> writes)
{
    Shadow shadow{};
    shadow[0x18] = 0x0F;
    for (const RegValue& write : writes) {
        shadow[write.reg] = write.value;
    }
    return shadow;
}

std::vector<RegValue> sidWrites(std::span<const PokeWrite> pokes, std::uint16_t base = 0xD400)
{
    std::vector<RegValue> result;
    for (const PokeWrite& poke : pokes) {
        if (poke.address >= base && poke.address < base + 0x20) {
            result.push_back({static_cast<std::uint8_t>(poke.address - base), poke.value});
        }
    }
    return result;
}

// True when the list ends with the tune's writes and has nothing before them but volume
// writes: libsidplayfp's PSID driver sets $D418 before it calls the tune's init.
bool isDriverThenTune(std::span<const RegValue> got, std::span<const RegValue> tune)
{
    if (got.size() < tune.size()) {
        return false;
    }
    const std::size_t lead = got.size() - tune.size();
    for (std::size_t i = 0; i < lead; ++i) {
        if (got[i].reg != 0x18) {
            return false;
        }
    }
    for (std::size_t i = 0; i < tune.size(); ++i) {
        if (!(got[lead + i] == tune[i])) {
            return false;
        }
    }
    return true;
}

// An engine set up as the player sets one up, with the builder wrapped in a tee when
// there's a sink. The tee goes live after the load, as the player's will: the power-on
// run belongs to no stream.
class Rig
{
public:
    Rig(const std::vector<std::uint8_t>& file, const EngineSettings& settings,
        SidWriteSink* sink = nullptr, bool live = true)
        : m_tune(file.data(), static_cast<uint_least32_t>(file.size())), m_settings(settings)
    {
        REQUIRE_MESSAGE(m_tune.getStatus(), std::string(m_tune.statusString()));
        m_tune.selectSong(0);

        // Before the builder: reSIDfp's chips take noise as they're built, too.
        resetResidfpNoise();
        std::string error;
        m_builder = makeBuilder(settings, error);
        REQUIRE_MESSAGE(m_builder != nullptr, error);
        if (sink != nullptr) {
            m_builder = wrapWithWriteTee(std::move(m_builder), *sink);
            REQUIRE(m_builder != nullptr);
        }

        m_config = makeSidConfig(settings, m_builder.get());
        // The default is a random delay; a fixed one keeps renders comparable.
        m_config.powerOnDelay = 0;
        REQUIRE_MESSAGE(engine.config(m_config), std::string(engine.error()));
        load();
        setTeeLive(*m_builder, live);
    }

    void load()
    {
        REQUIRE_MESSAGE(engine.load(&m_tune), std::string(engine.error()));
        applyAfterLoad(engine, *m_builder, m_settings);
        REQUIRE(teeHealthy(*m_builder));
    }

    // config() with anything changed releases the chips and makes new ones, as load() does.
    void reconfigure()
    {
        m_config.powerOnDelay ^= 1;
        REQUIRE_MESSAGE(engine.config(m_config), std::string(engine.error()));
        applyAfterLoad(engine, *m_builder, m_settings);
        REQUIRE(teeHealthy(*m_builder));
    }

    sidbuilder& builder() { return *m_builder; }

    std::vector<short> render(std::size_t frames)
    {
        return test::render(engine, frames, m_settings.stereo ? 2 : 1);
    }

    std::optional<Shadow> shadow(unsigned chip)
    {
        Shadow values;
        values.fill(0xEE);
        if (!teeShadow(*m_builder, chip, values)) {
            return std::nullopt;
        }
        return values;
    }

private:
    SidTune m_tune;
    EngineSettings m_settings;
    SidConfig m_config;
    std::unique_ptr<sidbuilder> m_builder;

public:
    // Declared after the builder, so it goes first: its chips belong to the builder.
    sidplayfp engine;
};

constexpr unsigned sampleRate = 48000;

struct Variant {
    std::string_view name;
    Engine engine;
    Sampling sampling;
};

constexpr Variant variants[] = {
    {"reSIDfp resample", Engine::ReSidFp, Sampling::Resample},
    {"reSIDfp interpolate", Engine::ReSidFp, Sampling::Interpolate},
    {"reSID resample", Engine::ReSid, Sampling::Resample},
    {"reSID interpolate", Engine::ReSid, Sampling::Interpolate},
    {"Lankila resample", Engine::Lankila, Sampling::Resample},
    {"Lankila interpolate", Engine::Lankila, Sampling::Interpolate},
};

constexpr Engine engines[] = {Engine::ReSidFp, Engine::ReSid, Engine::Lankila};

// A tune that uses every way into a chip, each frame: the play routine copies voice 3's
// oscillator (OSC3, $D41B) into the filter cutoff, so a read whose value comes from the
// emulation decides what is written next, and then steps voice 1's pitch. The read comes
// first, so that it, not a write, is the frame's first access to the chip. Voice 1 goes
// through the low-pass filter; voice 3 is a sawtooth too, 3OFF keeping it out of the
// output.
//
//   play:  lda $d41b      AD 1B D4
//          sta $d416      8D 16 D4
//          inc $fb        E6 FB
//          lda $fb        A5 FB
//          sta $d400      8D 00 D4
//          rts            60
constexpr std::uint8_t busyPlay[] = {
    0xAD, 0x1B, 0xD4, 0x8D, 0x16, 0xD4, 0xE6, 0xFB, 0xA5, 0xFB, 0x8D, 0x00, 0xD4, 0x60,
};
constexpr PokeWrite busyInit[] = {
    {0x00FB, 0x00}, {0xD418, 0x9F}, {0xD417, 0xF1}, {0xD415, 0x00}, {0xD416, 0x10},
    {0xD400, 0x45}, {0xD401, 0x1D}, {0xD405, 0x00}, {0xD406, 0xF0}, {0xD404, 0x21},
    {0xD40E, 0x37}, {0xD40F, 0x03}, {0xD413, 0x00}, {0xD414, 0xF0}, {0xD412, 0x21},
};

std::vector<std::uint8_t> makeBusyPsid(std::uint16_t flags = palMos6581)
{
    PsidOptions options;
    options.init = busyInit;
    options.play = busyPlay;
    options.flags = flags;
    options.name = "Busy";
    return makePsid(options);
}

// The saw tone on both chips of a 2SID tune, an octave apart.
constexpr PokeWrite twoSidInit[] = {
    {0xD418, 0x0F}, {0xD400, 0x45}, {0xD401, 0x1D}, {0xD405, 0x00}, {0xD406, 0xF0},
    {0xD404, 0x21}, {0xD438, 0x0C}, {0xD420, 0x8A}, {0xD421, 0x3A}, {0xD425, 0x00},
    {0xD426, 0xE0}, {0xD424, 0x11},
};

std::vector<std::uint8_t> makeTwoSidPsid()
{
    PsidOptions options;
    options.init = twoSidInit;
    options.secondSid = 0x42; // $D420
    options.name = "Two SIDs";
    return makePsid(options);
}

// PAL: 312 lines of 63 cycles between two calls of a PSID's play routine.
constexpr std::int64_t palFrameCycles = 312 * 63;

TEST_CASE("the write tee leaves every engine's samples bit for bit as they are")
{
    for (const Variant& variant : variants) {
        const std::string name(variant.name);
        CAPTURE(name);
        for (const std::uint16_t flags : {palMos6581, palMos8580}) {
            CAPTURE(flags);
            // Two seconds on the 6581, one on the 8580: reSIDfp is slow in a debug build.
            const std::size_t frames = flags == palMos6581 ? 2 * sampleRate : sampleRate;
            const std::vector<std::uint8_t> file = makeBusyPsid(flags);
            const EngineSettings settings = monoSettings(variant.engine, variant.sampling);

            const std::vector<short> plain = Rig(file, settings).render(frames);
            CHECK(acRms(plain) > 500.0); // it plays

            RecordingSink sink;
            const std::vector<short> live = Rig(file, settings, &sink).render(frames);
            CHECK(live == plain);
            // Two writes a frame, 50 frames a second: the tee was in the path.
            CHECK(sink.writes.size() > frames / sampleRate * 90);

            // Whether it forwards makes no difference either. A shorter render is the
            // start of the longer one.
            RecordingSink unused;
            const std::vector<short> notLive =
                Rig(file, settings, &unused, false).render(sampleRate / 2);
            CHECK(notLive == std::vector<short>(plain.begin(), plain.begin() + sampleRate / 2));
            CHECK(unused.writes.empty());
        }
    }
}

TEST_CASE("the write tee leaves a 2SID tune in stereo as it is")
{
    // Both chips' buffers go through the tee's chips to the mixer.
    constexpr std::size_t frames = sampleRate / 2;
    const std::vector<std::uint8_t> file = makeTwoSidPsid();
    for (const Engine engine : engines) {
        const std::string name(engineName(engine));
        CAPTURE(name);
        EngineSettings settings = monoSettings(engine);
        settings.stereo = true;

        Rig plainRig(file, settings);
        CHECK(plainRig.engine.installedSIDs() == 2);
        const std::vector<short> plain = plainRig.render(frames);

        RecordingSink sink;
        Rig teeRig(file, settings, &sink);
        CHECK(teeRig.engine.installedSIDs() == 2);
        CHECK(teeRig.render(frames) == plain);
    }
}

TEST_CASE("the reSIDfp noise reset makes reSIDfp repeat itself")
{
    // What the bit-for-bit comparisons above stand on: without the reset, two renders
    // differ. (If they ever stop differing, reSIDfp has changed, and the reset can go.)
    const std::vector<std::uint8_t> file = makeBusyPsid();
    const EngineSettings settings = monoSettings(Engine::ReSidFp);
    const std::vector<short> first = Rig(file, settings).render(sampleRate / 2);
    const std::vector<short> second = Rig(file, settings).render(sampleRate / 2);
    CHECK(first == second);
}

TEST_CASE("the sink gets the tune's writes in order, with their cycles")
{
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    const std::vector<RegValue> expected = sidWrites(sawToneInit);
    std::vector<Write> reference;
    for (const Engine engine : engines) {
        const std::string name(engineName(engine));
        CAPTURE(name);
        RecordingSink sink;
        Rig rig(file, monoSettings(engine), &sink);
        rig.render(sampleRate / 4);

        const std::vector<RegValue> got = sink.of(0);
        REQUIRE(got.size() == sink.writes.size()); // one SID: chip 0 only
        REQUIRE(isDriverThenTune(got, expected));

        std::int64_t last = 0;
        for (const Write& write : sink.writes) {
            CHECK(write.reg <= 0x18);
            CHECK(write.cycle >= last);
            last = write.cycle;
        }
        // The init routine runs within the first frames after the power-on run, which was
        // not live, and the cycles count from the reset before it.
        CHECK(sink.writes.front().cycle > 0);
        CHECK(sink.writes.back().cycle < 10 * palFrameCycles);
        // The engine's own cycle is on the same clock: past the last write, and about the
        // quarter second rendered past where the tee went live.
        const std::int64_t now = teeCycle(rig.builder());
        CHECK(now > sink.writes.back().cycle);
        CHECK(now > 12 * palFrameCycles);
        CHECK(now < 30 * palFrameCycles);
        // Init is lda #, sta abs for each write: 2 + 4 cycles apart.
        const std::size_t first = sink.writes.size() - expected.size();
        for (std::size_t i = first + 1; i < sink.writes.size(); ++i) {
            CHECK(sink.writes[i].cycle - sink.writes[i - 1].cycle == 6);
        }

        // The writes and their cycles come from the emulated C64, not from the chip: every
        // engine reports the same.
        if (reference.empty()) {
            reference = sink.writes;
        } else {
            CHECK(sink.writes == reference);
        }
    }
}

TEST_CASE("the sink gets the play routine's writes a frame apart")
{
    const std::vector<std::uint8_t> file = makeSweepPsid();
    for (const Engine engine : engines) {
        const std::string name(engineName(engine));
        CAPTURE(name);
        RecordingSink sink;
        Rig rig(file, monoSettings(engine), &sink);
        rig.render(sampleRate); // 50 frames

        std::vector<Write> steps;
        for (const Write& write : sink.writes) {
            if (write.reg == 0x00) {
                steps.push_back(write);
            }
        }
        REQUIRE(steps.size() >= 48);
        REQUIRE(steps.size() <= 51);
        for (std::size_t i = 0; i < steps.size(); ++i) {
            // inc $fb, from 0 at init.
            CHECK(steps[i].value == static_cast<std::uint8_t>(i + 1));
            // The interrupt waits for the instruction it lands in, so a call is a few
            // cycles late, never early: against the first call, the frames add up.
            const std::int64_t late =
                steps[i].cycle - steps[0].cycle - static_cast<std::int64_t>(i) * palFrameCycles;
            CHECK(late >= -7);
            CHECK(late <= 7);
        }
    }
}

TEST_CASE("the sink gets writes with the filter switch and the voice mutes applied")
{
    const std::vector<std::uint8_t> file = makePsid({.init = filteredSawToneInit});
    for (const Engine engine : engines) {
        const std::string name(engineName(engine));
        CAPTURE(name);

        SUBCASE("filter off: no voice is routed into the filter")
        {
            EngineSettings settings = monoSettings(engine);
            settings.sound.filter = false; // applyAfterLoad() switches it on the chips
            RecordingSink sink;
            Rig rig(file, settings, &sink);
            rig.render(sampleRate / 10);

            std::vector<RegValue> expected = sidWrites(filteredSawToneInit);
            for (RegValue& write : expected) {
                if (write.reg == 0x17) {
                    CHECK(write.value == 0xF1);
                    write.value = 0xF0; // resonance stays
                }
            }
            CHECK(isDriverThenTune(sink.of(0), expected));
            CHECK(rig.shadow(0) == shadowOf(expected));
        }

        SUBCASE("voice 1 muted: its gate and waveform bits are dropped")
        {
            RecordingSink sink;
            Rig rig(file, monoSettings(engine), &sink);
            rig.engine.mute(0, 0, true);
            rig.render(sampleRate / 10);

            std::vector<RegValue> expected = sidWrites(filteredSawToneInit);
            for (RegValue& write : expected) {
                if (write.reg == 0x04) {
                    CHECK(write.value == 0x21);
                    write.value = 0x00; // only test, ring and sync pass
                }
            }
            CHECK(isDriverThenTune(sink.of(0), expected));
            CHECK(rig.shadow(0) == shadowOf(expected));
        }

        SUBCASE("samples muted: the volume is held at 15")
        {
            const std::vector<std::uint8_t> digi =
                makePsid({.init = volumeDigiInit, .play = volumeDigiPlay});
            RecordingSink sink;
            Rig rig(digi, monoSettings(engine), &sink);
            rig.engine.mute(0, 3, true);
            rig.render(sampleRate / 5);

            REQUIRE(sink.writes.size() >= 8);
            for (const Write& write : sink.writes) {
                CHECK(write.reg == 0x18);
                CHECK(write.value == 0x0F);
            }
        }
    }
}

TEST_CASE("a tee that isn't live forwards nothing, and keeps its shadow")
{
    const std::vector<std::uint8_t> file = makeSweepPsid();
    for (const Engine engine : engines) {
        const std::string name(engineName(engine));
        CAPTURE(name);
        RecordingSink sink;
        Rig rig(file, monoSettings(engine), &sink, false);
        CHECK(!teeLive(rig.builder()));

        rig.render(sampleRate / 2);
        CHECK(sink.writes.empty());
        // The shadow followed the tune all the same: init's writes, and the pitch the
        // play routine has stepped up to.
        const std::optional<Shadow> before = rig.shadow(0);
        REQUIRE(before.has_value());
        CHECK((*before)[0x18] == 0x0F);
        CHECK((*before)[0x04] == 0x21);
        CHECK((*before)[0x01] == 0x08);
        CHECK((*before)[0x00] >= 23);
        CHECK((*before)[0x00] <= 26);

        setTeeLive(rig.builder(), true);
        CHECK(teeLive(rig.builder()));
        rig.render(sampleRate / 2);
        // From the next write on: the play routine's, continuing where the shadow was.
        REQUIRE(!sink.writes.empty());
        CHECK(sink.writes.front().reg == 0x00);
        CHECK(sink.writes.front().value == (*before)[0x00] + 1);
        CHECK(sink.writes.front().cycle > 20 * palFrameCycles);
        for (const Write& write : sink.writes) {
            CHECK(write.reg == 0x00);
        }

        setTeeLive(rig.builder(), false);
        const std::size_t count = sink.writes.size();
        rig.render(sampleRate / 2);
        CHECK(sink.writes.size() == count);
        const std::optional<Shadow> after = rig.shadow(0);
        REQUIRE(after.has_value());
        CHECK((*after)[0x00] > sink.writes.back().value);
    }
}

TEST_CASE("the tee's shadow holds the writes, and a reset clears it to the volume")
{
    const std::vector<std::uint8_t> file = makeBusyPsid();
    for (const Engine engine : engines) {
        const std::string name(engineName(engine));
        CAPTURE(name);
        RecordingSink sink;
        // Live from the start, power-on run included: a reset reaches no sink.
        Rig rig(file, monoSettings(engine), &sink, true);

        Shadow reset{};
        reset[0x18] = 0x0F;
        // After the load: libsidplayfp has reset the chip to full volume and run the
        // power-on delay, in which nothing writes to the SID.
        CHECK(rig.shadow(0) == reset);
        CHECK(sink.writes.empty());
        CHECK(!rig.shadow(1).has_value());

        rig.render(sampleRate / 2);
        Shadow expected{};
        for (const Write& write : sink.writes) {
            expected[write.reg] = write.value;
        }
        const std::optional<Shadow> played = rig.shadow(0);
        REQUIRE(played.has_value());
        CHECK(*played == expected);
        CHECK((*played)[0x17] == 0xF1);
        CHECK((*played)[0x18] == 0x9F);
        CHECK((*played)[0x12] == 0x21);
        CHECK((*played)[0x00] > 0x10); // the play routine's last step

        // sidplayfp::reset() restarts the tune: the chip's reset, then the power-on run.
        const std::size_t count = sink.writes.size();
        REQUIRE(rig.engine.reset());
        CHECK(rig.shadow(0) == reset);
        CHECK(sink.writes.size() == count);

        // And the cycles start over with it.
        rig.render(sampleRate / 10);
        REQUIRE(sink.writes.size() > count);
        CHECK(sink.writes[count].cycle < sink.writes[count - 1].cycle);
        CHECK(sink.writes[count].cycle == sink.writes.front().cycle);
    }
}

TEST_CASE("a 2SID tune's writes come from chip 0 and chip 1")
{
    const std::vector<std::uint8_t> file = makeTwoSidPsid();
    const std::vector<RegValue> first = sidWrites(twoSidInit, 0xD400);
    const std::vector<RegValue> second = sidWrites(twoSidInit, 0xD420);
    REQUIRE(first.size() == 6);
    REQUIRE(second.size() == 6);
    for (const Engine engine : engines) {
        const std::string name(engineName(engine));
        CAPTURE(name);
        RecordingSink sink;
        Rig rig(file, monoSettings(engine), &sink);
        REQUIRE(rig.engine.installedSIDs() == 2);
        rig.render(sampleRate / 4);

        for (const Write& write : sink.writes) {
            CHECK(write.chip <= 1);
        }
        CHECK(isDriverThenTune(sink.of(0), first));
        // The driver sets the volume of the first SID only.
        CHECK(sink.of(1) == second);
        // One time line for both chips.
        for (std::size_t i = 1; i < sink.writes.size(); ++i) {
            CHECK(sink.writes[i].cycle >= sink.writes[i - 1].cycle);
        }

        CHECK(rig.shadow(0) == shadowOf(first));
        CHECK(rig.shadow(1) == shadowOf(second));
        CHECK(!rig.shadow(2).has_value());
    }
}

// A builder that never has a chip to give, as one out of memory.
class NoChipsBuilder final : public sidbuilder
{
public:
    NoChipsBuilder() : sidbuilder("no chips") {}

protected:
    libsidplayfp::sidemu* create() override { return nullptr; }
    const char* getCredits() const override { return "none"; }
};

TEST_CASE("teeHealthy tells whether every chip of the tee has its chip behind it")
{
    const std::vector<std::uint8_t> file = makeSawTonePsid();

    SUBCASE("a tee over a working builder is healthy, before and after a load")
    {
        for (const Engine engine : engines) {
            const std::string name(engineName(engine));
            CAPTURE(name);
            RecordingSink sink;
            std::string error;
            std::unique_ptr<sidbuilder> inner = makeBuilder(monoSettings(engine), error);
            REQUIRE(inner != nullptr);
            sidbuilder* const innerAddress = inner.get();
            const std::unique_ptr<sidbuilder> tee = wrapWithWriteTee(std::move(inner), sink);
            REQUIRE(tee != nullptr);
            CHECK(teeHealthy(*tee));
            CHECK(!teeLive(*tee));
            CHECK(&innerBuilder(*tee) == innerAddress);
            CHECK(std::string_view(tee->name()) == innerAddress->name());
            CHECK(std::string_view(tee->credits()) == innerAddress->credits());

            Rig rig(file, monoSettings(engine), &sink);
            CHECK(teeHealthy(rig.builder()));
        }
    }

    SUBCASE("a tee whose wrapped builder gives no chip is not")
    {
        RecordingSink sink;
        const std::unique_ptr<sidbuilder> tee =
            wrapWithWriteTee(std::make_unique<NoChipsBuilder>(), sink);
        REQUIRE(tee != nullptr);
        CHECK(teeHealthy(*tee)); // no chips yet

        SidTune tune(file.data(), static_cast<uint_least32_t>(file.size()));
        REQUIRE(tune.getStatus());
        tune.selectSong(0);
        const EngineSettings settings = monoSettings(Engine::ReSid);
        sidplayfp engine;
        REQUIRE(engine.config(makeSidConfig(settings, tee.get())));
        // The load itself can't tell: the tee's chip takes the wrapped one when
        // libsidplayfp sets its model, which returns nothing.
        REQUIRE(engine.load(&tune));
        CHECK(!teeHealthy(*tee));
        CHECK(innerBuilder(*tee).usedDevices() == 0);

        // The chip without a chip behind it is silent, not a crash, and still reports.
        setTeeLive(*tee, true);
        Shadow shadow{};
        CHECK(teeShadow(*tee, 0, shadow));
        CHECK(shadow[0x18] == 0x0F);
        CHECK(engine.play(20000) == 0);
        CHECK(!sink.writes.empty());
        CHECK(!teeHealthy(*tee));
    }

    SUBCASE("a builder that isn't a tee is left alone")
    {
        std::string error;
        const std::unique_ptr<sidbuilder> plain = makeBuilder(monoSettings(Engine::ReSid), error);
        REQUIRE(plain != nullptr);
        CHECK(teeHealthy(*plain));
        CHECK(&innerBuilder(*plain) == plain.get());
        setTeeLive(*plain, true);
        CHECK(!teeLive(*plain));
        Shadow shadow;
        shadow.fill(0xEE);
        CHECK(!teeShadow(*plain, 0, shadow));
        CHECK(shadow[0] == 0xEE);

        RecordingSink sink;
        CHECK(wrapWithWriteTee(nullptr, sink) == nullptr);
    }
}

TEST_CASE("the tee hands its chips back in every order of unlock and destruction")
{
    // Run under the asan preset for the double frees and use-after-frees this is about;
    // the counts catch a chip that was never handed back.
    const std::vector<std::uint8_t> file = makeTwoSidPsid();
    for (const Engine engine : engines) {
        const std::string name(engineName(engine));
        CAPTURE(name);
        const EngineSettings settings = monoSettings(engine);

        SUBCASE("a tee nobody used")
        {
            RecordingSink sink;
            std::string error;
            const std::unique_ptr<sidbuilder> tee =
                wrapWithWriteTee(makeBuilder(settings, error), sink);
            REQUIRE(tee != nullptr);
            CHECK(tee->usedDevices() == 0);
        }

        SUBCASE("the builder goes with its chips still locked")
        {
            // The usual end: sidplayfp's destructor doesn't unlock, so the tee's destructor
            // deletes its chips, and each returns its own to the wrapped builder first.
            RecordingSink sink;
            Rig rig(file, settings, &sink);
            rig.render(1000);
            CHECK(rig.builder().usedDevices() == 2);
            CHECK(innerBuilder(rig.builder()).usedDevices() == 2);
        }

        SUBCASE("load() and config() again unlock the chips and lock new ones")
        {
            RecordingSink sink;
            Rig rig(file, settings, &sink);
            rig.render(1000);
            for (int i = 0; i < 2; ++i) {
                rig.load();
                CHECK(rig.builder().usedDevices() == 2);
                CHECK(innerBuilder(rig.builder()).usedDevices() == 2);
                rig.render(1000);
                rig.reconfigure();
                CHECK(rig.builder().usedDevices() == 2);
                CHECK(innerBuilder(rig.builder()).usedDevices() == 2);
                rig.render(1000);
            }
            // The new chips number from 0 again.
            CHECK(rig.shadow(0).has_value());
            CHECK(rig.shadow(1).has_value());
            CHECK(!rig.shadow(2).has_value());
        }
    }
}

} // namespace
} // namespace flipsid
