// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/recording/wav_file.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace flipsid::recording {
namespace {

constexpr std::uint16_t formatPcm = 1;
constexpr std::uint16_t formatFloat = 3;
constexpr std::uint16_t formatExtensible = 0xFFFE;
// RIFF + WAVE + "fmt " chunk of 40 bytes (extensible) + "data" chunk header.
constexpr std::uint32_t headerBytes = 12 + 8 + 40 + 8;
constexpr std::uint64_t maxDataBytes = std::numeric_limits<std::uint32_t>::max() - headerBytes;

// KSDATAFORMAT_SUBTYPE_PCM and _IEEE_FLOAT: the format tag, then the fixed GUID tail.
constexpr std::array<std::uint8_t, 14> guidTail = {0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80,
                                                   0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};

void put16(std::string& out, std::uint32_t value)
{
    out += static_cast<char>(value & 0xFF);
    out += static_cast<char>((value >> 8) & 0xFF);
}

void put32(std::string& out, std::uint32_t value)
{
    put16(out, value & 0xFFFF);
    put16(out, value >> 16);
}

std::uint32_t get16(const unsigned char* p) { return p[0] | (p[1] << 8); }
std::uint32_t get32(const unsigned char* p) { return get16(p) | (get16(p + 2) << 16); }

// Speaker masks for 1-8 channels (front left/right first), as Windows names them; more
// channels have none.
std::uint32_t channelMask(std::uint32_t channels)
{
    constexpr std::array<std::uint32_t, 9> masks = {0,     0x4,   0x3,   0x7,  0x33,
                                                    0x37,  0x3F,  0x13F, 0x63F};
    return channels < masks.size() ? masks[channels] : 0;
}

std::int32_t toInt(float sample, double scale, std::int32_t lo, std::int32_t hi)
{
    const double scaled = std::nearbyint(static_cast<double>(sample) * scale);
    return static_cast<std::int32_t>(std::clamp(scaled, static_cast<double>(lo),
                                                static_cast<double>(hi)));
}

} // namespace

std::string_view formatName(SampleFormat format)
{
    switch (format) {
    case SampleFormat::S16: return "s16";
    case SampleFormat::S24: return "s24";
    case SampleFormat::S32: return "s32";
    case SampleFormat::F32: return "f32";
    }
    return "?";
}

std::optional<SampleFormat> parseFormat(std::string_view name)
{
    for (const SampleFormat format :
         {SampleFormat::S16, SampleFormat::S24, SampleFormat::S32, SampleFormat::F32}) {
        if (formatName(format) == name) {
            return format;
        }
    }
    return std::nullopt;
}

unsigned bytesPerSample(SampleFormat format)
{
    switch (format) {
    case SampleFormat::S16: return 2;
    case SampleFormat::S24: return 3;
    case SampleFormat::S32:
    case SampleFormat::F32: return 4;
    }
    return 0;
}

WavWriter::~WavWriter()
{
    if (file_.is_open()) {
        close();
    }
}

bool WavWriter::open(const std::filesystem::path& path, std::uint32_t sampleRate,
                     std::uint32_t channels, SampleFormat format)
{
    if (file_.is_open()) {
        close();
    }
    error_.clear();
    frames_ = 0;
    framesAtPatch_ = 0;
    if (channels == 0 || channels > 16 || sampleRate == 0) {
        error_ = "unsupported channel count or rate";
        return false;
    }
    channels_ = channels;
    format_ = format;
    patchEveryFrames_ = sampleRate;

    file_.open(path, std::ios::binary | std::ios::trunc);
    if (!file_) {
        error_ = "can't create the file";
        return false;
    }
    const std::uint32_t bytes = bytesPerSample(format);
    const std::uint32_t blockAlign = bytes * channels;
    std::string header;
    header += "RIFF";
    put32(header, headerBytes - 8);
    header += "WAVEfmt ";
    put32(header, 40);
    put16(header, formatExtensible);
    put16(header, channels);
    put32(header, sampleRate);
    put32(header, sampleRate * blockAlign);
    put16(header, blockAlign);
    put16(header, bytes * 8);
    put16(header, 22);         // the extension's size
    put16(header, bytes * 8);  // valid bits
    put32(header, channelMask(channels));
    put16(header, format == SampleFormat::F32 ? formatFloat : formatPcm);
    header.append(reinterpret_cast<const char*>(guidTail.data()), guidTail.size());
    header += "data";
    put32(header, 0);
    file_.write(header.data(), static_cast<std::streamsize>(header.size()));
    if (!file_) {
        error_ = "can't write the header";
        file_.close();
        return false;
    }
    return true;
}

bool WavWriter::write(const float* interleaved, std::size_t frames)
{
    if (!file_.is_open() || !error_.empty()) {
        return false;
    }
    const std::uint32_t bytes = bytesPerSample(format_);
    const std::uint64_t dataBytes = (frames_ + frames) * bytes * channels_;
    if (dataBytes > maxDataBytes) {
        error_ = "the WAV file is full (4 GiB)";
        return false;
    }
    const std::size_t samples = frames * channels_;
    scratch_.resize(samples * bytes);
    char* out = scratch_.data();
    for (std::size_t i = 0; i < samples; ++i) {
        const float sample = interleaved[i];
        switch (format_) {
        case SampleFormat::S16: {
            const std::int32_t v = toInt(sample, 32768.0, -32768, 32767);
            out[0] = static_cast<char>(v & 0xFF);
            out[1] = static_cast<char>((v >> 8) & 0xFF);
            break;
        }
        case SampleFormat::S24: {
            const std::int32_t v = toInt(sample, 8388608.0, -8388608, 8388607);
            out[0] = static_cast<char>(v & 0xFF);
            out[1] = static_cast<char>((v >> 8) & 0xFF);
            out[2] = static_cast<char>((v >> 16) & 0xFF);
            break;
        }
        case SampleFormat::S32: {
            const std::int32_t v = toInt(sample, 2147483648.0, std::numeric_limits<std::int32_t>::min(),
                                         std::numeric_limits<std::int32_t>::max());
            const auto u = static_cast<std::uint32_t>(v);
            out[0] = static_cast<char>(u & 0xFF);
            out[1] = static_cast<char>((u >> 8) & 0xFF);
            out[2] = static_cast<char>((u >> 16) & 0xFF);
            out[3] = static_cast<char>((u >> 24) & 0xFF);
            break;
        }
        case SampleFormat::F32: {
            std::uint32_t u = 0;
            std::memcpy(&u, &sample, sizeof(u));
            out[0] = static_cast<char>(u & 0xFF);
            out[1] = static_cast<char>((u >> 8) & 0xFF);
            out[2] = static_cast<char>((u >> 16) & 0xFF);
            out[3] = static_cast<char>((u >> 24) & 0xFF);
            break;
        }
        }
        out += bytes;
    }
    file_.write(scratch_.data(), static_cast<std::streamsize>(scratch_.size()));
    if (!file_) {
        error_ = "writing the file failed (disk full?)";
        return false;
    }
    frames_ += frames;
    if (frames_ - framesAtPatch_ >= patchEveryFrames_) {
        framesAtPatch_ = frames_;
        return patchSizes();
    }
    return true;
}

bool WavWriter::patchSizes()
{
    const auto dataBytes = static_cast<std::uint32_t>(frames_ * bytesPerSample(format_) * channels_);
    std::string riff;
    put32(riff, headerBytes - 8 + dataBytes);
    std::string data;
    put32(data, dataBytes);
    const auto end = file_.tellp();
    file_.seekp(4);
    file_.write(riff.data(), 4);
    file_.seekp(headerBytes - 4);
    file_.write(data.data(), 4);
    file_.seekp(end);
    file_.flush();
    if (!file_) {
        error_ = "updating the WAV header failed";
        return false;
    }
    return true;
}

bool WavWriter::close()
{
    if (!file_.is_open()) {
        return error_.empty();
    }
    patchSizes();
    file_.close();
    if (!file_ && error_.empty()) {
        error_ = "closing the file failed";
    }
    return error_.empty();
}

bool WavReader::open(const std::filesystem::path& path)
{
    error_.clear();
    info_ = {};
    file_.close();
    file_.clear();
    file_.open(path, std::ios::binary);
    if (!file_) {
        error_ = "can't open the file";
        return false;
    }
    unsigned char riff[12];
    if (!file_.read(reinterpret_cast<char*>(riff), 12) || std::memcmp(riff, "RIFF", 4) != 0 ||
        std::memcmp(riff + 8, "WAVE", 4) != 0) {
        error_ = "not a WAV file";
        return false;
    }
    bool haveFormat = false;
    std::uint32_t bits = 0;
    std::uint16_t tag = 0;
    for (;;) {
        unsigned char chunk[8];
        if (!file_.read(reinterpret_cast<char*>(chunk), 8)) {
            error_ = "no data chunk";
            return false;
        }
        const std::uint32_t size = get32(chunk + 4);
        if (std::memcmp(chunk, "fmt ", 4) == 0) {
            if (size < 16 || size > 64) {
                error_ = "bad fmt chunk";
                return false;
            }
            unsigned char fmt[64];
            if (!file_.read(reinterpret_cast<char*>(fmt), size)) {
                error_ = "short fmt chunk";
                return false;
            }
            tag = static_cast<std::uint16_t>(get16(fmt));
            info_.channels = get16(fmt + 2);
            info_.sampleRate = get32(fmt + 4);
            bits = get16(fmt + 14);
            if (tag == formatExtensible && size >= 40) {
                tag = static_cast<std::uint16_t>(get16(fmt + 24));
            }
            haveFormat = true;
        } else if (std::memcmp(chunk, "data", 4) == 0) {
            if (!haveFormat) {
                error_ = "data before fmt";
                return false;
            }
            if (tag == formatFloat && bits == 32) {
                info_.format = SampleFormat::F32;
            } else if (tag == formatPcm && bits == 16) {
                info_.format = SampleFormat::S16;
            } else if (tag == formatPcm && bits == 24) {
                info_.format = SampleFormat::S24;
            } else if (tag == formatPcm && bits == 32) {
                info_.format = SampleFormat::S32;
            } else {
                error_ = "unsupported sample format";
                return false;
            }
            if (info_.channels == 0) {
                error_ = "no channels";
                return false;
            }
            info_.frames = size / (bytesPerSample(info_.format) * info_.channels);
            framesLeft_ = info_.frames;
            return true;
        } else {
            file_.seekg(size + (size & 1), std::ios::cur);
        }
    }
}

std::size_t WavReader::read(float* interleaved, std::size_t frames)
{
    frames = static_cast<std::size_t>(std::min<std::uint64_t>(frames, framesLeft_));
    if (frames == 0 || !file_) {
        return 0;
    }
    const unsigned bytes = bytesPerSample(info_.format);
    const std::size_t samples = frames * info_.channels;
    scratch_.resize(samples * bytes);
    if (!file_.read(scratch_.data(), static_cast<std::streamsize>(scratch_.size()))) {
        error_ = "short read";
        return 0;
    }
    const auto* in = reinterpret_cast<const unsigned char*>(scratch_.data());
    for (std::size_t i = 0; i < samples; ++i, in += bytes) {
        switch (info_.format) {
        case SampleFormat::S16:
            interleaved[i] = static_cast<float>(static_cast<std::int16_t>(get16(in)) / 32768.0);
            break;
        case SampleFormat::S24: {
            std::int32_t v = static_cast<std::int32_t>(in[0] | (in[1] << 8) | (in[2] << 16));
            if (v & 0x800000) {
                v -= 0x1000000;
            }
            interleaved[i] = static_cast<float>(v / 8388608.0);
            break;
        }
        case SampleFormat::S32:
            interleaved[i] = static_cast<float>(static_cast<std::int32_t>(get32(in)) / 2147483648.0);
            break;
        case SampleFormat::F32: {
            const std::uint32_t u = get32(in);
            std::memcpy(&interleaved[i], &u, sizeof(float));
            break;
        }
        }
    }
    framesLeft_ -= frames;
    return frames;
}

} // namespace flipsid::recording
