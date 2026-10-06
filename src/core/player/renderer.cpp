// SPDX-License-Identifier: GPL-2.0-or-later
#include "renderer.h"

#include <flipsid/log/log.h>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <numbers>
#include <utility>

#if defined(__APPLE__)
#include <pthread.h>
#include <sys/qos.h>
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace flipsid::player_detail {
namespace {

constexpr std::size_t maxChannels = 8;
// While nothing is consumed (held, device stopped or rerouting) the ring stays full: back
// off up to this. A user pause blocks until play() instead (sleep()). Anything that needs a
// faster response (play, a message, parking) notifies the thread.
constexpr std::chrono::microseconds maxBackoff{250'000};
constexpr std::chrono::microseconds minSleep{1'000};
constexpr std::chrono::microseconds maxActiveSleep{10'000};
constexpr auto statusInterval = std::chrono::milliseconds(250);
// A transition's hold lifts once the device has applied its flush and at least this much
// new audio is buffered (or the device's own buffering, if that's more): lifting it with
// less made the next device period run dry right where the new audio fades in.
constexpr double releaseMs = 25.0;
// Every song end fades out over at least this long, the output stage's own ramp: stopping
// mid-waveform would click.
constexpr double endRampMs = 5.0;

// The ring holds 150 ms, which is plenty while the machine is idle, but a busy one (a UI
// frame, a library scan, a compile) can keep a normal-priority thread off the CPU longer
// than that. The device callback runs at real-time priority; this thread gets the next
// best that needs no privileges. On Linux raising it needs CAP_SYS_NICE or an rtprio limit,
// so it stays at the default there.
void raiseThreadPriority()
{
#if defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#elif defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#endif
}

// Modular "newer of two hold tokens".
std::uint32_t newestHold(std::optional<std::uint32_t> a, std::uint32_t b)
{
    return a && static_cast<std::int32_t>(*a - b) > 0 ? *a : b;
}

} // namespace

Renderer::Renderer(Shared& shared) : s_(shared), scratch_(scratchFrames * maxChannels, 0.0f) {}

Renderer::~Renderer() = default;

void Renderer::run()
{
    log::RealtimeThreadScope realtime;
    raiseThreadPriority();
    applyAttachment();
    bool active = true;
    while (!s_.quit.load(std::memory_order_acquire)) {
        if (s_.parkRequest.load(std::memory_order_acquire)) {
            park();
            active = true;
            continue;
        }
        drainBacklog();
        const bool messages = processMessages();
        if (flushPending_ && ring_ != nullptr && current_) {
            performFlush();
        }
        const std::size_t written = ring_ != nullptr && current_ ? renderAvailable() : 0;
        // Without a session (lent to a seek) there's no new audio to wait for.
        if (holdToRelease_ && (!current_ || readyToRelease())) {
            releaseHoldNow();
        }
        if (endReached_ && current_ && ring_ != nullptr && ring_->atEndOfStream()) {
            // The device has played the subtune to its end: the worker moves on.
            retire(Retired::Reason::Ended, current_, std::nullopt, 0, endReason_);
            endReached_ = false;
            status_.hasSession = false;
            statusDirty_ = true;
        }
        publishPosition();
        if (statusDirty_ || Clock::now() - lastPublish_ >= statusInterval) {
            publishStatus();
        }
        if (written == 0) {
            sleep(active || messages);
            active = false;
        } else {
            active = true;
        }
    }
}

void Renderer::applyAttachment()
{
    const Attachment attachment = pending_;
    const bool formatChanged = attachment.format.generation != format_.generation;
    ring_ = attachment.ring;
    format_ = attachment.format;
    const double rate = std::max<std::uint32_t>(format_.sampleRate, 1);
    // A chunk's worth (5 ms): writing less than that at a time only costs wake-ups.
    minWriteFrames_ = std::max<std::size_t>(1, static_cast<std::size_t>(rate / 200.0));
    crossfadeFrames_ =
        std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(rate * crossfadeMs / 1000.0)));
    releaseFrames_ = std::max<std::size_t>(static_cast<std::size_t>(rate * releaseMs / 1000.0),
                                           attachment.latencyFrames);
    if (ring_ != nullptr) {
        releaseFrames_ = std::min(releaseFrames_, ring_->capacity());
    }
    lastReadPosition_ = ring_ != nullptr ? ring_->readPosition() : 0;
    if (formatChanged) {
        status_.map.clear();
        status_.generation = format_.generation;
        statusDirty_ = true;
    }
}

void Renderer::park()
{
    // Where the listener is now, in case the ring is replaced and the worker has to
    // recreate the session there.
    std::uint64_t resumeFrame = current_ ? current_->nextFrame() : 0;
    if (ring_ != nullptr && current_ && !flushPending_) {
        const auto position = status_.map.locate(ring_->readPosition());
        if (position && position->segment->session.lineage == current_->info().lineage) {
            resumeFrame = position->sessionFrame;
        }
    }

    s_.parked.store(true, std::memory_order_release);
    while (s_.parkRequest.load(std::memory_order_acquire) &&
           !s_.quit.load(std::memory_order_acquire)) {
        s_.renderWake.waitFor(std::chrono::milliseconds(50));
    }
    const std::uint32_t oldGeneration = format_.generation;
    const std::optional<std::uint32_t> attachHold = pending_.hold;
    applyAttachment();

    if (format_.generation != oldGeneration) {
        // The sessions render at the old rate or channel count, and whatever they had in
        // the old ring is gone: the worker recreates the current one where it was heard,
        // and its Replace releases the hold that keeps the new device quiet until then.
        std::optional<std::uint32_t> hold = holdToRelease_;
        if (attachHold) {
            hold = newestHold(hold, *attachHold);
        }
        holdToRelease_.reset();
        if (current_) {
            retire(Retired::Reason::Stale, current_, hold, resumeFrame);
        } else if (hold) {
            s_.output.releaseHold(*hold);
        }
        if (next_) {
            retire(Retired::Reason::Superseded, next_);
        }
        crossfading_ = false;
        flushPending_ = false;
        clearEnd();
        status_.hasSession = false;
        statusDirty_ = true;
    } else if (attachHold) {
        requestRelease(*attachHold);
    }
    // Only now: the UI wakes the worker once unpark() returns, and the stale session must
    // be in the retired queue by then.
    s_.parked.store(false, std::memory_order_release);
}

bool Renderer::processMessages()
{
    bool any = false;
    // Keep room to retire whatever a message displaces (up to two sessions), plus a
    // crossfade's end and a failure, before taking the next one.
    while (backlogCount_ + 4 <= backlogCapacity) {
        RenderMessage message;
        if (!s_.toRender.tryPop(message)) {
            break;
        }
        any = true;
        switch (message.kind) {
        case RenderMessage::Kind::Replace:
            applyReplace(message);
            break;
        case RenderMessage::Kind::Continue:
            applyContinue(message);
            break;
        case RenderMessage::Kind::ReleaseHold:
            if (message.hold) {
                requestRelease(*message.hold);
            }
            break;
        case RenderMessage::Kind::Lend:
            lend();
            break;
        case RenderMessage::Kind::SetEnd:
            if (current_ && (current_->info().tuneId != message.end.tuneId ||
                             current_->info().subtune != message.end.subtune)) {
                break; // for the subtune whose Replace is on its way, which brings it
            }
            applyEnd(message.end);
            if (endReached_ && current_ && current_->nextFrame() < endFrame_ && !silenceReached()) {
                // Later than it was (a longer length, play forever): the stream goes on.
                clearEnd();
            }
            break;
        }
        assert(!message.session); // never destroyed here
    }
    return any;
}

void Renderer::applyReplace(RenderMessage& message)
{
    if (message.session->info().generation != format_.generation) {
        const std::uint64_t resume = message.session->nextFrame();
        retire(Retired::Reason::Stale, message.session, message.hold, resume);
        return;
    }
    if (next_) {
        retire(Retired::Reason::Superseded, next_);
    }
    if (current_) {
        retire(Retired::Reason::Finished, current_);
    }
    crossfading_ = false;
    current_ = std::move(message.session);
    flushPending_ = true;
    clearEnd();
    silence_.reset(current_->info().sampleRate);
    applyEnd(message.end);
    if (message.hold) {
        holdToRelease_ = newestHold(holdToRelease_, *message.hold);
    }
    status_.hasSession = true;
    status_.failed = false;
    statusDirty_ = true;
}

void Renderer::applyContinue(RenderMessage& message)
{
    Session& session = *message.session;
    // Not while paused: nothing would play up to the frame it waits for until play(), so
    // the worker switches at the paused position instead (Worker::switchEngine()). A
    // switch taken before a pause just completes after it.
    const bool fits = current_ && !crossfading_ && !flushPending_ && !endReached_ &&
                      !s_.output.paused() &&
                      session.info().generation == format_.generation &&
                      session.info().lineage == current_->info().lineage &&
                      session.nextFrame() >= current_->nextFrame();
    if (!fits) {
        retire(Retired::Reason::Rejected, message.session);
        return;
    }
    if (next_) {
        retire(Retired::Reason::Superseded, next_);
    }
    next_ = std::move(message.session);
    s_.acceptedSerial.store(next_->info().serial, std::memory_order_release);
}

void Renderer::lend()
{
    // An engine switch that's waiting for its frame or crossfading has the settings the
    // worker counts as playing; the session it replaces has done its part.
    std::unique_ptr<Session> session;
    if (next_) {
        session = std::move(next_);
        retire(Retired::Reason::Finished, current_);
    } else {
        session = std::move(current_);
    }
    crossfading_ = false;
    // A Replace not flushed yet: the seek's own Replace flushes instead.
    flushPending_ = false;
    clearEnd();
    // Always answered, with or without a session: the worker waits for it.
    Retired retired;
    retired.reason = Retired::Reason::Lent;
    retired.session = std::move(session);
    if (backlogCount_ > 0 || !s_.retired.tryPush(std::move(retired))) {
        assert(backlogCount_ < backlogCapacity);
        backlog_[backlogCount_++] = std::move(retired);
    }
    status_.hasSession = false;
    statusDirty_ = true;
}

void Renderer::requestRelease(std::uint32_t hold)
{
    // A transition in flight releases when its audio is written; this one waits for that too.
    if (flushPending_ || holdToRelease_) {
        holdToRelease_ = newestHold(holdToRelease_, hold);
    } else {
        s_.output.releaseHold(hold);
    }
}

bool Renderer::readyToRelease() const
{
    // The device applies the flush on its next callback, once it has faded out what it
    // was playing (OutputStage); until then the dropped frames still take up the ring.
    // Counted as written rather than as buffered: a held device doesn't consume, so it's
    // the same there, and a consumer that ignores holds (the tests' ring readers) can't
    // keep the hold from ever lifting.
    return ring_ != nullptr && !flushPending_ && !ring_->flushPending() &&
           framesSinceFlush_ >= releaseFrames_;
}

void Renderer::releaseHoldNow()
{
    if (holdToRelease_) {
        s_.output.releaseHold(*holdToRelease_);
        holdToRelease_.reset();
    }
}

void Renderer::performFlush()
{
    // Publish the segment before flushing: once the device has applied the flush, the UI
    // may see the new read position, and must then find the segment that goes with it.
    status_.map.add({ring_->writePosition(), current_->nextFrame(), true, current_->info()});
    publishStatus();
    ring_->requestFlush();
    flushPending_ = false;
    framesSinceFlush_ = 0;
}

std::size_t Renderer::renderAvailable()
{
    const std::size_t writable = ring_->framesWritable();
    if (writable == 0 || (writable < minWriteFrames_ && !holdToRelease_)) {
        return 0;
    }
    const auto start = Clock::now();
    std::size_t written = 0;
    while (written < writable) {
        const std::size_t n = step(writable - written);
        if (n == 0) {
            break;
        }
        written += n;
    }
    if (written > 0) {
        // Render time over audio time, smoothed over about a second of audio.
        const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
        const double audio = static_cast<double>(written) / format_.sampleRate;
        const double weight = std::min(1.0, audio);
        load_ += (seconds / audio - load_) * weight;
    }
    return written;
}

std::size_t Renderer::step(std::size_t budget)
{
    while (current_ && !endReached_) {
        if (next_ && !crossfading_ && current_->nextFrame() == next_->nextFrame()) {
            beginCrossfade();
        }
        const std::uint64_t position = current_->nextFrame();
        if (position >= endFrame_) {
            reachEnd(SongEndReason::Length);
            return 0;
        }
        budget = static_cast<std::size_t>(std::min<std::uint64_t>(budget, endFrame_ - position));

        if (crossfading_) {
            Session& from = *current_;
            Session& to = *next_;
            if (from.stagedFrames() == 0 && !from.refill()) {
                // The old session stopped mid-fade: cut straight over.
                retire(Retired::Reason::Failed, current_);
                current_ = std::move(next_);
                crossfading_ = false;
                continue;
            }
            if (to.stagedFrames() == 0 && !to.refill()) {
                // The new one failed: stay with the old one.
                retire(Retired::Reason::Failed, next_);
                crossfading_ = false;
                status_.map.add({ring_->writePosition(), from.nextFrame(), false, from.info()});
                statusDirty_ = true;
                continue;
            }
            const std::uint32_t channels = format_.channels;
            const std::size_t n = std::min({budget, from.stagedFrames(), to.stagedFrames(),
                                            crossfadeFrames_ - crossfadeDone_, scratchFrames});
            const float* a = from.stagedData();
            const float* b = to.stagedData();
            float* out = scratch_.data();
            for (std::size_t i = 0; i < n; ++i) {
                const double t = (static_cast<double>(crossfadeDone_ + i) + 0.5) /
                                 static_cast<double>(crossfadeFrames_);
                float gainFrom;
                float gainTo;
                if (equalPower_) {
                    gainFrom = static_cast<float>(std::cos(t * std::numbers::pi / 2));
                    gainTo = static_cast<float>(std::sin(t * std::numbers::pi / 2));
                } else {
                    gainFrom = static_cast<float>(1.0 - t);
                    gainTo = static_cast<float>(t);
                }
                for (std::uint32_t c = 0; c < channels; ++c) {
                    const std::size_t k = i * channels + c;
                    out[k] = a[k] * gainFrom + b[k] * gainTo;
                }
            }
            fadeOut(out, n, position);
            write(out, n);
            from.consume(n);
            to.consume(n);
            crossfadeDone_ += n;
            if (crossfadeDone_ == crossfadeFrames_) {
                endCrossfade();
            }
            if (silenceReached()) {
                reachEnd(SongEndReason::Silence);
            }
            return n;
        }

        Session& session = *current_;
        if (session.stagedFrames() == 0 && !session.refill()) {
            failCurrent();
            return 0;
        }
        std::size_t n = std::min(budget, session.stagedFrames());
        if (next_) {
            // Stop exactly where the next session starts; beginCrossfade() takes it from there.
            n = static_cast<std::size_t>(
                std::min<std::uint64_t>(n, next_->nextFrame() - session.nextFrame()));
        }
        if (inFadeOut(position, n)) {
            n = std::min(n, scratchFrames);
            const std::size_t samples = n * format_.channels;
            std::copy_n(session.stagedData(), samples, scratch_.data());
            fadeOut(scratch_.data(), n, position);
            write(scratch_.data(), n);
        } else {
            write(session.stagedData(), n);
        }
        session.consume(n);
        if (silenceReached()) {
            reachEnd(SongEndReason::Silence);
        }
        return n;
    }
    return 0;
}

void Renderer::applyEnd(const SongEnd& end)
{
    const std::uint64_t rate = current_ ? current_->info().sampleRate : format_.sampleRate;
    if (end.lengthMs == 0) {
        endFrame_ = std::numeric_limits<std::uint64_t>::max();
        fadeFrames_ = 0;
    } else {
        endFrame_ = end.lengthMs * rate / 1000;
        const double fadeMs = std::max<double>(end.fadeMs, endRampMs);
        fadeFrames_ = std::min(endFrame_, static_cast<std::uint64_t>(std::llround(rate * fadeMs / 1000.0)));
    }
    silenceFrames_ = std::uint64_t{end.silenceMs} * rate / 1000;
}

bool Renderer::inFadeOut(std::uint64_t position, std::size_t count) const
{
    return fadeFrames_ > 0 && position + count > endFrame_ - fadeFrames_;
}

void Renderer::fadeOut(float* frames, std::size_t count, std::uint64_t position) const
{
    if (!inFadeOut(position, count)) {
        return;
    }
    const std::uint32_t channels = format_.channels;
    for (std::size_t i = 0; i < count; ++i) {
        const float gain = fadeOutGain(endFrame_ - (position + i), fadeFrames_);
        for (std::uint32_t c = 0; c < channels; ++c) {
            frames[i * channels + c] *= gain;
        }
    }
}

bool Renderer::silenceReached() const
{
    return silenceFrames_ > 0 && silence_.silentFrames() >= silenceFrames_;
}

void Renderer::reachEnd(SongEndReason reason)
{
    endReached_ = true;
    endReason_ = reason;
    if (next_) {
        retire(Retired::Reason::Superseded, next_);
    }
    crossfading_ = false;
    // What's in the ring still plays; the silence after it is intended, not an underrun.
    ring_->markEndOfStream();
    // A transition that ends at once (a seek to the end) has no more audio to wait for.
    releaseHoldNow();
    s_.songEnding.store(true, std::memory_order_release);
    statusDirty_ = true;
}

void Renderer::clearEnd()
{
    endReached_ = false;
    s_.songEnding.store(false, std::memory_order_release);
}

void Renderer::beginCrossfade()
{
    crossfading_ = true;
    crossfadeDone_ = 0;
    // Which fade keeps the level depends on how alike the two outputs are, lined up in
    // emulated time as the worker does (Worker::align(); measured 2026-09 on Commando,
    // Wizball and Cybernoid II, 20 s each, in 10 ms windows, worst deviation from the
    // expected level over the middle of the fade). Another sampling method filters
    // differently and correlates at 0.35 to 0.66 on average: equal power (sin/cos) stays
    // within 2.8 to 3.6 dB where linear strays 3.5 to 5.9 dB. Another engine on the same
    // sampling correlates at 0.71: both fades within 2.6 to 2.8 dB. Other settings on the
    // same sampling path (chip, filter, curve, bias) correlate at 0.93: linear stays within
    // 1.6 dB, where equal power swells up to 2.9 dB.
    const EngineSettings& from = current_->info().settings;
    const EngineSettings& to = next_->info().settings;
    // A variant read, no allocation: fine on the render thread.
    equalPower_ = from.sound.engine() != to.sound.engine() ||
                  from.sound.sampling != to.sound.sampling ||
                  fastSampling(from.sound) != fastSampling(to.sound);
    // The positions agree at the swap, so the new segment continues the old one's timeline.
    status_.map.add({ring_->writePosition(), next_->nextFrame(), false, next_->info()});
    publishStatus();
}

void Renderer::endCrossfade()
{
    retire(Retired::Reason::Finished, current_);
    current_ = std::move(next_);
    crossfading_ = false;
    statusDirty_ = true;
}

void Renderer::failCurrent()
{
    clearEnd();
    retire(Retired::Reason::Failed, current_);
    if (next_) {
        retire(Retired::Reason::Superseded, next_);
    }
    crossfading_ = false;
    // What's in the ring still plays; after that the silence is intended, not an underrun.
    ring_->markEndOfStream();
    releaseHoldNow();
    status_.hasSession = false;
    status_.failed = true;
    statusDirty_ = true;
}

void Renderer::write(const float* frames, std::size_t count)
{
    [[maybe_unused]] const std::size_t written = ring_->write(frames, count);
    // Only this thread writes, so the space counted by framesWritable() is still there.
    assert(written == count);
    framesSinceFlush_ += count;
    if (silenceFrames_ > 0) {
        silence_.feed(frames, count, format_.channels);
    }
}

void Renderer::retire(Retired::Reason reason, std::unique_ptr<Session>& session,
                      std::optional<std::uint32_t> hold, std::uint64_t resumeFrame,
                      SongEndReason endReason)
{
    if (!session) {
        return;
    }
    Retired retired;
    retired.reason = reason;
    retired.session = std::move(session);
    retired.hold = hold;
    retired.resumeFrame = resumeFrame;
    retired.endReason = endReason;
    if (backlogCount_ == 0 && s_.retired.tryPush(std::move(retired))) {
        return;
    }
    assert(backlogCount_ < backlogCapacity);
    backlog_[backlogCount_++] = std::move(retired);
}

void Renderer::drainBacklog()
{
    std::size_t sent = 0;
    while (sent < backlogCount_ && s_.retired.tryPush(std::move(backlog_[sent]))) {
        ++sent;
    }
    if (sent == 0) {
        return;
    }
    for (std::size_t i = sent; i < backlogCount_; ++i) {
        backlog_[i - sent] = std::move(backlog_[i]);
    }
    backlogCount_ -= sent;
}

void Renderer::publishPosition()
{
    RenderPosition position;
    RenderPosition heard;
    if (current_ && !flushPending_) {
        const std::uint32_t lineage = current_->info().lineage;
        // An ending subtune takes no engine switch: nothing plays up to its frame.
        if (!endReached_) {
            position.lineage = lineage;
            position.frame = current_->nextFrame();
        }
        // Where the device has read up to, once it's into the current lineage.
        if (ring_ != nullptr && !ring_->flushPending()) {
            const auto read = status_.map.locate(ring_->readPosition());
            if (read && read->segment->session.lineage == lineage) {
                heard.lineage = lineage;
                heard.frame = read->sessionFrame;
            }
        }
    }
    s_.renderPosition.store(position.pack(), std::memory_order_release);
    s_.readPosition.store(heard.pack(), std::memory_order_release);
}

void Renderer::publishStatus()
{
    status_.load = static_cast<float>(load_);
    s_.renderStatus.publish(status_);
    statusDirty_ = false;
    lastPublish_ = Clock::now();
}

void Renderer::sleep(bool afterActivity)
{
    if (ring_ == nullptr || !current_) {
        if (backlogCount_ > 0) {
            // Sessions still to hand back once the worker makes room.
            s_.renderWake.waitFor(std::chrono::milliseconds(10));
        } else {
            // Nothing to render until a message, a park request or quit, which all notify.
            s_.renderWake.wait();
        }
        return;
    }
    const bool transition = holdToRelease_ || flushPending_;
    const std::size_t readPosition = ring_->readPosition();
    // Only once the device has stopped reading (the pause's fade-out is over) and this
    // pass has published where it stopped: an engine switch while paused starts there.
    if (s_.output.paused() && !transition && backlogCount_ == 0 &&
        readPosition == lastReadPosition_) {
        // A user pause: nothing is consumed until play() (or a command's message), and
        // both wake this thread, so sleep until then rather than wake a few times a
        // second for nothing (power, DESIGN §5.1). A transition in flight still polls: it
        // must release its hold once the device has applied the flush.
        s_.renderWake.wait();
        backoff_ = minSleep;
        return;
    }
    if (afterActivity || readPosition != lastReadPosition_) {
        // Being consumed: sleep until about a chunk's worth has been played.
        lastReadPosition_ = readPosition;
        const std::size_t writable = ring_->framesWritable();
        const std::size_t missing = minWriteFrames_ > writable ? minWriteFrames_ - writable : 0;
        const auto wait = std::chrono::microseconds(
            static_cast<std::int64_t>(1e6 * static_cast<double>(missing) / format_.sampleRate));
        backoff_ = std::clamp(wait, minSleep, maxActiveSleep);
    } else {
        // A hold waits for the device's next period, not for a long backoff.
        backoff_ = std::min(backoff_ * 2, transition ? maxActiveSleep : maxBackoff);
    }
    if (s_.renderWake.waitFor(backoff_)) {
        // Woken on purpose: play() after a pause or stop, a message. The device may start
        // reading the ring any moment now, so the backoff starts over; staying at a
        // quarter-second sleep would let the 150 ms ring run dry.
        backoff_ = minSleep;
    }
}

} // namespace flipsid::player_detail
