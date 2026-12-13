// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/output/audio_output.h>

#include <flipsid/output/miniaudio_ids.h>
#include <flipsid/output/output_stage.h>
#include <flipsid/platform/thread_priority.h>

#include <miniaudio.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

namespace flipsid {
namespace {

// 3 rather than 2 periods: ALSA's dmix and PulseAudio glitch with only two 10 ms periods
// on busy systems, and the extra 10 ms doesn't matter for a player (the ring adds far more).
constexpr ma_uint32 devicePeriods = 3;

std::string describe(const char* what, ma_result result)
{
    return std::string(what) + ": " + ma_result_description(result);
}

bool validRate(std::uint32_t rate)
{
    return rate >= 8000 && rate <= 384000;
}

bool validate(const AudioOutput::OpenParams& params, std::string& error)
{
    if (params.sampleRate != 0 && !validRate(params.sampleRate)) {
        error = "sample rate " + std::to_string(params.sampleRate) + " Hz is out of range";
    } else if (params.sampleRate == 0 &&
               (!validRate(params.fallbackRate) || params.minNativeRate > params.maxNativeRate)) {
        error = "native rate range " + std::to_string(params.minNativeRate) + ".." +
                std::to_string(params.maxNativeRate) + " Hz or fallback " +
                std::to_string(params.fallbackRate) + " Hz is out of range";
    } else if (params.channels < 1 || params.channels > 8) {
        error = std::to_string(params.channels) + " channels is out of range (1-8)";
    } else if (params.periodMs < 1 || params.periodMs > 100) {
        error = "period of " + std::to_string(params.periodMs) + " ms is out of range (1-100)";
    } else if (params.bufferMs < 20 || params.bufferMs > 2000 ||
               params.bufferMs < 2 * params.periodMs) {
        error = "buffer of " + std::to_string(params.bufferMs) +
                " ms is out of range (20-2000, and at least two periods)";
    } else {
        return true;
    }
    return false;
}

} // namespace

struct AudioOutput::Impl {
    explicit Impl(Backend kind) : backend(kind) {}

    // miniaudio's data callback: the audio thread. Everything it touches is the stage, and
    // on Linux, and for the null device on macOS, once per device its own priority.
    static void onData(ma_device* device, void* output, const void* /*input*/, ma_uint32 frames)
    {
        Impl& self = *static_cast<Impl*>(device->pUserData);
#if defined(__linux__) || defined(__APPLE__)
        // Linux: miniaudio's SCHED_FIFO falls back to the default where RLIMIT_RTPRIO forbids
        // it; the thread then gets the nice our own threads get (#200). macOS: the null
        // device's thread is miniaudio's, at the default QoS, and keeps the clock the HardSID
        // follows; under real-time load it went stale (#427). It sleeps 10 ms between
        // periods. Core Audio's IO thread is real time already. Its first callback is the
        // only place we run on that thread, and then a few system calls, once.
        if (!self.callbackRaised.load(std::memory_order_relaxed)) {
            self.callbackRaised.store(true, std::memory_order_relaxed);
#if defined(__APPLE__)
            if (device->pContext->backend == ma_backend_null) {
                self.callbackSchedule = platform::raiseDeadlineThread({.periodUs = 10'000, .computationUs = 2'000});
                self.callbackScheduled.store(true, std::memory_order_release);
                self.post(Event::CallbackThread, false);
            }
#else
            self.callbackSchedule = platform::raiseTimeSharingThread();
            self.callbackScheduled.store(true, std::memory_order_release);
            self.post(Event::CallbackThread, false);
#endif
        }
#endif
        self.stage.process(static_cast<float*>(output), frames);
    }

    // Device notifications arrive on miniaudio's or the OS's threads (for Core Audio a
    // property listener thread, for the synchronous backends the device thread itself),
    // so only atomics and the wake callback here.
    static void onNotification(const ma_device_notification* notification)
    {
        Impl& self = *static_cast<Impl*>(notification->pDevice->pUserData);
        const bool unexpected = !self.stopRequested.load(std::memory_order_acquire);
        switch (notification->type) {
        case ma_device_notification_type_stopped:
            if (unexpected) {
                self.markLost(true);
            }
            break;
        case ma_device_notification_type_rerouted:
            self.post(Event::Rerouted, true);
            // Core Audio reports the reroute even when restarting on the new default failed
            // and left the device stopped.
            if (unexpected &&
                ma_device_get_state(notification->pDevice) == ma_device_state_stopped) {
                self.markLost(true);
            }
            break;
        default:
            break;
        }
    }

    void post(Event event, bool wakeUi)
    {
        pendingEvents.fetch_or(1u << static_cast<unsigned>(event), std::memory_order_acq_rel);
        if (wakeUi && wake) {
            wake();
        }
    }

    void markLost(bool wakeUi)
    {
        if (state.exchange(DeviceState::Lost, std::memory_order_acq_rel) != DeviceState::Lost) {
            post(Event::DeviceLost, wakeUi);
        }
    }

    bool ensureContext()
    {
        if (contextReady) {
            return true;
        }
        ma_backend backends[MA_BACKEND_COUNT];
        std::size_t count = 0;
        if (backend == Backend::Null) {
            backends[count++] = ma_backend_null;
        } else {
            // Everything compiled in, in miniaudio's priority order, except the null device:
            // a machine without working audio should get an error, not silent "playback".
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
        config.pulse.pApplicationName = "flipSID";
        config.jack.pClientName = "flipSID";
#if defined(_WIN32) || defined(__linux__)
        // The callback thread. Windows: TIME_CRITICAL, where miniaudio's default is HIGHEST.
        // With the device's Pro Audio usage below, MMCSS has it in the real-time range
        // anyway; this is what it keeps when MMCSS refuses (DESIGN §2.1). Linux: SCHED_FIFO
        // at MA_PTHREAD_REALTIME_THREAD_PRIORITY where RLIMIT_RTPRIO allows it, quietly the
        // default elsewhere (#200); "highest" is nothing there. JACK's thread is its own.
        config.threadPriority = ma_thread_priority_realtime;
#endif
        const ma_result result =
            ma_context_init(backends, static_cast<ma_uint32>(count), &config, &context);
        if (result != MA_SUCCESS) {
            error = describe("no usable audio backend", result);
            return false;
        }
        contextReady = true;
        return true;
    }

    // The null device of a System output (OpenParams::nullDevice) needs a context of its
    // own: a miniaudio context is one backend, picked when it's made.
    bool ensureNullContext()
    {
        if (backend == Backend::Null) {
            return ensureContext();
        }
        if (nullContextReady) {
            return true;
        }
        const ma_backend backends[] = {ma_backend_null};
        ma_context_config config = ma_context_config_init();
#if defined(_WIN32) || defined(__linux__)
        // Its thread takes the audio when the HardSID plays without an audio device, and
        // keeps the clock the HardSID follows: starved under load on Linux, it went stale.
        config.threadPriority = ma_thread_priority_realtime;
#endif
        const ma_result result = ma_context_init(backends, 1, &config, &nullContext);
        if (result != MA_SUCCESS) {
            error = describe("miniaudio's null device isn't available", result);
            return false;
        }
        nullContextReady = true;
        return true;
    }

    bool playbackDevices(ma_device_info*& infos, ma_uint32& count)
    {
        if (!ensureContext()) {
            return false;
        }
        const ma_result result = ma_context_get_devices(&context, &infos, &count, nullptr, nullptr);
        if (result != MA_SUCCESS) {
            error = describe("listing audio devices failed", result);
            return false;
        }
        return true;
    }

    const Backend backend;
    std::string error;

    ma_context context{};
    bool contextReady = false;
    ma_context nullContext{}; // ensureNullContext()
    bool nullContextReady = false;
    ma_device device{};
    bool deviceOpen = false;
    bool followsDefault = false;

    std::unique_ptr<AudioRing> ring;
    std::uint32_t ringRate = 0;
    OutputStage stage;
    std::atomic<std::uint32_t> sampleRate{0};
    std::atomic<std::uint32_t> channels{0};

    // Set before every stop we ask for, so a "stopped" notification without it means the
    // device went away.
    std::atomic<bool> stopRequested{true};
    std::atomic<DeviceState> state{DeviceState::Closed};
    std::atomic<std::uint32_t> pendingEvents{0};
    std::function<void()> wake;

    // The callback thread's raise (#200; the null device on macOS, #427): only that thread
    // writes callbackSchedule, before callbackScheduled; both are reset while no device runs.
    std::atomic<bool> callbackRaised{false};
    std::atomic<bool> callbackScheduled{false};
    platform::ThreadSchedule callbackSchedule;
};

AudioOutput::AudioOutput(Backend backend) : impl_(std::make_unique<Impl>(backend)) {}

AudioOutput::~AudioOutput()
{
    close();
    if (impl_->contextReady) {
        ma_context_uninit(&impl_->context);
    }
    if (impl_->nullContextReady) {
        ma_context_uninit(&impl_->nullContext);
    }
}

std::vector<AudioDeviceInfo> AudioOutput::enumerateDevices()
{
    std::vector<AudioDeviceInfo> devices;
    ma_device_info* infos = nullptr;
    ma_uint32 count = 0;
    if (!impl_->playbackDevices(infos, count)) {
        return devices;
    }
    devices.reserve(count);
    for (ma_uint32 i = 0; i < count; ++i) {
        devices.push_back({miniaudioDeviceId(impl_->context.backend, infos[i].id),
                           miniaudioString(infos[i].name, sizeof(infos[i].name)),
                           infos[i].isDefault != MA_FALSE});
    }
    return devices;
}

std::uint32_t AudioOutput::streamRateFor(const OpenParams& params, std::uint32_t deviceRate)
{
    if (params.sampleRate != 0) {
        return params.sampleRate;
    }
    return deviceRate >= params.minNativeRate && deviceRate <= params.maxNativeRate
               ? deviceRate
               : params.fallbackRate;
}

bool AudioOutput::open(const OpenParams& params)
{
    Impl& d = *impl_;
    close();
    d.error.clear();
    if (!validate(params, d.error) ||
        !(params.nullDevice ? d.ensureNullContext() : d.ensureContext())) {
        return false;
    }
    ma_context& context = params.nullDevice && d.backend != Backend::Null ? d.nullContext : d.context;

    ma_device_id deviceId{};
    bool explicitDevice = false;
    if (!params.deviceId.empty() && !params.nullDevice) {
        ma_device_info* infos = nullptr;
        ma_uint32 count = 0;
        if (d.playbackDevices(infos, count)) {
            for (ma_uint32 i = 0; i < count && !explicitDevice; ++i) {
                if (miniaudioDeviceId(d.context.backend, infos[i].id) == params.deviceId) {
                    deviceId = infos[i].id;
                    explicitDevice = true;
                }
            }
        }
        if (!explicitDevice) {
            d.post(Event::DeviceNotFound, true);
        }
    }

    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    // A null device ID is what makes miniaudio follow the system default (Core Audio and
    // WASAPI reroute to the new default by themselves; PulseAudio moves the stream).
    config.playback.pDeviceID = explicitDevice ? &deviceId : nullptr;
    config.playback.format = ma_format_f32;
    config.playback.channels = params.channels;
    config.playback.shareMode = ma_share_mode_shared;
    // On a device with more channels than we send (a 4-output interface), miniaudio maps
    // its extra ones by position: the default rectangular mix put (L+R) on a MOTU M4's
    // third output, as a front centre (#429). Simple puts stereo on the first two and
    // silence on the rest, as other players do; mono still goes to both.
    config.playback.channelMixMode = ma_channel_mix_mode_simple;
    // The null device runs at whatever it's asked for, and at miniaudio's default for 0.
    config.sampleRate =
        params.nullDevice && params.sampleRate == 0 ? params.fallbackRate : params.sampleRate;
    config.periodSizeInMilliseconds = params.periodMs;
    config.periods = devicePeriods;
    config.performanceProfile = ma_performance_profile_low_latency;
    // MMCSS "Pro Audio" for WASAPI's callback thread, as our render thread has; the default
    // usage registers nothing. Other backends ignore it.
    config.wasapi.usage = ma_wasapi_usage_pro_audio;
    // The stage writes every sample and clips after applying the volume, so neither the
    // pre-silencing nor miniaudio's own clipping pass is needed.
    config.noPreSilencedOutputBuffer = MA_TRUE;
    config.noClip = MA_TRUE;
    // The stage copes with any buffer size, and fixed-size callbacks cost an extra copy
    // through an intermediate buffer.
    config.noFixedSizedCallback = MA_TRUE;
    // When the device runs at another rate, miniaudio's linear resampler steps in. Its
    // low-pass is what keeps SID treble from aliasing, so use the steepest one. From 48 to
    // 44.1 kHz it still takes 1.3 dB off at 10 kHz and 5.3 dB at 20 kHz, and leaves
    // inharmonic images at |f - 3.9 kHz| (-24 dB for 10 kHz), which the low-pass, running
    // before the interpolation, can't remove. That's why the app asks for the device's own
    // rate (DESIGN §2.1).
    // WASAPI would otherwise resample a shared stream to the asked rate itself
    // (AUTOCONVERTPCM) and miniaudio would report that rate as the device's, so a switch
    // mid-tune to a device at another rate kept the old rate for good (#609). Converting
    // here instead keeps internalSampleRate the device's own, as on the other platforms.
    config.wasapi.noAutoConvertSRC = MA_TRUE;
    config.wasapi.noDefaultQualitySRC = MA_TRUE;
    config.resampling.algorithm = ma_resample_algorithm_linear;
    config.resampling.linear.lpfOrder = MA_MAX_FILTER_ORDER;
    config.pulse.pStreamNamePlayback = "flipSID";
    config.dataCallback = &Impl::onData;
    config.notificationCallback = &Impl::onNotification;
    config.pUserData = &d;

    d.stopRequested.store(true, std::memory_order_release);
    // A new device has a new callback thread, raised again.
    d.callbackRaised.store(false, std::memory_order_relaxed);
    d.callbackScheduled.store(false, std::memory_order_relaxed);
    ma_result result = ma_device_init(&context, &config, &d.device);
    if (result == MA_SUCCESS && config.sampleRate == 0) {
        // The device's own rate is only known once it's open. One the producer can't
        // render at means opening again at the fallback, which miniaudio converts.
        const ma_uint32 wanted = streamRateFor(params, d.device.playback.internalSampleRate);
        if (wanted != d.device.sampleRate) {
            ma_device_uninit(&d.device);
            config.sampleRate = wanted;
            result = ma_device_init(&context, &config, &d.device);
        }
    }
    if (result != MA_SUCCESS) {
        d.error = describe("opening the audio device failed", result);
        return false;
    }
    d.deviceOpen = true;
    d.followsDefault = !explicitDevice && !params.nullDevice;

    // The callback can't run before start(), so binding the stage now is safe; start()
    // synchronises with the device thread.
    const std::uint32_t rate = d.device.sampleRate;
    const auto capacity =
        static_cast<std::size_t>((std::uint64_t{rate} * params.bufferMs + 999) / 1000);
    if (!d.ring || d.ring->capacity() != capacity || d.ring->channels() != params.channels ||
        d.ringRate != rate) {
        d.ring = std::make_unique<AudioRing>(capacity, params.channels);
        d.ringRate = rate;
    }
    d.stage.bind(d.ring.get(), rate);
    d.sampleRate.store(rate, std::memory_order_release);
    d.channels.store(params.channels, std::memory_order_release);
    d.state.store(DeviceState::Stopped, std::memory_order_release);
    return true;
}

bool AudioOutput::start()
{
    Impl& d = *impl_;
    if (!d.deviceOpen) {
        d.error = "no audio device is open";
        return false;
    }
    if (d.state.load(std::memory_order_acquire) == DeviceState::Lost) {
        d.error = "the audio device was lost; open it again";
        return false;
    }
    d.stopRequested.store(false, std::memory_order_release);
    const ma_result result = ma_device_start(&d.device);
    if (result != MA_SUCCESS) {
        d.stopRequested.store(true, std::memory_order_release);
        d.error = describe("starting the audio device failed", result);
        return false;
    }
    // Not over Lost, if the device died right away.
    DeviceState expected = DeviceState::Stopped;
    d.state.compare_exchange_strong(expected, DeviceState::Running, std::memory_order_acq_rel);
    return true;
}

void AudioOutput::stop()
{
    Impl& d = *impl_;
    if (!d.deviceOpen) {
        return;
    }
    d.stopRequested.store(true, std::memory_order_release);
    ma_device_stop(&d.device);
    DeviceState expected = DeviceState::Running;
    d.state.compare_exchange_strong(expected, DeviceState::Stopped, std::memory_order_acq_rel);
}

void AudioOutput::close()
{
    Impl& d = *impl_;
    if (!d.deviceOpen) {
        return;
    }
    d.stopRequested.store(true, std::memory_order_release);
    ma_device_uninit(&d.device);
    d.deviceOpen = false;
    d.state.store(DeviceState::Closed, std::memory_order_release);
}

bool AudioOutput::isOpen() const
{
    return impl_->deviceOpen;
}

const std::string& AudioOutput::lastError() const
{
    return impl_->error;
}

AudioOutput::ActiveDevice AudioOutput::activeDevice() const
{
    ActiveDevice active;
    Impl& d = *impl_;
    if (!d.deviceOpen) {
        return active;
    }
    char name[MA_MAX_DEVICE_NAME_LENGTH + 1] = {};
    if (ma_device_get_name(&d.device, ma_device_type_playback, name, sizeof(name), nullptr) ==
        MA_SUCCESS) {
        active.name = name;
    }
    const ma_backend backend = d.device.pContext->backend;
    active.backend = ma_get_backend_name(backend);
    active.null = backend == ma_backend_null;
    active.followsDefault = d.followsDefault;
    // miniaudio updates these when it reroutes, on its own thread; a read right after a
    // Rerouted event may still see the old device's values.
    const ma_uint32 deviceRate = d.device.playback.internalSampleRate;
    active.deviceSampleRate = deviceRate;
    active.deviceChannels = d.device.playback.internalChannels;
    // The null device has no buffer behind its callback: it takes a period and waits
    // until the clock has caught up with it.
    const std::uint64_t deviceFrames =
        std::uint64_t{d.device.playback.internalPeriodSizeInFrames} *
        (active.null ? 1 : std::max<ma_uint32>(d.device.playback.internalPeriods, 1));
    if (deviceRate != 0) {
        active.latencyFrames = static_cast<std::uint32_t>(deviceFrames * sampleRate() / deviceRate);
    }
    return active;
}

AudioRing& AudioOutput::ring()
{
    assert(impl_->ring && "AudioOutput::ring() before a successful open()");
    return *impl_->ring;
}

std::uint32_t AudioOutput::sampleRate() const
{
    return impl_->sampleRate.load(std::memory_order_acquire);
}

std::uint32_t AudioOutput::channels() const
{
    return impl_->channels.load(std::memory_order_acquire);
}

void AudioOutput::setVolume(float linear)
{
    impl_->stage.setVolume(linear);
}

void AudioOutput::setMuted(bool muted)
{
    impl_->stage.setMuted(muted);
}

void AudioOutput::setPaused(bool paused)
{
    impl_->stage.setPaused(paused);
}

float AudioOutput::volume() const
{
    return impl_->stage.volume();
}

bool AudioOutput::muted() const
{
    return impl_->stage.muted();
}

bool AudioOutput::paused() const
{
    return impl_->stage.paused();
}

void AudioOutput::setLocalOutput(bool on)
{
    impl_->stage.setLocalOutput(on);
}

bool AudioOutput::localOutput() const
{
    return impl_->stage.localOutput();
}

std::uint32_t AudioOutput::hold()
{
    return impl_->stage.hold();
}

void AudioOutput::releaseHold(std::uint32_t token)
{
    impl_->stage.releaseHold(token);
}

bool AudioOutput::held() const
{
    return impl_->stage.held();
}

AudioOutput::Stats AudioOutput::stats() const
{
    const OutputStage& stage = impl_->stage;
    return {stage.framesPlayed(), stage.underrunFrames(), stage.underrunEvents(),
            impl_->state.load(std::memory_order_acquire)};
}

std::vector<AudioOutput::Event> AudioOutput::pollEvents()
{
    Impl& d = *impl_;
    // The synchronous backends (WASAPI, ALSA, PulseAudio) leave their device loop on an
    // error and may report nothing: the device is simply stopped.
    if (d.deviceOpen && !d.stopRequested.load(std::memory_order_acquire) &&
        d.state.load(std::memory_order_acquire) == DeviceState::Running &&
        ma_device_get_state(&d.device) == ma_device_state_stopped) {
        d.markLost(false);
    }

    std::vector<Event> events;
    const std::uint32_t pending = d.pendingEvents.exchange(0, std::memory_order_acq_rel);
    for (const Event event : {Event::DeviceNotFound, Event::Rerouted, Event::DeviceLost, Event::CallbackThread}) {
        if (pending & (1u << static_cast<unsigned>(event))) {
            events.push_back(event);
        }
    }
    return events;
}

std::string AudioOutput::callbackThreadPriority() const
{
    if (!impl_->callbackScheduled.load(std::memory_order_acquire)) {
        return "not known yet";
    }
    char text[32];
    platform::describe(impl_->callbackSchedule, text, sizeof(text));
    return text;
}

void AudioOutput::setWakeCallback(std::function<void()> wake)
{
    // The notification threads read it without a lock; opening the device publishes it.
    assert(!impl_->deviceOpen && "set the wake callback while no device is open");
    impl_->wake = std::move(wake);
}

} // namespace flipsid
