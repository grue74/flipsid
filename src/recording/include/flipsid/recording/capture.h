// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Records an audio input to a WAV file through miniaudio (DESIGN §7.3, "The recording
// tool"; shared with #165, #171 and #433). The capture callback converts the device's
// frames to floats and puts them into an AudioRing; a writer thread takes them out and
// writes the file. The callback never allocates, locks, logs or touches the file.
//
// It records what the device delivers, unconverted, or not at all: open() fails when the
// device's own rate, channel count or sample format isn't the one asked for (a format that
// holds the asked one exactly is accepted: an s24 recording from a device that delivers
// 24 bits in an s32 or f32 word). miniaudio and WASAPI would otherwise resample or convert
// without telling, so WASAPI's own conversion is turned off too.
//
// The device's clock against the system's is measured from the callbacks: frames
// delivered over the time between the first and the last callback. A device that drops
// buffers delivers fewer frames than the time says (dropout check 1, together with the
// sine check).
//
// Threads: everything here from one control thread; stats() from any thread.

#pragma once

#include <flipsid/recording/wav_file.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace flipsid::recording {

struct CaptureDeviceInfo {
    std::string id;   // as AudioOutput's IDs: "<backend>:<native id>"
    std::string name;
    bool isDefault = false;
    // A playback device to record what it plays (WASAPI loopback). For testing without an
    // interface; it records the system's mix at the mix format.
    bool loopback = false;
};

struct CaptureParams {
    std::string deviceId; // empty: the default capture (or, with loopback, playback) device
    bool loopback = false;
    std::uint32_t sampleRate = 48000;
    std::uint32_t channels = 2;
    SampleFormat format = SampleFormat::S24; // in the file, and asked of the device
    bool exclusive = false;                  // WASAPI exclusive mode
    std::uint32_t ringMs = 4000;             // how long the writer may stall
    std::uint32_t periodMs = 10;
};

struct CaptureDevice {
    std::string name;
    std::string backend;
    std::uint32_t sampleRate = 0;  // the device's own, as miniaudio negotiated it
    std::uint32_t channels = 0;
    std::string format;            // "s16", "s24", "s32", "f32", "u8"
    bool exclusive = false;
    bool loopback = false;
    std::uint32_t periodFrames = 0;
};

struct CaptureStats {
    std::uint64_t framesCaptured = 0; // delivered by the device
    std::uint64_t framesWritten = 0;  // in the file
    std::uint64_t overflowFrames = 0; // lost: the ring was full (the writer stalled)
    std::uint32_t overflowEvents = 0;
    std::uint32_t callbacks = 0;
    // Between a callback 2 s after the start (or the first, in a shorter recording) and the
    // last one, and the frames delivered after it.
    double callbackSeconds = 0.0;
    std::uint64_t framesAfterFirstCallback = 0;
    std::vector<float> peak;          // per channel, |sample|
    std::vector<std::uint64_t> clipped; // per channel, samples at or above -0.01 dBFS
    std::string writeError;           // empty when the file is fine

    // The device's rate measured against the system clock; 0 before two callbacks.
    double measuredRate() const;
    // How far that is from the nominal rate, in ppm.
    double ppmAgainst(std::uint32_t nominal) const;
};

class Capture {
public:
    enum class Backend : std::uint8_t {
        System, // the platform's real backends
        Null,   // miniaudio's null device: silence in real time (tests)
    };

    explicit Capture(Backend backend = Backend::System);
    ~Capture();
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;

    // Capture devices, then (on WASAPI) the playback devices as loopback sources.
    std::vector<CaptureDeviceInfo> enumerateDevices();

    // Opens the device and checks what it delivers. On failure returns false and sets
    // lastError(); a mismatch describes what the device delivers instead.
    bool open(const CaptureParams& params);
    // Starts the writer and the device; frames from then on go into the file.
    bool start(const std::filesystem::path& wavPath);
    // Stops the device, writes what's left in the ring and closes the file.
    CaptureStats stop();
    void close();

    bool isOpen() const;
    bool isRunning() const;
    const CaptureDevice& device() const;
    CaptureStats stats() const;
    const std::string& lastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace flipsid::recording
