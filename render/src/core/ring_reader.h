// SPDX-License-Identifier: GPL-3.0-or-later
// Reader of the engine's seqlock FFT ring (fft_ring.h). Pure C++; sees only the C layout of the header.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct zse_fft_ring;

namespace zsr {

struct FrameView {
    const float* data;  // valid only inside the poll callback
    uint32_t bins;
    double centerHz, spanHz;
    int64_t timestampNs;
    int64_t seq;
};

// Single-threaded: attach/poll/generationChanged are called from the render thread.
class RingReader {
public:
    // nullptr detaches. Validates the header; always resets to "unstarted" (no drop is counted for renumbering).
    bool attach(const zse_fft_ring* ring, std::string& err);
    bool attached() const { return ring_ != nullptr; }
    // Delivers up to maxFrames (oldest first) frames written since the last poll (Phase 1b plan, R6).
    size_t poll(const std::function<void(const FrameView&)>& fn, size_t maxFrames = 32);
    bool generationChanged() const;
    uint64_t dropped() const { return dropped_; }

private:
    const zse_fft_ring* ring_ = nullptr;
    uint32_t generation_ = 0;
    // Header constants cached at attach: the (engine-owned) header is never trusted again after validation.
    uint32_t maxBins_ = 0, slotCount_ = 0, stride_ = 0;
    bool started_ = false;
    int64_t next_ = 0;
    uint64_t dropped_ = 0;
    std::vector<float> buf_;
};

}  // namespace zsr
