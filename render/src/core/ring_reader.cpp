// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/ring_reader.h"

#include <algorithm>
#include <atomic>
#include <cstring>

#include <zeesdr/fft/fft_ring.h>

namespace zsr {

namespace {
constexpr uint32_t kMaxBinsLimit = 524288;

// Loads only: the ring is written by the engine, never by us. The const_cast just gives atomic_ref a mutable
// reference to the (const volatile) field.
int64_t loadAcquire(const volatile int64_t& v) {
    return std::atomic_ref<int64_t>(const_cast<int64_t&>(v)).load(std::memory_order_acquire);
}
int64_t loadRelaxed(const volatile int64_t& v) {
    return std::atomic_ref<int64_t>(const_cast<int64_t&>(v)).load(std::memory_order_relaxed);
}
uint32_t loadAcquire32(const volatile uint32_t& v) {
    return std::atomic_ref<uint32_t>(const_cast<uint32_t&>(v)).load(std::memory_order_acquire);
}
uint32_t loadRelaxed32(const uint32_t& v) {
    return std::atomic_ref<uint32_t>(const_cast<uint32_t&>(v)).load(std::memory_order_relaxed);
}
}  // namespace

bool RingReader::attach(const zse_fft_ring* ring, std::string& err) {
    started_ = false;
    next_ = 0;
    if (!ring) {
        ring_ = nullptr;
        generation_ = 0;
        buf_.clear();
        return true;
    }
    // Header fields other than write_seq/generation are constant for an allocation.
    if (ring->magic != ZSE_FFT_MAGIC) {
        err = "FFT ring: bad magic";
        return false;
    }
    if (ring->version != ZSE_FFT_VERSION) {
        err = "FFT ring: unsupported version";
        return false;
    }
    if (ring->slot_count == 0) {
        err = "FFT ring: slot_count is 0";
        return false;
    }
    if (ring->max_bins == 0 || ring->max_bins > kMaxBinsLimit) {
        err = "FFT ring: max_bins out of range";
        return false;
    }
    if (static_cast<uint64_t>(ring->slot_stride_bytes) <
        ZSE_FFT_SLOT_DATA_OFFSET + static_cast<uint64_t>(ring->max_bins) * 4u) {
        err = "FFT ring: slot stride too small";
        return false;
    }
    ring_ = ring;
    generation_ = loadAcquire32(ring->generation);
    buf_.assign(ring->max_bins, 0.0f);
    return true;
}

bool RingReader::generationChanged() const {
    return ring_ && loadAcquire32(ring_->generation) != generation_;
}

size_t RingReader::poll(const std::function<void(const FrameView&)>& fn, size_t maxFrames) {
    if (!ring_ || maxFrames == 0) return 0;
    const int64_t ws = loadAcquire(ring_->write_seq);
    if (ws < 0) return 0;  // nothing written in this allocation yet
    bool catchUp = false;
    if (!started_) {
        started_ = true;
        catchUp = true;
        next_ = std::max<int64_t>(ws - static_cast<int64_t>(ring_->slot_count) + 1, 0);
    }
    const int64_t limit = static_cast<int64_t>(std::min<uint64_t>(maxFrames, ring_->slot_count));
    if (ws - next_ + 1 > limit) {
        const int64_t jump = ws - limit + 1 - next_;
        next_ += jump;
        if (!catchUp) dropped_ += static_cast<uint64_t>(jump);
    }

    size_t delivered = 0;
    while (next_ <= ws && delivered < maxFrames) {
        const int64_t n = next_;
        const zse_fft_slot_header* slot = zse_fft_slot(ring_, n);
        const int64_t s1 = loadAcquire(slot->seq);
        if (s1 == 2 * n + 1) break;  // still being written: retry on the next poll, no drop
        bool ok = (s1 == 2 * n + 2);
        uint32_t bins = 0;
        double center = 0, span = 0;
        int64_t ts = 0;
        if (ok) {
            bins = loadRelaxed32(slot->bins);
            ok = bins != 0 && bins <= ring_->max_bins;
        }
        if (ok) {
            center = slot->center_hz;
            span = slot->sample_rate;
            ts = slot->timestamp_ns;
            std::memcpy(buf_.data(), zse_fft_slot_data(slot), static_cast<size_t>(bins) * sizeof(float));
            std::atomic_thread_fence(std::memory_order_acquire);
            ok = loadRelaxed(slot->seq) == s1;
        }
        ++next_;
        if (!ok) {
            // A slot never written in this allocation (seq 0), or any slot during the first catch-up, is not a drop.
            if (!catchUp && s1 != 0) ++dropped_;
            continue;
        }
        fn(FrameView{buf_.data(), bins, center, span, ts, n});
        ++delivered;
    }
    return delivered;
}

}  // namespace zsr
