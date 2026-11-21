// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR: the signal detector behind the Signal Finder (Phase 5a Task 1). Pure functions and small value classes on one
// FFT frame of dBFS bins (bin 0 lowest, bin n/2 at the centre frequency): a local noise floor, peak regions above it,
// a dB exponential average over frames, and a tracker that confirms, holds and drops signals. No engine, no threads;
// the module (engine/zeesdr_modules/signal_finder) owns the thread. Parameters are pinned in the Phase 5a plan (P15).
#pragma once
#include <zeesdr/api.h>
#include <zeesdr/detect/noise.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace zeesdr::detect {

struct DetectorParams {
    float thresholdDb = 8;          // a bin is above when it reaches the local floor + this
    int segments = 32;              // the floor is estimated in this many equal segments
    double edgeFraction = 0.02;     // the outer share of bins ignored at each edge
    int centreGuardBins = 3;        // +-this many bins around the centre are ignored while ignoreCentreSpike
    bool ignoreCentreSpike = true;  // the RTL-SDR's spike at the centre frequency
    int mergeGapBins = 3;           // runs of above bins separated by at most this many bins are one region
    int minBins = 2;                // a region needs at least this many above bins
};

struct Peak {
    double hz = 0;           // linear-power centroid of the region
    double bandwidthHz = 0;  // region width
    float peakDb = 0;        // the strongest bin
    float snrDb = 0;         // peakDb minus the local floor at the peak
};

// The floor at every bin: the 20th percentile of each of `segments` equal segments, linearly interpolated between the
// segment centres (flat beyond the first and last centre). Empty for empty input. `segments` is clamped to [1, bins].
ZEESDR_API std::vector<float> localFloor(std::span<const float> binsDb, int segments);
// The per-segment floors themselves (what `localFloor` interpolates); the reported noise floor is their median.
ZEESDR_API std::vector<float> segmentFloors(std::span<const float> binsDb, int segments);
// The median of the segment floors; NaN for empty input.
ZEESDR_API float medianFloor(std::span<const float> binsDb, int segments);

// The regions above the local floor, sorted by hz. Frequencies assume bin i lies at centreHz - sampleRate/2 + i * binHz.
ZEESDR_API std::vector<Peak> findPeaks(std::span<const float> binsDb, double centerHz, double sampleRate,
                                       const DetectorParams& p);

// dB exponential average (alpha: the weight of the new frame). Resets itself when the bin count, centre or rate changes.
class ZEESDR_API Averager {
public:
    void reset();
    void add(std::span<const float> binsDb, double centerHz, double sampleRate, float alpha);
    std::span<const float> value() const { return avg_; }
    bool empty() const { return avg_.empty(); }

private:
    std::vector<float> avg_;
    double centerHz_ = 0, sampleRate_ = 0;
};

struct Tracked {
    uint32_t id = 0;
    Peak peak;
    bool active = false;  // seen in the latest analysis
    int64_t firstMs = 0;
    int64_t lastMs = 0;
};

class ZEESDR_API Tracker {
public:
    static constexpr int kConfirmAnalyses = 3;  // consecutive analyses before a signal is published
    static constexpr size_t kMaxTracked = 512;  // candidates plus confirmed signals kept (bounds memory)

    // Forgets every signal (ids keep counting: they are never reused within a session). The next update() compares
    // with an empty published list.
    void reset();
    // One analysis. True when the published list changed (a signal added or removed, `active` flipped, a centre moved
    // by more than one bin, a bandwidth changed by more than 25 %): the caller rings the doorbell.
    bool update(const std::vector<Peak>& found, int64_t nowMs, int holdMs, int maxSignals, double binHz);
    // The published signals (confirmed; the strongest maxSignals by SNR as of the last update), sorted by hz.
    std::vector<Tracked> published() const;

private:
    struct Slot {
        Tracked t;
        int seen = 0;
        bool confirmed = false;
    };
    struct Mark {
        uint32_t id;
        bool active;
        double hz, bandwidthHz;
    };
    std::vector<Slot> slots_;
    std::vector<Mark> rung_;           // the published list as of the last true return
    std::vector<uint32_t> published_;  // ids of the published subset (maxSignals applied), sorted by hz
    uint32_t nextId_ = 1;
};

}  // namespace zeesdr::detect
