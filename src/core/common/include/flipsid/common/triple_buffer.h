// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#pragma once

#include <flipsid/common/cache_line.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <utility>

namespace flipsid {

FLIPSID_BEGIN_CACHE_ALIGNED

// Hands the latest snapshot of some state from one writer thread to one reader thread,
// e.g. the player's state to the UI. Both sides are wait-free and never block each other:
// the writer can publish as often as it likes, and the reader always gets the newest
// complete snapshot, skipping any it missed.
//
// Three slots: the writer owns one, the reader owns one, and the third ("middle") is
// swapped atomically between them together with a "fresh" bit. publish() swaps the
// writer's slot into the middle with the bit set; update() swaps the middle slot out to the
// reader if the bit is set. Both swaps are acq_rel, because each one hands a slot to the
// other side: release makes our writes to (or reads of) the slot complete before the
// other side's acquire lets it touch the slot.
//
// Copying T is up to the caller: assigning a T that owns memory (std::string, vectors)
// allocates, so a real-time writer should only publish plain data.
template <typename T>
class TripleBuffer {
public:
    TripleBuffer() = default;
    explicit TripleBuffer(const T& initial) : slots_{Slot{initial}, Slot{initial}, Slot{initial}} {}

    TripleBuffer(const TripleBuffer&) = delete;
    TripleBuffer& operator=(const TripleBuffer&) = delete;

    // Writer. The slot to fill before publish(). After a publish() it holds an older
    // snapshot (whatever the reader handed back), so write a complete snapshot every time
    // instead of updating fields in place.
    T& writeBuffer() noexcept { return slots_[back_].value; }

    void publish() noexcept
    {
        const auto fresh = static_cast<std::uint8_t>(back_ | freshBit);
        const std::uint8_t middle = middle_.exchange(fresh, std::memory_order_acq_rel);
        back_ = static_cast<std::uint8_t>(middle & indexMask);
    }

    template <typename U>
    void publish(U&& value)
    {
        writeBuffer() = std::forward<U>(value);
        publish();
    }

    // Reader. Takes the newest published snapshot, if there is one since the last call, and
    // returns whether there was.
    bool update() noexcept
    {
        // Only the reader clears the bit, so a set bit stays set until the exchange below.
        if ((middle_.load(std::memory_order_relaxed) & freshBit) == 0) {
            return false;
        }
        const std::uint8_t middle = middle_.exchange(front_, std::memory_order_acq_rel);
        front_ = static_cast<std::uint8_t>(middle & indexMask);
        return true;
    }

    // Reader. The snapshot taken by the last update() (or the initial value).
    const T& read() const noexcept { return slots_[front_].value; }

private:
    static constexpr std::uint8_t indexMask = 0x3;
    static constexpr std::uint8_t freshBit = 0x4;

    struct alignas(cacheLineSize) Slot {
        T value{};
    };

    std::array<Slot, 3> slots_{};
    alignas(cacheLineSize) std::atomic<std::uint8_t> middle_{1};
    alignas(cacheLineSize) std::uint8_t back_ = 0;  // writer only
    alignas(cacheLineSize) std::uint8_t front_ = 2; // reader only
};

FLIPSID_END_CACHE_ALIGNED

} // namespace flipsid
