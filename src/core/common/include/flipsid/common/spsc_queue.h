// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#pragma once

#include <flipsid/common/cache_line.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

namespace flipsid {

FLIPSID_BEGIN_CACHE_ALIGNED

// A bounded, wait-free queue for exactly one producer thread and one consumer thread: for
// example commands from the UI to the player, or sessions handed to the render thread and
// back. Move-only types such as std::unique_ptr are fine.
//
// The constructor allocates all storage; tryPush() and tryPop() never allocate, lock or
// block, so either side may be a real-time thread. T's constructors, assignment and
// destructor still run on the calling thread, though: from a real-time thread, move only
// cheap types through, and pop into a target that owns nothing (popping into a
// std::unique_ptr that still holds an object would free it right there).
//
// Memory ordering: head_ and tail_ are free-running counters and a slot is counter & mask,
// so "full" is head - tail == Capacity and every slot is usable. The producer constructs
// the element and then publishes it with a release store of head_, so the consumer's
// acquire load of head_ sees the finished element. In the other direction the consumer
// destroys the element before its release store of tail_, so after its acquire load of
// tail_ the producer knows the slot is free. Each side caches the other's counter and
// only reloads it (a miss on the other side's cache line) when the cached value says the
// queue is full or empty.
template <typename T, std::size_t Capacity>
class SpscQueue {
    static_assert(Capacity >= 2 && std::has_single_bit(Capacity),
                  "SpscQueue capacity must be a power of two");
    static_assert(std::is_nothrow_destructible_v<T>);

public:
    SpscQueue() : slots_(new Slot[Capacity]) {}

    ~SpscQueue()
    {
        // Both sides have stopped by now.
        const std::size_t head = head_.load(std::memory_order_acquire);
        for (std::size_t i = tail_.load(std::memory_order_relaxed); i != head; ++i) {
            slots_[i & mask].get()->~T();
        }
    }

    SpscQueue(const SpscQueue&) = delete;
    SpscQueue& operator=(const SpscQueue&) = delete;

    static constexpr std::size_t capacity() noexcept { return Capacity; }

    // Producer. Returns false, leaving value untouched, when the queue is full.
    bool tryPush(T&& value) noexcept(std::is_nothrow_move_constructible_v<T>)
    {
        return tryEmplace(std::move(value));
    }

    bool tryPush(const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>)
    {
        return tryEmplace(value);
    }

    template <typename... Args>
    bool tryEmplace(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args&&...>)
    {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        if (head - cachedTail_ == Capacity) {
            cachedTail_ = tail_.load(std::memory_order_acquire);
            if (head - cachedTail_ == Capacity) {
                return false;
            }
        }
        ::new (static_cast<void*>(slots_[head & mask].storage)) T(std::forward<Args>(args)...);
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

    // Consumer. Returns false, leaving out untouched, when the queue is empty.
    bool tryPop(T& out) noexcept(std::is_nothrow_move_assignable_v<T>)
    {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail == cachedHead_) {
            cachedHead_ = head_.load(std::memory_order_acquire);
            if (tail == cachedHead_) {
                return false;
            }
        }
        T* element = slots_[tail & mask].get();
        out = std::move(*element);
        element->~T();
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

    // Any thread. Only a snapshot while the other side keeps going.
    std::size_t sizeApprox() const noexcept
    {
        // tail first: it never passes head, so the difference can't wrap below zero.
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        const std::size_t head = head_.load(std::memory_order_acquire);
        return std::min(head - tail, Capacity);
    }

    bool emptyApprox() const noexcept { return sizeApprox() == 0; }

private:
    struct Slot {
        alignas(T) std::byte storage[sizeof(T)];

        T* get() noexcept { return std::launder(reinterpret_cast<T*>(storage)); }
    };

    static constexpr std::size_t mask = Capacity - 1;

    // Written by the producer.
    alignas(cacheLineSize) std::atomic<std::size_t> head_{0};
    std::size_t cachedTail_ = 0;

    // Written by the consumer.
    alignas(cacheLineSize) std::atomic<std::size_t> tail_{0};
    std::size_t cachedHead_ = 0;

    // Read-only after construction (the elements themselves are handed over via head_/tail_).
    alignas(cacheLineSize) const std::unique_ptr<Slot[]> slots_;
};

FLIPSID_END_CACHE_ALIGNED

} // namespace flipsid
