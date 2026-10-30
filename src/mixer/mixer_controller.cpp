// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/mixer/mixer_controller.h>

#include <flipsid/log/log.h>
#include <flipsid/mixer/net.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <utility>

namespace flipsid::mixer {

namespace {

using Clock = std::chrono::steady_clock;
using Ms = std::chrono::milliseconds;

// An update every 25 ms makes a fade smooth on the X Air (one every ~180 ms already
// sounded smooth on the Ultimate 64's mixer, docs/ultimate-rest-api.md) and is far below
// what a mixer's network side takes.
constexpr Ms stepInterval(25);
// How long a mixer gets to say where its fader is. A fade waits for it, so it's short.
constexpr Ms queryTimeout(300);
// A console that's off isn't tried again for every step of a fade.
constexpr Ms reconnectInterval(2000);
// The row's fader and mute follow the mixer this often. Each read waits at most
// pollTimeout, so a fade asked for meanwhile starts that much late at worst (its time
// runs from the call: only its first steps are skipped).
constexpr Ms pollInterval(500);
constexpr Ms pollTimeout(100);
// The X Air sends a meter subscription's values every 50 ms for 10 s. Asked again well
// before then, so a lost request doesn't blank the meter; stale after a second without.
constexpr Ms meterInterval(50);
constexpr Ms meterRenew(5000);
constexpr Ms meterStale(1000);

} // namespace

std::string formatDb(float db)
{
    if (std::isinf(db) && db < 0.0f) {
        return "-inf dB";
    }
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f dB", static_cast<double>(db));
    return text;
}

std::string describe(const MixerConfig& mixer)
{
    return "Mixer \"" + mixer.name + "\" (" + std::string(kindLabel(mixer.kind)) + " " + mixer.host + ", channel " +
           std::to_string(mixer.channel) + ")";
}

struct MixerController::Impl {
    struct Command {
        enum class Kind { Configure, Fade, SongStarted, Test, SetFader, SetMuted, UserFade, Metering } kind = Kind::Fade;
        std::vector<MixerConfig> mixers;
        Ms duration{0};
        Clock::time_point at;
        std::string id;
        float db = 0.0f;   // SetFader
        bool muted = false; // SetMuted
        bool out = false;   // UserFade
        bool on = false;    // Metering
    };

    struct Ramp {
        Clock::time_point start;
        double totalMs = 0.0;
        float fromDb = 0.0f;
    };

    // The user's Fade out / Fade in. A position (1: at levelDb, 0: -inf) that moves with
    // time rather than a ramp from a start, so turning around mid-way takes as long back
    // as it took to get there, without a jump.
    struct UserFade {
        float levelDb = 0.0f; // where Fade in goes back to
        double position = 1.0;
        bool out = true;      // the way it was last asked to go
        double totalMs = 0.0;
        Clock::time_point moved; // when position was last moved
        bool settled = false;    // the end's level reached the mixer (a lost one is sent again)
        bool ramping() const { return out ? position > 0.0 : position < 1.0; }
        bool moving() const { return ramping() || !settled; }
        void advance(Clock::time_point now)
        {
            if (ramping()) {
                const double elapsed = std::chrono::duration<double, std::milli>(now - moved).count();
                position = std::clamp(position + (out ? -elapsed : elapsed) / totalMs, 0.0, 1.0);
            }
            moved = now;
        }
    };

    // One mixer, as the thread keeps it.
    struct Mixer {
        MixerConfig config;
        net::UdpSocket udp;
        std::optional<Clock::time_point> lastConnect;
        std::optional<float> restoreDb; // the level a fade started from
        bool lowered = false;           // a fade of ours has moved the fader
        std::optional<Ramp> ramp;
        std::optional<UserFade> userFade; // from a Fade out until a Fade in is done
        float currentDb = 0.0f; // the last level sent while lowering
        Clock::time_point nextStep;
        Clock::time_point nextPoll;
        std::optional<Clock::time_point> nextSubscribe; // the meters' next request; none: now
        Clock::time_point lastMeters;                   // when the last ones came
        std::string lastError; // logged once until something works again
        MixerState state;      // as published
        bool moving() const { return ramp || (userFade && userFade->moving()); }
    };

    std::function<void()> onResult;
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::vector<Command> commands;
    std::vector<MixerConfig> configs; // for anyActive()
    std::vector<TestResult> results;
    std::vector<MixerState> published;
    bool quit = false;
    std::thread thread;

    // The thread's own.
    std::vector<Mixer> mixers;
    bool metering = false;

    void push(Command command)
    {
        {
            std::lock_guard lock(mutex);
            commands.push_back(std::move(command));
        }
        wake.notify_one();
    }

    void run();
    void apply(Command& command);
    void configure(std::vector<MixerConfig> list);
    void fade(Clock::time_point at, Ms duration);
    void songStarted();
    void test(const std::string& id);
    void userFade(Mixer& m, bool out, Ms duration);
    void step(Mixer& m, Clock::time_point now);
    void stepUser(Mixer& m, Clock::time_point now);
    void poll(Mixer& m, Clock::time_point now);
    void meter(Mixer& m, Clock::time_point now);
    bool takeMeters(Mixer& m, std::string_view packet);
    void setMetering(bool on);
    void publish();

    bool connect(Mixer& m, std::string& error);
    std::optional<OscReply> query(Mixer& m, const std::string& address, Ms timeout, std::string& error);
    std::optional<float> queryLevel(Mixer& m, std::string& error, Ms timeout = queryTimeout);
    bool setLevel(Mixer& m, float db, std::string& error);
    void fail(Mixer& m, const std::string& what, const std::string& error);
};

void MixerController::Impl::run()
{
    for (;;) {
        std::vector<Command> taken;
        {
            std::unique_lock lock(mutex);
            std::optional<Clock::time_point> next;
            for (const Mixer& m : mixers) {
                if (m.moving()) {
                    next = next ? std::min(*next, m.nextStep) : m.nextStep;
                } else if (m.config.active) {
                    next = next ? std::min(*next, m.nextPoll) : m.nextPoll;
                }
                if (metering && m.config.active) {
                    const auto due = Clock::now() + meterInterval;
                    next = next ? std::min(*next, due) : due;
                }
            }
            const auto ready = [this] { return quit || !commands.empty(); };
            if (next) {
                wake.wait_until(lock, *next, ready);
            } else {
                wake.wait(lock, ready);
            }
            if (quit) {
                return;
            }
            taken.swap(commands);
        }
        // An exception escaping would end the app; one ends only what it was doing.
        try {
            for (Command& command : taken) {
                apply(command);
            }
            const auto now = Clock::now();
            for (Mixer& m : mixers) {
                if (m.userFade && m.userFade->moving() && now >= m.nextStep) {
                    stepUser(m, now);
                } else if (m.ramp && now >= m.nextStep) {
                    step(m, now);
                } else if (!m.moving() && m.config.active && now >= m.nextPoll) {
                    poll(m, now);
                }
                if (metering && m.config.active) {
                    meter(m, now);
                } else if (m.state.inDb || m.state.outDb) {
                    m.state.inDb.reset(); // switched off while shown
                    m.state.outDb.reset();
                }
            }
            publish();
        } catch (const std::exception& e) {
            logError("mixer: %s", e.what());
        }
    }
}

void MixerController::Impl::apply(Command& command)
{
    switch (command.kind) {
    case Command::Kind::Configure:
        configure(std::move(command.mixers));
        break;
    case Command::Kind::Fade:
        fade(command.at, command.duration);
        break;
    case Command::Kind::SongStarted:
        songStarted();
        break;
    case Command::Kind::Test:
        test(command.id);
        break;
    case Command::Kind::Metering:
        setMetering(command.on);
        break;
    case Command::Kind::SetFader:
    case Command::Kind::SetMuted:
    case Command::Kind::UserFade:
        for (Mixer& m : mixers) {
            if (m.config.id != command.id) {
                continue;
            }
            std::string error;
            if (command.kind == Command::Kind::UserFade) {
                userFade(m, command.out, command.duration);
            } else if (command.kind == Command::Kind::SetFader) {
                // The user took the fader: where it is now is theirs, whatever a fade of
                // ours (the tunes' or the button's) remembered.
                m.ramp.reset();
                m.lowered = false;
                m.restoreDb.reset();
                m.userFade.reset();
                m.state.userFadedOut = false;
                m.state.fading = false;
                if (setLevel(m, command.db, error)) {
                    m.currentDb = command.db;
                    m.state.faderDb = command.db;
                } else {
                    fail(m, "can't move the fader", error);
                }
            } else {
                const std::string address = xairMuteAddress(m.config.channel);
                if (connect(m, error) && m.udp.send(oscMessage(address, std::int32_t{command.muted ? 0 : 1}), error)) {
                    m.state.muted = command.muted;
                    logInfo("%s: %s by the user", describe(m.config).c_str(), command.muted ? "muted" : "unmuted");
                } else {
                    fail(m, "can't mute or unmute", error);
                }
            }
        }
        break;
    }
}

void MixerController::Impl::configure(std::vector<MixerConfig> list)
{
    std::vector<Mixer> next;
    next.reserve(list.size());
    for (MixerConfig& config : list) {
        const auto old = std::find_if(mixers.begin(), mixers.end(),
                                      [&](const Mixer& m) { return m.config.id == config.id; });
        if (old != mixers.end()) {
            Mixer kept = std::move(*old);
            if (kept.config.host != config.host || kept.config.effectivePort() != config.effectivePort() ||
                kept.config.kind != config.kind || kept.config.channel != config.channel) {
                // Another fader: what a fade knew about the old one (its level to come back
                // to) could raise this one, and the old one is no longer ours to move.
                kept.udp.close();
                kept.lastConnect.reset();
                kept.ramp.reset();
                kept.lowered = false;
                kept.restoreDb.reset();
                kept.userFade.reset();
                kept.state.fading = false;
                kept.state.userFadedOut = false;
                kept.state.faderDb.reset();
                kept.state.muted.reset();
                kept.state.reachable = false;
                kept.state.inDb.reset();
                kept.state.outDb.reset();
                kept.nextPoll = {};
                kept.nextSubscribe.reset();
            }
            if (kept.config.levelDb != config.levelDb && config.levelDb && kept.lowered) {
                kept.restoreDb = config.levelDb; // the new fixed level is where it goes back to
            }
            if (kept.config.manual != config.manual) {
                // Either way, what a fade remembered is gone: the user's fader is where the
                // next fade starts (and, for the mixer's own level, goes back to).
                kept.ramp.reset();
                kept.lowered = false;
                kept.restoreDb.reset();
                kept.state.fading = kept.userFade && kept.userFade->moving(); // the user's goes on
                logInfo("%s: %s control", describe(config).c_str(), config.manual ? "manual" : "automatic");
            }
            kept.config = std::move(config);
            next.push_back(std::move(kept));
        } else {
            Mixer added;
            added.state.id = config.id;
            added.config = std::move(config);
            next.push_back(std::move(added));
        }
    }
    mixers = std::move(next);
}

void MixerController::Impl::fade(Clock::time_point at, Ms duration)
{
    const double totalMs = static_cast<double>(std::max<std::int64_t>(duration.count(), 1));
    for (Mixer& m : mixers) {
        if (!m.config.active || m.config.manual) {
            continue;
        }
        if (m.userFade && m.userFade->out) {
            continue; // faded out by the user: theirs until Fade in
        }
        if (m.userFade) {
            // On its way back in: the tune's fade takes over from where it is, and the next
            // song brings back the level the user's fade started from.
            UserFade& user = *m.userFade;
            user.advance(Clock::now());
            const float current = fadeLevelDb(user.levelDb, user.position * user.totalMs, user.totalMs);
            m.restoreDb = user.levelDb;
            m.lowered = true;
            m.currentDb = current;
            m.ramp = Ramp{at, totalMs, current};
            m.nextStep = Clock::now();
            m.userFade.reset();
            m.state.fading = true;
            m.state.userFadedOut = false;
            logInfo("%s: fading out from %s over %.1f s, ending the user's Fade in", describe(m.config).c_str(),
                    formatDb(current).c_str(), totalMs / 1000.0);
            continue;
        }
        if (m.ramp) {
            // A fade during a fade (a skip while the song's end fades): on from where it is.
            m.ramp = Ramp{at, totalMs, m.currentDb};
            m.nextStep = Clock::now();
            continue;
        }
        if (m.lowered) {
            continue; // down already, waiting for the next song
        }
        std::string error;
        float from = 0.0f;
        if (m.config.levelDb) {
            from = *m.config.levelDb;
        } else if (const auto level = queryLevel(m, error)) {
            from = *level;
        } else {
            fail(m, "can't read the fader, so it doesn't fade", error);
            continue;
        }
        m.restoreDb = from;
        m.lowered = true;
        m.currentDb = from;
        m.ramp = Ramp{at, totalMs, from};
        m.nextStep = Clock::now();
        m.state.fading = true;
        logInfo("%s: fading out from %s over %.1f s", describe(m.config).c_str(), formatDb(from).c_str(),
                totalMs / 1000.0);
    }
}

void MixerController::Impl::step(Mixer& m, Clock::time_point now)
{
    const Ramp& ramp = *m.ramp;
    const double elapsed = std::chrono::duration<double, std::milli>(now - ramp.start).count();
    const double remaining = ramp.totalMs - elapsed;
    const float db = fadeLevelDb(ramp.fromDb, remaining, ramp.totalMs);
    std::string error;
    if (setLevel(m, db, error)) {
        m.currentDb = db;
        m.state.faderDb = db;
        m.lastError.clear();
    } else {
        fail(m, "can't move the fader", error);
    }
    if (remaining <= 0.0) {
        m.ramp.reset();
        m.currentDb = minusInfinityDb;
        m.state.faderDb = minusInfinityDb;
        m.state.fading = false;
        m.nextPoll = now + pollInterval;
        return;
    }
    m.nextStep = now + stepInterval;
}

void MixerController::Impl::songStarted()
{
    for (Mixer& m : mixers) {
        if (!m.lowered || m.config.manual || m.userFade) {
            continue;
        }
        m.ramp.reset();
        m.state.fading = false;
        const float level = m.restoreDb.value_or(0.0f);
        std::string error;
        if (setLevel(m, level, error)) {
            m.state.faderDb = level;
            m.lowered = false;
            m.lastError.clear();
            logInfo("%s: back to %s", describe(m.config).c_str(), formatDb(level).c_str());
        } else {
            // Stays lowered, so the next song start tries again.
            fail(m, "can't put the fader back", error);
        }
    }
}

void MixerController::Impl::userFade(Mixer& m, bool out, Ms duration)
{
    const auto now = Clock::now();
    if (m.userFade) {
        UserFade& fade = *m.userFade;
        if (fade.out == out) {
            return; // asked again before the button turned
        }
        fade.advance(now); // turns around from where it is
        fade.out = out;
        fade.settled = false;
        fade.totalMs = static_cast<double>(std::max<std::int64_t>(duration.count(), 1));
        m.nextStep = now;
        m.state.fading = fade.moving();
        m.state.userFadedOut = out;
        logInfo("%s: fading %s by the user, back to %s", describe(m.config).c_str(), out ? "out" : "in",
                formatDb(fade.levelDb).c_str());
        return;
    }
    if (!out) {
        return; // up already
    }
    // The level to come back to: where a fade of ours started (it's what the next song
    // would have restored), or else where the fader is. Not a guess: one could later
    // raise a fader the user had down.
    float level = 0.0f;
    float current = 0.0f;
    if (m.ramp) {
        level = m.restoreDb.value_or(m.currentDb);
        current = m.currentDb;
    } else {
        std::string error;
        const auto read = queryLevel(m, error);
        if (!read) {
            fail(m, "can't read the fader, so it doesn't fade", error);
            return;
        }
        current = *read;
        // Still down from a tune's fade: it comes back to that fade's level. Moved since,
        // and where it is now is the user's.
        level = m.lowered && std::isinf(*read) && m.restoreDb ? *m.restoreDb : *read;
    }
    // Where the fader is on the way down (the fade's square law backwards), so a fade of
    // ours taken over goes on from there.
    double position = 0.0;
    if (!std::isinf(level) && !std::isinf(current)) {
        position = std::clamp(std::pow(10.0, static_cast<double>(current - level) / 40.0), 0.0, 1.0);
    }
    m.ramp.reset();
    m.lowered = false;
    m.restoreDb.reset();
    const double totalMs = static_cast<double>(std::max<std::int64_t>(duration.count(), 1));
    m.userFade = UserFade{level, position, true, totalMs, now};
    m.nextStep = now;
    m.state.fading = m.userFade->moving();
    m.state.userFadedOut = true;
    logInfo("%s: fading out by the user from %s over %.1f s", describe(m.config).c_str(), formatDb(current).c_str(),
            position * totalMs / 1000.0);
}

void MixerController::Impl::stepUser(Mixer& m, Clock::time_point now)
{
    UserFade& fade = *m.userFade;
    fade.advance(now);
    const float db = fadeLevelDb(fade.levelDb, fade.position * fade.totalMs, fade.totalMs);
    std::string error;
    const bool sent = setLevel(m, db, error);
    if (sent) {
        m.currentDb = db;
        m.state.faderDb = db;
        m.lastError.clear();
    } else {
        fail(m, "can't move the fader", error);
    }
    // The end's level is sent until it goes through: a fader left above -inf would read as
    // moved by the user, and the level to come back to would be forgotten.
    if (fade.ramping() || !sent) {
        m.nextStep = now + stepInterval;
        return;
    }
    fade.settled = true;
    m.state.fading = false;
    m.nextPoll = now + pollInterval;
    if (!fade.out) {
        logInfo("%s: faded in by the user, at %s", describe(m.config).c_str(), formatDb(fade.levelDb).c_str());
        m.userFade.reset();
        m.state.userFadedOut = false;
    }
}

void MixerController::Impl::test(const std::string& id)
{
    TestResult result;
    result.id = id;
    const auto found = std::find_if(mixers.begin(), mixers.end(), [&](const Mixer& m) { return m.config.id == id; });
    if (found == mixers.end()) {
        result.text = "Not set up";
    } else {
        found->lastConnect.reset(); // a test tries now, whatever failed before
        std::string error;
        if (const auto level = queryLevel(*found, error)) {
            result.ok = true;
            result.levelDb = level;
            result.text = "Channel " + std::to_string(found->config.channel) + " is at " + formatDb(*level);
        } else {
            result.text = error;
        }
        logInfo("%s: test: %s", describe(found->config).c_str(), result.text.c_str());
    }
    {
        std::lock_guard lock(mutex);
        results.push_back(std::move(result));
    }
    if (onResult) {
        onResult();
    }
}

bool MixerController::Impl::connect(Mixer& m, std::string& error)
{
    if (m.udp.isOpen()) {
        return true;
    }
    const auto now = Clock::now();
    if (m.lastConnect && now - *m.lastConnect < reconnectInterval) {
        error = m.lastError.empty() ? std::string("not connected") : m.lastError;
        return false;
    }
    m.lastConnect = now;
    if (m.config.host.empty()) {
        error = "no address set";
        return false;
    }
    return m.udp.connect(m.config.host, m.config.effectivePort(), error);
}

std::optional<OscReply> MixerController::Impl::query(Mixer& m, const std::string& address, Ms timeout,
                                                     std::string& error)
{
    if (!connect(m, error)) {
        return std::nullopt;
    }
    const auto deadline = Clock::now() + timeout;
    const auto left = [&] {
        return std::max(std::chrono::duration_cast<Ms>(deadline - Clock::now()), Ms(0));
    };
    while (const auto packet = m.udp.receive(Ms(0))) {
        takeMeters(m, *packet); // late answers to an earlier read aren't this one's
    }
    if (!m.udp.send(oscMessage(address), error)) {
        return std::nullopt;
    }
    while (const auto packet = m.udp.receive(left())) {
        if (takeMeters(m, *packet)) {
            continue;
        }
        auto reply = parseOsc(*packet);
        if (reply && reply->address == address && (reply->f || reply->i)) {
            return reply;
        }
    }
    error = "no answer within " + std::to_string(timeout.count()) + " ms";
    return std::nullopt;
}

std::optional<float> MixerController::Impl::queryLevel(Mixer& m, std::string& error, Ms timeout)
{
    const auto reply = query(m, xairFaderAddress(m.config.channel), timeout, error);
    if (!reply || !reply->f) {
        if (reply) {
            error = "the mixer's answer had no level";
        }
        return std::nullopt;
    }
    return xairFaderToDb(*reply->f);
}

void MixerController::Impl::poll(Mixer& m, Clock::time_point now)
{
    m.nextPoll = now + pollInterval;
    std::string error;
    const auto level = queryLevel(m, error, pollTimeout);
    m.state.reachable = level.has_value();
    if (!level) {
        return; // not logged: a mixer that's off would fill the log
    }
    m.state.faderDb = *level;
    if (m.userFade && !m.userFade->moving() && !std::isinf(*level)) {
        // Raised on the mixer while faded out: the level is the user's again, and a Fade in
        // would first drop it to nothing.
        logInfo("%s: moved on the mixer, so it's no longer faded out", describe(m.config).c_str());
        m.userFade.reset();
        m.state.userFadedOut = false;
    }
    if (m.lowered && !m.ramp && !std::isinf(*level)) {
        // Likewise after a tune's fade: the next song doesn't put back a level over theirs.
        logInfo("%s: moved on the mixer after a fade, so the next song leaves it", describe(m.config).c_str());
        m.lowered = false;
        m.restoreDb.reset();
        m.currentDb = *level;
    }
    if (const auto on = query(m, xairMuteAddress(m.config.channel), pollTimeout, error)) {
        if (on->i) {
            m.state.muted = *on->i == 0;
        } else if (on->f) {
            m.state.muted = *on->f < 0.5f;
        }
    }
}

void MixerController::Impl::setMetering(bool on)
{
    metering = on;
    for (Mixer& m : mixers) {
        // Off, the subscriptions run out by themselves within 10 s; what still comes is
        // drained with the next read.
        m.nextSubscribe.reset();
        m.state.inDb.reset();
        m.state.outDb.reset();
    }
}

void MixerController::Impl::meter(Mixer& m, Clock::time_point now)
{
    if (!m.nextSubscribe || now >= *m.nextSubscribe) {
        m.nextSubscribe = now + meterRenew;
        std::string error;
        if (!connect(m, error) || !m.udp.send(xairMeterRequest(m.config.channel), error)) {
            return; // not logged: the row says it isn't answering
        }
    }
    while (const auto packet = m.udp.receive(Ms(0))) {
        takeMeters(m, *packet);
    }
    if (now - m.lastMeters > meterStale) {
        m.state.inDb.reset();
        m.state.outDb.reset();
    }
}

bool MixerController::Impl::takeMeters(Mixer& m, std::string_view packet)
{
    const auto reply = parseOsc(packet);
    const auto meters = reply ? parseXairChannelMeters(*reply) : std::nullopt;
    if (!meters) {
        return false;
    }
    if (!metering || !m.config.active) {
        return true; // a subscription running out
    }
    // In 0.5 dB steps: finer only redraws the row for nothing.
    const auto step = [](float db) { return std::isinf(db) ? db : std::round(db * 2.0f) / 2.0f; };
    m.state.inDb = step(meters->inDb);
    m.state.outDb = step(meters->outDb);
    m.lastMeters = Clock::now();
    return true;
}

void MixerController::Impl::publish()
{
    std::vector<MixerState> now;
    now.reserve(mixers.size());
    for (Mixer& m : mixers) {
        m.state.id = m.config.id;
        now.push_back(m.state);
    }
    bool changed = false;
    {
        std::lock_guard lock(mutex);
        changed = now != published;
        if (changed) {
            published = std::move(now);
        }
    }
    if (changed && onResult) {
        onResult();
    }
}

bool MixerController::Impl::setLevel(Mixer& m, float db, std::string& error)
{
    if (!connect(m, error)) {
        return false;
    }
    const std::uint32_t channel = m.config.channel;
    return m.udp.send(oscMessage(xairFaderAddress(channel), xairDbToFader(db)), error);
}

void MixerController::Impl::fail(Mixer& m, const std::string& what, const std::string& error)
{
    if (error == m.lastError) {
        return;
    }
    m.lastError = error;
    logError("%s %s: %s", describe(m.config).c_str(), what.c_str(), error.c_str());
}

MixerController::MixerController(std::function<void()> onResult) : impl_(std::make_unique<Impl>())
{
    impl_->onResult = std::move(onResult);
    impl_->thread = std::thread([impl = impl_.get()] { impl->run(); });
}

MixerController::~MixerController()
{
    {
        std::lock_guard lock(impl_->mutex);
        impl_->quit = true;
    }
    impl_->wake.notify_one();
    impl_->thread.join();
}

void MixerController::configure(std::vector<MixerConfig> mixers)
{
    {
        std::lock_guard lock(impl_->mutex);
        impl_->configs = mixers;
    }
    Impl::Command command;
    command.kind = Impl::Command::Kind::Configure;
    command.mixers = std::move(mixers);
    impl_->push(std::move(command));
}

void MixerController::fadeOut(std::chrono::milliseconds duration)
{
    Impl::Command command;
    command.kind = Impl::Command::Kind::Fade;
    command.duration = duration;
    command.at = Clock::now();
    impl_->push(std::move(command));
}

void MixerController::songStarted()
{
    Impl::Command command;
    command.kind = Impl::Command::Kind::SongStarted;
    impl_->push(std::move(command));
}

void MixerController::test(std::string id)
{
    Impl::Command command;
    command.kind = Impl::Command::Kind::Test;
    command.id = std::move(id);
    impl_->push(std::move(command));
}

void MixerController::setFader(std::string id, float db)
{
    Impl::Command command;
    command.kind = Impl::Command::Kind::SetFader;
    command.id = std::move(id);
    command.db = db;
    impl_->push(std::move(command));
}

void MixerController::setMuted(std::string id, bool muted)
{
    Impl::Command command;
    command.kind = Impl::Command::Kind::SetMuted;
    command.id = std::move(id);
    command.muted = muted;
    impl_->push(std::move(command));
}

void MixerController::userFade(std::string id, bool out, std::chrono::milliseconds duration)
{
    Impl::Command command;
    command.kind = Impl::Command::Kind::UserFade;
    command.id = std::move(id);
    command.out = out;
    command.duration = duration;
    impl_->push(std::move(command));
}

void MixerController::setMetering(bool on)
{
    Impl::Command command;
    command.kind = Impl::Command::Kind::Metering;
    command.on = on;
    impl_->push(std::move(command));
}

std::vector<MixerState> MixerController::states() const
{
    std::lock_guard lock(impl_->mutex);
    return impl_->published;
}

std::vector<TestResult> MixerController::takeTestResults()
{
    std::lock_guard lock(impl_->mutex);
    return std::exchange(impl_->results, {});
}

bool MixerController::anyActive() const
{
    std::lock_guard lock(impl_->mutex);
    return std::any_of(impl_->configs.begin(), impl_->configs.end(),
                       [](const MixerConfig& m) { return m.active && !m.host.empty(); });
}

} // namespace flipsid::mixer
