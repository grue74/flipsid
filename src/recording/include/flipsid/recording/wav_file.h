// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// WAV files for recordings (DESIGN §7.3, "The recording tool"): written as
// WAVE_FORMAT_EXTENSIBLE with 16, 24 or 32-bit PCM or 32-bit float, and read back in the
// same formats (plus plain PCM and float headers) for the checks and the tests.
//
// The writer patches the header's sizes every second or so, not only at close(), so a
// recording cut short by a crash or a pulled cable is still a readable file up to there.
// A WAV holds at most 4 GiB: a 2-channel 24-bit file at 96 kHz fills it after 2 h 4 min;
// write() fails once it's full.

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>

namespace flipsid::recording {

enum class SampleFormat : std::uint8_t { S16, S24, S32, F32 };

// "s16", "s24", "s32", "f32".
std::string_view formatName(SampleFormat format);
std::optional<SampleFormat> parseFormat(std::string_view name);
unsigned bytesPerSample(SampleFormat format);

class WavWriter {
public:
    WavWriter() = default;
    ~WavWriter();
    WavWriter(const WavWriter&) = delete;
    WavWriter& operator=(const WavWriter&) = delete;

    // Creates or replaces the file. On failure returns false and sets error().
    bool open(const std::filesystem::path& path, std::uint32_t sampleRate,
              std::uint32_t channels, SampleFormat format);
    // Interleaved floats in -1..1; integer formats are clamped and rounded. A 24-bit sample
    // that came from a 24-bit device as a float goes back to the same integer exactly.
    bool write(const float* interleaved, std::size_t frames);
    // Writes the final sizes and closes; false if anything failed since open().
    bool close();

    bool isOpen() const { return file_.is_open(); }
    std::uint64_t framesWritten() const { return frames_; }
    const std::string& error() const { return error_; }

private:
    bool patchSizes();

    std::ofstream file_;
    std::uint32_t channels_ = 0;
    SampleFormat format_ = SampleFormat::S24;
    std::uint64_t frames_ = 0;
    std::uint64_t framesAtPatch_ = 0;
    std::uint32_t patchEveryFrames_ = 0;
    std::string scratch_;
    std::string error_;
};

struct WavInfo {
    std::uint32_t sampleRate = 0;
    std::uint32_t channels = 0;
    SampleFormat format = SampleFormat::S16;
    std::uint64_t frames = 0;
};

// Reads a WAV in blocks, as floats in -1..1.
class WavReader {
public:
    bool open(const std::filesystem::path& path);
    const WavInfo& info() const { return info_; }
    // Up to `frames` frames; 0 at the end or on a read error (see error()).
    std::size_t read(float* interleaved, std::size_t frames);
    const std::string& error() const { return error_; }

private:
    std::ifstream file_;
    WavInfo info_;
    std::uint64_t framesLeft_ = 0;
    std::string scratch_;
    std::string error_;
};

} // namespace flipsid::recording
