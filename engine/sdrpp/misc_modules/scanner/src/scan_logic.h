// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR: the scanner's decisions as pure functions (no engine, no threads), so they are unit-tested
// (engine/tests/test_scan_logic.cpp). Upstream's findSignal/getMaxLevel worked on the GUI waterfall's latest line; here
// they work on one frame of the engine's FFT ring.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace zeesdr::scan {

// One FFT frame: `count` dBFS bins evenly covering [centerHz - spanHz/2, centerHz + spanHz/2), bin 0 lowest.
struct Frame {
    const float* bins = nullptr;
    size_t count = 0;
    double centerHz = 0;
    double spanHz = 0;
    double lowHz() const { return centerHz - spanHz / 2; }
    double highHz() const { return centerHz + spanHz / 2; }
    bool valid() const { return bins != nullptr && count > 0 && std::isfinite(centerHz) && spanHz > 0 && std::isfinite(spanHz); }
};

// The 20th percentile of the bins: the noise floor, which signals covering up to 80 % of the view do not raise. NaN
// when there are no bins.
inline float noiseFloor(std::span<const float> bins) {
    if (bins.empty()) return std::numeric_limits<float>::quiet_NaN();
    std::vector<float> v(bins.begin(), bins.end());
    const size_t k = v.size() / 5;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

// The strongest bin between fromHz and toHz (inclusive bins; upstream getMaxLevel). -inf when the span lies entirely
// outside the frame or the frame is invalid.
inline float peakIn(const Frame& f, double fromHz, double toHz) {
    if (!f.valid() || !(toHz >= fromHz) || toHz < f.lowHz() || fromHz >= f.highHz()) return -std::numeric_limits<float>::infinity();
    const double binHz = f.spanHz / static_cast<double>(f.count);
    const double hi = static_cast<double>(f.count - 1);
    const size_t a = static_cast<size_t>(std::clamp(std::floor((fromHz - f.lowHz()) / binHz), 0.0, hi));
    const size_t b = static_cast<size_t>(std::clamp(std::floor((toHz - f.lowHz()) / binHz), 0.0, hi));
    float m = -std::numeric_limits<float>::infinity();
    for (size_t i = a; i <= b; i++) m = std::max(m, f.bins[i]);
    return m;
}

// True if hz is within half a step of a locked-out frequency.
inline bool lockedOut(const std::vector<double>& lockouts, double hz, double stepHz) {
    return std::any_of(lockouts.begin(), lockouts.end(), [&](double l) { return std::fabs(l - hz) < stepHz / 2; });
}

struct Search {
    std::optional<double> found;  // the first active position
    double firstChecked = std::numeric_limits<double>::quiet_NaN();  // the first position examined (NaN: none)
    double lastChecked = std::numeric_limits<double>::quiet_NaN();  // the last position examined (NaN: none)
    int quiet = 0;                // positions examined below the level
    bool reachedStop = false;     // the next position would pass stopHz (rather than leave the frame)
};

// At most this many positions are examined per frame (review of Task 10, I3: a 1 Hz step over a wide range must not
// hold the worker, or the API mutex, for seconds).
constexpr int64_t kMaxPositionsPerFrame = 65536;

// The first k >= 0 whose position fromHz + k*step has its measured span inside the frame's low edge.
inline int64_t firstInFrame(const Frame& f, double fromHz, double stepHz, double centreShiftHz, double widthHz) {
    const double k = std::ceil((f.lowHz() + widthHz / 2 - centreShiftHz - fromHz) / stepHz - 1e-9);
    return k > 0 ? static_cast<int64_t>(std::min(k, 9e15)) : 0;
}

// Upstream findSignal, upwards: examines fromHz, fromHz + step, ... up to stopHz. A position hz is measured over
// [hz + shift - width/2, hz + shift + width/2], shift being where the receiver's passband centre lies relative to the
// frequency it is tuned to (0 for FM and AM; half the bandwidth for USB, minus that for LSB). Positions whose span starts
// below the frame are skipped arithmetically; the first one reaching above it ends the search, as do stopHz and
// kMaxPositionsPerFrame. Locked-out positions are passed over without counting. The first position whose peak reaches
// `level` is `found`.
inline Search findSignalUp(const Frame& f, double fromHz, double stopHz, double stepHz, double widthHz, float level,
                           const std::vector<double>& lockouts, double centreShiftHz = 0) {
    Search s;
    if (!f.valid() || !(stepHz > 0) || !(widthHz >= 0) || !std::isfinite(fromHz)) return s;
    const int64_t k0 = firstInFrame(f, fromHz, stepHz, centreShiftHz, widthHz);
    for (int64_t k = k0; k < k0 + kMaxPositionsPerFrame; k++) {
        const double hz = fromHz + static_cast<double>(k) * stepHz;
        if (hz > stopHz + 1e-6) {
            s.reachedStop = true;
            break;
        }
        const double c = hz + centreShiftHz;
        if (c + widthHz / 2 > f.highHz()) break;
        if (c - widthHz / 2 < f.lowHz()) continue;
        if (lockedOut(lockouts, hz, stepHz)) continue;
        if (std::isnan(s.firstChecked)) s.firstChecked = hz;
        s.lastChecked = hz;
        if (peakIn(f, c - widthHz / 2, c + widthHz / 2) >= level) {
            s.found = hz;
            return s;
        }
        s.quiet++;
    }
    return s;
}

// Owner bug (0.2.0-beta.3, a live RTL-SDR scanning 74-76 MHz): with a movable centre the engine's normal tuning put
// each new position at the far edge of the band, so a 2 MHz range inside a 2.4 MHz band needed two retunes per pass
// and the scanner only ever showed 74.0 and 74.3. Where to put the centre instead when `posHz` is outside the usable
// part of the band: `posHz` at the bottom of it, so the rest of the range is in view, or the whole remaining range
// centred when it fits. The usable part leaves out half the receiver's bandwidth and 5 % of the band at each edge
// (the tuner's roll-off). The centre is then moved half a step off the position grid, so the tuner's DC spike sits
// between two positions instead of on one. Pure.
inline double usableHalfSpan(double bandHz, double vfoBandwidthHz) { return bandHz / 2 - vfoBandwidthHz / 2 - bandHz * 0.05; }
inline bool needsPlacement(double posHz, double centreHz, double bandHz, double vfoBandwidthHz, double shiftHz) {
    return std::fabs(posHz + shiftHz - centreHz) > usableHalfSpan(bandHz, vfoBandwidthHz);
}
inline double placeCentre(double posHz, double startHz, double stopHz, double stepHz, double bandHz, double vfoBandwidthHz,
                          double shiftHz) {
    const double half = usableHalfSpan(bandHz, vfoBandwidthHz);
    if (!(half > 0)) return posHz + shiftHz;
    double c = posHz + shiftHz + half;
    if (stopHz + shiftHz <= c + half) c = (posHz + stopHz) / 2 + shiftHz;
    if (stepHz > 0) {
        const double d = std::fmod(c - shiftHz - startHz, stepHz);
        const double off = c - (d < 0 ? d + stepHz : d) + stepHz / 2;  // half a step past the grid position below
        if (std::fabs(posHz + shiftHz - off) <= half) c = off;
        else if (std::fabs(posHz + shiftHz - (off - stepHz)) <= half) c = off - stepHz;
    }
    return c;
}

// True when every position of the range inside the frame (at least one) reaches the level. Bounded like findSignalUp.
inline bool allActive(const Frame& f, double startHz, double stopHz, double stepHz, double widthHz, float level,
                      double centreShiftHz = 0) {
    if (!f.valid() || !(stepHz > 0)) return false;
    int examined = 0;
    const int64_t k0 = firstInFrame(f, startHz, stepHz, centreShiftHz, widthHz);
    for (int64_t k = k0; k < k0 + kMaxPositionsPerFrame; k++) {
        const double hz = startHz + static_cast<double>(k) * stepHz;
        const double c = hz + centreShiftHz;
        if (hz > stopHz + 1e-6 || c + widthHz / 2 > f.highHz()) break;
        if (c - widthHz / 2 < f.lowHz()) continue;
        examined++;
        if (peakIn(f, c - widthHz / 2, c + widthHz / 2) < level) return false;
    }
    return examined > 0;
}

// Ruling I5: a frame counts only when it shows the expected centre (within 1 Hz) and was taken at least dwellMs after
// the retune (both timestamps on the FFT ring's clock, ns).
inline bool acceptFrame(double frameCenterHz, int64_t frameNs, double expectedCenterHz, int64_t retuneNs, int dwellMs) {
    if (!std::isfinite(frameCenterHz) || std::fabs(frameCenterHz - expectedCenterHz) > 1.0) return false;
    return frameNs >= retuneNs + static_cast<int64_t>(dwellMs) * 1'000'000;
}

// The level the strongest of `bins` noise-only bins typically reaches, from the noise floor (20th percentile). FFT
// noise power per bin is close to exponentially distributed: its 20th percentile is -ln(0.8) = 0.223 times the mean and
// the largest of N bins about ln(N) times the mean. So the peak sits 10*log10(ln(N) / 0.223) dB above the floor (15 dB
// for 1000 bins). Automatic level = this + margin, so the peak search does not stop on plain noise.
inline float expectedNoisePeak(float floorDb, size_t bins) {
    const double n = std::max<double>(static_cast<double>(bins), 2.0);
    return floorDb + static_cast<float>(10.0 * std::log10(std::log(n) / 0.2231435513));
}

// How many bins of a frame a measured width covers (at least 1).
inline size_t binsIn(const Frame& f, double widthHz) {
    if (!f.valid() || !(widthHz > 0)) return 1;
    return std::max<size_t>(1, static_cast<size_t>(widthHz / (f.spanHz / static_cast<double>(f.count))) + 1);
}

enum class LevelMode { Auto, Squelch, Manual };

// The automatic level (owner bug, beta.5: "I see signals that don't get picked up"). It used to be the expected noise
// peak (13-15 dB above the floor) PLUS the margin, so with the default 10 dB a signal needed about 23 dB, and with the
// owner's 18 dB about 31 dB: measured live, a VOR beacon 28 dB up and FM stations 21-23 dB up were all missed. Now the
// margin is measured from the noise floor itself, as its help says, and the expected noise peak only sets a floor under
// it: kNoiseGuardDb above that peak, plain noise reaches the level in about 1 window in 10 000 (for 78 bins).
constexpr float kNoiseGuardDb = 5.0f;
inline float autoLevel(float floorDb, size_t bins, float marginDb) {
    return std::max(floorDb + marginDb, expectedNoisePeak(floorDb, bins) + kNoiseGuardDb);
}

// The level a signal must reach. Auto: noise floor + margin. Squelch: the scanned radio's squelch level while its
// squelch is on (squelchDb set), else auto. Manual: manualDb.
inline float effectiveLevel(LevelMode mode, float floorDb, float marginDb, std::optional<float> squelchDb, float manualDb) {
    switch (mode) {
        case LevelMode::Manual: return manualDb;
        case LevelMode::Squelch:
            if (squelchDb) return *squelchDb;
            [[fallthrough]];
        case LevelMode::Auto: break;
    }
    return floorDb + marginDb;
}

// The range position after hz: hz + step, or startHz again (wrapped = true) once that would pass stopHz.
inline double nextPosition(double hz, double startHz, double stopHz, double stepHz, bool& wrapped) {
    const double n = hz + stepHz;
    wrapped = n > stopHz + 1e-6;
    return wrapped ? startHz : n;
}

// Ruling B2: the scanner's recent hits. seq starts at 1 and grows by one per hit; the ring keeps the newest 256.
struct Hit {
    int64_t seq;
    double hz;
    float dbfs;
    int64_t index;   // the position's step number from the range start
    int64_t whenMs;  // Unix time, ms
};
class HitRing {
public:
    static constexpr size_t kCapacity = 256;
    void push(double hz, float dbfs, int64_t index, int64_t whenMs) {
        hits_.push_back(Hit{++last_, hz, dbfs, index, whenMs});
        if (hits_.size() > kCapacity) hits_.pop_front();
    }
    // Hits with seq > sinceSeq, oldest first.
    std::vector<Hit> since(int64_t sinceSeq) const {
        std::vector<Hit> out;
        for (const Hit& h : hits_)
            if (h.seq > sinceSeq) out.push_back(h);
        return out;
    }
    int64_t lastSeq() const { return last_; }
    // The oldest seq still kept (0 when empty). A reader that asked since n and gets firstSeq > n + 1 missed hits.
    int64_t firstSeq() const { return hits_.empty() ? 0 : hits_.front().seq; }
    void clear() { hits_.clear(); }  // keeps lastSeq: sequence numbers never repeat

private:
    std::deque<Hit> hits_;
    int64_t last_ = 0;
};

// ---- List mode (Phase 3b Task 3) ----

// One channel of a list scan. mode (WFM, NFM, AM, DSB, USB, LSB, CW, RAW) and bandwidthHz, when set, are applied to the
// scanned radio before it is tuned there.
struct Channel {
    double hz = 0;
    std::optional<double> bandwidthHz;
    std::optional<std::string> mode;
};

inline bool validRadioMode(std::string_view m) {
    return m == "WFM" || m == "NFM" || m == "AM" || m == "DSB" || m == "USB" || m == "LSB" || m == "CW" || m == "RAW";
}

// A radio mode's VFO reference point (zeesdr::VfoRef: 0 lower edge, 1 centre, 2 upper edge) and default bandwidth, as
// the radio's demodulators declare them (getVFOReference / getDefaultBandwidth); for reachability of a list channel
// before its mode is applied (review M2).
inline int modeReference(std::string_view m) { return m == "USB" ? 0 : m == "LSB" ? 2 : 1; }
inline double modeDefaultBandwidth(std::string_view m) {
    if (m == "WFM") return 150000;
    if (m == "NFM") return 12500;
    if (m == "AM") return 10000;
    if (m == "DSB") return 4600;
    if (m == "USB" || m == "LSB") return 2800;
    if (m == "CW") return 200;
    return 48000;  // RAW: the audio sample rate
}

// Walks a channel list in order, wrapping. Locked-out and unreachable channels are passed over and counted; a pass ends
// when the cursor wraps past the last channel, and its summary is then available once through passCompleted().
class ChannelCursor {
public:
    struct Summary {
        int visited = 0;      // channels returned by next() in the pass
        int lockedOut = 0;
        int unreachable = 0;  // passed over by the reachable predicate, or reported with markUnreachable()
    };

    static ChannelCursor fromList(std::vector<Channel> channels) {
        ChannelCursor c;
        c.channels_ = std::move(channels);
        return c;
    }
    bool empty() const { return channels_.empty(); }
    size_t size() const { return channels_.size(); }
    const Channel& at(size_t i) const { return channels_[i]; }

    // The index of the next channel that is reachable and not locked out, or nullopt when none is, after a whole loop
    // (or when the list is empty).
    template <class Reachable, class Locked>
    std::optional<size_t> next(Reachable reachable, Locked locked) {
        const size_t n = channels_.size();
        for (size_t tries = 0; tries < n; tries++) {
            const size_t i = pos_ < 0 ? 0 : (static_cast<size_t>(pos_) + 1) % n;
            if (pos_ >= 0 && i == 0) wrap();
            pos_ = static_cast<int64_t>(i);
            const Channel& ch = channels_[i];
            if (locked(ch.hz)) {
                cur_.lockedOut++;
                continue;
            }
            if (!reachable(ch)) {
                cur_.unreachable++;
                continue;
            }
            cur_.visited++;
            return i;
        }
        return std::nullopt;
    }
    // The channel next() returned could not be tuned after all (counted as unreachable instead of visited).
    void markUnreachable() {
        if (cur_.visited > 0) cur_.visited--;
        cur_.unreachable++;
    }
    // True once after each wrap; `out` gets that pass's summary.
    bool passCompleted(Summary& out) {
        if (!passDone_) return false;
        passDone_ = false;
        out = last_;
        return true;
    }

private:
    void wrap() {
        last_ = cur_;
        cur_ = Summary{};
        passDone_ = true;
    }
    std::vector<Channel> channels_;
    int64_t pos_ = -1;
    Summary cur_, last_;
    bool passDone_ = false;
};

}  // namespace zeesdr::scan
