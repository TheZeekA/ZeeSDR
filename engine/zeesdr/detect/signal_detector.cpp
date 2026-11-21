// SPDX-License-Identifier: GPL-3.0-or-later
#include "signal_detector.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace zeesdr::detect {

namespace {

int clampSegments(size_t bins, int segments) {
    return static_cast<int>(std::clamp<size_t>(segments < 1 ? 1 : static_cast<size_t>(segments), 1, std::max<size_t>(bins, 1)));
}

// Segment s covers [bins*s/segs, bins*(s+1)/segs).
size_t segLo(size_t bins, int segs, int s) { return bins * static_cast<size_t>(s) / static_cast<size_t>(segs); }

float percentile20(std::span<const float> seg, std::vector<float>& scratch) {
    scratch.assign(seg.begin(), seg.end());
    const size_t k = scratch.size() / 5;  // the same rank as noiseFloor
    std::nth_element(scratch.begin(), scratch.begin() + static_cast<std::ptrdiff_t>(k), scratch.end());
    return scratch[k];
}

}  // namespace

std::vector<float> segmentFloors(std::span<const float> binsDb, int segments) {
    std::vector<float> out;
    if (binsDb.empty()) return out;
    const int segs = clampSegments(binsDb.size(), segments);
    out.reserve(static_cast<size_t>(segs));
    std::vector<float> scratch;  // one buffer reused for every segment
    scratch.reserve(binsDb.size() / static_cast<size_t>(segs) + 1);
    for (int s = 0; s < segs; s++) {
        const size_t lo = segLo(binsDb.size(), segs, s), hi = segLo(binsDb.size(), segs, s + 1);
        out.push_back(percentile20(binsDb.subspan(lo, hi - lo), scratch));
    }
    return out;
}

float medianFloor(std::span<const float> binsDb, int segments) {
    std::vector<float> f = segmentFloors(binsDb, segments);
    if (f.empty()) return std::numeric_limits<float>::quiet_NaN();
    std::sort(f.begin(), f.end());
    const size_t mid = f.size() / 2;
    return f.size() % 2 == 1 ? f[mid] : 0.5f * (f[mid - 1] + f[mid]);
}

std::vector<float> localFloor(std::span<const float> binsDb, int segments) {
    std::vector<float> out(binsDb.size());
    if (binsDb.empty()) return out;
    const int segs = clampSegments(binsDb.size(), segments);
    const std::vector<float> f = segmentFloors(binsDb, segs);
    // Segment centres in bin units: the middle of [lo, hi - 1]
    std::vector<double> c(static_cast<size_t>(segs));
    for (int s = 0; s < segs; s++)
        c[static_cast<size_t>(s)] = 0.5 * static_cast<double>(segLo(binsDb.size(), segs, s) + segLo(binsDb.size(), segs, s + 1) - 1);
    size_t s = 0;  // the segment whose centre is the last one at or below the bin
    for (size_t i = 0; i < binsDb.size(); i++) {
        const double x = static_cast<double>(i);
        if (x <= c.front()) { out[i] = f.front(); continue; }
        if (x >= c.back()) { out[i] = f.back(); continue; }
        while (s + 2 < c.size() && c[s + 1] <= x) s++;
        const double t = (x - c[s]) / (c[s + 1] - c[s]);
        out[i] = static_cast<float>(f[s] + t * (f[s + 1] - f[s]));
    }
    return out;
}

std::vector<Peak> findPeaks(std::span<const float> binsDb, double centerHz, double sampleRate, const DetectorParams& p) {
    std::vector<Peak> peaks;
    const size_t n = binsDb.size();
    if (n < 4 || !(sampleRate > 0) || !std::isfinite(sampleRate) || !std::isfinite(centerHz)) return peaks;
    const double binHz = sampleRate / static_cast<double>(n);
    const double lowHz = centerHz - sampleRate / 2;
    const std::vector<float> floor = localFloor(binsDb, p.segments);
    const size_t edge = static_cast<size_t>(std::clamp(p.edgeFraction, 0.0, 0.25) * static_cast<double>(n));
    const size_t limit = n - edge;  // bins [edge, limit) are examined
    const long centre = static_cast<long>(n / 2);
    const long guard = p.ignoreCentreSpike ? std::max(p.centreGuardBins, 0) : -1;
    const float threshold = p.thresholdDb;
    const size_t gapMax = static_cast<size_t>(std::max(p.mergeGapBins, 0));

    auto above = [&](size_t i) {
        if (i < edge || i >= limit) return false;
        if (std::labs(static_cast<long>(i) - centre) <= guard) return false;
        const float v = binsDb[i];
        return std::isfinite(v) && v >= floor[i] + threshold;
    };

    size_t i = edge;
    while (i < limit) {
        if (!above(i)) { i++; continue; }
        // A region: the run of above bins, joined to the next run while the gap between them is at most gapMax bins
        const size_t start = i;
        size_t end = i;
        int count = 1;
        for (;;) {
            bool joined = false;
            for (size_t k = end + 1; k <= end + 1 + gapMax && k < limit; k++) {
                if (above(k)) { end = k; count++; joined = true; break; }
            }
            if (!joined) break;
        }
        i = end + 1;
        if (count < p.minBins) continue;
        double sumP = 0, sumPF = 0;
        float peakDb = -std::numeric_limits<float>::infinity();
        size_t peakBin = start;
        for (size_t b = start; b <= end; b++) {
            const float v = binsDb[b];
            if (!std::isfinite(v)) continue;
            const double pw = std::pow(10.0, static_cast<double>(v) / 10.0);
            sumP += pw;
            sumPF += pw * (lowHz + static_cast<double>(b) * binHz);
            if (v > peakDb) { peakDb = v; peakBin = b; }
        }
        if (!(sumP > 0)) continue;
        Peak pk;
        pk.hz = sumPF / sumP;
        pk.bandwidthHz = static_cast<double>(end - start + 1) * binHz;
        pk.peakDb = peakDb;
        pk.snrDb = peakDb - floor[peakBin];
        peaks.push_back(pk);
    }
    return peaks;  // ascending by hz: regions are found left to right
}

void Averager::reset() {
    avg_.clear();
    centerHz_ = sampleRate_ = 0;
}

void Averager::add(std::span<const float> binsDb, double centerHz, double sampleRate, float alpha) {
    if (binsDb.empty()) return;
    if (avg_.size() != binsDb.size() || centerHz != centerHz_ || sampleRate != sampleRate_) {
        avg_.assign(binsDb.begin(), binsDb.end());
        centerHz_ = centerHz;
        sampleRate_ = sampleRate;
        return;
    }
    const float a = std::clamp(alpha, 0.0f, 1.0f);
    for (size_t i = 0; i < avg_.size(); i++) avg_[i] += a * (binsDb[i] - avg_[i]);
}

void Tracker::reset() {
    slots_.clear();
    rung_.clear();
    published_.clear();
}

bool Tracker::update(const std::vector<Peak>& found, int64_t nowMs, int holdMs, int maxSignals, double binHz) {
    const double bin = binHz > 0 ? binHz : 1.0;
    // 1. Pair detections with tracked signals, nearest first (each used at most once)
    struct Pair { double dist; size_t f, s; };
    std::vector<Pair> pairs;
    for (size_t f = 0; f < found.size(); f++) {
        for (size_t s = 0; s < slots_.size(); s++) {
            const double d = std::fabs(found[f].hz - slots_[s].t.peak.hz);
            const double tol = std::max(std::max(found[f].bandwidthHz, slots_[s].t.peak.bandwidthHz) / 2, 2 * bin);
            if (d <= tol) pairs.push_back({d, f, s});
        }
    }
    std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return a.dist < b.dist; });
    std::vector<char> fUsed(found.size(), 0), sUsed(slots_.size(), 0);
    for (const Pair& pr : pairs) {
        if (fUsed[pr.f] || sUsed[pr.s]) continue;
        fUsed[pr.f] = sUsed[pr.s] = 1;
        Slot& sl = slots_[pr.s];
        const Peak& pk = found[pr.f];
        // Smooth the width. The centre only moves once it is more than 2 bins away (hysteresis): a region that jitters
        // by a bin either way stays put and does not ring the doorbell
        if (std::fabs(pk.hz - sl.t.peak.hz) > 2 * bin) sl.t.peak.hz = pk.hz;
        sl.t.peak.bandwidthHz = 0.5 * (sl.t.peak.bandwidthHz + pk.bandwidthHz);
        sl.t.peak.peakDb = pk.peakDb;
        sl.t.peak.snrDb = pk.snrDb;
        sl.t.active = true;
        sl.t.lastMs = nowMs;
        sl.seen++;
    }
    // 2. Unmatched tracked signals: a candidate is dropped (it must be seen in consecutive analyses); a confirmed one
    //    is listed as inactive until it has been unseen for holdMs
    std::vector<Slot> next;
    next.reserve(slots_.size() + found.size());
    for (size_t s = 0; s < slots_.size(); s++) {
        Slot& sl = slots_[s];
        if (!sUsed[s]) {
            if (!sl.confirmed) continue;
            if (nowMs - sl.t.lastMs > static_cast<int64_t>(std::max(holdMs, 0))) continue;
            sl.t.active = false;
        }
        next.push_back(std::move(sl));
    }
    // 3. New detections become candidates
    for (size_t f = 0; f < found.size(); f++) {
        if (fUsed[f]) continue;
        Slot sl;
        sl.t.peak = found[f];
        sl.t.active = true;
        sl.t.firstMs = sl.t.lastMs = nowMs;
        sl.seen = 1;
        next.push_back(std::move(sl));
    }
    slots_ = std::move(next);
    // Bound memory: keep the confirmed ones, then the strongest candidates
    if (slots_.size() > kMaxTracked) {
        std::stable_sort(slots_.begin(), slots_.end(), [](const Slot& a, const Slot& b) {
            if (a.confirmed != b.confirmed) return a.confirmed;
            return a.t.peak.snrDb > b.t.peak.snrDb;
        });
        slots_.resize(kMaxTracked);
    }
    // 4. Confirm: a signal gets its id once, when it is first published
    for (Slot& sl : slots_) {
        if (!sl.confirmed && sl.seen >= kConfirmAnalyses) {
            sl.confirmed = true;
            sl.t.id = nextId_++;
        }
    }
    // 5. The published subset: the strongest maxSignals confirmed signals, sorted by hz
    std::vector<const Slot*> conf;
    for (const Slot& sl : slots_)
        if (sl.confirmed) conf.push_back(&sl);
    const size_t cap = static_cast<size_t>(std::max(maxSignals, 0));
    if (conf.size() > cap) {
        std::stable_sort(conf.begin(), conf.end(), [](const Slot* a, const Slot* b) { return a->t.peak.snrDb > b->t.peak.snrDb; });
        conf.resize(cap);
    }
    std::sort(conf.begin(), conf.end(), [](const Slot* a, const Slot* b) { return a->t.peak.hz < b->t.peak.hz; });
    published_.clear();
    std::vector<Mark> now;
    for (const Slot* sl : conf) {
        published_.push_back(sl->t.id);
        now.push_back({sl->t.id, sl->t.active, sl->t.peak.hz, sl->t.peak.bandwidthHz});
    }
    // 6. Changed since the last doorbell?
    bool changed = now.size() != rung_.size();
    for (size_t i = 0; !changed && i < now.size(); i++) {
        const Mark& a = now[i];
        const Mark& b = rung_[i];  // both sorted by hz: a different id at the same place is a change as well
        if (a.id != b.id || a.active != b.active || std::fabs(a.hz - b.hz) > bin ||
            std::fabs(a.bandwidthHz - b.bandwidthHz) > 0.25 * b.bandwidthHz)
            changed = true;
    }
    if (changed) rung_ = std::move(now);
    return changed;
}

std::vector<Tracked> Tracker::published() const {
    std::vector<Tracked> out;
    for (uint32_t id : published_) {
        auto it = std::find_if(slots_.begin(), slots_.end(), [&](const Slot& s) { return s.confirmed && s.t.id == id; });
        if (it != slots_.end()) out.push_back(it->t);
    }
    return out;  // published_ is sorted by hz
}

}  // namespace zeesdr::detect
