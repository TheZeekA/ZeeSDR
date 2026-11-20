// SPDX-License-Identifier: GPL-3.0-or-later
// zeesdr_net: a bounded byte ring between a DSP thread (the producer) and one sending thread (the consumer). Phase 3c,
// ruling I7: the DSP thread makes no system call and allocates nothing per packet.
//
// - The buffer is allocated once, in the constructor.
// - push() never blocks: when the ring is full the oldest bytes are dropped (whole units) and counted.
// - The lock is a spin lock held only for one memcpy: a push, or at most 16 KiB of a pop. The DSP thread normally just
//   spins for a few microseconds; only if the holder was preempted (about 2000 spins) does it yield the processor
//   (security review M3). No kernel wait object is involved, unlike a contended mutex.
// - `unit` (e.g. 4 for stereo int16 frames) keeps drops and pops on whole frames, so a TCP byte stream never goes out of
//   step. Pushes must be whole units.
// - One producer and one consumer at a time; clear() and the counters may be called from any thread.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <thread>
#include <vector>
#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>
#define ZEESDR_RING_PAUSE() _mm_pause()
#else
#define ZEESDR_RING_PAUSE() ((void)0)
#endif

namespace zeesdr::net {

class ByteRing {
public:
    explicit ByteRing(size_t capBytes, size_t unit = 1)
        : unit_(unit ? unit : 1), cap_(std::max<size_t>(capBytes / (unit ? unit : 1), 1) * (unit ? unit : 1)), buf_(cap_) {}
    ByteRing(const ByteRing&) = delete;
    ByteRing& operator=(const ByteRing&) = delete;

    size_t capacity() const { return cap_; }
    // A lower limit than the capacity (e.g. one second at the current sample rate), whole units, at least one unit.
    // Takes effect on the next push; 0 means the capacity.
    void setLimit(size_t bytes) { limit_.store(bytes, std::memory_order_relaxed); }
    size_t limit() const {
        const size_t l = limit_.load(std::memory_order_relaxed);
        if (l == 0 || l >= cap_) return cap_;
        return std::max(l - l % unit_, unit_);
    }
    size_t unit() const { return unit_; }

    // Never blocks for longer than a concurrent pop's memcpy; never allocates.
    void push(const uint8_t* data, size_t n) {
        n -= n % unit_;
        if (n == 0) return;
        const size_t lim = limit();
        Guard g(lock_);
        if (n >= lim) {
            // Only the newest lim bytes can be kept: everything queued and the start of this push go
            dropped_.fetch_add(count_ + (n - lim), std::memory_order_relaxed);
            data += n - lim;
            n = lim;
            head_ = 0;
            count_ = 0;
        }
        else if (count_ + n > lim) {
            size_t drop = count_ + n - lim;
            drop = (drop + unit_ - 1) / unit_ * unit_;
            head_ = (head_ + drop) % cap_;
            count_ -= drop;
            dropped_.fetch_add(drop, std::memory_order_relaxed);
        }
        const size_t tail = (head_ + count_) % cap_;
        const size_t first = std::min(n, cap_ - tail);
        std::memcpy(buf_.data() + tail, data, first);
        if (n > first) std::memcpy(buf_.data(), data + first, n - first);
        count_ += n;
        size_.store(count_, std::memory_order_relaxed);
    }

    // Copies out up to `max` bytes (rounded down to whole units); returns how many. Each lock hold copies at most
    // kPopPiece bytes (or one unit, if larger), so the producer never waits long behind a big pop.
    size_t pop(uint8_t* out, size_t max) {
        max -= max % unit_;
        const size_t piece = std::max(kPopPiece - kPopPiece % unit_, unit_);
        size_t total = 0;
        while (total < max) {
            Guard g(lock_);
            const size_t n = std::min({max - total, count_, piece});
            if (n == 0) break;
            const size_t first = std::min(n, cap_ - head_);
            std::memcpy(out + total, buf_.data() + head_, first);
            if (n > first) std::memcpy(out + total + first, buf_.data(), n - first);
            head_ = (head_ + n) % cap_;
            count_ -= n;
            size_.store(count_, std::memory_order_relaxed);
            total += n;
        }
        return total;
    }

    size_t size() const { return size_.load(std::memory_order_relaxed); }
    void clear() {
        Guard g(lock_);
        head_ = count_ = 0;
        size_.store(0, std::memory_order_relaxed);
    }
    uint64_t droppedBytes() const { return dropped_.load(std::memory_order_relaxed); }
    void resetCounters() { dropped_.store(0, std::memory_order_relaxed); }

private:
    struct Guard {
        std::atomic_flag& f;
        explicit Guard(std::atomic_flag& flag) : f(flag) {
            // Spins (the other side only copies at most kPopPiece bytes or one push); after about 2000 spins the
            // holder was preempted, so give the processor away instead of burning it (M3)
            int spins = 0;
            while (f.test_and_set(std::memory_order_acquire))
                while (f.test(std::memory_order_relaxed)) {
                    if (++spins < 2000) ZEESDR_RING_PAUSE();
                    else std::this_thread::yield();
                }
        }
        ~Guard() { f.clear(std::memory_order_release); }
    };

    static constexpr size_t kPopPiece = 16 * 1024;
    const size_t unit_, cap_;
    std::vector<uint8_t> buf_;
    size_t head_ = 0, count_ = 0;  // guarded by lock_
    std::atomic<size_t> size_{0};
    std::atomic<size_t> limit_{0};
    std::atomic<uint64_t> dropped_{0};
    std::atomic_flag lock_;  // clear (C++20 default-initialises atomic_flag to clear)
};

}  // namespace zeesdr::net
