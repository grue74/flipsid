// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#pragma once

#include <flipsid/common/audio_ring.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace flipsid {

struct AudioDeviceInfo {
    std::string id;         // stable and opaque: for OpenParams::deviceId and the settings file
    std::string name;       // for display
    bool isDefault = false; // the system default right now
};

// Plays what the player writes into ring() on an audio device, through miniaudio
// (DESIGN §2.1). We ask miniaudio for float32 frames at sampleRate() and let it convert to
// the device's own format and rate inside its callback, which it does without allocating.
// sampleRate() is the device's own rate when OpenParams::sampleRate is 0, so that nothing
// needs converting; it stays what it was opened at when miniaudio reroutes the stream to
// another device, which may then need converting (ActiveDevice::deviceSampleRate). On
// PulseAudio a reroute leaves deviceSampleRate at the old sink's rate: miniaudio doesn't
// update it there, and the sound server converts instead.
//
// Threads:
//  - The control thread (the UI) calls everything not marked otherwise. Those calls may
//    block for a while (device start/stop, enumeration) and aren't thread-safe with each
//    other.
//  - The player's render thread is the ring's only producer.
//  - The device callback, on miniaudio's or the OS's audio thread, is the only consumer.
//    It runs an OutputStage (see output_stage.h for volume, pause and underrun rules).
//  - Volume, mute, pause, stats(), sampleRate() and channels() work from any thread and
//    are real-time safe.
//
// The ring lives as long as the AudioOutput. open() replaces it only when its size,
// channel count or rate changes (the producer must not be writing then, and must fetch
// ring() again); otherwise it keeps its contents, so switching devices doesn't drop the
// buffered audio.
//
// Device changes are reported through pollEvents(). miniaudio tells us about them on its
// own threads; we only set a flag there and call the wake callback, so the UI can come
// and poll. The UI should also poll now and then while playing (the position display does
// that anyway): some backends stop the device after an error without any notification,
// and pollEvents() is where that is detected.
class AudioOutput {
public:
    enum class Backend : std::uint8_t {
        System, // the platform's real backends; never falls back to the null device by itself
        Null,   // miniaudio's null device: consumes audio in real time and plays nothing (tests)
    };

    enum class DeviceState : std::uint8_t {
        Closed,
        Stopped,
        Running,
        Lost, // stopped without us asking (unplugged, driver reset): close() and open() again
    };

    enum class Event : std::uint8_t {
        DeviceNotFound, // open() didn't find OpenParams::deviceId and used the system default
        Rerouted,       // the stream moved on: the default changed while we followed it
        DeviceLost,     // see DeviceState::Lost
        // Linux, and the null device on macOS: the device's callback thread has run and
        // been raised (#200, #427); callbackThreadPriority() says to what, for the log.
        CallbackThread,
    };

    struct OpenParams {
        std::string deviceId; // empty: the system default, following it when it changes
        // The stream's rate, which the producer renders at. 0: the device's own, so
        // miniaudio needn't resample, if it's within minNativeRate..maxNativeRate;
        // otherwise fallbackRate, which miniaudio converts to the device's (see
        // streamRateFor()).
        std::uint32_t sampleRate = 48000;
        std::uint32_t minNativeRate = 8000;
        std::uint32_t maxNativeRate = 192000;
        std::uint32_t fallbackRate = 48000;
        std::uint32_t channels = 2;
        std::uint32_t bufferMs = 150; // ring size: how far the render thread may run ahead
        std::uint32_t periodMs = 10;  // device period; a hint that the backend may round
        // miniaudio's null device instead of a real one: it takes the ring's audio in real
        // time and plays nothing, so the player keeps its clock when no audio device opens
        // and the sound comes from SID hardware (DESIGN §7.3). Only ever by the caller's
        // choice. deviceId is ignored; a sampleRate of 0 means fallbackRate, since the null
        // device has no rate of its own.
        bool nullDevice = false;
    };

    struct Stats {
        std::uint64_t framesPlayed = 0;   // frames taken from the ring, since construction
        std::uint64_t underrunFrames = 0; // silence inserted because the ring ran dry
        std::uint32_t underrunEvents = 0;
        DeviceState state = DeviceState::Closed;
    };

    struct ActiveDevice {
        std::string name;
        std::string backend;         // miniaudio's name for it, e.g. "Core Audio", "WASAPI"
        bool followsDefault = false; // opened as the system default (asked for, or as a fallback)
        std::uint32_t deviceSampleRate = 0; // miniaudio resamples if it isn't sampleRate()
        std::uint32_t deviceChannels = 0;
        // Approximate buffering after the ring, at sampleRate(). The null device holds
        // nothing: one period, which is how far its callback runs ahead of real time.
        std::uint32_t latencyFrames = 0;
        bool null = false; // the null device: nothing is heard (OpenParams::nullDevice, Backend::Null)
    };

    explicit AudioOutput(Backend backend = Backend::System);
    ~AudioOutput();

    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;

    // Playback devices. Asks the OS each time, which can take tens of milliseconds, so call
    // it when a device list is about to be shown. Empty on failure (see lastError()).
    std::vector<AudioDeviceInfo> enumerateDevices();

    // The rate open(params) runs the stream at on a device whose own rate is deviceRate:
    // params.sampleRate, or for 0 the device's rate when it's within the native range,
    // else the fallback.
    static std::uint32_t streamRateFor(const OpenParams& params, std::uint32_t deviceRate);

    // Closes any open device first. On failure returns false and sets lastError().
    bool open(const OpenParams& params);
    bool start();
    void stop();
    void close();
    bool isOpen() const;
    const std::string& lastError() const;
    // Describes the open device; after a Rerouted event it describes the new one.
    ActiveDevice activeDevice() const;

    // Valid once open() has succeeded; see the class comment for its lifetime.
    AudioRing& ring();
    // The rate and channel count the player must render at (any thread).
    std::uint32_t sampleRate() const;
    std::uint32_t channels() const;

    // Any thread, real-time safe. Volume is linear gain (1 = unchanged, up to 4).
    // Paused: the callback outputs silence and leaves the ring alone.
    void setVolume(float linear);
    void setMuted(bool muted);
    void setPaused(bool paused);
    // Off: silent like mute, keeping the user's mute as it is (OutputStage).
    void setLocalOutput(bool on);
    float volume() const;
    bool muted() const;
    bool paused() const;
    bool localOutput() const;
    Stats stats() const;

    // Any thread, real-time safe: the producer's own pause for its transitions (see
    // OutputStage). hold() returns a token; releaseHold(token) lifts it and every older one.
    std::uint32_t hold();
    void releaseHold(std::uint32_t token);
    bool held() const;

    // Events since the last call, each at most once, in enum order.
    std::vector<Event> pollEvents();
    // After Event::CallbackThread: "SCHED_FIFO 11", "nice -11", "time-constraint 10/2 ms",
    // "default priority".
    std::string callbackThreadPriority() const;

    // Called whenever an event is queued, possibly on one of miniaudio's threads (for
    // WASAPI, ALSA and PulseAudio that can be the device thread between two periods, but
    // never inside the data callback). Keep it short and thread-safe, e.g. push an SDL
    // event. Set it while no device is open.
    void setWakeCallback(std::function<void()> wake);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace flipsid
