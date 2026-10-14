// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// ultimate's service against fake devices: a hand-written DeviceApi that records every
// call, answers from a script, and can hold sidplay until the test lets it go (or the
// service cancels it). That makes "two devices at once" and "the newer play wins"
// deterministic: the test waits for the held call instead of sleeping.

#include "fixtures/temp_dir.h"

#include <flipsid/common/timed_wait.h>
#include <flipsid/log/log.h>
#include <flipsid/ultimate/ultimate_service.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace flipsid {
namespace {

using namespace std::chrono_literals;
using ultimate::ApiResult;
using ultimate::DeviceConfig;
using ultimate::DeviceState;
using ultimate::DeviceStatus;
using ultimate::QuitAction;
using ultimate::UltimateService;

constexpr auto timeout = 10s;

struct QuietLog {
    QuietLog() { log::setStderrEcho(false); }
    ~QuietLog() { log::setStderrEcho(true); }
};

constexpr const char* u64Info =
    R"({"product":"Ultimate 64 Elite","firmware_version":"3.15a","core_version":"1.50"})";
constexpr const char* cartridgeInfo = R"({"product":"Ultimate II+","firmware_version":"3.15a"})";

// One device: what it answers and what it was asked, shared by the test and the fake API
// the service makes for it.
struct FakeDevice {
    mutable std::mutex mutex;
    std::condition_variable changed;

    // The script.
    std::string infoBody = u64Info;
    int infoStatus = 200;
    std::map<std::string, std::string> config{{"System Mode", "PAL"}, {"Turbo Control", "Off"}};
    int sidplayStatus = 200;
    std::string memory = std::string(1, '\x01');  // $02A6: PAL
    bool holdSidplay = false;
    // A held sidplay that answers once released, cancelled or not: the 200 that was already
    // on its way when the service cancelled.
    bool ignoreCancel = false;

    // What happened.
    std::vector<std::string> calls;
    int sidplaysHeld = 0;

    std::vector<std::string> log() const
    {
        std::lock_guard lock(mutex);
        return calls;
    }
    void record(std::string call)
    {
        {
            std::lock_guard lock(mutex);
            calls.push_back(std::move(call));
        }
        changed.notify_all();
    }
    void setHold(bool hold)
    {
        {
            std::lock_guard lock(mutex);
            holdSidplay = hold;
        }
        changed.notify_all();
    }
    // Waits until `count` sidplay calls are held at once.
    bool waitForHeld(int count)
    {
        std::unique_lock lock(mutex);
        return waitFor(changed, lock, timeout, [&] { return sidplaysHeld == count; });
    }
    std::string configValue(const std::string& item) const
    {
        std::lock_guard lock(mutex);
        return config.at(item);
    }
};

ApiResult answer(int status, std::string body = {})
{
    ApiResult result;
    result.status = status;
    result.body = std::move(body);
    if (status < 200 || status >= 300) {
        result.error = "HTTP " + std::to_string(status);
    }
    return result;
}

ApiResult cancelledResult()
{
    ApiResult result;
    result.failure = http::Failure::Cancelled;
    result.error = "cancelled";
    return result;
}

class FakeApi final : public ultimate::DeviceApi {
public:
    FakeApi(std::shared_ptr<FakeDevice> device, const http::CancelToken* cancel)
        : device_(std::move(device)), cancel_(cancel)
    {
    }

    ApiResult info() override
    {
        if (cancelled()) {
            return cancelledResult();
        }
        device_->record("info");
        std::lock_guard lock(device_->mutex);
        return answer(device_->infoStatus, device_->infoBody);
    }

    ApiResult configItem(std::string_view category, std::string_view item) override
    {
        if (cancelled()) {
            return cancelledResult();
        }
        device_->record("get " + std::string(item));
        std::lock_guard lock(device_->mutex);
        const auto found = device_->config.find(std::string(item));
        if (found == device_->config.end()) {
            return answer(404);
        }
        return answer(200, "{\"" + std::string(category) + "\":{\"" + std::string(item) +
                               "\":{\"current\":\"" + found->second + "\"}},\"errors\":[]}");
    }

    ApiResult setConfigItem(std::string_view, std::string_view item,
                            std::string_view value) override
    {
        if (cancelled()) {
            return cancelledResult();
        }
        device_->record("set " + std::string(item) + "=" + std::string(value));
        std::lock_guard lock(device_->mutex);
        device_->config[std::string(item)] = std::string(value);
        return answer(200, R"({"errors":[]})");
    }

    ApiResult sidplay(std::span<const std::uint8_t> sid, std::string_view fileName,
                      std::uint32_t songnr) override
    {
        if (cancelled()) {
            return cancelledResult();
        }
        device_->record("sidplay " + std::string(fileName) + " #" + std::to_string(songnr) +
                        " " + std::to_string(sid.size()) + " bytes");
        std::unique_lock lock(device_->mutex);
        if (device_->holdSidplay) {
            ++device_->sidplaysHeld;
            device_->changed.notify_all();
            // Short slices: the service cancels through the token, which has no condvar.
            while (device_->holdSidplay && (device_->ignoreCancel || !cancelled())) {
                waitFor(device_->changed, lock, 2ms, [&] { return !device_->holdSidplay; });
            }
            --device_->sidplaysHeld;
            device_->changed.notify_all();
            if (cancelled() && !device_->ignoreCancel) {
                lock.unlock();
                device_->record("sidplay cancelled");
                return cancelledResult();
            }
        }
        return answer(device_->sidplayStatus, R"({"errors":[]})");
    }

    ApiResult reset() override
    {
        if (cancelled()) {
            return cancelledResult();
        }
        device_->record("reset");
        return answer(200, R"({"errors":[]})");
    }

    ApiResult readMemory(std::uint16_t address, std::uint16_t length) override
    {
        if (cancelled()) {
            return cancelledResult();
        }
        char text[32];
        std::snprintf(text, sizeof text, "readmem %04X %u", static_cast<unsigned>(address),
                      static_cast<unsigned>(length));
        device_->record(text);
        std::lock_guard lock(device_->mutex);
        return answer(200, device_->memory);
    }

private:
    bool cancelled() const { return cancel_ != nullptr && cancel_->cancelled(); }

    std::shared_ptr<FakeDevice> device_;
    const http::CancelToken* cancel_;
};

// The fake devices by host, and the service's change notifications to wait on.
class Rig {
public:
    Rig()
        : service_([this] { changed(); },
                   [this](const DeviceConfig& config, const http::CancelToken* cancel)
                       -> std::unique_ptr<ultimate::DeviceApi> {
                       std::lock_guard lock(mutex_);
                       timeouts_.push_back({config.connectTimeoutMs, config.requestTimeoutMs});
                       const auto found = devices_.find(config.host);
                       if (found == devices_.end()) {
                           return nullptr;
                       }
                       return std::make_unique<FakeApi>(found->second, cancel);
                   })
    {
    }

    std::shared_ptr<FakeDevice> device(const std::string& host)
    {
        std::lock_guard lock(mutex_);
        auto& device = devices_[host];
        if (!device) {
            device = std::make_shared<FakeDevice>();
        }
        return device;
    }

    UltimateService& service() { return service_; }

    // Each API the service made: its connect and request timeouts.
    using Timeouts = std::pair<std::uint32_t, std::uint32_t>;
    std::vector<Timeouts> timeouts()
    {
        std::lock_guard lock(mutex_);
        return timeouts_;
    }

    DeviceStatus status(const std::string& id)
    {
        for (DeviceStatus& s : service_.status()) {
            if (s.id == id) {
                return s;
            }
        }
        FAIL("no device " << id);
        return {};
    }

    // Waits for the service to report what `predicate` wants; it rechecks on every change
    // and every 20 ms.
    template <typename Predicate>
    bool waitUntil(Predicate predicate)
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        std::unique_lock lock(changeMutex_);
        while (!predicate()) {
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            const int seen = changes_;
            waitFor(changeCv_, lock, 20ms, [&] { return changes_ != seen; });
        }
        return true;
    }

    bool waitForState(const std::string& id, DeviceState state)
    {
        return waitUntil([&] { return status(id).state == state; });
    }

private:
    void changed()
    {
        {
            std::lock_guard lock(changeMutex_);
            ++changes_;
        }
        changeCv_.notify_all();
    }

    std::mutex mutex_;
    std::map<std::string, std::shared_ptr<FakeDevice>> devices_;
    std::vector<Timeouts> timeouts_;
    std::mutex changeMutex_;
    std::condition_variable changeCv_;
    int changes_ = 0;
    // Last: its workers use the members above until it's gone.
    UltimateService service_;
};

DeviceConfig device(std::string id, bool active = true, std::uint32_t startDelayMs = 0,
                    QuitAction onQuit = QuitAction::Reset)
{
    DeviceConfig config;
    config.id = id;
    config.name = "Device " + id;
    config.host = "host-" + id;
    config.password = "secret";
    config.active = active;
    config.startDelayMs = startDelayMs;
    config.onQuit = onQuit;
    config.onDisconnect = onQuit; // the same choice in these tests unless said otherwise
    return config;
}

// A PSID file of `length` bytes loaded at `load`, written to `dir`.
std::string writeTune(const test::TempDir& dir, const std::string& name, std::uint16_t load,
                      std::size_t length)
{
    std::string bytes(0x7C, '\0');
    bytes.replace(0, 4, "PSID");
    const auto put16 = [&](std::size_t at, std::uint16_t value) {
        bytes[at] = static_cast<char>(value >> 8);
        bytes[at + 1] = static_cast<char>(value & 0xFF);
    };
    put16(4, 2);
    put16(6, 0x7C);
    put16(8, load);
    put16(10, load);
    put16(12, static_cast<std::uint16_t>(load + 3));
    put16(14, 3);
    put16(16, 1);
    bytes.append(length, '\x60');
    const auto path = dir / name;
    std::ofstream(path, std::ios::binary) << bytes;
    return path.string();
}

bool contains(const std::vector<std::string>& calls, const std::string& call)
{
    return std::find(calls.begin(), calls.end(), call) != calls.end();
}

std::size_t countOf(const std::vector<std::string>& calls, std::string_view prefix)
{
    return static_cast<std::size_t>(std::count_if(calls.begin(), calls.end(), [&](const auto& c) {
        return c.compare(0, prefix.size(), prefix) == 0;
    }));
}

TEST_CASE("ultimate service: plays on two devices at once")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Commando.sid", 0x1000, 0x100);
    Rig rig;
    auto a = rig.device("host-a");
    auto b = rig.device("host-b");
    a->setHold(true);
    b->setHold(true);
    rig.service().setDevices({device("a", true, 0), device("b", true, 400)});
    CHECK(rig.service().anyActive());

    const auto before = std::chrono::steady_clock::now();
    const std::uint64_t generation = rig.service().play(tune, 2);
    CHECK(generation > 0);
    // Both uploads are in flight together: neither waits for the other.
    REQUIRE(a->waitForHeld(1));
    REQUIRE(b->waitForHeld(1));
    CHECK(rig.status("a").state == DeviceState::Sending);
    CHECK(rig.status("a").generation == generation);
    a->setHold(false);
    b->setHold(false);

    REQUIRE(rig.waitForState("a", DeviceState::Playing));
    REQUIRE(rig.waitForState("b", DeviceState::Playing));
    const DeviceStatus sa = rig.status("a");
    const DeviceStatus sb = rig.status("b");
    CHECK(sa.generation == generation);
    CHECK(sb.generation == generation);
    CHECK(sa.message.empty());
    REQUIRE(sa.info);
    CHECK(sa.info->product == "Ultimate 64 Elite");
    CHECK(sa.readyAt >= before);
    // b's start delay is on top of its 200.
    CHECK(sb.readyAt >= before + 400ms);
    CHECK(sb.readyAt - sa.readyAt >= 300ms);

    REQUIRE(rig.service().waitUntilIdle(timeout));
    const auto calls = a->log();
    REQUIRE(calls.size() >= 2);
    CHECK(calls.front() == "info");
    CHECK(contains(calls, "sidplay Commando.sid #2 380 bytes"));
    // Already PAL at 1 MHz: nothing to change.
    CHECK(countOf(calls, "set ") == 0);
}

TEST_CASE("ultimate service: the timeouts reach the API, and new ones make a new API")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Commando.sid", 0x1000, 0x100);
    Rig rig;
    rig.device("host-a");
    DeviceConfig a = device("a");
    a.connectTimeoutMs = 1234;
    a.requestTimeoutMs = 5678;
    rig.service().setDevices({a});
    std::uint64_t generation = rig.service().play(tune, 1);
    REQUIRE(rig.waitUntil([&] { return rig.status("a").generation == generation &&
                                       rig.status("a").state == DeviceState::Playing; }));
    generation = rig.service().play(tune, 2); // the same API again
    REQUIRE(rig.waitUntil([&] { return rig.status("a").generation == generation &&
                                       rig.status("a").state == DeviceState::Playing; }));
    using T = Rig::Timeouts;
    CHECK(rig.timeouts() == std::vector<T>{{1234, 5678}});

    a.connectTimeoutMs = 7000;
    rig.service().setDevices({a});
    generation = rig.service().play(tune, 1);
    REQUIRE(rig.waitUntil([&] { return rig.status("a").generation == generation &&
                                       rig.status("a").state == DeviceState::Playing; }));
    CHECK(rig.timeouts() == std::vector<T>{{1234, 5678}, {7000, 5678}});
    a.requestTimeoutMs = 20000;
    rig.service().setDevices({a});
    generation = rig.service().play(tune, 2);
    REQUIRE(rig.waitUntil([&] { return rig.status("a").generation == generation &&
                                       rig.status("a").state == DeviceState::Playing; }));
    CHECK(rig.timeouts() == std::vector<T>{{1234, 5678}, {7000, 5678}, {7000, 20000}});
    REQUIRE(rig.service().waitUntilIdle(timeout));
}

TEST_CASE("ultimate service: only the newest play counts")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string first = writeTune(dir, "First.sid", 0x1000, 0x10);
    const std::string second = writeTune(dir, "Second.sid", 0x1000, 0x20);
    Rig rig;
    auto a = rig.device("host-a");
    a->setHold(true);
    rig.service().setDevices({device("a")});

    const std::uint64_t g1 = rig.service().play(first, 1);
    REQUIRE(a->waitForHeld(1));
    const std::uint64_t g2 = rig.service().play(second, 3);
    CHECK(g2 > g1);
    CHECK(rig.status("a").generation == g2);
    // The slow upload is cancelled, and the newer one is the one in flight now.
    REQUIRE(rig.waitUntil([&] {
        const auto calls = a->log();
        return contains(calls, "sidplay cancelled") && countOf(calls, "sidplay Second") == 1;
    }));
    REQUIRE(a->waitForHeld(1));
    CHECK(rig.status("a").state == DeviceState::Sending);
    a->setHold(false);

    REQUIRE(rig.waitForState("a", DeviceState::Playing));
    CHECK(rig.status("a").generation == g2);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    const auto calls = a->log();
    CHECK(countOf(calls, "info") == 1);
    CHECK(contains(calls, "sidplay First.sid #1 140 bytes"));
    CHECK(contains(calls, "sidplay Second.sid #3 156 bytes"));
    CHECK(countOf(calls, "sidplay") == 3); // two uploads and the cancel
}

TEST_CASE("ultimate service: a late answer doesn't count after off and on again")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Tune.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    {
        std::lock_guard lock(a->mutex);
        a->ignoreCancel = true;
    }
    a->setHold(true);
    rig.service().setDevices({device("a")});
    const std::uint64_t generation = rig.service().play(tune, 0);
    REQUIRE(a->waitForHeld(1));
    // Off and on again while the upload is out: the generation stays the same.
    rig.service().setDevices({device("a", false)});
    rig.service().setDevices({device("a")});
    CHECK(rig.status("a").state == DeviceState::Idle);
    a->setHold(false);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    const DeviceStatus s = rig.status("a");
    CHECK(s.generation == generation);
    CHECK(s.state == DeviceState::Idle);
    CHECK(s.readyAt == std::chrono::steady_clock::time_point{});
}

TEST_CASE("ultimate service: a last-page tune is skipped without the fix")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    // $0801-$FFBF, like Spedecore.
    const std::string lastPage = writeTune(dir, "Spedecore.sid", 0x0801, 0xFFBF - 0x0801 + 1);
    const std::string lastByte = writeTune(dir, "Sorex.sid", 0xF000, 0x1000);
    const std::string fine = writeTune(dir, "Fine.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    rig.service().setDevices({device("a")});

    rig.service().play(lastPage, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    DeviceStatus s = rig.status("a");
    CHECK(s.state == DeviceState::Skipped);
    CHECK(s.skipped == ultimate::TuneFit::LastPage);
    CHECK(s.message.find("$FF00") != std::string::npos);
    CHECK(countOf(a->log(), "sidplay") == 0);
    // 3.15a is the target, but has no fix.
    CHECK(std::count_if(s.warnings.begin(), s.warnings.end(), [](const auto& w) {
              return w.find("last-page") != std::string::npos;
          }) == 1);
    CHECK(std::none_of(s.warnings.begin(), s.warnings.end(), [](const auto& w) {
        return w.find("older") != std::string::npos;
    }));

    rig.service().play(lastByte, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    s = rig.status("a");
    CHECK(s.state == DeviceState::Skipped);
    CHECK(s.message.find("$FFFF") != std::string::npos);

    rig.service().play(fine, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(rig.status("a").state == DeviceState::Playing);
    CHECK(rig.status("a").message.empty());

    // Newer firmware is assumed fixed: the same tune is sent. Info is read again on the
    // next activation.
    {
        std::lock_guard lock(a->mutex);
        a->infoBody = R"({"product":"Ultimate 64 Elite","firmware_version":"3.15b",)"
                      R"("core_version":"1.50"})";
    }
    rig.service().setDevices({device("a", false)});
    rig.service().setDevices({device("a", true)});
    rig.service().play(lastPage, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    s = rig.status("a");
    CHECK(s.state == DeviceState::Playing);
    CHECK(s.warnings.empty());
    CHECK(countOf(a->log(), "sidplay Spedecore") == 1);
}

TEST_CASE("ultimate service: old firmware warns, unreadable tunes fail")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    Rig rig;
    auto a = rig.device("host-a");
    {
        std::lock_guard lock(a->mutex);
        a->infoBody = R"({"product":"Ultimate 64","firmware_version":"3.14e","core_version":"1.4"})";
    }
    rig.service().setDevices({device("a")});
    rig.service().play((dir / "missing.sid").string(), 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    DeviceStatus s = rig.status("a");
    CHECK(s.state == DeviceState::Failed);
    CHECK(s.message.find("can't read the tune") != std::string::npos);
    CHECK(std::count_if(s.warnings.begin(), s.warnings.end(), [](const auto& w) {
              return w == "firmware 3.14e is older than 3.15a";
          }) == 1);

    const auto text = dir / "notes.sid";
    std::ofstream(text) << "not a tune";
    rig.service().play(text.string(), 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    s = rig.status("a");
    CHECK(s.state == DeviceState::Failed);
    CHECK(s.message.find("can't play this file") != std::string::npos);
}

TEST_CASE("ultimate service: the device's errors")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Tune.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    {
        std::lock_guard lock(a->mutex);
        a->infoStatus = 403;
    }
    rig.service().setDevices({device("a"), device("unknown")});
    rig.service().play(tune, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(rig.status("a").state == DeviceState::Failed);
    CHECK(rig.status("a").message == "HTTP 403");
    // The factory knows no device there.
    CHECK(rig.status("unknown").state == DeviceState::Failed);
    CHECK(rig.status("unknown").message.find("host-unknown") != std::string::npos);

    {
        std::lock_guard lock(a->mutex);
        a->infoStatus = 200;
        a->sidplayStatus = 415;
    }
    rig.service().play(tune, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(rig.status("a").state == DeviceState::Failed);
    CHECK(rig.status("a").message == "the firmware refused it (ends at $FFFF)");
}

TEST_CASE("ultimate service: a machine's timing is forced and put back")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Tune.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    {
        std::lock_guard lock(a->mutex);
        a->config["System Mode"] = "NTSC";
        a->config["Turbo Control"] = "Off";
    }
    rig.service().setDevices({device("a")});
    rig.service().play(tune, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(rig.status("a").state == DeviceState::Playing);
    auto calls = a->log();
    // Only what differs is set, before the tune is sent.
    const std::vector<std::string> expected = {
        "info", "get System Mode", "set System Mode=PAL", "get Turbo Control",
        "sidplay Tune.sid #0 140 bytes"};
    CHECK(calls == expected);
    CHECK(a->configValue("System Mode") == "PAL");

    // Once per activation.
    rig.service().play(tune, 2);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    calls = a->log();
    CHECK(countOf(calls, "get ") == 2);
    CHECK(calls.back() == "sidplay Tune.sid #2 140 bytes");

    rig.service().setDevices({device("a", false)});
    CHECK_FALSE(rig.service().anyActive());
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(rig.status("a").state == DeviceState::Inactive);
    calls = a->log();
    CHECK(calls.back() == "set System Mode=NTSC");
    CHECK(countOf(calls, "set ") == 2);
    CHECK(a->configValue("System Mode") == "NTSC");

    // Active again: read again, forced again.
    rig.service().setDevices({device("a")});
    rig.service().play(tune, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    calls = a->log();
    CHECK(countOf(calls, "set System Mode=PAL") == 2);
    CHECK(countOf(calls, "info") == 2);

    // Removed: put back too.
    rig.service().setDevices({});
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(rig.service().status().empty());
    CHECK(a->configValue("System Mode") == "NTSC");
    CHECK(countOf(a->log(), "set System Mode=NTSC") == 2);
}

TEST_CASE("ultimate service: nothing is put back that wasn't changed")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Tune.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    rig.service().setDevices({device("a")});
    rig.service().play(tune, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    rig.service().setDevices({device("a", false)});
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(countOf(a->log(), "set ") == 0);
}

TEST_CASE("ultimate service: a cartridge's C64 that is NTSC")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Tune.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    {
        std::lock_guard lock(a->mutex);
        a->infoBody = cartridgeInfo;
        a->memory = std::string(1, '\0');
    }
    rig.service().setDevices({device("a")});
    rig.service().play(tune, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    const DeviceStatus s = rig.status("a");
    CHECK(s.state == DeviceState::Playing);
    CHECK(std::count(s.warnings.begin(), s.warnings.end(),
                     "the C64 is NTSC: PAL tunes play about 3.8 % sharp") == 1);
    auto calls = a->log();
    // No machine timing on a cartridge; the flag is read after the tune started.
    CHECK(countOf(calls, "get ") == 0);
    CHECK(calls.back() == "readmem 02A6 1");

    // Read once, never again.
    rig.service().play(tune, 2);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    calls = a->log();
    CHECK(countOf(calls, "readmem") == 1);
    CHECK(calls.back() == "sidplay Tune.sid #2 140 bytes");
    CHECK(rig.status("a").warnings == s.warnings);
}

TEST_CASE("ultimate service: a PAL cartridge has no warning")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Tune.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    {
        std::lock_guard lock(a->mutex);
        a->infoBody = cartridgeInfo;
    }
    rig.service().setDevices({device("a")});
    rig.service().play(tune, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    const DeviceStatus s = rig.status("a");
    CHECK(s.state == DeviceState::Playing);
    CHECK(std::none_of(s.warnings.begin(), s.warnings.end(),
                       [](const auto& w) { return w.find("NTSC") != std::string::npos; }));
    CHECK(countOf(a->log(), "readmem") == 1);
}

TEST_CASE("ultimate service: stop resets the active devices")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Tune.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    auto b = rig.device("host-b");
    rig.service().setDevices({device("a"), device("b", false)});
    rig.service().play(tune, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    rig.service().stop();
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(rig.status("a").state == DeviceState::Idle);
    CHECK(a->log().back() == "reset");
    CHECK(b->log().empty());

    // A stop supersedes a play still uploading.
    a->setHold(true);
    const std::uint64_t generation = rig.service().play(tune, 0);
    REQUIRE(a->waitForHeld(1));
    rig.service().stop();
    REQUIRE(rig.service().waitUntilIdle(timeout));
    const DeviceStatus s = rig.status("a");
    CHECK(s.state == DeviceState::Idle);
    CHECK(s.generation > generation);
    const auto calls = a->log();
    CHECK(calls[calls.size() - 2] == "sidplay cancelled");
    CHECK(calls.back() == "reset");
}

TEST_CASE("ultimate service: inactive devices get nothing")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Tune.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    auto b = rig.device("host-b");
    rig.service().setDevices({device("a", false), device("b", false)});
    CHECK_FALSE(rig.service().anyActive());
    rig.service().play(tune, 0);
    rig.service().stop();
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(a->log().empty());
    CHECK(b->log().empty());
    const auto statuses = rig.service().status();
    REQUIRE(statuses.size() == 2);
    CHECK(statuses[0].id == "a");
    CHECK(statuses[1].id == "b");
    CHECK(statuses[0].state == DeviceState::Inactive);
    CHECK(statuses[1].state == DeviceState::Inactive);
}

TEST_CASE("ultimate service: a connect check on an inactive device")
{
    QuietLog quiet;
    Rig rig;
    auto a = rig.device("host-a");
    {
        std::lock_guard lock(a->mutex);
        a->infoBody = cartridgeInfo;
    }
    rig.service().setDevices({device("a", false)});
    rig.service().check("a");
    rig.service().check("nobody");
    REQUIRE(rig.service().waitUntilIdle(timeout));
    DeviceStatus s = rig.status("a");
    CHECK(s.state == DeviceState::Inactive);
    REQUIRE(s.info);
    CHECK(s.info->deviceClass == ultimate::DeviceClass::Cartridge);
    CHECK(a->log() == std::vector<std::string>{"info"});

    {
        std::lock_guard lock(a->mutex);
        a->infoStatus = 403;
    }
    rig.service().check("a");
    REQUIRE(rig.service().waitUntilIdle(timeout));
    s = rig.status("a");
    CHECK(s.state == DeviceState::Failed);
    CHECK(s.message == "HTTP 403");
    // What it learned before stays.
    CHECK(s.info);
    CHECK_FALSE(rig.service().anyActive());
}

TEST_CASE("ultimate service: quit resets or keeps playing")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Tune.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    auto b = rig.device("host-b");
    auto c = rig.device("host-c");
    for (const auto& d : {a, b}) {
        std::lock_guard lock(d->mutex);
        d->config["System Mode"] = "NTSC";
    }
    rig.service().setDevices({device("a", true, 0, QuitAction::Reset),
                              device("b", true, 0, QuitAction::KeepPlaying),
                              device("c", false)});
    rig.service().play(tune, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(a->configValue("System Mode") == "PAL");
    CHECK(b->configValue("System Mode") == "PAL");

    rig.service().shutdown(5s);
    auto calls = a->log();
    REQUIRE(calls.size() >= 2);
    CHECK(calls[calls.size() - 2] == "reset");
    CHECK(calls.back() == "set System Mode=NTSC");
    // Keep playing: the clock isn't changed under the tune.
    calls = b->log();
    CHECK(countOf(calls, "reset") == 0);
    CHECK(calls.back() == "sidplay Tune.sid #0 140 bytes");
    CHECK(c->log().empty());

    // Nothing more after the quit.
    rig.service().play(tune, 0);
    rig.service().check("a");
    CHECK_FALSE(rig.service().anyActive());
    CHECK(a->log().size() == 7);
}

TEST_CASE("ultimate service: a playing device that is let go gets its quit action")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Tune.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    auto a2 = rig.device("host-a2");
    auto b = rig.device("host-b");
    auto c = rig.device("host-c");
    rig.service().setDevices({device("a"), device("b", true, 0, QuitAction::KeepPlaying),
                              device("c")});
    rig.service().play(tune, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));

    // Another address: the old box is reset, the new one gets nothing yet.
    DeviceConfig moved = device("a");
    moved.host = "host-a2";
    // Turned off: reset unless it keeps playing. Removed (c): reset.
    rig.service().setDevices({moved, device("b", false, 0, QuitAction::KeepPlaying)});
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(a->log().back() == "reset");
    CHECK(countOf(b->log(), "reset") == 0);
    CHECK(c->log().back() == "reset");
    CHECK(countOf(a2->log(), "reset") == 0);

    // Not playing: nothing to reset.
    rig.service().setDevices({});
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(countOf(a2->log(), "reset") == 0);
}

TEST_CASE("ultimate service: a new address takes the change's choice for the old box")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Tune.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    rig.device("host-a2");
    {
        std::lock_guard lock(a->mutex);
        a->config["System Mode"] = "NTSC";
    }
    rig.service().setDevices({device("a")});
    rig.service().play(tune, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(rig.status("a").mayBePlaying);

    // The user chose "keep playing" for this disconnect, though it would reset on quit.
    DeviceConfig moved = device("a");
    moved.host = "host-a2";
    moved.onDisconnect = QuitAction::KeepPlaying;
    rig.service().setDevices({moved});
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(countOf(a->log(), "reset") == 0);
    // Nor is its clock changed under the tune.
    CHECK(a->configValue("System Mode") == "PAL");
    CHECK_FALSE(rig.status("a").mayBePlaying); // the new box got nothing yet
}

TEST_CASE("ultimate service: a device kept playing isn't stopped when it's removed later")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Tune.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    {
        std::lock_guard lock(a->mutex);
        a->config["System Mode"] = "NTSC";
    }
    DeviceConfig keep = device("a");
    keep.onDisconnect = QuitAction::KeepPlaying;
    rig.service().setDevices({keep});
    rig.service().play(tune, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));

    keep.active = false;
    rig.service().setDevices({keep});
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK_FALSE(rig.status("a").mayBePlaying); // the user's now

    // Later, with "stop" as the choice: removed, and still nothing touches the tune.
    keep.onDisconnect = QuitAction::Reset;
    rig.service().setDevices({keep});
    rig.service().setDevices({});
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(countOf(a->log(), "reset") == 0);
    CHECK(a->configValue("System Mode") == "PAL");
}

TEST_CASE("ultimate service: let go after a failed play or an unsent stop still resets")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Tune.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    auto b = rig.device("host-b");
    auto c = rig.device("host-c");
    rig.service().setDevices({device("a"), device("b", true, 0, QuitAction::KeepPlaying),
                              device("c")});
    rig.service().play(tune, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));

    // a: the next tune fails, the box still plays the first one.
    {
        std::lock_guard lock(a->mutex);
        a->sidplayStatus = 500;
    }
    rig.service().play(tune, 1);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK(rig.status("a").state == DeviceState::Failed);

    // c: turned off, on and off again; nothing new was sent in between.
    rig.service().setDevices({device("a"), device("b", true, 0, QuitAction::KeepPlaying),
                              device("c", false)});
    rig.service().setDevices({device("a"), device("b", true, 0, QuitAction::KeepPlaying),
                              device("c")});
    REQUIRE(rig.service().waitUntilIdle(timeout));

    // b keeps playing on quit, but the user's stop is let go of with it before it's sent:
    // held behind a slow play.
    {
        std::lock_guard lock(b->mutex);
        b->holdSidplay = true;
        b->ignoreCancel = true;
    }
    rig.service().play(tune, 2);
    REQUIRE(rig.waitUntil([&] {
        std::lock_guard lock(b->mutex);
        return b->sidplaysHeld == 1;
    }));
    rig.service().stop();
    rig.service().setDevices({device("a", false), device("c", false)});
    {
        std::lock_guard lock(b->mutex);
        b->holdSidplay = false;
    }
    b->changed.notify_all();
    REQUIRE(rig.service().waitUntilIdle(timeout));

    // Each box was reset after the last tune that went out to it. (A stop on its way when
    // a device is let go may add a second reset; harmless.)
    for (const auto& d : {a, b, c}) {
        const auto calls = d->log();
        const auto lastPlay = std::find_if(calls.rbegin(), calls.rend(), [](const auto& call) {
            return call.starts_with("sidplay") && call != "sidplay cancelled";
        });
        CHECK(std::find(calls.rbegin(), lastPlay, "reset") != lastPlay);
    }
}

TEST_CASE("ultimate service: quit after a stop doesn't reset again")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Tune.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    {
        std::lock_guard lock(a->mutex);
        a->config["System Mode"] = "NTSC";
    }
    rig.service().setDevices({device("a")});
    rig.service().play(tune, 0);
    REQUIRE(rig.service().waitUntilIdle(timeout));
    rig.service().stop();
    REQUIRE(rig.service().waitUntilIdle(timeout));
    CHECK_FALSE(rig.status("a").mayBePlaying);
    CHECK(countOf(a->log(), "reset") == 1);

    rig.service().shutdown(5s);
    CHECK(countOf(a->log(), "reset") == 1);
    CHECK(a->configValue("System Mode") == "NTSC"); // put back all the same
}

TEST_CASE("ultimate service: quit doesn't wait for a dead device")
{
    QuietLog quiet;
    test::TempDir dir("flipsid-ultimate");
    const std::string tune = writeTune(dir, "Tune.sid", 0x1000, 0x10);
    Rig rig;
    auto a = rig.device("host-a");
    a->setHold(true);
    rig.service().setDevices({device("a")});
    rig.service().play(tune, 0);
    REQUIRE(a->waitForHeld(1));
    // The upload in flight is cancelled; the quit's reset then runs.
    const auto start = std::chrono::steady_clock::now();
    rig.service().shutdown(5s);
    CHECK(std::chrono::steady_clock::now() - start < 4s);
    const auto calls = a->log();
    CHECK(contains(calls, "sidplay cancelled"));
    CHECK(calls.back() == "reset");
}

} // namespace
} // namespace flipsid
