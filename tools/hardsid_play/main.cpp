// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
// hardsid_play: plays a .sid file on a HardSID 4U (DESIGN §7.3). The emulated C64 runs in
// libsidplayfp, the write tee hands over every SID register write, the clock adapter puts
// them on the unit's clock, and the HardSID driver sends them. The stepping stone before
// the player's own SID-out service: the same tee, adapter, sequences and driver, with one
// thread and the unit as the only pacer in place of the scheduler and the audio clock.
//
// A manual check on real hardware, like hardsid_probe, whose simulated unit, trace and
// stop handler it shares. Built with the tests so it keeps compiling; never installed or
// shipped. --dry-run plays into the simulated unit with no USB I/O at all.

#include "probe.h"
#include "utf8_args.h"

#include <flipsid/engines/engine_factory.h>
#include <flipsid/engines/engine_settings.h>
#include <flipsid/engines/sid_write_sink.h>
#include <flipsid/hardsid/device.h>
#include <flipsid/hardsid/protocol.h>
#include <flipsid/hardsid/transport.h>
#include <flipsid/player/c64_roms.h>
#include <flipsid/player/tune_files.h>
#include <flipsid/sidout/clock_adapter.h>
#include <flipsid/sidout/device_op.h>
#include <flipsid/sidout/sequences.h>
#include <flipsid/sidout/write_ops.h>

#include <sidplayfp/SidConfig.h>
#include <sidplayfp/SidInfo.h>
#include <sidplayfp/SidTune.h>
#include <sidplayfp/SidTuneInfo.h>
#include <sidplayfp/sidbuilder.h>
#include <sidplayfp/sidplayfp.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::play {
namespace {

using hardsid::DeviceResult;
using hardsid::DeviceState;
using sidout::DeviceOp;
using sidout::TuneWrite;

constexpr int exitOk = 0;
constexpr int exitFail = 1;
constexpr int exitUsage = 2;
constexpr int exitNotSilenced = 3;
constexpr int exitSignal = 130;

// As the player's sessions: about 5 ms of emulation a play() call.
constexpr unsigned eventsPerChunk = 5000;
// Between two tries while the unit is busy, and while the emulation is far enough ahead.
constexpr std::int64_t waitUs = 2000;

struct Options {
    bool help = false;
    bool dryRun = false;
    bool verbose = false;
    bool raw = false;
    std::string file;
    std::string roms;
    std::string port;
    unsigned subtune = 0;  // 0: the tune's start song
    double seconds = -1.0; // below 0: until stopped
    // Sockets as numbered on the unit, 1-4, for the tune's chips 1-3; 0: none.
    std::array<unsigned, sidout::maxChips> sockets{};
    double deviceHz = sidout::defaultDeviceHz;
    Engine engine = Engine::ReSidFp;
    double leadMs = 100.0;
    double packageMs = 15.0;
    hardsid::PackageShape shape = hardsid::PackageShape::A;
};

void printUsage()
{
    std::printf(
        "hardsid_play: plays a .sid file on a HardSID 4U.\n"
        "\n"
        "  hardsid_play [options] FILE.sid\n"
        "\n"
        "The emulated C64 runs here; every SID register write goes to the unit, timed on the\n"
        "unit's own clock. No sound comes from this computer.\n"
        "\n"
        "  --socket N       the socket (1-4) of the tune's first SID. Mandatory\n"
        "  --socket2 N      the socket of a 2SID tune's second SID\n"
        "  --socket3 N      the socket of a 3SID tune's third SID\n"
        "                   (a SID without a socket is dropped, with a notice)\n"
        "  --subtune N      the subtune to play (default: the tune's start song)\n"
        "  --seconds S      stop after S seconds of the tune (default: play until Ctrl-C)\n"
        "  --raw            no pitch correction: the tune's own frequency values, 26 cents\n"
        "                   sharp for a PAL tune at 1 MHz. The tempo is always corrected\n"
        "  --device-hz F    the unit's clock in Hz (default 1000000)\n"
        "  --engine E       resid, residfp, lankila or residfp-grue (default residfp): the\n"
        "                   emulation behind the tune's own register reads; it isn't heard\n"
        "  --lead-ms M      how far the emulation is kept ahead of the unit (default 100)\n"
        "  --package-ms P   a package holds at most this much of the timeline (default 15)\n"
        "  --shape S        a, b or vendor: the package layout (default a)\n"
        "  --roms DIR       the C64 ROMs (default: assets/roms of the source tree). RSID and\n"
        "                   BASIC tunes need them\n"
        "  --port P         the unit's USB location, as 'hardsid_probe list' prints it\n"
        "  --dry-run        NO USB: plays into a simulated unit on a virtual clock, as fast\n"
        "                   as the emulation renders, and prints the same statistics\n"
        "  --verbose        prints every USB transfer\n"
        "  --help           this text\n"
        "\n"
        "Every second: tune time, writes in that second, packages sent, packages in the unit,\n"
        "how often the unit was busy, late writes (due before the unit's position when they\n"
        "were handed over), underruns (the unit ran down to its last package), and writes\n"
        "lost to a full buffer here.\n"
        "\n"
        "Ctrl-C stops: what is queued is dropped and the chips are left silent, $18 = 0.\n"
        "Exit codes: 0 played, 1 failed, 2 usage, 3 COULD NOT SILENCE THE UNIT, 130 stopped\n"
        "by a signal. If a note is left sounding: 'hardsid_probe silence'.\n");
}

// --- The command line ---------------------------------------------------------------------

bool parseUnsigned(const char* text, unsigned long least, unsigned long most, unsigned& out)
{
    if (!text || *text == '\0' || *text == '-') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const unsigned long value = std::strtoul(text, &end, 10);
    if (errno != 0 || *end != '\0' || value < least || value > most) {
        return false;
    }
    out = static_cast<unsigned>(value);
    return true;
}

bool parseDouble(const char* text, double least, double most, double& out)
{
    if (!text || *text == '\0') {
        return false;
    }
    char* end = nullptr;
    const double value = std::strtod(text, &end);
    if (*end != '\0' || !(value >= least) || !(value <= most)) {
        return false;
    }
    out = value;
    return true;
}

bool parseEngine(std::string_view text, Engine& out)
{
    if (text == "resid") {
        out = Engine::ReSid;
    } else if (text == "residfp") {
        out = Engine::ReSidFp;
    } else if (text == "lankila") {
        out = Engine::Lankila;
    } else if (text == "residfp-grue") {
        out = Engine::Grue;
    } else {
        return false;
    }
    return true;
}

bool parseShape(std::string_view text, hardsid::PackageShape& out)
{
    if (text == "a" || text == "A") {
        out = hardsid::PackageShape::A;
    } else if (text == "b" || text == "B") {
        out = hardsid::PackageShape::B;
    } else if (text == "vendor") {
        out = hardsid::PackageShape::Stream;
    } else {
        return false;
    }
    return true;
}

bool parse(int argc, char* argv[], Options& options)
{
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : nullptr;
        bool took = true;
        bool ok = true;

        if (arg == "--help" || arg == "-h") {
            options.help = true;
            took = false;
        } else if (arg == "--dry-run") {
            options.dryRun = true;
            took = false;
        } else if (arg == "--verbose") {
            options.verbose = true;
            took = false;
        } else if (arg == "--raw") {
            options.raw = true;
            took = false;
        } else if (arg == "--socket") {
            ok = parseUnsigned(value, 1, sidout::maxSockets, options.sockets[0]);
        } else if (arg == "--socket2") {
            ok = parseUnsigned(value, 1, sidout::maxSockets, options.sockets[1]);
        } else if (arg == "--socket3") {
            ok = parseUnsigned(value, 1, sidout::maxSockets, options.sockets[2]);
        } else if (arg == "--subtune") {
            ok = parseUnsigned(value, 1, 256, options.subtune);
        } else if (arg == "--seconds") {
            ok = parseDouble(value, 0.001, 86'400.0, options.seconds);
        } else if (arg == "--device-hz") {
            ok = parseDouble(value, sidout::minDeviceHz, sidout::maxDeviceHz, options.deviceHz);
        } else if (arg == "--lead-ms") {
            ok = parseDouble(value, 5.0, 2000.0, options.leadMs);
        } else if (arg == "--package-ms") {
            ok = parseDouble(value, 1.0, 250.0, options.packageMs);
        } else if (arg == "--engine") {
            ok = value && parseEngine(value, options.engine);
        } else if (arg == "--shape") {
            ok = value && parseShape(value, options.shape);
        } else if (arg == "--roms" || arg == "--port") {
            ok = value != nullptr;
            if (ok) {
                (arg == "--roms" ? options.roms : options.port) = value;
            }
        } else if (!arg.empty() && arg[0] != '-' && options.file.empty()) {
            options.file = arg;
            took = false;
        } else {
            std::fprintf(stderr, "Unknown argument '%s'.\n", arg.c_str());
            return false;
        }
        if (!ok) {
            std::fprintf(stderr, "Bad or missing value for %s.\n", arg.c_str());
            return false;
        }
        if (took) {
            ++i;
        }
    }
    if (options.help) {
        return true;
    }
    if (options.file.empty()) {
        std::fprintf(stderr, "No .sid file given.\n");
        return false;
    }
    if (options.sockets[0] == 0) {
        std::fprintf(stderr, "--socket N is mandatory: the socket (1-4) the tune's first SID "
                             "plays on.\n");
        return false;
    }
    for (unsigned a = 0; a < sidout::maxChips; ++a) {
        for (unsigned b = a + 1; b < sidout::maxChips; ++b) {
            if (options.sockets[a] != 0 && options.sockets[a] == options.sockets[b]) {
                std::fprintf(stderr, "Socket %u is given to two SIDs.\n", options.sockets[a]);
                return false;
            }
        }
    }
    return true;
}

// --- The tune -----------------------------------------------------------------------------

// Gets the writes of one play() call. Fixed in size, because onWrite() runs inside the
// emulation: a chunk is 5,000 scheduler events and so can't hold more writes than that.
class WriteBuffer final : public SidWriteSink {
public:
    static constexpr std::size_t capacity = 16'384;

    WriteBuffer() : writes_(capacity) {}

    void onWrite(unsigned chip, std::int64_t cycle, std::uint8_t reg,
                 std::uint8_t value) noexcept override
    {
        if (size_ == capacity) {
            ++overflows_;
            return;
        }
        writes_[size_++] = TuneWrite{cycle, static_cast<std::uint8_t>(chip), reg, value};
    }

    std::span<const TuneWrite> writes() const noexcept { return {writes_.data(), size_}; }
    void clear() noexcept { size_ = 0; }
    std::uint64_t overflows() const noexcept { return overflows_; }

private:
    std::vector<TuneWrite> writes_;
    std::size_t size_ = 0;
    std::uint64_t overflows_ = 0;
};

// The C64 model libsidplayfp set up, from its speed string ("50 Hz VBI (PAL)", "CIA
// (NTSC)", "60 Hz VBI (PAL FIXED)"), as the player's sessions read it.
sidout::C64Clock clockOf(const sidplayfp& engine, const SidTuneInfo& tune)
{
    const char* speed = engine.info().speedString();
    const std::string_view text(speed != nullptr ? speed : "");
    const auto open = text.rfind('(');
    if (open != std::string_view::npos) {
        const std::string_view model = text.substr(open + 1);
        if (model.starts_with("NTSC")) {
            return sidout::C64Clock::Ntsc;
        }
        if (model.starts_with("PAL")) {
            return sidout::C64Clock::Pal;
        }
    }
    return tune.clockSpeed() == SidTuneInfo::CLOCK_NTSC ? sidout::C64Clock::Ntsc
                                                        : sidout::C64Clock::Pal;
}

double wallSeconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// --- The player ---------------------------------------------------------------------------

class Player {
public:
    explicit Player(const Options& options) : options_(options), ops_(2 * WriteBuffer::capacity + 1) {}
    ~Player() { finish(); }

    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    bool loadTune();
    bool openDevice();
    // Plays until the time is up, a stop is requested or something fails.
    bool run();
    // Silence and close. Returns the exit code for how the unit was left.
    int finish();
    void printSummary() const;

private:
    template <typename Call> bool retry(Call&& call, bool ignoreStop);
    bool submitOne(const DeviceOp& op, bool ignoreStop);
    bool flushPackage(bool ignoreStop);
    bool play(const DeviceOp& op);
    void track(std::int64_t nowUs) noexcept;
    double estimate(std::int64_t nowUs) const noexcept;
    bool waitForLead();
    bool silence();
    void explain(DeviceResult result) const;
    void printSecond();

    Options options_;

    // The tune and its emulation. The builder goes after the engine that uses its chips.
    TuneFiles files_;
    std::unique_ptr<SidTune> tune_;
    WriteBuffer sink_;
    std::unique_ptr<sidbuilder> builder_;
    std::unique_ptr<sidplayfp> engine_;
    sidout::ClockAdapter adapter_;
    sidout::ChipSockets chipSockets_{sidout::noSocket, sidout::noSocket, sidout::noSocket};
    std::array<bool, sidout::maxSockets> usedSockets_{};
    std::vector<DeviceOp> ops_;
    double c64Hz_ = 0.0;
    std::int64_t startCycle_ = 0;
    std::int64_t endCycle_ = 0;
    double renderWall_ = 0.0;

    // The unit, or the simulated one.
    probe::VirtualClock virtualClock_;
    hardsid::DeviceClock* clock_ = nullptr;
    std::unique_ptr<hardsid::UsbHost> host_;
    std::unique_ptr<hardsid::UsbTransport> real_;
    std::unique_ptr<probe::SimulatedUnit> simulated_;
    std::unique_ptr<probe::TraceTransport> trace_;
    std::unique_ptr<hardsid::HardSidDevice> device_;
    probe::RateMeter meter_;
    bool opened_ = false;
    bool finished_ = false;
    int finishCode_ = exitOk;
    bool failed_ = false;

    // What each socket's chip last got, for the gate-only silence.
    std::array<std::array<std::uint8_t, sidout::sidRegisterCount>, sidout::maxSockets> image_{};

    // The timeline, in device cycles on the driver's count (DeviceStats::cyclesSent):
    // where playing started, and how far the ops handed over reach.
    std::uint64_t base_ = 0;
    std::uint64_t timeline_ = 0;
    std::uint64_t inPackage_ = 0;
    std::uint64_t spanCycles_ = 0;
    double leadCycles_ = 0.0;

    // Where the unit is: the last package boundary seen, and the host time it was seen at.
    bool anchored_ = false;
    std::uint64_t anchorCycles_ = 0;
    std::int64_t anchorUs_ = 0;
    std::uint64_t seenReads_ = 0;
    std::uint64_t seenPackages_ = 0;
    std::uint64_t seenCyclesSent_ = 0;
    std::uint64_t seenPosition_ = 0;
    std::int64_t firstSendUs_ = -1;
    std::int64_t lastSendUs_ = -1;
    bool playing_ = false;
    bool primed_ = false;
    bool low_ = false;

    // Counters.
    std::uint64_t writes_ = 0;       // device writes handed over
    std::uint64_t tuneWrites_ = 0;   // the tune's own
    std::uint64_t dropped_ = 0;      // of chips without a socket
    std::uint64_t late_ = 0;
    std::uint64_t underruns_ = 0;
    std::uint64_t timeouts_ = 0;
    std::uint64_t basePackages_ = 0;
    std::uint64_t baseBusy_ = 0;
    unsigned mostInUnit_ = 0;
    // The second being counted.
    std::uint64_t second_ = 0;
    std::uint64_t secondWrites_ = 0;
    std::uint64_t secondPackages_ = 0;
    std::uint64_t peakWrites_ = 0;
    std::uint64_t peakPackages_ = 0;
};

bool Player::loadTune()
{
    std::string error;
    if (!readTuneFile(options_.file, files_, error)) {
        std::fprintf(stderr, "FAIL: can't read %s: %s\n", options_.file.c_str(), error.c_str());
        return false;
    }
    tune_ = parseTune(files_, error);
    if (!tune_) {
        std::fprintf(stderr, "FAIL: %s isn't a tune libsidplayfp knows: %s\n",
                     options_.file.c_str(), error.c_str());
        return false;
    }
    const SidTuneInfo& header = *tune_->getInfo();
    if (options_.subtune > header.songs()) {
        std::fprintf(stderr, "FAIL: the tune has %u subtunes, not %u.\n", header.songs(),
                     options_.subtune);
        return false;
    }
    tune_->selectSong(options_.subtune);
    const SidTuneInfo& info = *tune_->getInfo();

    // The ROMs: flipSID's own, beside the sources this was built from, unless told.
    const std::string romFolder =
        options_.roms.empty() ? findBundledRoms({FLIPSID_SOURCE_DIR "/assets/roms", "assets/roms"})
                              : options_.roms;
    const C64Roms roms = loadC64Roms(romFolder);
    const bool rsid = info.compatibility() == SidTuneInfo::COMPATIBILITY_R64;
    const bool basic = info.compatibility() == SidTuneInfo::COMPATIBILITY_BASIC;
    if ((rsid || basic) && (!roms.kernal.present() || (basic && !roms.basic.present()))) {
        std::fprintf(stderr,
                     "FAIL: this is %s tune, which needs the C64's %s, and %s has %s.\n"
                     "      Give the folder with --roms DIR (VICE's data folder will do).\n",
                     basic ? "a BASIC" : "an RSID", basic ? "KERNAL and BASIC ROMs" : "KERNAL ROM",
                     romFolder.empty() ? "no ROM folder was found: assets/roms" : romFolder.c_str(),
                     romFolder.empty() ? "to be beside the sources" : "none");
        for (const std::string& problem : roms.problems) {
            std::fprintf(stderr, "      %s\n", problem.c_str());
        }
        return false;
    }

    EngineSettings settings;
    settings.sound = defaultSound(options_.engine);
    // Nobody hears the emulation: the cheaper sampling, in mono.
    settings.sound.sampling = Sampling::Interpolate;
    settings.stereo = false;
    settings.sampleRate = 44'100;
    builder_ = makeBuilder(settings, error);
    if (!builder_) {
        std::fprintf(stderr, "FAIL: no engine: %s\n", error.c_str());
        return false;
    }
    builder_ = wrapWithWriteTee(std::move(builder_), sink_);
    SidConfig config = makeSidConfig(settings, builder_.get());
    // libsidplayfp's default is a random delay; a fixed one makes two runs alike.
    config.powerOnDelay = 0;

    engine_ = std::make_unique<sidplayfp>();
    if (roms.any()) {
        engine_->setRoms(roms.kernal.present() ? roms.kernal.data.data() : nullptr,
                         roms.basic.present() ? roms.basic.data.data() : nullptr,
                         roms.chargen.present() ? roms.chargen.data.data() : nullptr);
    }
    if (!engine_->config(config) || !engine_->load(tune_.get())) {
        std::fprintf(stderr, "FAIL: libsidplayfp: %s\n", engine_->error());
        return false;
    }
    applyAfterLoad(*engine_, *builder_, settings);
    if (!teeHealthy(*builder_)) {
        std::fprintf(stderr, "FAIL: the engine made no chip for one of the tune's SIDs.\n");
        return false;
    }

    const sidout::C64Clock clock = clockOf(*engine_, info);
    if (!adapter_.configure(clock, options_.deviceHz,
                            options_.raw ? sidout::PitchMode::Raw : sidout::PitchMode::Corrected)) {
        std::fprintf(stderr, "FAIL: --device-hz is out of range.\n");
        return false;
    }
    const sidout::ClockRational rational = sidout::c64ClockHz(clock);
    c64Hz_ = static_cast<double>(rational.numerator) / static_cast<double>(rational.denominator);

    const auto text = [&info](unsigned index) {
        const char* line = index < info.numberOfInfoStrings() ? info.infoString(index) : nullptr;
        return line != nullptr && *line != '\0' ? line : "?";
    };
    std::printf("Tune:    %s\n", text(0));
    std::printf("Author:  %s\n", text(1));
    std::printf("Subtune: %u of %u, %s%s\n", info.currentSong(), info.songs(),
                rsid ? "RSID" : (basic ? "BASIC" : "PSID"),
                roms.any() ? "" : " (no C64 ROMs loaded)");
    std::printf("Clock:   %s, %.3f Hz (%s). Unit: %.3f Hz, so delays x %.7f.\n",
                clock == sidout::C64Clock::Ntsc ? "NTSC" : "PAL", c64Hz_,
                engine_->info().speedString(), adapter_.deviceHz(), adapter_.deviceHz() / c64Hz_);

    const unsigned chips = std::min<unsigned>(engine_->info().numberOfSIDs(), sidout::maxChips);
    for (unsigned chip = 0; chip < chips; ++chip) {
        const char* model =
            engine_->info().sidModel(chip) == SidTuneInfo::SIDMODEL_8580 ? "8580" : "6581";
        if (options_.sockets[chip] == 0) {
            std::printf("SID %u:   %s -> NO SOCKET: its writes are dropped (--socket%u N).\n",
                        chip + 1, model, chip + 1);
            continue;
        }
        chipSockets_[chip] = static_cast<std::uint8_t>(options_.sockets[chip] - 1);
        usedSockets_[chipSockets_[chip]] = true;
        std::printf("SID %u:   %s -> socket %u (what is in the socket isn't known here).\n",
                    chip + 1, model, options_.sockets[chip]);
    }
    for (unsigned chip = chips; chip < sidout::maxChips; ++chip) {
        if (options_.sockets[chip] != 0) {
            std::printf("Note:    --socket%u isn't used: the tune has %u SID%s.\n", chip + 1, chips,
                        chips == 1 ? "" : "s");
        }
    }
    if (options_.raw) {
        std::printf("Pitch:   raw registers: %+.1f cents off at this unit's clock.\n",
                    1200.0 * std::log2(adapter_.deviceHz() / c64Hz_));
    } else {
        std::printf("Pitch:   corrected (frequency registers x %.7f; A4 7493 -> %u).\n",
                    c64Hz_ / adapter_.deviceHz(), adapter_.scaleFrequency(7493));
    }
    std::printf("Engine:  %s. Lead %.0f ms, packages of %.0f ms at most.\n\n",
                engineName(options_.engine).data(), options_.leadMs, options_.packageMs);
    return true;
}

void Player::explain(DeviceResult result) const
{
    switch (result) {
    case DeviceResult::Ok:
        break;
    case DeviceResult::Gone:
        std::printf("NOT CONNECTED: no HardSID 4U%s%s (USB: %s).\n",
                    options_.port.empty() ? "" : " at port ", options_.port.c_str(),
                    hardsid::usbResultName(device_->lastUsbResult()));
        break;
    case DeviceResult::InUse:
        std::printf("IN USE: another program has the unit (USB: %s at the claim).\n",
                    hardsid::usbResultName(device_->lastUsbResult()));
        break;
    case DeviceResult::Failed:
        std::printf("FAILED: %s (USB: %s).\n", hardsid::deviceFailureText(device_->failure()),
                    hardsid::usbResultName(device_->lastUsbResult()));
        break;
    case DeviceResult::Busy:
    case DeviceResult::Timeout:
    case DeviceResult::NotOpen:
        std::printf("FAILED: %s.\n", hardsid::deviceResultName(result));
        break;
    }
}

bool Player::openDevice()
{
    if (options_.dryRun) {
        // This branch makes no USB host, so nothing is listed, opened or sent to: the
        // simulated unit is the only transport there is.
        clock_ = &virtualClock_;
        simulated_ = std::make_unique<probe::SimulatedUnit>(virtualClock_);
        trace_ = std::make_unique<probe::TraceTransport>(*simulated_, *clock_, options_.verbose);
    } else {
        clock_ = &hardsid::steadyDeviceClock();
        std::string error;
        host_ = hardsid::createUsbHost(error);
        if (!host_) {
            std::fprintf(stderr, "FAIL: the USB layer didn't start: %s\n", error.c_str());
            return false;
        }
        real_ = host_->transport(options_.port);
        trace_ = std::make_unique<probe::TraceTransport>(*real_, *clock_, options_.verbose);
    }
    device_ = std::make_unique<hardsid::HardSidDevice>(*trace_, *clock_);
    // Only the open, the command blocks and failures are printed, unless --verbose.
    trace_->budget(0, 0);

    hardsid::OpenParams params;
    params.shape = options_.shape;
    params.sockets = usedSockets_;
    DeviceResult result = device_->open(params);
    if (result != DeviceResult::Ok) {
        explain(result);
        return false;
    }
    opened_ = true;
    // The reset has to be through before the tune's first write: the timeline starts on an
    // idle unit, and the reset's 40 ms wait isn't part of the tune.
    result = device_->waitEmpty(1000);
    if (result != DeviceResult::Ok) {
        std::printf("FAIL: the reset didn't play out within a second.\n");
        explain(result);
        return false;
    }
    std::printf("Open sequence done: configuration %s; mode block %s; abort block %s; sockets "
                "reset, $18 = 0.\n\n",
                device_->configurationWasSet() ? "set to 1" : "was 1 already",
                device_->lastModeUs() >= 0 ? "sent" : "not needed",
                device_->lastAbortUs() >= 0 ? "sent" : "not needed");
    return true;
}

// Looks at what the last device call learned. Called after every one.
void Player::track(std::int64_t nowUs) noexcept
{
    const hardsid::DeviceStats& stats = device_->stats();
    // Only the tune counts: the abort and the silence at the end move the position in
    // jumps and leave the unit idle on purpose.
    if (!playing_) {
        return;
    }
    if (stats.statusReads != seenReads_) {
        seenReads_ = stats.statusReads;
        meter_.sample(device_->lastStatus(), device_->position(), device_->queueEmpty(), nowUs);
        const unsigned inUnit = device_->packagesInUnit();
        mostInUnit_ = std::max(mostInUnit_, inUnit);
        // One package or none left while the tune plays: the unit is about to run empty, or
        // has. Counted once for each time it gets there.
        const bool low = inUnit <= 1;
        // Primed by the lead being reached, or, for a host too slow to ever reach it, by
        // twice the lead's worth of the tune having been handed over (run 17).
        if (!primed_ && static_cast<double>(timeline_ - base_) >= 2.0 * leadCycles_) {
            primed_ = true;
        }
        if (primed_ && low && !low_) {
            ++underruns_;
        }
        low_ = low;
    }
    // The driver's position steps when the play cursor does: a package boundary, seen now.
    if (anchored_ && device_->position() != seenPosition_) {
        anchorCycles_ = device_->position();
        anchorUs_ = nowUs;
    }
    seenPosition_ = device_->position();
    if (stats.packagesSent != seenPackages_) {
        const std::uint64_t sent = stats.packagesSent - seenPackages_;
        // Packages that found the unit idle start executing as they land: the timeline goes
        // on from here, however long the unit sat waiting.
        if (!anchored_ || device_->reckonedPending() <= sent) {
            anchored_ = true;
            anchorCycles_ = seenCyclesSent_;
            anchorUs_ = nowUs;
        }
        secondPackages_ += sent;
        seenPackages_ = stats.packagesSent;
        if (firstSendUs_ < 0) {
            firstSendUs_ = nowUs;
        }
        lastSendUs_ = nowUs;
    }
    seenCyclesSent_ = stats.cyclesSent;
}

// The unit's position on the timeline now, by the host's clock from the last package
// boundary seen. A boundary is seen up to one status read after it happened, so this lags
// by that (a package's length at most) and never leads. It runs on past what was sent:
// where the unit would be if it had been fed, which is what a late write is measured by.
double Player::estimate(std::int64_t nowUs) const noexcept
{
    if (!anchored_) {
        return static_cast<double>(base_);
    }
    return static_cast<double>(anchorCycles_)
           + static_cast<double>(nowUs - anchorUs_) * adapter_.deviceHz() / 1e6;
}

template <typename Call> bool Player::retry(Call&& call, bool ignoreStop)
{
    std::int64_t busySinceUs = -1;
    std::int64_t limitUs = 0;
    for (;;) {
        if (!ignoreStop && probe::stopRequested()) {
            return false;
        }
        const DeviceResult result = call();
        const std::int64_t now = clock_->nowUs();
        track(now);
        if (result == DeviceResult::Ok) {
            return true;
        }
        if (result == DeviceResult::Busy) {
            // The unit holds eight packages: one of them ends before long, or it is stuck.
            if (busySinceUs < 0) {
                busySinceUs = now;
                limitUs = 3'000'000 + static_cast<std::int64_t>(device_->queuedCycles());
            } else if (now - busySinceUs > limitUs) {
                std::printf("FAIL: the unit stayed busy for %.1f s: its queue isn't draining "
                            "(%u packages in the unit).\n",
                            static_cast<double>(now - busySinceUs) / 1e6, device_->packagesInUnit());
                failed_ = true;
                return false;
            }
            clock_->sleepUs(waitUs);
            continue;
        }
        if (result == DeviceResult::Timeout) {
            // Nothing went out. The driver gives up at the third in a row.
            ++timeouts_;
            continue;
        }
        explain(result);
        failed_ = true;
        return false;
    }
}

bool Player::submitOne(const DeviceOp& op, bool ignoreStop)
{
    const bool sent = retry(
        [this, &op] { return device_->submit(std::span<const DeviceOp>(&op, 1)).result; },
        ignoreStop);
    if (sent && op.write && sidout::isValid(op)) {
        image_[op.socket][op.reg] = op.value;
    }
    return sent;
}

bool Player::flushPackage(bool ignoreStop)
{
    inPackage_ = 0;
    return retry([this] { return device_->flush(); }, ignoreStop);
}

// One op of the tune: into the open package, which is closed and sent when it holds
// --package-ms of the timeline (or is full, which the driver sees to).
bool Player::play(const DeviceOp& op)
{
    DeviceOp rest = op;
    // The vendor's shape has no package ends of ours: a package goes when it is full.
    const bool spans = options_.shape != hardsid::PackageShape::Stream;
    while (spans && rest.delay != 0 && inPackage_ + rest.delay > spanCycles_) {
        const std::uint64_t room = spanCycles_ > inPackage_ ? spanCycles_ - inPackage_ : 0;
        if (room >= hardsid::minDelay) {
            if (rest.delay - room < (rest.write ? hardsid::minWriteDelay : hardsid::minDelay)) {
                // Splitting would leave a remainder under the floor, which the encoder would
                // have to pad: let this package run that little over instead.
                break;
            }
            if (!submitOne(sidout::delayOp(static_cast<std::uint32_t>(room)), false)) {
                return false;
            }
            timeline_ += room;
            rest.delay -= static_cast<std::uint32_t>(room);
        }
        if (!flushPackage(false)) {
            return false;
        }
    }
    const std::uint64_t packagesBefore = device_->stats().packagesSent;
    if (!submitOne(rest, false)) {
        return false;
    }
    // A package that filled up went out without this op, which opens the next one.
    inPackage_ = device_->stats().packagesSent != packagesBefore ? rest.delay
                                                                 : inPackage_ + rest.delay;
    timeline_ += rest.delay;
    if (rest.write) {
        ++writes_;
        ++secondWrites_;
        if (anchored_ && static_cast<double>(timeline_) < estimate(clock_->nowUs())) {
            ++late_;
        }
    }
    return true;
}

// Holds the emulation back while it is --lead-ms ahead of the unit. No status is read
// for this: the position is reckoned from the last package boundary.
bool Player::waitForLead()
{
    for (;;) {
        if (probe::stopRequested()) {
            return false;
        }
        const double position = estimate(clock_->nowUs());
        if (static_cast<double>(timeline_) - position <= leadCycles_) {
            return true;
        }
        primed_ = true;
        // What the open package holds is no lead to the unit. Normally that is under
        // --package-ms; with the vendor's shape it can be everything, so it goes out when
        // the unit itself has less than half the lead.
        if (device_->hasUnsent()
            && static_cast<double>(device_->stats().cyclesSent) - position < leadCycles_ / 2.0) {
            if (!flushPackage(false)) {
                return false;
            }
            continue;
        }
        clock_->sleepUs(waitUs);
    }
}

void Player::printSecond()
{
    const hardsid::DeviceStats& stats = device_->stats();
    const double leadMs =
        (static_cast<double>(timeline_) - estimate(clock_->nowUs())) * 1000.0 / adapter_.deviceHz();
    std::printf("%6llu s  writes/s %6llu  packages %7llu (+%llu)  in unit %u  busy %llu  "
                "late %llu  underruns %llu  overflows %llu  lead %.0f ms\n",
                static_cast<unsigned long long>(second_ + 1),
                static_cast<unsigned long long>(secondWrites_),
                static_cast<unsigned long long>(stats.packagesSent - basePackages_),
                static_cast<unsigned long long>(secondPackages_), device_->packagesInUnit(),
                static_cast<unsigned long long>(stats.busy - baseBusy_),
                static_cast<unsigned long long>(late_), static_cast<unsigned long long>(underruns_),
                static_cast<unsigned long long>(sink_.overflows()), leadMs);
    peakWrites_ = std::max(peakWrites_, secondWrites_);
    peakPackages_ = std::max(peakPackages_, secondPackages_);
    secondWrites_ = 0;
    secondPackages_ = 0;
    ++second_;
}

bool Player::run()
{
    const hardsid::DeviceStats& stats = device_->stats();
    base_ = stats.cyclesSent;
    timeline_ = base_;
    basePackages_ = stats.packagesSent;
    baseBusy_ = stats.busy;
    seenReads_ = stats.statusReads;
    seenPackages_ = stats.packagesSent;
    seenCyclesSent_ = stats.cyclesSent;
    seenPosition_ = device_->position();
    spanCycles_ = static_cast<std::uint64_t>(options_.packageMs * adapter_.deviceHz() / 1000.0);
    leadCycles_ = options_.leadMs * adapter_.deviceHz() / 1000.0;
    const double endCycles = options_.seconds > 0.0 ? options_.seconds * adapter_.deviceHz() : -1.0;
    const double cyclesPerSecond = adapter_.deviceHz();

    // The tune's timeline starts where the emulation stands now: the first op's delay is
    // the time from here to the tune's first write.
    startCycle_ = teeCycle(*builder_);
    endCycle_ = startCycle_;
    adapter_.start(startCycle_);
    setTeeLive(*builder_, true);
    playing_ = true;
    std::printf("Playing%s. Ctrl-C stops and silences.\n",
                options_.seconds > 0.0 ? "" : " until stopped");
    // The unit is idle, and whether its first delay after idle counts isn't known (DESIGN
    // §7.3, item 10): a throwaway one goes first, as the scheduler's priming will send.
    // (Of the write floor's length: the tune's first write may follow it at once.)
    if (!play(sidout::delayOp(hardsid::minWriteDelay))) {
        return !failed_;
    }

    for (;;) {
        if (!waitForLead()) {
            return !failed_;
        }
        // Stop once the unit has played that long, not once that much was rendered.
        if (endCycles > 0.0
            && estimate(clock_->nowUs()) - static_cast<double>(base_) >= endCycles) {
            return true;
        }

        sink_.clear();
        const double before = wallSeconds();
        const int produced = engine_->play(eventsPerChunk);
        renderWall_ += wallSeconds() - before;
        if (produced < 0) {
            std::printf("FAIL: the emulation stopped: %s\n", engine_->error());
            failed_ = true;
            return false;
        }
        // Where the emulation stands, exactly: the next chunk's first write can't be
        // before it, so the filler up to here never overshoots.
        endCycle_ = teeCycle(*builder_);

        std::span<const TuneWrite> writes = sink_.writes();
        tuneWrites_ += writes.size();
        for (;;) {
            const sidout::Conversion done =
                sidout::writesToOps(adapter_, chipSockets_, writes, endCycle_, ops_);
            dropped_ += done.dropped;
            for (std::size_t i = 0; i < done.ops; ++i) {
                if (!play(ops_[i])) {
                    return !failed_;
                }
            }
            if (done.filled) {
                break;
            }
            writes = writes.subspan(done.writes);
        }

        while (static_cast<double>(timeline_ - base_)
               >= static_cast<double>(second_ + 1) * cyclesPerSecond) {
            printSecond();
        }
    }
}

// Drops what is queued and leaves the mapped sockets silent, with $18 = 0, as on quit
// (DESIGN §7.3). Nothing here looks at the stop flag: this is what a stop asks for.
bool Player::silence()
{
    if (device_->state() != DeviceState::Ready) {
        return false;
    }
    // Forgets what wasn't sent, and sends the abort block when the unit got anything.
    if (device_->abort() != DeviceResult::Ok) {
        return false;
    }
    std::array<sidout::SocketState, sidout::maxSockets> states{};
    std::size_t count = 0;
    for (unsigned socket = 0; socket < sidout::maxSockets; ++socket) {
        if (usedSockets_[socket]) {
            states[count++] = sidout::socketStateFromImage(
                static_cast<std::uint8_t>(socket),
                std::span<const std::uint8_t, sidout::sidRegisterCount>(image_[socket]));
        }
    }
    const sidout::OpSequence sequence = sidout::silenceSequence(
        std::span<const sidout::SocketState>(states.data(), count), sidout::VolumeRegister::Zero);
    for (const DeviceOp& op : sequence) {
        if (!submitOne(op, true)) {
            return false;
        }
    }
    if (!flushPackage(true)) {
        return false;
    }
    // Empty by the cursors and by the reckoning: the cursors alone read the same while the
    // package with the silence in it still runs.
    return device_->waitEmpty(static_cast<unsigned>(1000 + sequence.cycles() / 1000))
           == DeviceResult::Ok;
}

int Player::finish()
{
    if (finished_) {
        return finishCode_;
    }
    finished_ = true;
    playing_ = false;
    if (builder_) {
        setTeeLive(*builder_, false);
    }
    if (!device_ || !opened_) {
        return finishCode_;
    }
    std::printf("\nLeaving the chips silent%s:\n",
                probe::stopRequested() ? " (stop requested)" : "");
    failed_ = false;
    bool silent = silence();
    if (!silent) {
        // The open sequence is a silence of its own: it aborts what is queued and resets
        // the sockets. It also is the only way back after a failure.
        std::printf("That didn't go through: opening the unit again, which aborts and resets.\n");
        hardsid::OpenParams params;
        params.shape = options_.shape;
        params.sockets = usedSockets_;
        silent = device_->open(params) == DeviceResult::Ok
                 && device_->waitEmpty(1000) == DeviceResult::Ok;
    }
    device_->close();
    if (silent) {
        std::printf("Chips silent: queue dropped, silence sequence executed, $18 = 0.\n");
    } else {
        std::printf("\n"
                    "*** COULD NOT SILENCE THE UNIT. ***\n"
                    "*** If a note still sounds: run 'hardsid_probe silence', or switch the "
                    "HardSID off. ***\n\n");
        finishCode_ = exitNotSilenced;
    }
    return finishCode_;
}

void Player::printSummary() const
{
    if (!device_ || !opened_) {
        return;
    }
    const hardsid::DeviceStats& stats = device_->stats();
    const double hz = adapter_.deviceHz();
    const double handed = static_cast<double>(timeline_ - base_) / hz;
    const double emulated = static_cast<double>(endCycle_ - startCycle_) / c64Hz_;
    const std::uint64_t packages = seenPackages_ - basePackages_;
    const auto count = [](std::uint64_t value) { return static_cast<unsigned long long>(value); };

    std::printf("\nSummary\n");
    std::printf("  Tune time handed to the driver: %.3f s (%.3f s emulated).\n", handed, emulated);
    if (handed > 0.0) {
        std::printf("  Writes: %llu of the tune, %llu to the unit (%.0f a second; the busiest "
                    "second had %llu).\n",
                    count(tuneWrites_), count(writes_), static_cast<double>(writes_) / handed,
                    count(std::max(peakWrites_, secondWrites_)));
        std::printf("  Packages: %llu (%.1f a second; the busiest second had %llu). Most in the "
                    "unit: %u.\n",
                    count(packages), static_cast<double>(packages) / handed,
                    count(std::max(peakPackages_, secondPackages_)), mostInUnit_);
    }
    std::printf("  Busy: %llu. Late writes: %llu. Underruns: %llu. Sink overflows: %llu. "
                "Transfer timeouts: %llu.\n",
                count(stats.busy - baseBusy_), count(late_), count(underruns_),
                count(sink_.overflows()), count(timeouts_));
    if (dropped_ != 0) {
        std::printf("  Writes dropped (SIDs without a socket): %llu.\n", count(dropped_));
    }
    if (adapter_.cyclesBehind() != 0) {
        std::printf("  Writes behind the filler: %llu, by %lld C64 cycles at worst. (Should be 0.)\n",
                    count(adapter_.cyclesBehind()), static_cast<long long>(adapter_.worstBehind()));
    }
    if (renderWall_ > 0.0) {
        std::printf("  Emulation: %.3f s of tune rendered in %.3f s: %.1f x real time.\n", emulated,
                    renderWall_, emulated / renderWall_);
    }
    // Between the first and the last package boundary seen, like the probe's `tail`.
    if (meter_.valid()) {
        const double rate = meter_.cyclesPerSecond();
        const double span = static_cast<double>(meter_.lastUs - meter_.firstUs);
        std::printf("  Unit clock: %llu device cycles in %.3f s of host time: %.1f a second, "
                    "%+.0f ppm from %.0f\n"
                    "              (good to about +-%.0f ppm: a boundary is seen up to %.1f ms "
                    "late)%s.\n",
                    count(meter_.lastPosition - meter_.firstPosition), span / 1e6, rate,
                    (rate / hz - 1.0) * 1e6, hz,
                    static_cast<double>(meter_.longestGapUs) / span * 1e6,
                    static_cast<double>(meter_.longestGapUs) / 1000.0,
                    underruns_ != 0 ? "; NOT VALID: the unit ran empty on the way" : "");
    }
    if (simulated_) {
        std::printf("  Simulated unit: %llu writes received, %u packages into a full ring "
                    "(must be 0).\n",
                    count(simulated_->writes()), simulated_->overfills());
    }
}

int runPlayer(const Options& options)
{
    if (options.dryRun) {
        std::printf("DRY RUN: no USB I/O. A simulated unit answers (a 16-slot ring at exactly "
                    "1 MHz, on a\nvirtual clock that only moves when this tool sleeps or "
                    "transfers), so the tune runs as\nfast as it renders. It shows what would "
                    "be sent; it makes no sound.\n\n");
    }
    Player player(options);
    if (!player.loadTune()) {
        return exitFail;
    }
    bool ok = player.openDevice();
    ok = ok && player.run();
    const int silenced = player.finish();
    player.printSummary();
    if (silenced != exitOk) {
        return silenced;
    }
    if (probe::stopRequested()) {
        return exitSignal;
    }
    return ok ? exitOk : exitFail;
}

} // namespace
} // namespace flipsid::play

int main(int argc, char* argv[])
{
    using namespace flipsid::play;

    flipsid::tools::Utf8Args args(argc, argv);
    Options options;
    if (!parse(args.argc(), args.argv(), options)) {
        std::fprintf(stderr, "Try 'hardsid_play --help'.\n");
        return exitUsage;
    }
    if (options.help) {
        printUsage();
        return exitOk;
    }
    // Line by line also into a pipe or a file, so a log is complete up to the moment
    // something went wrong.
#if defined(_WIN32)
    // The Windows runtime has no line buffering: unbuffered.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
#else
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
#endif
    flipsid::probe::installStopHandler();
    try {
        return runPlayer(options);
    } catch (const std::exception& error) {
        // The player's destructor has silenced the chips on the way here.
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return exitFail;
    }
}
