// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include "worker.h"

#include <flipsid/log/log.h>

#include <sidplayfp/SidTune.h>
#include <sidplayfp/SidTuneInfo.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <cinttypes>
#include <exception>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace flipsid::player_detail {
namespace {

// PSID strings are ISO-8859-1 in practice (HVSC has names like "Søren"); the UI is UTF-8.
// Trailing padding only; a leading space may be the author's (library's headerString()).
std::string trimSpaces(std::string text)
{
    const std::size_t last = text.find_last_not_of(' ');
    text.resize(last == std::string::npos ? 0 : last + 1);
    return text;
}

std::string latin1ToUtf8(const char* text)
{
    std::string out;
    if (text == nullptr) {
        return out;
    }
    for (const char* p = text; *p != '\0'; ++p) {
        const auto c = static_cast<unsigned char>(*p);
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

TuneInfo::Chip chipFrom(SidTuneInfo::model_t model)
{
    switch (model) {
    case SidTuneInfo::SIDMODEL_6581:
        return TuneInfo::Chip::Mos6581;
    case SidTuneInfo::SIDMODEL_8580:
        return TuneInfo::Chip::Mos8580;
    case SidTuneInfo::SIDMODEL_ANY:
        return TuneInfo::Chip::Any;
    default:
        return TuneInfo::Chip::Unknown;
    }
}

TuneInfo::Clock clockFrom(SidTuneInfo::clock_t clock)
{
    switch (clock) {
    case SidTuneInfo::CLOCK_PAL:
        return TuneInfo::Clock::Pal;
    case SidTuneInfo::CLOCK_NTSC:
        return TuneInfo::Clock::Ntsc;
    case SidTuneInfo::CLOCK_ANY:
        return TuneInfo::Clock::Any;
    default:
        return TuneInfo::Clock::Unknown;
    }
}

// libsidplayfp doesn't expose the PSID/RSID header version, so read it from the file:
// the magic ID, then the version as a big-endian 16-bit word.
std::uint16_t formatVersion(const std::vector<std::uint8_t>& data)
{
    if (data.size() < 6) {
        return 0;
    }
    const bool sid = (data[0] == 'P' || data[0] == 'R') && data[1] == 'S' && data[2] == 'I' &&
                     data[3] == 'D';
    return sid ? static_cast<std::uint16_t>(data[4] << 8 | data[5]) : 0;
}

std::shared_ptr<const TuneInfo> makeTuneInfo(const SidTune& tune, const TuneFiles& files,
                                             const std::string& path, const char* md5,
                                             std::uint16_t powerOnDelay, SubtuneRequest request)
{
    const SidTuneInfo& header = *tune.getInfo();
    auto info = std::make_shared<TuneInfo>();
    info->path = path;
    const unsigned strings = header.numberOfInfoStrings();
    // Trimmed of trailing padding, as the library's parseTuneHeader() has them.
    info->title = strings > 0 ? trimSpaces(latin1ToUtf8(header.infoString(0))) : std::string();
    info->author = strings > 1 ? trimSpaces(latin1ToUtf8(header.infoString(1))) : std::string();
    info->released = strings > 2 ? trimSpaces(latin1ToUtf8(header.infoString(2))) : std::string();
    info->format = header.formatString() != nullptr ? header.formatString() : "";
    info->formatVersion = formatVersion(files.data);
    info->md5 = md5;
    info->subtunes = header.songs();
    info->startSubtune = header.startSong();
    info->sidCount = static_cast<std::uint32_t>(std::clamp(header.sidChips(), 1, 3));
    for (std::uint32_t i = 0; i < info->sidCount; ++i) {
        info->chips[i] = chipFrom(header.sidModel(i));
        info->sidAddresses[i] = header.sidChipBase(i);
    }
    info->clock = clockFrom(header.clockSpeed());
    info->rsid = header.compatibility() == SidTuneInfo::COMPATIBILITY_R64 ||
                 header.compatibility() == SidTuneInfo::COMPATIBILITY_BASIC;
    info->basic = header.compatibility() == SidTuneInfo::COMPATIBILITY_BASIC;
    info->loadAddress = header.loadAddr();
    info->initAddress = header.initAddr();
    info->playAddress = header.playAddr();
    info->dataSize = header.c64dataLen();
    info->powerOnDelay = powerOnDelay;
    info->request = request;
    return info;
}

SubtuneRequest subtuneRequest(const Command& command)
{
    if (command.subtuneSource == SubtuneSource::None ||
        (command.subtuneSource == SubtuneSource::Caller && command.subtune == 0)) {
        return {};
    }
    return {command.subtune, command.subtuneSource};
}

// A request the tune can't play, and what plays instead.
void logPassedOver(const TuneInfo& info)
{
    const SubtuneRequest& request = info.request;
    if (request.source == SubtuneSource::None || info.requestInRange()) {
        return;
    }
    const std::string why = request.subtune == 0
                                ? std::string("subtunes count from 1")
                                : "the tune has " + std::to_string(info.subtunes);
    // The file name rather than the title, which can be empty.
    std::string_view name = info.path;
    if (const auto slash = name.find_last_of("/\\"); slash != std::string_view::npos) {
        name.remove_prefix(slash + 1);
    }
    if (request.source == SubtuneSource::FileName) {
        logWarn("the file name \"%.*s\" asks for subtune %u, but %s; playing the start subtune (%u)",
                static_cast<int>(name.size()), name.data(), request.subtune, why.c_str(),
                info.startSubtune);
    } else {
        logWarn("subtune %u was asked for \"%.*s\", but %s; playing the start subtune (%u)",
                request.subtune, static_cast<int>(name.size()), name.data(), why.c_str(),
                info.startSubtune);
    }
}

std::optional<std::uint32_t> newestHold(std::optional<std::uint32_t> a,
                                        std::optional<std::uint32_t> b)
{
    if (!a) {
        return b;
    }
    if (!b) {
        return a;
    }
    return static_cast<std::int32_t>(*a - *b) > 0 ? a : b;
}

} // namespace

template <typename Absorb>
Worker::Interrupt Worker::poll(Absorb&& absorb)
{
    if (s_.quit.load(std::memory_order_acquire)) {
        return Interrupt::Abort;
    }
    fetchCommands();
    // New ROMs and song ends are for the sessions made from now on (and a note to the
    // render thread), so any job can take them in passing rather than end for them.
    while (!pending_.empty()) {
        Command& front = pending_.front();
        if (front.kind == Command::Kind::SetRoms) {
            setRoms(front.name);
        } else if (front.kind == Command::Kind::SetSongEnd ||
                   front.kind == Command::Kind::SetLengthLookup) {
            setSongEnd(front);
        } else if (front.kind == Command::Kind::SetSettingsLookup) {
            setSettingsLookup(front);
        } else {
            break;
        }
        pending_.pop_front();
        ++status_.commandsDone;
    }
    if (pending_.empty()) {
        return Interrupt::Continue;
    }
    const Interrupt interrupt = absorb(pending_.front());
    if (interrupt != Interrupt::Abort) {
        pending_.pop_front();
    }
    return interrupt;
}

Worker::Worker(Shared& shared) : s_(shared) {}

Worker::~Worker() = default;

void Worker::run()
{
    while (!s_.quit.load(std::memory_order_acquire)) {
        collectRetired();
        if (restore_) {
            const std::optional<std::uint32_t> hold = restore_->hold;
            guarded(hold, [this] { restore(); });
            publish(true);
            continue;
        }
        Command command;
        if (takeCommand(command)) {
            guarded(command.hold, [this, &command] { handle(command); });
            ++status_.commandsDone;
            // Not while commands wait: the one that cut a job short is still queued, and
            // only once it has run is it known whether it replaced the tune.
            fetchCommands();
            if (pending_.empty()) {
                resumeInterrupted();
            }
            publish(true);
            continue;
        }
        if (ended_) {
            guarded(std::nullopt, [this] { songEnded(); });
            publish(true);
            continue;
        }
        if (needsSwitch()) {
            // Settings taken over by a transition that then didn't happen (it failed, or
            // was a no-op): switch the playing session over after all.
            guarded(std::nullopt, [this] { switchEngine(settings_); });
            publish(true);
            continue;
        }
        waitForWork();
    }
}

template <typename Job>
void Worker::guarded(std::optional<std::uint32_t> hold, Job&& job)
{
    // libsidplayfp and the standard library can throw where we don't expect it (a
    // malformed file, running out of memory). An exception escaping this thread would end
    // the whole app, so it ends only the job, like any other failure: what played keeps
    // playing, and the output doesn't stay held.
    try {
        job();
    } catch (const std::exception& e) {
        status_.activity = PlayerActivity::Idle;
        settings_ = playingSettings_;
        status_.settings = settings_;
        reportError(std::string("Unexpected error: ") + e.what());
        releaseHold(hold);
    }
}

void Worker::fetchCommands()
{
    Command command;
    while (s_.commands.tryPop(command)) {
        pending_.push_back(std::move(command));
        command = Command{};
    }
}

bool Worker::needsSwitch() const
{
    if (!files_ || lineage_ == 0 || awaitedSerial_ != 0 || sameSound(settings_, playingSettings_)) {
        return false;
    }
    // Only while the render thread plays our newest session; with nothing playing, the
    // next session is made with settings_ anyway.
    const auto position = RenderPosition::unpack(s_.renderPosition.load(std::memory_order_acquire));
    return position.lineage == (lineage_ & RenderPosition::lineageMask);
}

bool Worker::takeCommand(Command& command)
{
    fetchCommands();
    while (!pending_.empty()) {
        command = std::move(pending_.front());
        pending_.pop_front();
        if (!skipSuperseded(command)) {
            return true;
        }
        ++status_.commandsDone;
    }
    return false;
}

bool Worker::skipSuperseded(Command& command)
{
    using Kind = Command::Kind;
    const auto isLoad = [](const Command& c) { return c.kind == Kind::LoadFile || c.kind == Kind::LoadData; };
    const auto replaces = [](const Command& c) {
        return c.kind == Kind::Stop || c.kind == Kind::SelectSubtune || c.kind == Kind::StepSubtune ||
               c.kind == Kind::Seek || c.kind == Kind::Restart;
    };
    bool laterLoad = false;
    bool laterReplace = false;
    bool laterEngine = false;
    bool laterRoms = false;
    bool laterSongEnd = false;
    bool laterLookup = false;
    bool laterSettingsLookup = false;
    for (const Command& later : pending_) {
        laterLoad = laterLoad || isLoad(later);
        laterReplace = laterReplace || replaces(later);
        laterEngine = laterEngine || later.kind == Kind::SetEngine;
        laterRoms = laterRoms || later.kind == Kind::SetRoms;
        laterSongEnd = laterSongEnd || later.kind == Kind::SetSongEnd;
        laterLookup = laterLookup || later.kind == Kind::SetLengthLookup;
        laterSettingsLookup = laterSettingsLookup || later.kind == Kind::SetSettingsLookup;
    }
    if (command.kind == Kind::SetRoms) {
        return laterRoms;
    }
    if (command.kind == Kind::SetSongEnd) {
        return laterSongEnd;
    }
    if (command.kind == Kind::SetLengthLookup) {
        return laterLookup;
    }
    if (command.kind == Kind::SetSettingsLookup) {
        return laterSettingsLookup;
    }
    // Every transition takes a newer hold than the ones before it, so the holds of
    // skipped commands need no release of their own: the later command's covers them.
    if (command.kind == Kind::SetEngine) {
        if (laterEngine) {
            return true;
        }
        if (laterLoad || laterReplace) {
            // The next session is made with these settings anyway: no switch needed.
            settings_ = command.settings;
            status_.settings = settings_;
            return true;
        }
        return false;
    }
    if (laterLoad) {
        return isLoad(command) || replaces(command);
    }
    if (replaces(command) && laterReplace) {
        // Only its effect on the subtune matters to the ones after it.
        if (files_) {
            if (command.kind == Kind::SelectSubtune) {
                subtune_ = std::clamp<std::uint32_t>(command.subtune, 1,
                                                     std::max<std::uint32_t>(tune_->subtunes, 1));
            } else if (command.kind == Kind::StepSubtune) {
                subtune_ = stepSubtune(command.step);
            }
        }
        return true;
    }
    return false;
}

void Worker::handle(Command& command)
{
    using Kind = Command::Kind;
    if (command.kind == Kind::LoadFile || command.kind == Kind::LoadData) {
        if (command.fadeMs > 0 && fadeFirst(command)) {
            return;
        }
        if (command.fadeMs > 0 && !command.hold) {
            command.hold = s_.output.hold();
        }
        deferred_.reset();
        changeEnd_.reset();
        load(command);
        return;
    }
    if (command.kind == Kind::SetEngine) {
        switchEngine(command.settings);
        return;
    }
    if (command.kind == Kind::SetRoms) {
        setRoms(command.name);
        return;
    }
    if (command.kind == Kind::SetSongEnd || command.kind == Kind::SetLengthLookup) {
        setSongEnd(command);
        return;
    }
    if (command.kind == Kind::SetSettingsLookup) {
        setSettingsLookup(command);
        if (files_ && lineage_ != 0 && !sameSound(settings_, playingSettings_)) {
            switchEngine(settings_);
        }
        return;
    }
    if (command.kind == Kind::AddSidTee) {
        addSidTee();
        return;
    }
    // A step while a subtune change waits for its fade counts from where that lands
    // (user request 2026-11-12: Next twice during the fade went one ahead, not two as in
    // the playlist), whether it joins the wait or, the fade just over and the change not
    // heard yet, runs at once in its place; at the end that way it's dropped, so the
    // waiting change stays.
    if (command.kind == Kind::StepSubtune && deferred_ && files_ &&
        (deferred_->kind == Kind::StepSubtune || deferred_->kind == Kind::SelectSubtune)) {
        const std::uint32_t subtunes = std::max<std::uint32_t>(tune_->subtunes, 1);
        const std::uint32_t to = flipsid::stepSubtune(
            deferredSubtune(), command.step,
            skippedSubtunesOf(subtunes, endOptions_.skipShorterThanMs, lengths_.get()));
        if (to == 0) {
            releaseHold(command.hold);
            return;
        }
        command.kind = Kind::SelectSubtune;
        command.subtune = to;
    }
    if (command.fadeMs > 0 && fadeFirst(command)) {
        return;
    }
    if (command.fadeMs > 0 && !command.hold) {
        // Nothing to fade: the change happens at once, quieted as the UI would have.
        command.hold = s_.output.hold();
    }
    if (deferred_ && command.kind != Kind::AddSidTee) {
        // Another change replaces what plays first (a seek, a restart, or one without a
        // fade): the waiting one is dropped, with the end its fade set.
        deferred_.reset();
        changeEnd_.reset();
    }
    if (!files_) {
        // Nothing loaded (yet, or the load failed): nothing to do but let the output go.
        releaseHold(command.hold);
        return;
    }
    const std::uint32_t subtunes = std::max<std::uint32_t>(tune_->subtunes, 1);
    switch (command.kind) {
    case Kind::Stop:
    case Kind::Restart:
        requestSidReset();
        replaceAt(subtune_, 0, command.hold, false);
        break;
    case Kind::SelectSubtune:
        requestSidReset();
        replaceAt(std::clamp<std::uint32_t>(command.subtune, 1, subtunes), 0, command.hold, false);
        break;
    case Kind::StepSubtune:
        // The UI only sends steps it can't check itself (the tune is still loading), so
        // one that runs off the end restarts the first or last subtune.
        requestSidReset();
        replaceAt(stepSubtune(command.step), 0, command.hold, false);
        break;
    case Kind::Seek: {
        // At or past where the subtune ends: end it now, as playing to there would, rather
        // than emulate every minute up to the target first (a 5:00 seek in a 3:55 subtune
        // took 87 s, all of it shown as "Seeking").
        if (const SongEnd end = endOf(subtune_); end.lengthMs != 0 && command.ms >= end.lengthMs) {
            finishSubtune(SongEndReason::Length, "a seek past its length", command.hold);
            break;
        }
        Borrowed playing = borrowForSeek(command.ms);
        replaceAt(subtune_, command.ms, command.hold, true, std::nullopt, std::move(playing));
        break;
    }
    default:
        break;
    }
}

void Worker::load(Command& command)
{
    status_.activity = PlayerActivity::Loading;
    status_.progress = 0.0f;
    publish(true);
    // The hold has silenced what played; the chips reset while this loads.
    requestSidReset();

    auto files = std::make_unique<TuneFiles>();
    std::string error;
    bool ok = true;
    if (command.kind == Command::Kind::LoadFile) {
        ok = readTuneFile(command.name, *files, error);
    } else {
        files->name = command.name;
        files->data = std::move(command.data);
        if (files->data.empty()) {
            ok = false;
            error = "no data";
        }
    }
    std::unique_ptr<SidTune> tune;
    if (ok) {
        tune = parseTune(*files, error);
        ok = tune != nullptr;
    }
    std::unique_ptr<Session> session;
    std::shared_ptr<const TuneInfo> info;
    std::uint16_t delay = 0;
    const std::uint32_t tuneId = ++loads_;
    if (ok) {
        char md5[SidTune::MD5_LENGTH + 1] = {};
        tune->createMD5New(md5);
        delay = powerOnDelayFor(md5);
        info = makeTuneInfo(*tune, *files, command.name, md5, delay, subtuneRequest(command));
        // A BASIC program without the BASIC and KERNAL ROMs runs into libsidplayfp's empty
        // BASIC area ("Illegal instruction $12 at $A872") or plays silence: don't start it.
        if (info->basic && (!roms_ || !roms_->basic.present() || !roms_->kernal.present())) {
            ok = false;
            error = "it's a BASIC program, which needs the C64's BASIC and KERNAL ROMs. Choose "
                    "their folder in Settings.";
        }
    }
    if (ok) {
        std::uint32_t subtune = info->requestInRange() ? info->request.subtune : info->startSubtune;
        if (!info->requestInRange() && endOptions_.advanceSubtunes && endOptions_.skipShorterThanMs != 0 &&
            lookup_) {
            // A whole tune whose start subtune is a jingle starts at its first song, as
            // advancing would go on (SongEndOptions::skipShorterThanMs).
            const std::uint32_t subtunes = std::max<std::uint32_t>(info->subtunes, 1);
            const std::vector<bool> skipped =
                skippedSubtunes(subtunes, endOptions_.skipShorterThanMs, [&](std::uint32_t s) {
                    const auto ms = lookup_(info->md5, s);
                    return ms && *ms > 0 ? ms : std::nullopt;
                });
            if (const std::uint32_t first = firstSong(subtune, skipped); first != subtune) {
                logInfo("Start subtune %u is shorter than %u s: starting at %u", subtune,
                        endOptions_.skipShorterThanMs / 1000, first);
                subtune = first;
            }
        }
        const OutputFormat out = format();
        SessionParams params;
        params.files = files.get();
        params.subtune = subtune;
        params.settings = settingsFor(*info, subtune);
        params.sampleRate = out.sampleRate;
        params.channels = out.channels;
        params.powerOnDelay = delay;
        params.serial = newSerial();
        params.lineage = params.serial;
        params.generation = out.generation;
        params.tuneId = tuneId;
        params.md5 = info->md5;
        params.roms = roms_.get();
        params.sidTee = sidTeeWanted();
        params.liveSeparation = &s_.dualSidSeparation;
        session = Session::create(params, error);
        ok = session != nullptr;
    }
    status_.activity = PlayerActivity::Idle;
    if (!ok) {
        reportError("Can't play " + command.name + ": " + error);
        ++status_.failedLoads;
        if (files_ && command.pausedBefore) {
            // load() unpaused the output for the new tune, and only the hold keeps the old
            // one quiet. A playing tune plays on, but one that was paused or stopped (an
            // ended one is stopped, at its start) stays so: released into an unpaused
            // output, it would start again as if it played, and a playlist wouldn't go
            // on past this entry (#562).
            s_.output.setPaused(true);
            status_.failedLoadStopped = command.stoppedBefore;
            ++status_.failedLoadPauses;
        }
        releaseHold(command.hold);
        return;
    }

    files_ = std::move(files);
    tune_ = info;
    tuneId_ = tuneId;
    powerOnDelay_ = delay;
    subtune_ = session->info().subtune;
    lineage_ = session->info().lineage;
    playingSettings_ = session->info().settings;
    if (settingsLookup_) {
        settings_ = playingSettings_;
        status_.settings = settings_;
    }
    playingTimeline_ = {session->info().timelineOffset, session->info().cyclesPerFrame};
    ended_.reset();
    refreshLengths();
    status_.tune = info;
    status_.files = files_;
    status_.tuneId = tuneId;
    status_.subtune = subtune_;
    logPassedOver(*info);
    const bool fromFileName =
        info->request.source == SubtuneSource::FileName && info->requestInRange();
    logInfo("Playing \"%s\" by %s, subtune %u of %u%s (%s); C64 ROMs: %s", info->title.c_str(),
            info->author.c_str(), subtune_, info->subtunes,
            fromFileName ? " from the file name" : "", command.name.c_str(),
            romsText(session->info().roms).c_str());
    if (info->basic && !session->info().roms.basic) {
        logWarn("\"%s\" is a BASIC program: it needs the C64's BASIC and KERNAL ROMs, which "
                "aren't set up (Settings > C64 ROMs)",
                info->title.c_str());
    }

    RenderMessage message;
    message.kind = RenderMessage::Kind::Replace;
    message.hold = command.hold;
    message.session = std::move(session);
    message.end = endOf(subtune_);
    send(std::move(message));
}

Worker::Replaced Worker::replaceAt(std::uint32_t subtune, std::uint64_t ms,
                                   std::optional<std::uint32_t> hold, bool seeking,
                                   std::optional<std::uint64_t> exactFrame, Borrowed borrowed)
{
    subtune_ = subtune;
    status_.subtune = subtune;
    if (settingsLookup_ && tune_) {
        // Another subtune may have settings of its own (a subtune assignment).
        settings_ = settingsFor(*tune_, subtune_);
        status_.settings = settings_;
    }
    const auto started = Clock::now();
    std::unique_ptr<Session> session = std::move(borrowed.session);
    // Where the fast-forward starts, for the log: a borrowed session is already on its way.
    std::uint64_t fromMs =
        session ? session->nextFrame() * 1000 / std::max(session->info().sampleRate, 1u) : 0;
    std::string error;
    const auto targetFor = [&](const Session& s) {
        return exactFrame ? *exactFrame : framesFor(ms, s.info().sampleRate);
    };
    // With the playing session lent, nothing plays until this hands one over: a job cut
    // short must make sure the tune comes back, and a failure must say it stopped.
    const auto cutShort = [&] {
        if (borrowed.lent && !s_.quit.load(std::memory_order_acquire)) {
            interrupted_ = Interrupted{lineage_, subtune_, ms};
        }
        return Replaced::CutShort;
    };

    for (;;) {
        if (s_.quit.load(std::memory_order_acquire)) {
            return Replaced::CutShort;
        }
        if (!session) {
            session = makeSession(subtune_, settings_, std::nullopt, error);
            if (!session) {
                status_.activity = PlayerActivity::Idle;
                reportError("Can't play subtune " + std::to_string(subtune_) + ": " + error);
                if (borrowed.lent) {
                    // Nothing plays to keep: bring the tune back where the seek went.
                    interrupted_ = Interrupted{lineage_, subtune_, ms};
                }
                releaseHold(hold);
                // Most likely the settings: keep what plays.
                settings_ = playingSettings_;
                status_.settings = settings_;
                return Replaced::Failed;
            }
            if (exactFrame) {
                align(*session, *exactFrame);
            }
        }
        const std::uint64_t target = targetFor(*session);
        if (session->nextFrame() >= target) {
            break;
        }

        status_.activity = PlayerActivity::Seeking;
        status_.seekTargetMs = ms;
        status_.progress = static_cast<float>(static_cast<double>(session->nextFrame()) /
                                              static_cast<double>(target));
        publish(true);
        lastProgress_ = Clock::now();

        bool restart = false;
        bool retarget = false;
        bool abort = false;
        const auto absorb = [&](Command& command) {
            if (command.kind == Command::Kind::Seek) {
                // A newer seek in the same subtune (the slider being dragged): keep going if
                // it's further on, start over if it's behind us.
                ++status_.commandsDone;
                ms = command.ms;
                exactFrame.reset();
                session->setTimelineOffset(0); // a seek's timeline is the tune's own
                hold = newestHold(hold, command.hold);
                return framesFor(ms, session->info().sampleRate) >= session->nextFrame()
                           ? Interrupt::Continue
                           : Interrupt::Restart;
            }
            if (command.kind == Command::Kind::SetEngine) {
                ++status_.commandsDone;
                settings_ = command.settings;
                status_.settings = settings_;
                return Interrupt::Restart;
            }
            return Interrupt::Abort;
        };
        const auto keepGoing = [&] {
            const auto now = Clock::now();
            if (now - lastProgress_ >= std::chrono::milliseconds(100)) {
                lastProgress_ = now;
                status_.progress = static_cast<float>(static_cast<double>(session->nextFrame()) /
                                                      static_cast<double>(target));
                collectRetired();
                publish(true);
            }
            if (format().generation != session->info().generation) {
                restart = true; // the output changed format under us
                return false;
            }
            switch (poll(absorb)) {
            case Interrupt::Continue:
                if (targetFor(*session) != target) {
                    retarget = true;
                    return false;
                }
                return true;
            case Interrupt::Restart:
                restart = true;
                return false;
            case Interrupt::Stop:
            case Interrupt::Abort:
                abort = true;
                return false;
            }
            return true;
        };

        const Session::FastForward result = session->fastForward(target, keepGoing);
        if (result == Session::FastForward::Failed) {
            status_.activity = PlayerActivity::Idle;
            reportError("The tune stopped while seeking: " + session->failure());
            if (borrowed.lent) {
                // What played is gone, so don't pretend it plays on: the render thread
                // takes the failed session and stops as after a jam (its lineage isn't
                // ours, so that isn't reported twice).
                RenderMessage message;
                message.kind = RenderMessage::Kind::Replace;
                message.hold = hold;
                message.session = std::move(session);
                send(std::move(message));
            } else {
                releaseHold(hold);
            }
            return Replaced::Failed;
        }
        if (abort || s_.quit.load(std::memory_order_acquire)) {
            status_.activity = PlayerActivity::Idle;
            releaseHold(hold);
            return cutShort();
        }
        if (restart) {
            session.reset();
            fromMs = 0;
        }
        // Reached, or retargeted: the loop checks the (new) target.
    }

    if (seeking && ms > 0) {
        const double seconds = std::chrono::duration<double>(Clock::now() - started).count();
        const std::uint64_t from = std::min(fromMs, ms);
        logInfo("Seeked to %.1f s from %.1f s in %.0f ms (%.0fx real time)",
                static_cast<double>(ms) / 1000.0, static_cast<double>(from) / 1000.0,
                seconds * 1000.0,
                static_cast<double>(ms - from) / 1000.0 / std::max(seconds, 1e-6));
    } else if (const std::uint64_t target = targetFor(*session); target > 0) {
        // A session recreated where it was heard (a device at another rate, the write
        // tee added mid-tune, an engine switch while paused): silent for as long as the
        // emulation takes to get there, which a log without this line doesn't explain.
        const double seconds = std::chrono::duration<double>(Clock::now() - started).count();
        const double at =
            static_cast<double>(target) / std::max<std::uint32_t>(session->info().sampleRate, 1);
        logInfo("Recreated the session at %.1f s in %.0f ms (%.0fx real time)", at,
                seconds * 1000.0, at / std::max(seconds, 1e-6));
    }
    status_.activity = PlayerActivity::Idle;
    status_.progress = 1.0f;
    lineage_ = session->info().lineage;
    playingSettings_ = session->info().settings;
    playingTimeline_ = {session->info().timelineOffset, session->info().cyclesPerFrame};
    ended_.reset();

    RenderMessage message;
    message.kind = RenderMessage::Kind::Replace;
    message.hold = hold;
    message.session = std::move(session);
    message.end = endOf(subtune_);
    send(std::move(message));
    return Replaced::Done;
}

Borrowed Worker::borrowForSeek(std::uint64_t ms)
{
    Borrowed borrowed;
    if (!files_ || lineage_ == 0) {
        return borrowed;
    }
    // An engine switch on its way: whether the render thread takes it decides which
    // session plays, so wait for the verdict (it comes within a render pass or two).
    for (int i = 0; awaitedSerial_ != 0 && i < 100; ++i) {
        collectRetired();
        if (awaitedSerial_ != 0) {
            s_.workerWake.waitFor(std::chrono::milliseconds(1));
        }
    }
    if (awaitedSerial_ != 0 || !sameSound(settings_, playingSettings_)) {
        return borrowed; // new settings: the seek starts a session with them anyway
    }
    const OutputFormat out = format();
    const auto position = RenderPosition::unpack(s_.renderPosition.load(std::memory_order_acquire));
    if (position.lineage != (lineage_ & RenderPosition::lineageMask) ||
        framesFor(ms, out.sampleRate) < position.frame) {
        return borrowed; // something else plays, or it has rendered past the target
    }

    lendAnswered_ = false;
    lent_.reset();
    RenderMessage message;
    message.kind = RenderMessage::Kind::Lend;
    send(std::move(message));
    while (!lendAnswered_) {
        if (s_.quit.load(std::memory_order_acquire)) {
            return borrowed;
        }
        collectRetired();
        if (!lendAnswered_) {
            s_.workerWake.waitFor(std::chrono::milliseconds(1));
        }
    }
    borrowed.lent = true;
    std::unique_ptr<Session> session = std::move(lent_);
    if (!session || session->info().generation != out.generation ||
        !sameSound(session->info().settings, settings_)) {
        return borrowed; // it went stale or was replaced meanwhile: from the start
    }
    // The seek's timeline is the tune's own (a session from an engine switch ran on its
    // predecessor's).
    session->setTimelineOffset(0);
    if (session->nextFrame() > framesFor(ms, session->info().sampleRate)) {
        return borrowed;
    }
    const std::uint32_t serial = newSerial();
    session->setIdentity(serial, serial);
    borrowed.session = std::move(session);
    return borrowed;
}

void Worker::switchEngine(const EngineSettings& requested)
{
    settings_ = requested;
    status_.settings = requested;
    publish(false);

    std::unique_ptr<Session> next;
    std::string error;
    bool restart = false;
    const auto absorb = [&](Command& command) {
        if (command.kind != Command::Kind::SetEngine) {
            return Interrupt::Abort;
        }
        ++status_.commandsDone;
        settings_ = command.settings;
        status_.settings = settings_;
        restart = true;
        return Interrupt::Restart;
    };

    for (;;) {
        if (s_.quit.load(std::memory_order_acquire) || restore_) {
            return;
        }
        // An earlier switch may still be on its way to the render thread; what's playing
        // depends on whether it gets taken, so wait for the verdict first.
        while (awaitedSerial_ != 0) {
            collectRetired();
            if (awaitedSerial_ == 0) {
                break;
            }
            if (poll(absorb) == Interrupt::Abort || s_.quit.load(std::memory_order_acquire)) {
                return;
            }
            s_.workerWake.waitFor(std::chrono::milliseconds(1));
        }
        if (rejected_ && (!sameSound(rejected_->info().settings, settings_) ||
                          rejected_->info().lineage != lineage_)) {
            rejected_.reset();
        }
        if (rejected_) {
            next = std::move(rejected_); // try again with it, further on
        }
        if (restart) {
            restart = false;
            next.reset();
        }
        if (!files_ || lineage_ == 0 || sameSound(settings_, playingSettings_)) {
            return; // nothing playing, or already what's asked for
        }
        if (s_.output.paused()) {
            // Nothing is heard, so there's nothing to crossfade, and nothing plays up to
            // the frame a Continue would wait for until play(): recreate the session with
            // the new settings where playback will resume instead.
            switchWhilePaused();
            return;
        }

        if (!next) {
            next = makeSession(subtune_, settings_, lineage_, error);
            if (!next) {
                reportError("Can't switch the emulation: " + error);
                settings_ = playingSettings_;
                status_.settings = settings_;
                return;
            }
        }
        if (next->info().generation != format().generation) {
            next.reset();
            continue;
        }

        // Where's the render thread? It must be playing our newest lineage.
        const auto mask = RenderPosition::lineageMask;
        RenderPosition position =
            RenderPosition::unpack(s_.renderPosition.load(std::memory_order_acquire));
        if (position.lineage != (lineage_ & mask)) {
            if (position.lineage == 0) {
                return; // nothing plays (a failure, or a device change): later sessions use settings_
            }
            if (poll(absorb) == Interrupt::Abort) {
                return;
            }
            collectRetired();
            s_.workerWake.waitFor(std::chrono::milliseconds(1));
            continue;
        }

        const std::uint32_t rate = next->info().sampleRate;
        const auto margin = static_cast<std::uint64_t>(rate * switchMarginMs / 1000.0);
        if (next->nextFrame() < position.frame + margin) {
            const std::uint64_t target =
                position.frame + static_cast<std::uint64_t>(rate * switchLeadMs / 1000.0);
            // Engines make slightly different numbers of frames per emulated second
            // (cyclesPerSample()), 13 ms a minute apart at worst: meeting at the same frame
            // count would skip or repeat that much of the music. Exact at the frame it
            // hands over at, which is this target, so again for every new one.
            align(*next, target);
            bool abort = false;
            const auto keepGoing = [&] {
                const auto now = Clock::now();
                if (now - lastProgress_ >= std::chrono::milliseconds(100)) {
                    lastProgress_ = now;
                    collectRetired();
                }
                if (restore_ || format().generation != next->info().generation) {
                    abort = true;
                    return false;
                }
                switch (poll(absorb)) {
                case Interrupt::Continue:
                    return true;
                case Interrupt::Restart:
                    return false;
                case Interrupt::Stop:
                case Interrupt::Abort:
                    abort = true;
                    return false;
                }
                return true;
            };
            const Session::FastForward result = next->fastForward(target, keepGoing);
            if (result == Session::FastForward::Failed) {
                reportError("The new emulation stopped while catching up: " + next->failure());
                settings_ = playingSettings_;
                status_.settings = settings_;
                return;
            }
            if (abort) {
                return;
            }
            continue; // look where the render thread is now
        }

        awaitedSerial_ = next->info().serial;
        awaitedSettings_ = next->info().settings;
        awaitedTimeline_ = {next->info().timelineOffset, next->info().cyclesPerFrame};
        RenderMessage message;
        message.kind = RenderMessage::Kind::Continue;
        message.session = std::move(next);
        send(std::move(message));
        // The verdict is handled at the top of the loop; if it's taken, playingSettings_
        // becomes settings_ and the loop ends.
    }
}

void Worker::align(Session& session, std::uint64_t frame) const
{
    // Emulated cycles since the subtune started, by the playing session's count...
    const double cycles =
        static_cast<double>(static_cast<std::int64_t>(frame) - playingTimeline_.offset) *
        playingTimeline_.cyclesPerFrame;
    // ...and the same moment in the new session's own frames.
    const double own = std::max(0.0, cycles / session.info().cyclesPerFrame);
    session.setTimelineOffset(static_cast<std::int64_t>(frame) - std::llround(own));
}

void Worker::switchWhilePaused()
{
    // Where the device will resume: once it has applied the flush of our newest Replace,
    // which it does even while paused. Until then keep taking engine changes (the slider
    // or a quick A/B), and leave anything else to the main loop.
    const auto absorb = [&](Command& command) {
        if (command.kind != Command::Kind::SetEngine) {
            return Interrupt::Abort;
        }
        ++status_.commandsDone;
        settings_ = command.settings;
        status_.settings = settings_;
        return Interrupt::Continue;
    };
    RenderPosition heard;
    for (;;) {
        if (s_.quit.load(std::memory_order_acquire) || restore_ || !s_.output.paused()) {
            return; // needsSwitch() tries again, the normal way if playing
        }
        heard = RenderPosition::unpack(s_.readPosition.load(std::memory_order_acquire));
        if (heard.lineage == (lineage_ & RenderPosition::lineageMask)) {
            break;
        }
        if (poll(absorb) == Interrupt::Abort) {
            return;
        }
        collectRetired();
        s_.workerWake.waitFor(std::chrono::milliseconds(2));
    }
    if (sameSound(settings_, playingSettings_)) {
        return; // switched back meanwhile
    }
    logInfo("Switching the emulation while paused, at %.3f s",
            static_cast<double>(heard.frame) / std::max(format().sampleRate, 1u));
    // The hold keeps a play() pressed meanwhile silent until the new session's audio is in.
    replaceAt(subtune_, 0, s_.output.hold(), false, heard.frame);
}

void Worker::restore()
{
    const Restore restore = *restore_;
    restore_.reset();
    if (!files_ || restore.lineage != lineage_) {
        releaseHold(restore.hold);
        return;
    }
    const std::uint32_t subtune = subtune_;
    if (replaceAt(subtune, restore.ms, restore.hold, false) == Replaced::CutShort) {
        // By a load, stop or subtune change, which replaces the tune unless it fails (a
        // bad file); then the tune must come back. The app reopens at a new rate just
        // before such commands (its RatePolicy), so this is the usual order.
        interrupted_ = Interrupted{restore.lineage, subtune, restore.ms};
    }
}

void Worker::resumeInterrupted()
{
    const std::optional<Interrupted> interrupted = std::exchange(interrupted_, std::nullopt);
    if (!interrupted || !files_ || interrupted->lineage != lineage_ || restore_) {
        return; // replaced after all, or already being restored
    }
    logInfo("Bringing the tune back at %.1f s", static_cast<double>(interrupted->ms) / 1000.0);
    subtune_ = interrupted->subtune;
    status_.subtune = subtune_;
    // The command's own hold is gone with its failure; this one keeps the device quiet
    // until the tune is back, and fades it in.
    restore_ = Restore{lineage_, interrupted->ms, s_.output.hold()};
}

void Worker::setSettingsLookup(Command& command)
{
    settingsLookup_ = std::move(command.settingsLookup);
    if (settingsLookup_ && tune_) {
        settings_ = settingsFor(*tune_, subtune_);
        status_.settings = settings_;
    }
}

EngineSettings Worker::settingsFor(const TuneInfo& tune, std::uint32_t subtune) const
{
    if (!settingsLookup_) {
        return settings_;
    }
    EngineSettings settings = settingsLookup_(settingsQuery(tune, subtune));
    settings.sampleRate = settings_.sampleRate;
    return settings;
}

void Worker::setSongEnd(Command& command)
{
    if (command.kind == Command::Kind::SetLengthLookup) {
        lookup_ = std::move(command.lookup);
    } else {
        endOptions_ = command.songEnd;
    }
    refreshLengths();
    if (files_ && lineage_ != 0) {
        // What plays ends by the new rules too (a Replace on its way brings its own).
        RenderMessage message;
        message.kind = RenderMessage::Kind::SetEnd;
        message.end = endWithChange(subtune_);
        send(std::move(message));
    }
}

void Worker::refreshLengths()
{
    if (!tune_) {
        lengths_.reset();
        status_.lengths.reset();
        return;
    }
    auto lengths = std::make_shared<std::vector<SubtuneLength>>(std::max<std::uint32_t>(tune_->subtunes, 1));
    for (std::uint32_t i = 0; i < lengths->size(); ++i) {
        std::optional<std::uint32_t> ms;
        if (lookup_) {
            ms = lookup_(tune_->md5, i + 1);
        }
        (*lengths)[i] = ms && *ms > 0 ? SubtuneLength{*ms, LengthSource::Songlengths}
                                     : SubtuneLength{endOptions_.defaultLengthMs, LengthSource::Default};
    }
    lengths_ = std::move(lengths);
    status_.lengths = lengths_;
}

SongEnd Worker::endOf(std::uint32_t subtune) const
{
    SongEnd end;
    end.tuneId = tuneId_;
    end.subtune = subtune;
    if (endOptions_.playForever || !lengths_ || subtune < 1 || subtune > lengths_->size()) {
        return end;
    }
    const SubtuneLength& length = (*lengths_)[subtune - 1];
    end.lengthMs = length.ms;
    end.fadeMs = std::min<std::uint32_t>(endOptions_.fadeOutMs, length.ms / 4);
    end.fadeGain = endOptions_.fadeAudio;
    // A known length is the length: a tune may well pause longer than a few seconds.
    if (length.source == LengthSource::Default) {
        end.silenceMs = endOptions_.silenceSeconds * 1000;
    }
    return end;
}

SongEnd Worker::endWithChange(std::uint32_t subtune) const
{
    SongEnd end = endOf(subtune);
    if (changeEnd_ && changeEnd_->lineage == lineage_ && subtune == subtune_) {
        end.changeFadeMs = changeEnd_->fadeMs;
    }
    return end;
}

std::optional<std::chrono::milliseconds> Worker::renderedUntilEnd() const
{
    if (!files_ || lineage_ == 0 || !lengths_) {
        return std::nullopt;
    }
    SongEnd end = endWithChange(subtune_);
    const auto position = RenderPosition::unpack(s_.renderPosition.load(std::memory_order_acquire));
    const std::uint32_t rate = format().sampleRate;
    if ((end.lengthMs == 0 && end.changeFadeMs == 0) || rate == 0 ||
        position.lineage != (lineage_ & RenderPosition::lineageMask)) {
        return std::nullopt;
    }
    if (end.lengthMs == 0) {
        end.lengthMs = std::numeric_limits<std::uint32_t>::max();
    }
    std::uint64_t endFrame = end.lengthMs * rate / 1000;
    if (end.changeFadeMs != 0) {
        endFrame = std::min(endFrame, (changeEnd_->startMs + end.changeFadeMs) * rate / 1000);
    }
    const std::uint64_t left = endFrame > position.frame ? endFrame - position.frame : 0;
    return std::chrono::milliseconds(left * 1000 / rate);
}

bool Worker::fadeFirst(Command& command)
{
    if (!files_ || lineage_ == 0 || s_.output.paused() || ended_) {
        return false;
    }
    const auto position = RenderPosition::unpack(s_.renderPosition.load(std::memory_order_acquire));
    const std::uint64_t rate = format().sampleRate;
    if (rate == 0 || position.lineage != (lineage_ & RenderPosition::lineageMask)) {
        return false; // what plays isn't ours yet (a change on its way): nothing to fade
    }
    if (changeEnd_ && changeEnd_->lineage == lineage_) {
        // Another change while one fades: it takes the waiting one's place, and the fade
        // goes on as it was.
        logInfo("Player: a newer change waits for the fade-out instead");
        command.hold.reset();
        deferred_ = std::move(command);
        return true;
    }
    // The fade starts about where the render thread is (exactly: where it is when the
    // SetEnd arrives). What's in the ring before it plays as it was, so it's heard the
    // ring's 150 ms after asking.
    const std::uint64_t frame = position.frame;
    const std::uint64_t startMs = (frame * 1000 + rate - 1) / rate;
    const std::uint32_t fadeMs = command.fadeMs;
    const SongEnd own = endOf(subtune_);
    if (own.lengthMs != 0 && own.lengthMs <= startMs + fadeMs) {
        // It ends by itself sooner: the change waits for that end.
        command.hold.reset();
        deferred_ = std::move(command);
        return true;
    }
    changeEnd_ = ChangeEnd{lineage_, startMs, fadeMs};
    command.hold.reset();
    deferred_ = std::move(command);
    logInfo("Player: fading out over %u ms before the change", fadeMs);
    RenderMessage message;
    message.kind = RenderMessage::Kind::SetEnd;
    message.end = endWithChange(subtune_);
    send(std::move(message));
    return true;
}

void Worker::updateFadeStatus()
{
    status_.fadeStartMs = 0;
    status_.fadeMs = 0;
    status_.changeFade = false;
    if (!files_ || lineage_ == 0) {
        return;
    }
    if (changeEnd_ && changeEnd_->lineage == lineage_) {
        status_.fadeStartMs = changeEnd_->startMs;
        status_.fadeMs = changeEnd_->fadeMs;
        status_.changeFade = true;
        return;
    }
    const SongEnd end = endOf(subtune_);
    if (end.lengthMs != 0 && end.fadeMs > 0) {
        status_.fadeStartMs = end.lengthMs - end.fadeMs;
        status_.fadeMs = end.fadeMs;
    }
    status_.changeFade = deferred_.has_value();
}

void Worker::songEnded()
{
    const Ended ended = *std::exchange(ended_, std::nullopt);
    if (!files_ || ended.lineage != lineage_) {
        return;
    }
    if (deferred_) {
        // The fade a change asked for has been heard (or the subtune ended first): now the
        // change, not the next subtune, and not counted as an end.
        Command command = std::move(*deferred_);
        deferred_.reset();
        changeEnd_.reset();
        command.fadeMs = 0;
        command.hold = s_.output.hold();
        if (command.kind == Command::Kind::Stop) {
            s_.output.setPaused(true); // Player::stop() left it playing for the fade
        }
        handle(command);
        return;
    }
    // The device has played the end already, so there's nothing to fade out: the hold
    // only keeps it quiet until the next audio is in, which then fades in.
    finishSubtune(ended.reason, ended.reason == SongEndReason::Silence ? "silence" : "its length",
                  s_.output.hold());
}

void Worker::finishSubtune(SongEndReason reason, const char* why, std::optional<std::uint32_t> hold)
{
    ++status_.songsEnded;
    status_.lastEnd = reason;
    const std::uint32_t subtunes = std::max<std::uint32_t>(tune_->subtunes, 1);
    logInfo("Subtune %u of %u of \"%s\" ended (%s)", subtune_, subtunes, tune_->title.c_str(), why);
    // Either way a subtune plays from its start next.
    requestSidReset();
    if (endOptions_.advanceSubtunes && subtune_ < subtunes) {
        // The next one that isn't a sound effect or a jingle (SongEndOptions).
        const std::vector<bool> skipped =
            skippedSubtunesOf(subtunes, endOptions_.skipShorterThanMs, lengths_.get());
        if (const std::uint32_t next = nextSubtune(subtune_, skipped); next != 0) {
            if (next == subtune_ + 2) {
                logInfo("Subtune %u is shorter than %u s: passed over", subtune_ + 1,
                        endOptions_.skipShorterThanMs / 1000);
            } else if (next != subtune_ + 1) {
                logInfo("Subtunes %u to %u are shorter than %u s: passed over", subtune_ + 1, next - 1,
                        endOptions_.skipShorterThanMs / 1000);
            }
            replaceAt(next, 0, hold, false);
            return;
        }
        logInfo("The subtunes after %u are shorter than %u s: passed over", subtune_,
                endOptions_.skipShorterThanMs / 1000);
    }
    // The last one (or any, when subtunes don't advance): stopped at its start, as after
    // stop(). Player::snapshot() sees endStops and takes the pause over.
    s_.output.setPaused(true);
    ++status_.endStops;
    replaceAt(subtune_, 0, hold, false);
}

std::uint32_t Worker::stepSubtune(int step) const
{
    // Past the sound effects and jingles, as advancing goes (SongEndOptions); with none
    // that way, where it is.
    const std::uint32_t subtunes = std::max<std::uint32_t>(tune_->subtunes, 1);
    const std::uint32_t to = flipsid::stepSubtune(
        subtune_, step, skippedSubtunesOf(subtunes, endOptions_.skipShorterThanMs, lengths_.get()));
    return to != 0 ? to : subtune_;
}

std::uint32_t Worker::deferredSubtune() const
{
    using Kind = Command::Kind;
    if (!deferred_) {
        return subtune_;
    }
    const std::uint32_t subtunes = std::max<std::uint32_t>(tune_->subtunes, 1);
    if (deferred_->kind == Kind::SelectSubtune) {
        return std::clamp<std::uint32_t>(deferred_->subtune, 1, subtunes);
    }
    if (deferred_->kind == Kind::StepSubtune) {
        return stepSubtune(deferred_->step);
    }
    return subtune_; // a stop, a restart, a seek: the same subtune again
}

std::unique_ptr<Session> Worker::makeSession(std::uint32_t subtune, const EngineSettings& settings,
                                             std::optional<std::uint32_t> lineage,
                                             std::string& error)
{
    const OutputFormat out = format();
    SessionParams params;
    params.files = files_.get();
    params.subtune = subtune;
    params.settings = settings;
    params.sampleRate = out.sampleRate;
    params.channels = out.channels;
    params.powerOnDelay = powerOnDelay_;
    params.serial = newSerial();
    params.lineage = lineage.value_or(params.serial);
    params.generation = out.generation;
    params.tuneId = tuneId_;
    params.md5 = tune_ ? tune_->md5 : std::string();
    params.roms = roms_.get();
    params.sidTee = sidTeeWanted();
    params.liveSeparation = &s_.dualSidSeparation;
    return Session::create(params, error);
}

bool Worker::sidTeeWanted()
{
    std::lock_guard lock(s_.sidMutex);
    return s_.sidStream != nullptr || s_.sidTeeAhead;
}

void Worker::requestSidReset()
{
    std::lock_guard lock(s_.sidMutex);
    if (s_.sidStream != nullptr) {
        s_.sidStream->requestReset();
    }
}

void Worker::addSidTee()
{
    // A switch that waits for another try was made without the tee.
    if (rejected_ && !rejected_->hasSidTee()) {
        rejected_.reset();
    }
    if (!files_ || lineage_ == 0 || !sidTeeWanted()) {
        return;
    }
    // Every session handed over so far is ahead of this in the render thread's queue. It
    // answers with a Stale session, recreated like one a device change left behind
    // (restore()), or lets the hold go when what plays has the tee already.
    RenderMessage message;
    message.kind = RenderMessage::Kind::AddSidTee;
    message.hold = s_.output.hold();
    send(std::move(message));
}

void Worker::setRoms(const std::string& directory)
{
    if (directory.empty()) {
        if (roms_ && roms_->any()) {
            logInfo("C64 ROMs: none from now on");
        }
        roms_ = std::make_shared<const C64Roms>();
        status_.roms = roms_;
        return;
    }
    auto roms = std::make_shared<C64Roms>(loadC64Roms(directory));
    const auto describe = [](const char* what, const C64Rom& rom) {
        if (rom.present()) {
            logInfo("C64 ROMs: %s %s (%s)", what, rom.file.c_str(), rom.description.c_str());
        }
    };
    describe("KERNAL", roms->kernal);
    describe("BASIC", roms->basic);
    describe("CHARGEN", roms->chargen);
    for (const std::string& problem : roms->problems) {
        logWarn("C64 ROMs in %s: %s", directory.c_str(), problem.c_str());
    }
    if (!roms->any()) {
        logWarn("C64 ROMs: none found in %s; libsidplayfp's own minimal KERNAL stands in",
                directory.c_str());
    }
    roms_ = std::move(roms);
    status_.roms = roms_;
}

OutputFormat Worker::format() const
{
    return OutputFormat::unpack(s_.outputFormat.load(std::memory_order_acquire));
}

std::uint32_t Worker::newSerial()
{
    // Never 0 in the low 16 bits: that's "no lineage" in RenderPosition.
    do {
        ++serial_;
    } while ((serial_ & RenderPosition::lineageMask) == 0);
    return serial_;
}

std::uint64_t Worker::framesFor(std::uint64_t ms, std::uint32_t sampleRate) const
{
    return ms * sampleRate / 1000;
}

void Worker::send(RenderMessage message)
{
    const bool carriesSession = message.session != nullptr;
    // The render thread drains its queue on every pass, so a full one clears within
    // milliseconds (unless it's parked for a device change).
    while (!s_.toRender.tryPush(std::move(message))) {
        if (s_.quit.load(std::memory_order_acquire)) {
            return;
        }
        s_.renderWake.notify();
        collectRetired();
        s_.workerWake.waitFor(std::chrono::milliseconds(1));
    }
    if (carriesSession) {
        ++outstanding_;
    }
    s_.renderWake.notify();
}

void Worker::releaseHold(std::optional<std::uint32_t> hold)
{
    if (!hold) {
        return;
    }
    RenderMessage message;
    message.kind = RenderMessage::Kind::ReleaseHold;
    message.hold = hold;
    send(std::move(message));
}

void Worker::collectRetired()
{
    if (awaitedSerial_ != 0 &&
        s_.acceptedSerial.load(std::memory_order_acquire) == awaitedSerial_) {
        // The render thread took the switch; it plays at the frame it was made for.
        playingSettings_ = awaitedSettings_;
        playingTimeline_ = awaitedTimeline_;
        awaitedSerial_ = 0;
    }
    Retired retired;
    while (s_.retired.tryPop(retired)) {
        std::unique_ptr<Session> session = std::move(retired.session);
        if (retired.reason == Retired::Reason::Lent) {
            lendAnswered_ = true;
            if (session) {
                --outstanding_;
            }
            lent_ = std::move(session);
            retired = Retired{};
            continue;
        }
        --outstanding_;
        const SessionInfo info = session->info();
        switch (retired.reason) {
        case Retired::Reason::Rejected:
            if (info.serial == awaitedSerial_) {
                awaitedSerial_ = 0;
                rejected_ = std::move(session); // the switch tries again with it
            }
            break;
        case Retired::Reason::Failed:
            if (info.lineage == lineage_) {
                reportError("The tune stopped: " + session->failure());
                publish(true);
            }
            break;
        case Retired::Reason::Stale:
            if (info.lineage == lineage_ && files_) {
                const std::optional<std::uint32_t> hold =
                    newestHold(restore_ ? restore_->hold : std::nullopt, retired.hold);
                restore_ = Restore{lineage_, retired.resumeFrame * 1000 / std::max(info.sampleRate, 1u),
                                   hold};
            } else {
                releaseHold(retired.hold);
            }
            break;
        case Retired::Reason::Ended:
            // Only what the newest Replace started: a command since has replaced it.
            if (info.lineage == lineage_ && files_) {
                ended_ = Ended{info.lineage, retired.endReason};
            }
            break;
        case Retired::Reason::Finished:
        case Retired::Reason::Superseded:
        case Retired::Reason::Lent: // above
            break;
        }
        retired = Retired{};
    }
}

void Worker::waitForWork()
{
    if (awaitedSerial_ != 0) {
        s_.workerWake.waitFor(std::chrono::milliseconds(2));
    } else if (s_.output.paused()) {
        // Nothing plays, so nothing can fail, and retired sessions can wait: until a
        // command or play(), which both wake us (power, DESIGN §5.1).
        s_.workerWake.wait();
    } else if (outstanding_ >= 1) {
        // A replaced session or an engine switch will come back soon (> 1). Or nothing is
        // expected, but the playing session could fail (a CPU jam) or end, and the render
        // thread can't wake us: it mustn't take the lock.
        auto timeout = std::chrono::milliseconds(outstanding_ > 1 ? 100 : 250);
        if (s_.songEnding.load(std::memory_order_acquire)) {
            // The device is playing out the end: the next subtune should follow promptly.
            timeout = std::chrono::milliseconds(5);
        } else if (const auto untilEnd = renderedUntilEnd()) {
            timeout = std::clamp(*untilEnd, std::chrono::milliseconds(5), timeout);
        }
        s_.workerWake.waitFor(timeout);
    } else {
        s_.workerWake.wait();
    }
}

void Worker::publish(bool wakeUi)
{
    updateFadeStatus();
    s_.workerStatus.publish(status_);
    if (wakeUi) {
        std::lock_guard lock(s_.wakeMutex);
        if (s_.wake) {
            s_.wake();
        }
    }
}

void Worker::reportError(const std::string& message)
{
    logError("%s", message.c_str());
    status_.lastError = message;
    ++status_.errorCount;
}

} // namespace flipsid::player_detail
