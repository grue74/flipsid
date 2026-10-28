// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// MixerController against a fake X Air on 127.0.0.1: it asks for the fader, fades it down
// to nothing within the time given, and puts it back when the next song starts; a fixed
// level isn't asked for, and a mixer that doesn't answer isn't touched.

#include <flipsid/log/log.h>
#include <flipsid/mixer/mixer_controller.h>
#include <flipsid/mixer/net.h>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

namespace flipsid::mixer {
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

struct QuietLog {
    QuietLog() { log::setStderrEcho(false); }
    ~QuietLog() { log::setStderrEcho(true); }
};

// Answers fader queries with its fader (`fader` at first, then what it's sent) and records
// every fader it's sent; answers and takes the mute (/mix/on) too.
class FakeXAir {
public:
    explicit FakeXAir(float fader, bool answers = true) : fader_(fader), answers_(answers)
    {
        std::string error;
        REQUIRE_MESSAGE(socket_.bindLoopback(0, error), error);
        thread_ = std::thread([this] { run(); });
    }
    ~FakeXAir()
    {
        stop_ = true;
        thread_.join();
    }
    std::uint16_t port() const { return socket_.port(); }

    struct Set {
        Clock::time_point at;
        float fader = 0.0f;
    };
    std::vector<Set> sets()
    {
        std::lock_guard lock(mutex_);
        return sets_;
    }
    int queries() const { return queries_; }
    bool muted() const { return muted_; }
    int muteSets() const { return muteSets_; }
    // Waits until a set matches, or a second has passed.
    bool waitFor(const std::function<bool(const std::vector<Set>&)>& done)
    {
        const auto deadline = Clock::now() + 1s;
        while (Clock::now() < deadline) {
            if (done(sets())) {
                return true;
            }
            std::this_thread::sleep_for(5ms);
        }
        return done(sets());
    }

private:
    void run()
    {
        while (!stop_) {
            net::UdpSocket::Peer from;
            const auto packet = socket_.receive(20ms, &from);
            if (!packet) {
                continue;
            }
            const auto message = parseOsc(*packet);
            if (message && message->address == "/ch/03/mix/on") {
                if (message->i) {
                    muted_ = *message->i == 0;
                    ++muteSets_;
                } else if (answers_) {
                    socket_.sendTo(oscMessage("/ch/03/mix/on", std::int32_t{muted_ ? 0 : 1}), from);
                }
                continue;
            }
            if (!message || message->address != "/ch/03/mix/fader") {
                continue;
            }
            if (message->f) {
                std::lock_guard lock(mutex_);
                sets_.push_back({Clock::now(), *message->f});
                fader_ = *message->f; // as a mixer would, it answers what it was set to
            } else {
                ++queries_;
                if (answers_) {
                    socket_.sendTo(oscMessage("/ch/03/mix/fader", fader_), from);
                }
            }
        }
    }

    net::UdpSocket socket_;
    std::atomic<float> fader_;
    bool answers_;
    std::atomic<bool> stop_{false};
    std::atomic<int> queries_{0};
    std::atomic<bool> muted_{false};
    std::atomic<int> muteSets_{0};
    std::mutex mutex_;
    std::vector<Set> sets_;
    std::thread thread_;
};

MixerConfig xair(std::uint16_t port)
{
    MixerConfig config;
    config.id = "m1";
    config.name = "Test";
    config.kind = MixerKind::XAir;
    config.host = "127.0.0.1";
    config.port = port;
    config.channel = 3;
    return config;
}

TEST_CASE("mixer controller: fades the X Air's fader out and back")
{
    QuietLog quiet;
    FakeXAir fake(0.5f); // -10 dB
    MixerController controller;
    CHECK(!controller.anyActive());
    controller.configure({xair(fake.port())});
    CHECK(controller.anyActive());

    // Nothing faded yet: a song start leaves the fader alone.
    controller.songStarted();
    std::this_thread::sleep_for(50ms);
    CHECK(fake.sets().empty());

    const auto start = Clock::now();
    controller.fadeOut(200ms);
    REQUIRE(fake.waitFor([](const auto& sets) { return !sets.empty() && sets.back().fader == 0.0f; }));
    const auto sets = fake.sets();
    CHECK(fake.queries() >= 1); // the fade's, and the row's reads every 0.5 s
    CHECK(sets.size() >= 4);
    CHECK(sets.front().fader <= 0.5f);
    for (std::size_t i = 1; i < sets.size(); ++i) {
        CHECK(sets[i].fader <= sets[i - 1].fader);
    }
    // Down within the fade, plus a step and some slack for a busy machine.
    CHECK(sets.back().at - start < 400ms);

    // The next song: back to where it was.
    controller.songStarted();
    REQUIRE(fake.waitFor([](const auto& sets) { return sets.back().fader > 0.0f; }));
    CHECK(fake.sets().back().fader == doctest::Approx(0.5f));
}

TEST_CASE("mixer controller: a fixed level isn't asked for; a silent mixer isn't touched")
{
    QuietLog quiet;
    {
        FakeXAir fake(0.5f);
        MixerController controller;
        MixerConfig config = xair(fake.port());
        config.levelDb = 0.0f; // fader 0.75
        controller.configure({config});
        controller.fadeOut(60ms);
        REQUIRE(fake.waitFor([](const auto& sets) { return !sets.empty() && sets.back().fader == 0.0f; }));
        CHECK(fake.sets().front().fader <= 0.75f); // from the fixed level, not the mixer's 0.5
        CHECK(fake.sets().front().fader > 0.6f);
        controller.songStarted();
        REQUIRE(fake.waitFor([](const auto& sets) { return sets.back().fader > 0.0f; }));
        CHECK(fake.sets().back().fader == doctest::Approx(0.75f));
    }
    {
        FakeXAir fake(0.5f, false);
        MixerController controller;
        controller.configure({xair(fake.port())});
        controller.fadeOut(60ms);
        std::this_thread::sleep_for(500ms); // the 300 ms query timeout and the fade's time
        CHECK(fake.queries() >= 1);
        CHECK(fake.sets().empty());
    }
}

// Waits up to a second for the controller's published state to satisfy `done`.
bool waitForState(const MixerController& controller, const std::function<bool(const MixerState&)>& done)
{
    const auto deadline = Clock::now() + 1500ms;
    while (Clock::now() < deadline) {
        for (const MixerState& state : controller.states()) {
            if (done(state)) {
                return true;
            }
        }
        std::this_thread::sleep_for(10ms);
    }
    return false;
}

TEST_CASE("mixer controller: the row's state, the user's fader and mute, and manual control")
{
    QuietLog quiet;
    FakeXAir fake(0.5f); // -10 dB
    MixerController controller;
    MixerConfig config = xair(fake.port());
    controller.configure({config});
    // Read by itself: where the fader is, and that it isn't muted.
    REQUIRE(waitForState(controller, [](const MixerState& s) {
        return s.reachable && s.faderDb && s.muted && !*s.muted;
    }));
    CHECK(*controller.states().front().faderDb == doctest::Approx(-10.0f));

    // The user's mute: sent as /mix/on 0, never touched by a fade.
    controller.setMuted("m1", true);
    REQUIRE(waitForState(controller, [](const MixerState& s) { return s.muted && *s.muted; }));
    CHECK(fake.muted());
    controller.fadeOut(60ms);
    REQUIRE(fake.waitFor([](const auto& sets) { return !sets.empty() && sets.back().fader == 0.0f; }));
    controller.songStarted();
    REQUIRE(fake.waitFor([](const auto& sets) { return sets.back().fader > 0.0f; }));
    CHECK(fake.muteSets() == 1);
    CHECK(fake.muted());

    // Manual: no fades; the user's fader goes to the mixer.
    config.manual = true;
    controller.configure({config});
    const std::size_t before = fake.sets().size();
    controller.fadeOut(60ms);
    std::this_thread::sleep_for(200ms);
    CHECK(fake.sets().size() == before);
    controller.setFader("m1", 0.0f);
    REQUIRE(fake.waitFor([](const auto& sets) { return sets.back().fader == doctest::Approx(0.75f); }));

    // Back to automatic: the next fade starts from where the user left it (0 dB), and goes
    // back there.
    config.manual = false;
    controller.configure({config});
    std::this_thread::sleep_for(50ms);
    controller.fadeOut(60ms);
    REQUIRE(fake.waitFor([](const auto& sets) { return sets.back().fader == 0.0f; }));
    controller.songStarted();
    REQUIRE(fake.waitFor([](const auto& sets) { return sets.back().fader > 0.0f; }));
    CHECK(fake.sets().back().fader == doctest::Approx(0.75f));
}

TEST_CASE("mixer controller: a test reports the fader's level")
{
    QuietLog quiet;
    FakeXAir fake(0.75f);
    std::atomic<int> woken{0};
    MixerController controller([&] { ++woken; });
    controller.configure({xair(fake.port())});
    controller.test("m1");
    controller.test("nope");
    const auto deadline = Clock::now() + 1s;
    while (woken < 2 && Clock::now() < deadline) {
        std::this_thread::sleep_for(5ms);
    }
    const auto results = controller.takeTestResults();
    REQUIRE(results.size() == 2);
    CHECK(results[0].ok);
    REQUIRE(results[0].levelDb);
    CHECK(*results[0].levelDb == doctest::Approx(0.0f));
    CHECK(results[0].text == "Channel 3 is at 0.0 dB");
    CHECK(!results[1].ok);
    CHECK(controller.takeTestResults().empty());
}

} // namespace
} // namespace flipsid::mixer
