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
constexpr Ms connectTimeout(1000);
// A console that's off isn't tried again for every step of a fade.
constexpr Ms reconnectInterval(2000);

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
        enum class Kind { Configure, Fade, SongStarted, Test } kind = Kind::Fade;
        std::vector<MixerConfig> mixers;
        Ms duration{0};
        Clock::time_point at;
        std::string id;
    };

    struct Ramp {
        Clock::time_point start;
        double totalMs = 0.0;
        float fromDb = 0.0f;
    };

    // One mixer, as the thread keeps it.
    struct Mixer {
        MixerConfig config;
        net::UdpSocket udp;
        std::unique_ptr<net::TcpLines> tcp = std::make_unique<net::TcpLines>();
        std::optional<Clock::time_point> lastConnect;
        std::optional<float> restoreDb; // the level a fade started from
        bool lowered = false;           // a fade of ours has moved the fader
        std::optional<Ramp> ramp;
        float currentDb = 0.0f; // the last level sent while lowering
        Clock::time_point nextStep;
        std::string lastError; // logged once until something works again
    };

    std::function<void()> onResult;
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::vector<Command> commands;
    std::vector<MixerConfig> configs; // for anyActive()
    std::vector<TestResult> results;
    bool quit = false;
    std::thread thread;

    // The thread's own.
    std::vector<Mixer> mixers;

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
    void step(Mixer& m, Clock::time_point now);

    bool connect(Mixer& m, std::string& error);
    std::optional<float> queryLevel(Mixer& m, std::string& error);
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
                if (m.ramp) {
                    next = next ? std::min(*next, m.nextStep) : m.nextStep;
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
                if (m.ramp && now >= m.nextStep) {
                    step(m, now);
                }
            }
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
                kept.config.kind != config.kind) {
                kept.udp.close();
                kept.tcp->close();
                kept.lastConnect.reset();
            }
            if (kept.config.levelDb != config.levelDb && config.levelDb && kept.lowered) {
                kept.restoreDb = config.levelDb; // the new fixed level is where it goes back to
            }
            kept.config = std::move(config);
            next.push_back(std::move(kept));
        } else {
            Mixer added;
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
        if (!m.config.active) {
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
        m.lastError.clear();
    } else {
        fail(m, "can't move the fader", error);
    }
    if (remaining <= 0.0) {
        m.ramp.reset();
        m.currentDb = minusInfinityDb;
        return;
    }
    m.nextStep = now + stepInterval;
}

void MixerController::Impl::songStarted()
{
    for (Mixer& m : mixers) {
        if (!m.lowered) {
            continue;
        }
        m.ramp.reset();
        const float level = m.restoreDb.value_or(0.0f);
        std::string error;
        if (setLevel(m, level, error)) {
            m.lowered = false;
            m.lastError.clear();
            logInfo("%s: back to %s", describe(m.config).c_str(), formatDb(level).c_str());
        } else {
            // Stays lowered, so the next song start tries again.
            fail(m, "can't put the fader back", error);
        }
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
    const bool udp = m.config.kind != MixerKind::YamahaQl;
    if (udp ? m.udp.isOpen() : m.tcp->isOpen()) {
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
    return udp ? m.udp.connect(m.config.host, m.config.effectivePort(), error)
               : m.tcp->connect(m.config.host, m.config.effectivePort(), connectTimeout, error);
}

std::optional<float> MixerController::Impl::queryLevel(Mixer& m, std::string& error)
{
    if (!connect(m, error)) {
        return std::nullopt;
    }
    const auto deadline = Clock::now() + queryTimeout;
    const auto left = [&] {
        return std::max(std::chrono::duration_cast<Ms>(deadline - Clock::now()), Ms(0));
    };
    const std::uint32_t channel = m.config.channel;
    if (m.config.kind == MixerKind::YamahaQl) {
        while (m.tcp->readLine(Ms(0))) {
            // What came unasked (NOTIFY lines, OKs of our sets) isn't the answer.
        }
        if (!m.tcp->send(rcpGetFader(channel), error)) {
            return std::nullopt;
        }
        while (const auto line = m.tcp->readLine(left())) {
            if (const auto level = parseRcpFader(*line, channel)) {
                return dbFromYamahaLevel(*level);
            }
            if (line->rfind("ERROR", 0) == 0) {
                error = "the console said: " + *line;
                return std::nullopt;
            }
        }
        error = m.tcp->isOpen() ? "no answer within " + std::to_string(queryTimeout.count()) + " ms"
                                : std::string("the connection closed");
        return std::nullopt;
    }
    while (m.udp.receive(Ms(0))) {
    }
    const bool xair = m.config.kind == MixerKind::XAir;
    const std::string address = xair ? xairFaderAddress(channel) : yamahaOscFaderAddress(false, channel);
    if (!m.udp.send(oscMessage(address), error)) {
        return std::nullopt;
    }
    while (const auto packet = m.udp.receive(left())) {
        const auto reply = parseOsc(*packet);
        if (!reply) {
            continue;
        }
        if (xair && reply->address == address && reply->f) {
            return xairFaderToDb(*reply->f);
        }
        // Yamaha's answer format isn't documented for get (unverified): take the first
        // reply about this parameter that carries a level.
        if (!xair && reply->address.find("MIXER:Current/InCh/Fader/Level") != std::string::npos) {
            if (reply->i) {
                return dbFromYamahaLevel(*reply->i);
            }
            if (reply->f) {
                return *reply->f;
            }
        }
    }
    error = "no answer within " + std::to_string(queryTimeout.count()) + " ms";
    return std::nullopt;
}

bool MixerController::Impl::setLevel(Mixer& m, float db, std::string& error)
{
    if (!connect(m, error)) {
        return false;
    }
    const std::uint32_t channel = m.config.channel;
    switch (m.config.kind) {
    case MixerKind::XAir:
        return m.udp.send(oscMessage(xairFaderAddress(channel), xairDbToFader(db)), error);
    case MixerKind::YamahaOsc:
        return m.udp.send(oscMessage(yamahaOscFaderAddress(true, channel), yamahaLevelFromDb(db)), error);
    case MixerKind::YamahaQl:
        if (!m.tcp->send(rcpSetFader(channel, yamahaLevelFromDb(db)), error)) {
            return false;
        }
        // The console answers every set; read what's there so it doesn't pile up.
        while (m.tcp->readLine(Ms(0))) {
        }
        return true;
    }
    return false;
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
