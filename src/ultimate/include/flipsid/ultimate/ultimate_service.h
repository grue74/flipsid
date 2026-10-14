// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Plays the current tune on the active Ultimate devices (DESIGN §7.1, #267, #151). Each
// configured device has a worker thread of its own, so a slow or dead device never holds
// up the others, the UI or playback. Every request can be cancelled, and only the newest
// play or stop counts: a newer one cancels the request in flight. Results come back as
// statuses the UI copies; onChange (called with no lock held) is the app's cue to look.
//
// The service never polls a device. It talks to one only when told to: play, stop, a
// connect check, deactivation (timing restored) and quit. It never saves the device's
// settings to flash: what it changes is in memory and put back.
//
//     UltimateService service([this] { wake(); });
//     service.setDevices(devicesFromSettings());
//     const auto generation = service.play(path, subtune);
//     // later, on the UI thread: wait for Playing of `generation` and its readyAt
//     for (const DeviceStatus& s : service.status()) ...

#pragma once

#include <flipsid/ultimate/device_api.h>
#include <flipsid/ultimate/device_info.h>
#include <flipsid/ultimate/http.h>
#include <flipsid/ultimate/sid_image.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace flipsid::ultimate {

enum class QuitAction : std::uint8_t { Reset, KeepPlaying };

struct DeviceConfig {
    std::string id;  // stable, from the settings
    std::string name;
    std::string host;  // "host[:port]"
    std::string password;
    bool active = false;
    std::uint32_t startDelayMs = 0;
    QuitAction onQuit = QuitAction::Reset;
    // What a device that may be playing gets when it's turned off, removed or given another
    // address (the old box). The app asks the user, when they want that, before it tells
    // the service.
    QuitAction onDisconnect = QuitAction::Reset;
    // Each request's (http::Timeouts): to reach it, and without progress after that.
    std::uint32_t connectTimeoutMs = 3000;
    std::uint32_t requestTimeoutMs = 15000;
    bool operator==(const DeviceConfig&) const = default;
};

enum class DeviceState : std::uint8_t {
    Inactive,  // not an active output (may still have info from a check)
    Idle,      // active, nothing sent yet, or stopped
    Checking,  // connect check running
    Sending,   // uploading the tune
    Playing,   // the device answered 200 for `generation`
    Skipped,   // the tune can't play on it (message says why)
    Failed     // the last request failed (message says why)
};
const char* describe(DeviceState state);

struct DeviceStatus {
    std::string id;
    DeviceState state = DeviceState::Inactive;
    std::string message;                // the error or skip reason; empty otherwise
    TuneFit skipped = TuneFit::Ok;      // Skipped: why
    std::vector<std::string> warnings;  // e.g. "firmware 3.14e is older than 3.15a"
    std::optional<DeviceInfo> info;     // from the last successful GET /v1/info
    std::uint64_t generation = 0;       // the play or stop this state is about
    // Playing: when the emulation may start (the 200's time + startDelayMs).
    std::chrono::steady_clock::time_point readyAt{};
    std::uint32_t lastRequestMs = 0;  // how long the last sidplay took
    // A tune went out to it and no reset has gone through since: letting go of it or
    // quitting does what the user chose for that.
    bool mayBePlaying = false;
};

// Makes the API for a device. The token cancels its requests and outlives the API.
using ApiFactory =
    std::function<std::unique_ptr<DeviceApi>(const DeviceConfig&, const http::CancelToken*)>;

class UltimateService {
public:
    // Without a factory, devices are reached over REST (makeRestApi).
    explicit UltimateService(std::function<void()> onChange = {}, ApiFactory factory = {});
    // Cancels the requests in flight and joins the workers, with no quit actions (that's
    // shutdown()).
    ~UltimateService();
    UltimateService(const UltimateService&) = delete;
    UltimateService& operator=(const UltimateService&) = delete;

    // Adds, removes and updates devices by id. A device that turns inactive or is removed
    // first gets the timing flipSID changed put back. A new host is a new device: its old
    // worker restores the old one and ends.
    void setDevices(std::vector<DeviceConfig> devices);

    // Sends the tune to every active device and returns the request's generation. It
    // supersedes (cancels) any earlier play or stop still in flight. songnr counts from 1;
    // 0 plays the start song.
    std::uint64_t play(std::string path, std::uint32_t songnr);
    // machine:reset on every active device; supersedes a play in flight.
    void stop();
    // GET /v1/info on that device, active or not.
    void check(const std::string& id);

    // Copies, in setDevices() order.
    std::vector<DeviceStatus> status() const;
    bool anyActive() const;

    // On quit: each active device that may be playing is reset (onQuit Reset), and each
    // one that doesn't keep playing gets its timing put back, all in parallel. Waits at
    // most `budget` in total, then cancels what's left and joins.
    // Afterwards the service does nothing more.
    void shutdown(std::chrono::milliseconds budget);

    // Waits until no worker has anything to do; false on timeout. For tests and tools.
    bool waitUntilIdle(std::chrono::milliseconds timeout) const;

private:
    struct Worker;
    struct Job;

    void retireLocked(std::unique_ptr<Worker> worker);
    void workerMain(Worker& worker);
    void runJob(Worker& worker, const Job& job);
    void runPlay(Worker& worker, const Job& job);
    void runStop(Worker& worker, const Job& job);
    void runCheck(Worker& worker, const Job& job);
    void runRestore(Worker& worker, const Job& job);
    void resetDone(Worker& worker);
    void runQuit(Worker& worker, const Job& job);
    bool ensureApi(Worker& worker, const DeviceConfig& config, std::string& error);
    // Both return false when cancelled.
    bool forceTiming(Worker& worker);
    bool restoreTiming(Worker& worker, const DeviceConfig& config);
    std::vector<std::string> warningsOf(const Worker& worker) const;
    // Applies `change` if the status is still about the job's generation and the device is
    // still in the activation the job was taken in, then calls onChange; false when it was
    // superseded.
    bool updateStatus(Worker& worker, const Job& job,
                      const std::function<void(DeviceStatus&)>& change);
    // Applies `change` regardless (device facts, like its info), then calls onChange.
    void updateDevice(Worker& worker, const std::function<void(DeviceStatus&)>& change);
    bool allIdleLocked() const;
    void stopAndJoinAll();
    void notify();

    std::function<void()> onChange_;
    ApiFactory factory_;

    mutable std::mutex mutex_;
    mutable std::condition_variable idle_;
    std::vector<std::unique_ptr<Worker>> workers_;  // in setDevices() order
    std::vector<std::unique_ptr<Worker>> retired_;  // restoring, then ending
    std::uint64_t generation_ = 0;
    bool shutDown_ = false;
};

} // namespace flipsid::ultimate
