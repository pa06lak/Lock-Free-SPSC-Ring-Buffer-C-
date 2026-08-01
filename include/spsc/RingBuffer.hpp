#pragma once

#include <array>
#include <atomic>
#include <cstddef>

namespace spsc {

// Bounded, wait-free single-producer/single-consumer queue.
//
// Exactly one thread may call push(); exactly one *other* thread may call
// pop(). Any other usage is undefined — see README for why that constraint is
// what removes the need for CAS.
//
// ---------------------------------------------------------------------------
// STATUS: the four method bodies below are unimplemented. Everything else in
// this repo (tests, benchmarks, build) is finished and waiting on them.
// Delete kImplemented once you have filled them in; the test suite reads it to
// avoid spinning forever against a queue that always reports empty.
// ---------------------------------------------------------------------------

template <typename T, std::size_t Capacity>
class RingBuffer {
    static_assert((Capacity & (Capacity - 1)) == 0 && Capacity >= 2,
                  "Capacity must be a power of two and >= 2");

    static constexpr std::size_t kMask = Capacity - 1;

    // NOTE: 64 is the textbook figure and the right one on x86. This machine
    // (Apple M4) reports `sysctl hw.cachelinesize` = 128. M3 asks you to
    // measure the padding effect — measure it at 64 *and* 128 here and put
    // both numbers in the README. libc++ does not implement
    // std::hardware_destructive_interference_size, so this is hardcoded.
    static constexpr std::size_t kCacheLine = 128;

public:
    // Flip to true once push/pop/empty/full are written.
    static constexpr bool kImplemented = false;

    static constexpr std::size_t capacity() { return Capacity; }

    // Usable slots. One is always left empty so that read == write means
    // "empty" unambiguously.
    static constexpr std::size_t usable() { return Capacity - 1; }

    // Producer only. Returns false if full; never overwrites.
    bool push(const T& item);

    // Consumer only. Returns false if empty; on success writes into `out`.
    bool pop(T& out);

    bool empty() const;
    bool full() const;

private:
    // --- YOUR TASK (M2) --------------------------------------------------
    // Each access below needs a memory order. Decide each one and write down
    // why before you look at the answers in the guide:
    //
    //   (a) producer loading its own writeIndex_
    //   (b) producer loading readIndex_        (the full-check)
    //   (c) producer storing writeIndex_       (after writing the slot)
    //   (d) consumer loading its own readIndex_
    //   (e) consumer loading writeIndex_       (the empty-check)
    //   (f) consumer storing readIndex_        (after reading the slot)
    //
    // Two of these are the synchronizes-with edges that make the queue
    // correct. You should be able to name which store pairs with which load
    // and state what that pairing guarantees.
    // ---------------------------------------------------------------------

    alignas(kCacheLine) std::atomic<std::size_t> writeIndex_{0};
    alignas(kCacheLine) std::atomic<std::size_t> readIndex_{0};

    // M4: non-atomic, single-thread-owned caches of the *other* side's index,
    // to keep the fast path off the cross-core bus. Each sits on the same
    // cache line as its owner's index, which is what you want — they are only
    // ever touched by that one thread.
    alignas(kCacheLine) std::size_t readIndexCache_{0};   // producer-owned
    alignas(kCacheLine) std::size_t writeIndexCache_{0};  // consumer-owned

    alignas(kCacheLine) std::array<T, Capacity> buffer_{};
};

// ===========================================================================
// Implementations. Replace each body; delete the [[maybe_unused]] markers.
// ===========================================================================

template <typename T, std::size_t Capacity>
bool RingBuffer<T, Capacity>::push([[maybe_unused]] const T& item) {
    // next = (writeIndex_ + 1) & kMask
    // full  -> return false
    // else  -> buffer_[writeIndex_] = item; publish next; return true
    return false;
}

template <typename T, std::size_t Capacity>
bool RingBuffer<T, Capacity>::pop([[maybe_unused]] T& out) {
    // empty -> return false
    // else  -> out = buffer_[readIndex_]; publish (readIndex_ + 1) & kMask
    return false;
}

template <typename T, std::size_t Capacity>
bool RingBuffer<T, Capacity>::empty() const {
    return true;
}

template <typename T, std::size_t Capacity>
bool RingBuffer<T, Capacity>::full() const {
    return false;
}

}  // namespace spsc
