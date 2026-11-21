// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4b Task 1: LRPT frame synchronisation on soft symbols, in front of the Viterbi decoder (plan ruling Q4.2).
//
// A Meteor-M LRPT stream is a QPSK stream of 1 024-byte CADUs (4-byte marker 0x1ACFFC1D + 1 020 bytes), convolutionally
// coded at rate 1/2, so one CADU is 8 192 symbols. The carrier loop leaves a 90 degree phase ambiguity and the
// receiver may deliver I and Q swapped: 4 rotations x swap = 8 hypotheses. The search correlates the soft stream
// with the convolutionally encoded marker under all 8 hypotheses (only the 26 symbols that do not depend on the
// bits before the marker are used), picks the hypothesis and the symbol position, and locks after 3 markers one frame
// apart. While locked each frame is derotated, Viterbi decoded, derandomised and Reed-Solomon corrected. After 8
// frames in a row that show neither the marker nor a valid Reed-Solomon result, the decoder drops the lock.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>
#include "viterbi.h"

namespace lrpt {

constexpr uint32_t kMarker = 0x1ACFFC1Du;
constexpr size_t kFrameSyms = 8192;      // symbols per CADU (1 024 bytes, rate 1/2, 2 bits per symbol)
constexpr size_t kFrameBytes = 1024;
constexpr int kLockMarkers = 3;
constexpr int kDropMisses = 8;
constexpr int kHypotheses = 8;

// Hypothesis h (0-7): swap the pair first when h >= 4, then rotate by (h & 3) * 90 degrees. Applies to one soft pair.
void applyHypothesis(int h, int8_t a, int8_t b, int8_t& oa, int8_t& ob);

class LinkDecoder {
public:
    struct Frame {
        uint8_t vcdu[1020];  // derandomised, error corrected (the 892 data bytes followed by the 128 parity bytes)
        int corrected = 0;   // symbols the Reed-Solomon decoder repaired
        int hypothesis = 0;
    };
    struct Stats {
        uint64_t framesGood = 0;      // Reed-Solomon accepted (including repaired)
        uint64_t framesRepaired = 0;  // good frames that needed corrections
        uint64_t framesBad = 0;       // locked, but Reed-Solomon gave up: dropped
        uint64_t markerMisses = 0;    // locked frames whose marker did not match
        uint64_t locks = 0;
        uint64_t losses = 0;
    };
    using FrameFn = std::function<void(const Frame&)>;

    explicit LinkDecoder(FrameFn onFrame);
    // Appends soft values (G1/G2 pairs); a trailing odd value is kept for the next call. The callback runs from this
    // call, on the caller's thread.
    void push(const int8_t* soft, size_t n);
    bool locked() const { return locked_; }
    int hypothesis() const { return hyp_; }
    const Stats& stats() const { return stats_; }
    void reset();

private:
    void search();
    void decodeFrames();
    int score(const int8_t* p, int h, int& energy) const;  // marker correlation at a symbol; 100 * sum / energy
    void compact();

    FrameFn onFrame_;
    std::vector<int8_t> buf_;
    size_t pos_ = 0;  // index (in values, always even) of the next symbol to look at
    bool locked_ = false;
    int hyp_ = 0;
    int misses_ = 0;
    Stats stats_;
    Viterbi27 viterbi_;
    std::vector<int8_t> tmp_;
    std::vector<uint8_t> bits_;
};

}  // namespace lrpt
