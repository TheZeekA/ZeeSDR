// SPDX-License-Identifier: GPL-3.0-or-later
// Test support: an FFT ring with the fft_ring.h layout, written by hand so tests can also produce torn writes,
// lapped readers and renumbered (reallocated) rings without the engine.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>

#include <malloc.h>

#include <zeesdr/fft/fft_ring.h>

namespace zsr_test {

class FakeRing {
public:
    explicit FakeRing(uint32_t maxBins, uint32_t slotCount = 32, int64_t firstSeq = 0) : next_(firstSeq) {
        stride_ = (64u + maxBins * 4u + 63u) / 64u * 64u;
        size_t total = ZSE_FFT_SLOTS_OFFSET + static_cast<size_t>(stride_) * slotCount;
        mem_ = static_cast<unsigned char*>(_aligned_malloc(total, 64));
        std::memset(mem_, 0, total);
        auto* h = reinterpret_cast<zse_fft_ring*>(mem_);
        h->magic = ZSE_FFT_MAGIC;
        h->version = ZSE_FFT_VERSION;
        h->slot_count = slotCount;
        h->max_bins = maxBins;
        h->write_seq = -1;
        h->generation = 1;
        h->slot_stride_bytes = stride_;
    }
    ~FakeRing() { _aligned_free(mem_); }
    FakeRing(const FakeRing&) = delete;
    FakeRing& operator=(const FakeRing&) = delete;

    zse_fft_ring* header() { return reinterpret_cast<zse_fft_ring*>(mem_); }
    zse_fft_slot_header* slot(int64_t seq) { return const_cast<zse_fft_slot_header*>(zse_fft_slot(header(), seq)); }

    // Writer protocol of fft_ring.h; numbers frames from firstSeq. Returns the frame number.
    int64_t write(std::span<const float> data, double centerHz, double spanHz, int64_t tsNs) {
        int64_t n = beginTornWrite(data, centerHz, spanHz, tsNs);
        finishTornWrite(n);
        return n;
    }
    // Writes frame n completely but leaves seq odd (2n+1) and write_seq untouched.
    int64_t beginTornWrite(std::span<const float> data, double centerHz, double spanHz, int64_t tsNs) {
        int64_t n = next_++;
        auto* s = slot(n);
        s->seq = 2 * n + 1;
        s->bins = static_cast<uint32_t>(data.size());
        s->center_hz = centerHz;
        s->sample_rate = spanHz;
        s->timestamp_ns = tsNs;
        std::memcpy(const_cast<float*>(zse_fft_slot_data(s)), data.data(), data.size() * sizeof(float));
        return n;
    }
    void finishTornWrite(int64_t n) {
        slot(n)->seq = 2 * n + 2;
        header()->write_seq = n;
    }
    void bumpGeneration() { header()->generation = header()->generation + 1; }

private:
    uint32_t stride_ = 0;
    int64_t next_;
    unsigned char* mem_ = nullptr;
};

}  // namespace zsr_test
