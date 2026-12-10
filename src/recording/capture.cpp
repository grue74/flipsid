// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/recording/capture.h>

#include <flipsid/common/audio_ring.h>
#include <flipsid/output/miniaudio_ids.h>

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>

namespace flipsid::recording {
namespace {

// Core Audio shows a multichannel interface as one device of all its inputs (a Scarlett
// 8i6: 10), where WASAPI splits it into pairs.
constexpr std::uint32_t maxChannels = 16;
// The callback converts into this many frames at a time; a longer period goes in parts.
constexpr std::uint32_t scratchFrames = 4096;
// WASAPI delivers what it buffered before the start in a burst of callbacks (one period's
// worth more than the time says, seen on loopback): the clock is measured from 2 s on.
constexpr std::int64_t clockSettleNs = 2'000'000'000;

std::string_view maFormatName(ma_format format)
{
    switch (format) {
    case ma_format_u8: return "u8";
    case ma_format_s16: return "s16";
    case ma_format_s24: return "s24";
    case ma_format_s32: return "s32";
    case ma_format_f32: return "f32";
    default: return "unknown";
    }
}

ma_format toMa(SampleFormat format)
{
    switch (format) {
    case SampleFormat::S16: return ma_format_s16;
    case SampleFormat::S24: return ma_format_s24;
    case SampleFormat::S32: return ma_format_s32;
    case SampleFormat::F32: return ma_format_f32;
    }
    return ma_format_f32;
}

// Whether a file in `file` format holds every sample of `device` exactly.
bool holdsExactly(SampleFormat file, ma_format device)
{
    switch (device) {
    case ma_format_u8:
    case ma_format_s16: return true;
    case ma_format_s24: return file != SampleFormat::S16;
    case ma_format_s32: return file == SampleFormat::S32;
    case ma_format_f32: return file == SampleFormat::F32;
    default: return false;
    }
}

std::string describe(const char* what, ma_result result)
{
    return std::string(what) + ": " + ma_result_description(result);
}

std::int64_t nowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// Device samples to floats, without allocating.
void toFloat(ma_format format, const void* in, std::size_t samples, float* out)
{
    const auto* bytes = static_cast<const unsigned char*>(in);
    switch (format) {
    case ma_format_f32: std::memcpy(out, in, samples * sizeof(float)); break;
    case ma_format_s16:
        for (std::size_t i = 0; i < samples; ++i) {
            std::int16_t v;
            std::memcpy(&v, bytes + i * 2, 2);
            out[i] = static_cast<float>(v) / 32768.0f;
        }
        break;
    case ma_format_s24:
        for (std::size_t i = 0; i < samples; ++i) {
            const unsigned char* p = bytes + i * 3;
            std::int32_t v = p[0] | (p[1] << 8) | (p[2] << 16);
            if (v & 0x800000) {
                v -= 0x1000000;
            }
            out[i] = static_cast<float>(v) / 8388608.0f;
        }
        break;
    case ma_format_s32:
        for (std::size_t i = 0; i < samples; ++i) {
            std::int32_t v;
            std::memcpy(&v, bytes + i * 4, 4);
            out[i] = static_cast<float>(static_cast<double>(v) / 2147483648.0);
        }
        break;
    case ma_format_u8:
        for (std::size_t i = 0; i < samples; ++i) {
            out[i] = (static_cast<float>(bytes[i]) - 128.0f) / 128.0f;
        }
        break;
    default: std::fill(out, out + samples, 0.0f); break;
    }
}

} // namespace

double CaptureStats::measuredRate() const
{
    return callbackSeconds > 0 ? static_cast<double>(framesAfterFirstCallback) / callbackSeconds : 0.0;
}

double CaptureStats::ppmAgainst(std::uint32_t nominal) const
{
    const double rate = measuredRate();
    return rate > 0 && nominal > 0 ? (rate / nominal - 1.0) * 1e6 : 0.0;
}

struct Capture::Impl {
    bool nullBackend = false;
    ma_context context{};
    bool contextReady = false;
    ma_device device{};
    bool deviceOpen = false;
    bool running = false;
    CaptureParams params;
    CaptureDevice info;
    std::string error;

    std::unique_ptr<AudioRing> ring;
    std::vector<float> scratch;

    // Written by the callback.
    std::atomic<std::uint64_t> framesCaptured{0};
    std::atomic<std::uint64_t> overflowFrames{0};
    std::atomic<std::uint32_t> overflowEvents{0};
    std::atomic<std::uint32_t> callbacks{0};
    std::atomic<std::int64_t> firstNs{0};
    std::atomic<std::int64_t> lastNs{0};
    std::atomic<std::uint64_t> firstFrames{0};
    // The clock is measured from a callback after the start's burst (see clockSettleNs).
    std::atomic<std::int64_t> refNs{0};
    std::atomic<std::uint64_t> refFrames{0};

    // Written by the writer thread.
    std::thread writerThread;
    std::atomic<bool> stopWriter{false};
    WavWriter writer;
    std::atomic<std::uint64_t> framesWritten{0};
    std::array<std::atomic<float>, maxChannels> peak{};
    std::array<std::atomic<std::uint64_t>, maxChannels> clipped{};
    mutable std::mutex errorMutex;
    std::string writeError;

    bool ensureContext()
    {
        if (contextReady) {
            return true;
        }
        ma_backend backends[MA_BACKEND_COUNT];
        std::size_t count = 0;
        if (nullBackend) {
            backends[count++] = ma_backend_null;
        } else {
            ma_backend enabled[MA_BACKEND_COUNT];
            std::size_t enabledCount = 0;
            ma_get_enabled_backends(enabled, MA_BACKEND_COUNT, &enabledCount);
            for (std::size_t i = 0; i < enabledCount; ++i) {
                if (enabled[i] != ma_backend_null && enabled[i] != ma_backend_custom) {
                    backends[count++] = enabled[i];
                }
            }
        }
        ma_context_config config = ma_context_config_init();
        config.pulse.pApplicationName = "flipSID recording";
        config.jack.pClientName = "flipSID recording";
        const ma_result result =
            ma_context_init(backends, static_cast<ma_uint32>(count), &config, &context);
        if (result != MA_SUCCESS) {
            error = describe("no usable audio backend", result);
            return false;
        }
        contextReady = true;
        return true;
    }

    static void onData(ma_device* device, void* /*output*/, const void* input, ma_uint32 frameCount)
    {
        auto* self = static_cast<Impl*>(device->pUserData);
        const std::int64_t now = nowNs();
        const std::uint64_t total =
            self->framesCaptured.fetch_add(frameCount, std::memory_order_relaxed) + frameCount;
        const std::int64_t first = self->firstNs.load(std::memory_order_relaxed);
        if (first == 0) {
            self->firstFrames.store(total, std::memory_order_relaxed);
            self->firstNs.store(now, std::memory_order_relaxed);
        } else if (self->refNs.load(std::memory_order_relaxed) == 0 && now - first >= clockSettleNs) {
            self->refFrames.store(total, std::memory_order_relaxed);
            self->refNs.store(now, std::memory_order_relaxed);
        }
        self->lastNs.store(now, std::memory_order_relaxed);
        self->callbacks.fetch_add(1, std::memory_order_relaxed);
        if (input == nullptr) {
            return;
        }
        const ma_format format = device->capture.format;
        const ma_uint32 channels = device->capture.channels;
        const std::size_t bytesPerFrame = ma_get_bytes_per_frame(format, channels);
        const auto* in = static_cast<const unsigned char*>(input);
        std::uint64_t lost = 0;
        for (ma_uint32 done = 0; done < frameCount;) {
            const ma_uint32 part = std::min(frameCount - done, scratchFrames);
            toFloat(format, in + done * bytesPerFrame, std::size_t{part} * channels,
                    self->scratch.data());
            lost += part - self->ring->write(self->scratch.data(), part);
            done += part;
        }
        if (lost > 0) {
            self->overflowFrames.fetch_add(lost, std::memory_order_relaxed);
            self->overflowEvents.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void writerLoop()
    {
        const std::uint32_t channels = params.channels;
        const std::size_t chunk = std::max<std::uint32_t>(256, params.sampleRate / 20);
        std::vector<float> buffer(chunk * channels);
        std::array<float, maxChannels> localPeak{};
        std::array<std::uint64_t, maxChannels> localClipped{};
        bool failed = false;
        for (;;) {
            const std::size_t frames = ring->read(buffer.data(), chunk);
            if (frames == 0) {
                if (stopWriter.load(std::memory_order_acquire)) {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            for (std::size_t f = 0; f < frames; ++f) {
                for (std::uint32_t c = 0; c < channels; ++c) {
                    const float magnitude = std::fabs(buffer[f * channels + c]);
                    localPeak[c] = std::max(localPeak[c], magnitude);
                    if (magnitude >= 0.999f) {
                        ++localClipped[c];
                    }
                }
            }
            for (std::uint32_t c = 0; c < channels; ++c) {
                peak[c].store(localPeak[c], std::memory_order_relaxed);
                clipped[c].store(localClipped[c], std::memory_order_relaxed);
            }
            if (!failed) {
                if (writer.write(buffer.data(), frames)) {
                    framesWritten.fetch_add(frames, std::memory_order_relaxed);
                } else {
                    failed = true;
                    const std::lock_guard lock(errorMutex);
                    writeError = writer.error();
                }
            }
        }
        if (!writer.close() && !failed) {
            const std::lock_guard lock(errorMutex);
            writeError = writer.error();
        }
    }

    CaptureStats snapshot() const
    {
        CaptureStats stats;
        stats.framesCaptured = framesCaptured.load(std::memory_order_relaxed);
        stats.framesWritten = framesWritten.load(std::memory_order_relaxed);
        stats.overflowFrames = overflowFrames.load(std::memory_order_relaxed);
        stats.overflowEvents = overflowEvents.load(std::memory_order_relaxed);
        stats.callbacks = callbacks.load(std::memory_order_relaxed);
        std::int64_t from = refNs.load(std::memory_order_relaxed);
        std::uint64_t framesAtFrom = refFrames.load(std::memory_order_relaxed);
        if (from == 0) {
            from = firstNs.load(std::memory_order_relaxed);
            framesAtFrom = firstFrames.load(std::memory_order_relaxed);
        }
        const std::int64_t last = lastNs.load(std::memory_order_relaxed);
        if (from != 0 && last > from) {
            stats.callbackSeconds = static_cast<double>(last - from) / 1e9;
            // The frames up to the reference callback were captured before it ran, so they
            // don't count against the time after it.
            stats.framesAfterFirstCallback = stats.framesCaptured - framesAtFrom;
        }
        for (std::uint32_t c = 0; c < params.channels && c < maxChannels; ++c) {
            stats.peak.push_back(peak[c].load(std::memory_order_relaxed));
            stats.clipped.push_back(clipped[c].load(std::memory_order_relaxed));
        }
        const std::lock_guard lock(errorMutex);
        stats.writeError = writeError;
        return stats;
    }

    bool findDevice(const std::string& id, bool loopback, ma_device_id& out)
    {
        ma_device_info* playback = nullptr;
        ma_uint32 playbackCount = 0;
        ma_device_info* capture = nullptr;
        ma_uint32 captureCount = 0;
        if (ma_context_get_devices(&context, &playback, &playbackCount, &capture, &captureCount) !=
            MA_SUCCESS) {
            return false;
        }
        const ma_device_info* infos = loopback ? playback : capture;
        const ma_uint32 count = loopback ? playbackCount : captureCount;
        for (ma_uint32 i = 0; i < count; ++i) {
            if (miniaudioDeviceId(context.backend, infos[i].id) == id) {
                out = infos[i].id;
                return true;
            }
        }
        return false;
    }
};

Capture::Capture(Backend backend) : impl_(std::make_unique<Impl>())
{
    impl_->nullBackend = backend == Backend::Null;
}

Capture::~Capture()
{
    close();
    if (impl_->contextReady) {
        ma_context_uninit(&impl_->context);
    }
}

std::vector<CaptureDeviceInfo> Capture::enumerateDevices()
{
    std::vector<CaptureDeviceInfo> devices;
    if (!impl_->ensureContext()) {
        return devices;
    }
    ma_device_info* playback = nullptr;
    ma_uint32 playbackCount = 0;
    ma_device_info* capture = nullptr;
    ma_uint32 captureCount = 0;
    const ma_result result = ma_context_get_devices(&impl_->context, &playback, &playbackCount,
                                                    &capture, &captureCount);
    if (result != MA_SUCCESS) {
        impl_->error = describe("can't list the audio devices", result);
        return devices;
    }
    const ma_backend backend = impl_->context.backend;
    for (ma_uint32 i = 0; i < captureCount; ++i) {
        devices.push_back({miniaudioDeviceId(backend, capture[i].id),
                           miniaudioString(capture[i].name, sizeof(capture[i].name)),
                           capture[i].isDefault != 0, false});
    }
    if (backend == ma_backend_wasapi) {
        for (ma_uint32 i = 0; i < playbackCount; ++i) {
            devices.push_back({miniaudioDeviceId(backend, playback[i].id),
                               miniaudioString(playback[i].name, sizeof(playback[i].name)),
                               playback[i].isDefault != 0, true});
        }
    }
    return devices;
}

bool Capture::open(const CaptureParams& params)
{
    close();
    Impl& d = *impl_;
    d.error.clear();
    if (params.channels == 0 || params.channels > maxChannels) {
        d.error = "1 to 16 channels";
        return false;
    }
    if (params.sampleRate < 8000 || params.sampleRate > 384000) {
        d.error = "unsupported sample rate";
        return false;
    }
    if (!d.ensureContext()) {
        return false;
    }
    if (params.loopback && d.context.backend != ma_backend_wasapi && !d.nullBackend) {
        d.error = "loopback recording needs WASAPI (Windows)";
        return false;
    }
    ma_device_id deviceId{};
    const bool explicitDevice = !params.deviceId.empty();
    if (explicitDevice && !d.findDevice(params.deviceId, params.loopback, deviceId)) {
        d.error = "no such device: " + params.deviceId;
        return false;
    }

    ma_device_config config =
        ma_device_config_init(params.loopback ? ma_device_type_loopback : ma_device_type_capture);
    config.capture.pDeviceID = explicitDevice ? &deviceId : nullptr;
    // In shared mode the device delivers the system mix format whatever is asked; asking
    // for floats then converts nothing. In exclusive mode the ask is what's negotiated.
    config.capture.format = params.exclusive ? toMa(params.format) : ma_format_f32;
    config.capture.channels = params.channels;
    config.capture.shareMode = params.exclusive ? ma_share_mode_exclusive : ma_share_mode_shared;
    config.sampleRate = params.sampleRate;
    config.periodSizeInMilliseconds = params.periodMs;
    config.periods = 3;
    config.dataCallback = &Impl::onData;
    config.pUserData = &d;
    // WASAPI would resample a shared stream to the asked rate without telling.
    config.wasapi.noAutoConvertSRC = MA_TRUE;
    config.wasapi.noDefaultQualitySRC = MA_TRUE;
    // PulseAudio (and PipeWire through it) remixes by channel position, and miniaudio asks
    // for a speaker layout (AIFF: FL, FR, ...) and converts to its own again. An
    // interface's Pro Audio source is aux0..auxN, which matches none of those: every
    // channel came out digital silence, or the wrong inputs on the last two (a Scarlett
    // 8i6, 2026-12-10). Asking for aux positions on both sides takes the channels as they
    // are. Stereo keeps the speaker map, which is what a stereo source has.
    std::array<ma_channel, maxChannels> auxMap{};
    if (d.context.backend == ma_backend_pulseaudio && params.channels > 2) {
        config.pulse.channelMap = 2; // PA_CHANNEL_MAP_AUX (miniaudio's constant is private)
        for (std::uint32_t c = 0; c < params.channels && c < maxChannels; ++c) {
            auxMap[c] = static_cast<ma_channel>(MA_CHANNEL_AUX_0 + c);
        }
        config.capture.pChannelMap = auxMap.data();
    }

    const ma_result result = ma_device_init(&d.context, &config, &d.device);
    if (result != MA_SUCCESS) {
        d.error = describe(params.exclusive ? "can't open the device in exclusive mode"
                                            : "can't open the device",
                           result);
        return false;
    }
    d.deviceOpen = true;

    const ma_device& dev = d.device;
    d.info = {};
    d.info.name = miniaudioString(dev.capture.name, sizeof(dev.capture.name));
    d.info.backend = ma_get_backend_name(d.context.backend);
    d.info.sampleRate = dev.capture.internalSampleRate;
    d.info.channels = dev.capture.internalChannels;
    d.info.format = maFormatName(dev.capture.internalFormat);
    d.info.exclusive = params.exclusive;
    d.info.loopback = params.loopback;
    d.info.periodFrames = dev.capture.internalPeriodSizeInFrames;

    std::string mismatch;
    if (dev.capture.internalSampleRate != params.sampleRate) {
        mismatch = "the device runs at " + std::to_string(dev.capture.internalSampleRate) +
                   " Hz, not " + std::to_string(params.sampleRate) +
                   " Hz: set the rate in the OS's sound settings (and the interface's own "
                   "control panel), or record at the device's rate";
    } else if (dev.capture.internalChannels != params.channels) {
        mismatch = "the device has " + std::to_string(dev.capture.internalChannels) +
                   " channels, not " + std::to_string(params.channels) +
                   ": record all of them, so none are mixed or dropped";
    } else if (!holdsExactly(params.format, dev.capture.internalFormat)) {
        mismatch = std::string("the device delivers ") +
                   std::string(maFormatName(dev.capture.internalFormat)) + ", which " +
                   std::string(formatName(params.format)) + " can't hold exactly" +
                   (params.exclusive ? ""
                                     : " (shared mode delivers the system mix: record f32, or "
                                       "use exclusive mode for s24)");
    }
    if (!mismatch.empty()) {
        d.error = mismatch;
        close();
        return false;
    }

    d.params = params;
    const std::size_t ringFrames =
        std::max<std::size_t>(std::size_t{params.sampleRate} * params.ringMs / 1000, 4096);
    d.ring = std::make_unique<AudioRing>(ringFrames, params.channels);
    d.scratch.assign(std::size_t{scratchFrames} * params.channels, 0.0f);
    return true;
}

bool Capture::start(const std::filesystem::path& wavPath)
{
    Impl& d = *impl_;
    if (!d.deviceOpen || d.running) {
        d.error = d.running ? "already recording" : "no device open";
        return false;
    }
    if (!d.writer.open(wavPath, d.params.sampleRate, d.params.channels, d.params.format)) {
        d.error = d.writer.error();
        return false;
    }
    d.ring->reset();
    d.framesCaptured = 0;
    d.overflowFrames = 0;
    d.overflowEvents = 0;
    d.callbacks = 0;
    d.firstNs = 0;
    d.lastNs = 0;
    d.firstFrames = 0;
    d.refNs = 0;
    d.refFrames = 0;
    d.framesWritten = 0;
    for (std::uint32_t c = 0; c < maxChannels; ++c) {
        d.peak[c] = 0.0f;
        d.clipped[c] = 0;
    }
    d.writeError.clear();
    d.stopWriter = false;
    d.writerThread = std::thread([&d] { d.writerLoop(); });

    const ma_result result = ma_device_start(&d.device);
    if (result != MA_SUCCESS) {
        d.error = describe("can't start the device", result);
        d.stopWriter = true;
        d.writerThread.join();
        return false;
    }
    d.running = true;
    return true;
}

CaptureStats Capture::stop()
{
    Impl& d = *impl_;
    if (d.running) {
        ma_device_stop(&d.device);
        d.running = false;
    }
    if (d.writerThread.joinable()) {
        d.stopWriter.store(true, std::memory_order_release);
        d.writerThread.join();
    }
    return d.snapshot();
}

void Capture::close()
{
    stop();
    Impl& d = *impl_;
    if (d.deviceOpen) {
        ma_device_uninit(&d.device);
        d.deviceOpen = false;
    }
}

bool Capture::isOpen() const { return impl_->deviceOpen; }
bool Capture::isRunning() const { return impl_->running; }
const CaptureDevice& Capture::device() const { return impl_->info; }
CaptureStats Capture::stats() const { return impl_->snapshot(); }
const std::string& Capture::lastError() const { return impl_->error; }

} // namespace flipsid::recording
