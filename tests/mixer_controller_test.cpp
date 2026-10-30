// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// MixerController against a fake X Air on 127.0.0.1: it asks for the fader, fades it down
// to nothing within the time given, and puts it back when the next song starts; a fixed
// level isn't asked for, and a mixer that doesn't answer isn't touched. The user's Fade
// out / Fade in goes back to the first level however it's clicked, and never above it.

#include <flipsid/log/log.h>
#include <flipsid/mixer/mixer_controller.h>
#include <flipsid/mixer/net.h>

#include <doctest/doctest.h>

#include <algorithm>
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
    // The fader moved on the mixer itself.
    void move(float fader) { fader_ = fader; }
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

// Every fader the fake was sent from `from` on is at most `level` (the X Air law's float).
bool neverAbove(const std::vector<FakeXAir::Set>& sets, std::size_t from, float level)
{
    for (std::size_t i = from; i < sets.size(); ++i) {
        if (sets[i].fader > level + 1e-4f) {
            return false;
        }
    }
    return true;
}

// The faders sent from `from` on only go one way (up: rising), with no step back.
bool oneWay(const std::vector<FakeXAir::Set>& sets, std::size_t from, bool rising)
{
    for (std::size_t i = from + 1; i < sets.size(); ++i) {
        const float change = sets[i].fader - sets[i - 1].fader;
        if (rising ? change < -1e-4f : change > 1e-4f) {
            return false;
        }
    }
    return true;
}

// Sends a fade with `call` and waits for a new fader at `fader` (the last one may already
// be there from the fade before).
bool fadeTo(FakeXAir& fake, const std::function<void()>& call, float fader)
{
    const std::size_t from = fake.sets().size();
    call();
    return fake.waitFor([&](const auto& sets) {
        return sets.size() > from && sets.back().fader == doctest::Approx(fader);
    });
}

TEST_CASE("mixer controller: the user's Fade out and Fade in, turned around, keep the first level")
{
    QuietLog quiet;
    FakeXAir fake(0.5f); // -10 dB
    MixerController controller;
    controller.configure({xair(fake.port())});
    REQUIRE(waitForState(controller, [](const MixerState& s) { return s.reachable; }));

    // Out, then back in before it's down: it turns where it is, without a jump, and stops
    // at -10 dB, taking about as long back as it went down.
    const auto started = Clock::now();
    controller.userFade("m1", true, 400ms);
    REQUIRE(waitForState(controller, [](const MixerState& s) { return s.userFadedOut && s.fading; }));
    std::this_thread::sleep_for(150ms);
    controller.userFade("m1", true, 400ms); // a second click before the button turned: nothing
    const std::size_t atTurn = fake.sets().size();
    const auto turned = Clock::now();
    const auto down = turned - started;
    controller.userFade("m1", false, 400ms);
    REQUIRE(fake.waitFor([&](const auto& sets) {
        return sets.size() > atTurn + 1 && sets.back().fader == doctest::Approx(0.5f);
    }));
    const auto back = Clock::now() - turned;
    REQUIRE(waitForState(controller, [](const MixerState& s) { return !s.userFadedOut && !s.fading; }));
    auto sets = fake.sets();
    REQUIRE(atTurn >= 2);
    CHECK(sets.front().fader <= 0.5f);
    CHECK(sets.front().fader > 0.3f);       // not from the bottom
    // The turn: the lowest fader sent (a step already on its way may follow the click).
    const auto lowest = std::min_element(sets.begin(), sets.end(),
                                         [](const auto& a, const auto& b) { return a.fader < b.fader; });
    const auto turn = static_cast<std::size_t>(lowest - sets.begin());
    CHECK(turn + 2 >= atTurn);
    CHECK(turn + 1 < sets.size());
    CHECK(oneWay(sets, 0, false) == false);  // it did turn
    CHECK(oneWay(sets, turn, true));         // and from there only rose
    CHECK(lowest->fader > 0.1f);             // from mid-way, not from the bottom...
    CHECK(sets[turn + 1].fader < 0.5f);      // ...nor straight to the top
    CHECK(sets[turn + 1].fader - lowest->fader < 0.05f);
    CHECK(neverAbove(sets, 0, 0.5f));
    if (down < 350ms) { // not already at the bottom (a very slow machine)
        CHECK(back > down / 2);
        CHECK(back < down + 150ms);
    }

    // On, off, on, off: still back to -10 dB, never above it.
    const std::size_t before = fake.sets().size();
    controller.userFade("m1", true, 200ms);
    std::this_thread::sleep_for(60ms);
    controller.userFade("m1", false, 200ms);
    std::this_thread::sleep_for(30ms);
    controller.userFade("m1", true, 200ms);
    std::this_thread::sleep_for(40ms);
    controller.userFade("m1", false, 200ms);
    REQUIRE(waitForState(controller, [](const MixerState& s) { return !s.userFadedOut && !s.fading; }));
    REQUIRE(fake.waitFor([](const auto& sets) { return sets.back().fader == doctest::Approx(0.5f); }));
    CHECK(neverAbove(fake.sets(), before, 0.5f));

    // All the way out: it stays there; the tunes' fades and the next song leave it alone.
    REQUIRE(fadeTo(fake, [&] { controller.userFade("m1", true, 60ms); }, 0.0f));
    REQUIRE(waitForState(controller, [](const MixerState& s) { return s.userFadedOut && !s.fading; }));
    const std::size_t atBottom = fake.sets().size();
    controller.fadeOut(60ms);
    controller.songStarted();
    std::this_thread::sleep_for(200ms);
    CHECK(fake.sets().size() == atBottom);

    // Fade in: back to -10 dB, and the button with it.
    REQUIRE(fadeTo(fake, [&] { controller.userFade("m1", false, 60ms); }, 0.5f));
    REQUIRE(waitForState(controller, [](const MixerState& s) { return !s.userFadedOut && !s.fading; }));
    CHECK(neverAbove(fake.sets(), atBottom, 0.5f));
}

TEST_CASE("mixer controller: Fade out takes over a tune's fade, and a tune's fade a Fade in")
{
    QuietLog quiet;
    FakeXAir fake(0.5f); // -10 dB
    MixerController controller;
    controller.configure({xair(fake.port())});
    REQUIRE(waitForState(controller, [](const MixerState& s) { return s.reachable; }));

    // A tune's fade under way: Fade out goes on down from where it is, and Fade in comes
    // back to the level the tune's fade started from, as the next song would have.
    controller.fadeOut(400ms);
    REQUIRE(fake.waitFor([](const auto& sets) { return sets.size() >= 3; }));
    std::this_thread::sleep_for(100ms);
    REQUIRE(fadeTo(fake, [&] { controller.userFade("m1", true, 400ms); }, 0.0f));
    CHECK(oneWay(fake.sets(), 0, false)); // down all the way, never back up to start over
    controller.songStarted();
    std::this_thread::sleep_for(100ms);
    CHECK(fake.sets().back().fader == 0.0f);
    REQUIRE(fadeTo(fake, [&] { controller.userFade("m1", false, 60ms); }, 0.5f));
    CHECK(neverAbove(fake.sets(), 0, 0.5f));
    REQUIRE(waitForState(controller, [](const MixerState& s) { return !s.userFadedOut && !s.fading; }));

    // Fading back in when a tune's fade starts: that fade takes over from where it is, and
    // the next song brings back -10 dB.
    controller.userFade("m1", true, 60ms);
    REQUIRE(waitForState(controller, [](const MixerState& s) { return s.userFadedOut && !s.fading; }));
    controller.userFade("m1", false, 400ms);
    std::this_thread::sleep_for(100ms);
    const std::size_t atTune = fake.sets().size();
    controller.fadeOut(100ms);
    REQUIRE(fake.waitFor([&](const auto& sets) { return sets.size() > atTune && sets.back().fader == 0.0f; }));
    CHECK(oneWay(fake.sets(), atTune, false));
    CHECK(!controller.states().front().userFadedOut);
    REQUIRE(fadeTo(fake, [&] { controller.songStarted(); }, 0.5f));
    CHECK(neverAbove(fake.sets(), 0, 0.5f));
}

TEST_CASE("mixer controller: moving the fader, or another channel, ends a fade's memory")
{
    QuietLog quiet;
    FakeXAir fake(0.5f); // -10 dB
    MixerController controller;
    MixerConfig config = xair(fake.port());
    controller.configure({config});
    REQUIRE(waitForState(controller, [](const MixerState& s) { return s.reachable; }));

    // Faded out, then raised on the mixer: no longer faded out (a Fade in would first drop
    // it to nothing).
    REQUIRE(fadeTo(fake, [&] { controller.userFade("m1", true, 60ms); }, 0.0f));
    REQUIRE(waitForState(controller, [](const MixerState& s) { return s.userFadedOut && !s.fading; }));
    fake.move(0.6f); // after the fake has the fade's last 0, which would undo it
    REQUIRE(waitForState(controller, [](const MixerState& s) { return !s.userFadedOut; }));

    // A tune's fade done, then raised on the mixer (-20 dB): the next song leaves it, and
    // Fade out goes from there and back to it.
    std::size_t from = fake.sets().size();
    controller.fadeOut(60ms);
    REQUIRE(fake.waitFor([&](const auto& sets) { return sets.size() > from + 1 && sets.back().fader == 0.0f; }));
    REQUIRE(waitForState(controller, [](const MixerState& s) { return !s.fading; }));
    fake.move(0.375f);
    REQUIRE(waitForState(controller, [](const MixerState& s) { return s.faderDb && *s.faderDb > -21.0f; }));
    from = fake.sets().size();
    controller.songStarted();
    std::this_thread::sleep_for(100ms);
    CHECK(fake.sets().size() == from);
    REQUIRE(fadeTo(fake, [&] { controller.userFade("m1", true, 60ms); }, 0.0f));
    CHECK(fake.sets()[from].fader <= 0.375f + 1e-4f);
    CHECK(fake.sets()[from].fader > 0.2f);
    REQUIRE(fadeTo(fake, [&] { controller.userFade("m1", false, 60ms); }, 0.375f));
    CHECK(neverAbove(fake.sets(), from, 0.375f));

    // Faded out, then the row's fader (manual control) moved: that level is the user's.
    controller.userFade("m1", true, 60ms);
    REQUIRE(waitForState(controller, [](const MixerState& s) { return s.userFadedOut && !s.fading; }));
    config.manual = true;
    controller.configure({config});
    std::this_thread::sleep_for(50ms);
    CHECK(controller.states().front().userFadedOut); // manual control alone doesn't end it
    controller.setFader("m1", -20.0f);
    REQUIRE(waitForState(controller, [](const MixerState& s) { return !s.userFadedOut; }));
    REQUIRE(fake.waitFor([](const auto& sets) { return sets.back().fader == doctest::Approx(0.375f); }));

    // Fading out, then the entry moved to another channel (one the fake doesn't take):
    // that fade is over, and nothing more is sent to channel 3.
    config.manual = false;
    controller.configure({config});
    controller.userFade("m1", true, 400ms);
    REQUIRE(waitForState(controller, [](const MixerState& s) { return s.userFadedOut && s.fading; }));
    config.channel = 4;
    controller.configure({config});
    std::this_thread::sleep_for(50ms);
    from = fake.sets().size();
    std::this_thread::sleep_for(150ms);
    CHECK(fake.sets().size() == from);
    CHECK(!controller.states().front().userFadedOut);
}

} // namespace
} // namespace flipsid::mixer
