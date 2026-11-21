// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR "Reduce hiss & static": the audio-path noise reducer (docs/superpowers/noise-reduction.md).
//
// A pure, header-only DSP library with no engine, no threads and no SDR++ types, so it is unit-tested on synthetic audio.
// It works on interleaved stereo float audio (SDR++'s stereo_t is two floats, l then r) and has four stages, run in this
// order, each with its own control:
//   1. Static blanker  : removes short clicks and crackle (a run of at most 16 samples far above the recent level is
//                        replaced by a straight line between its neighbours).
//   2. Hiss reducer    : spectral gating on a 1024-point short-time Fourier transform (sqrt-Hann windows, 75 % overlap).
//                        The noise floor of every frequency bin is tracked (a minimum tracker that rises slowly, so a held
//                        note or a steady voice is not learned as noise, and learned afresh in the first 0.25 s); bins at or
//                        near the floor are turned down, bins well above it pass. One gain mask is shared by both channels,
//                        so the stereo image of a WFM station is kept.
//   3. Auto-notch      : the same transform finds steady narrow tones (whistles, carriers, heterodynes: a bin far above the
//                        bins around it for a good fraction of a second) and turns just those bins down.
//   4. Treble cut      : a 4th-order Butterworth low-pass.
//
// Guarantees (tested): with `enabled == false`, or no stage on, process() copies its input bit for bit; it allocates
// nothing (every buffer is sized in the constructor); NaN and infinity in the input are replaced by silence and the output
// is always finite; recursive state is flushed so it never reaches denormals; the latency is fixed and reported by
// latencySamples(). Settings are atomics, so another thread may change them while process() runs. process(), reset() and
// setSampleRate() must not run at the same time.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <string_view>


namespace zeesdr::nr {

// What the user picks. Custom keeps whatever the advanced controls say; the others are macros over them (profile()).
enum class Level { Off, Light, Medium, Strong, Custom };

// The kind of signal the audio comes from; the profiles differ by it.
enum class Family { Wfm, Nfm, Am, Ssb };

struct Settings {
    int hissPercent = 0;     // 0 = hiss reducer off .. 100 = strongest
    int blankerPercent = 0;  // 0 = static blanker off .. 100 = most eager
    int trebleCutHz = 0;     // 0 = off, else the -3 dB cutoff in Hz
    bool autoNotch = false;  // remove steady whistles and carriers

    bool any() const { return hissPercent > 0 || blankerPercent > 0 || trebleCutHz > 0 || autoNotch; }
    bool operator==(const Settings&) const = default;
};

inline constexpr int kMinTrebleCutHz = 1000;
inline constexpr int kMaxTrebleCutHz = 16000;

inline const char* levelKey(Level l) {
    switch (l) {
        case Level::Light:  return "light";
        case Level::Medium: return "medium";
        case Level::Strong: return "strong";
        case Level::Custom: return "custom";
        default:            return "off";
    }
}

inline bool levelFromKey(std::string_view k, Level& out) {
    for (Level l : { Level::Off, Level::Light, Level::Medium, Level::Strong, Level::Custom }) {
        if (k == levelKey(l)) { out = l; return true; }
    }
    return false;
}

// The advanced values a level stands for in a family. Off and Custom return all-off (the caller keeps its own values for Custom).
inline Settings profile(Family f, Level l) {
    struct Row { int hiss, blank, cut; bool notch; };
    // Light, Medium, Strong. Speech-bandwidth modes cut the treble that carries only noise; WFM keeps its music (15 kHz at most).
    static constexpr Row kWfm[3] = { { 20, 0, 15000, false }, { 40, 20, 12000, false }, { 60, 40, 9000, false } };
    static constexpr Row kNfm[3] = { { 30, 20, 0, false }, { 50, 40, 4500, false }, { 70, 60, 3500, false } };
    static constexpr Row kAm[3]  = { { 30, 20, 5000, false }, { 50, 40, 4500, true }, { 70, 60, 3500, true } };
    static constexpr Row kSsb[3] = { { 30, 20, 3500, false }, { 50, 40, 3000, true }, { 70, 60, 2700, true } };
    int i = l == Level::Light ? 0 : l == Level::Medium ? 1 : l == Level::Strong ? 2 : -1;
    if (i < 0) { return {}; }
    const Row& r = (f == Family::Wfm ? kWfm : f == Family::Nfm ? kNfm : f == Family::Am ? kAm : kSsb)[i];
    return Settings{ r.hiss, r.blank, r.cut, r.notch };
}

namespace detail {

constexpr float kPi = 3.14159265358979323846f;

inline float flush(float v) { return std::fabs(v) < 1e-20f ? 0.0f : v; }

// Audio in, bounded and finite: NaN becomes silence, anything beyond +-8 is limited.
inline float sanitize(float x) {
    if (!(std::fabs(x) <= 8.0f)) { return std::isnan(x) ? 0.0f : (x > 0 ? 8.0f : -8.0f); }
    return x;
}

// ---- radix-2 complex FFT, in place, fixed size -------------------------------------------------------------------------
template <int N>
class Fft {
public:
    Fft() {
        for (int i = 0; i < N / 2; i++) {
            const double a = -2.0 * 3.14159265358979323846 * i / N;
            tw_[i] = { static_cast<float>(std::cos(a)), static_cast<float>(std::sin(a)) };
        }
        int bits = 0;
        while ((1 << bits) < N) { bits++; }
        for (int i = 0; i < N; i++) {
            int r = 0;
            for (int b = 0; b < bits; b++) { if (i & (1 << b)) { r |= 1 << (bits - 1 - b); } }
            rev_[i] = r;
        }
    }

    // inverse == false: forward. inverse: conjugate transform, scaled by 1/N.
    void run(std::complex<float>* x, bool inverse) const {
        for (int i = 0; i < N; i++) {
            if (i < rev_[i]) { std::swap(x[i], x[rev_[i]]); }
        }
        for (int len = 2; len <= N; len <<= 1) {
            const int half = len / 2, stride = N / len;
            for (int s = 0; s < N; s += len) {
                for (int j = 0; j < half; j++) {
                    std::complex<float> w = tw_[j * stride];
                    if (inverse) { w = std::conj(w); }
                    const std::complex<float> t = x[s + j + half] * w;
                    x[s + j + half] = x[s + j] - t;
                    x[s + j] = x[s + j] + t;
                }
            }
        }
        if (inverse) {
            const float k = 1.0f / N;
            for (int i = 0; i < N; i++) { x[i] *= k; }
        }
    }

private:
    std::array<std::complex<float>, N / 2> tw_;
    std::array<int, N> rev_;
};

// ---- the static blanker, one channel -----------------------------------------------------------------------------------
class ClickBlanker {
public:
    static constexpr int kDelay = 24;   // samples; must exceed kMaxRun + 2
    static constexpr int kMaxRun = 16;  // a longer burst is a real sound (a plosive, a loud onset), not a click

    void reset() {
        ring_.fill(0.0f);
        w_ = 0; run_ = 0; warm_ = 0; env_ = 0.0f; lastGood_ = 0.0f;
    }

    // `k`: how many times the recent average level a sample must exceed to count as a click.
    float process(float x, float k, uint32_t& clicks) {
        const float a = std::fabs(x);
        bool bad = false;
        if (warm_ < 96) {  // learn the level first
            env_ += (a - env_) * (1.0f / 32.0f);
            warm_++;
        } else {
            bad = a > (run_ > 0 ? 0.5f : 1.0f) * k * (std::max)(env_, 0.02f);  // inside a click the bar is lower: its tail is part of it
        }
        const int pos = w_;
        if (bad) {
            run_++;
            if (run_ > kMaxRun) {  // too long for a click: leave it as it is and follow it
                run_ = 0;
                env_ += (a - env_) * 0.25f;
                lastGood_ = x;
            }
        } else {
            if (run_ > 0) {  // the run ended: draw a straight line from the last good sample to this one
                const float step = (x - lastGood_) / static_cast<float>(run_ + 1);
                for (int j = 1; j <= run_; j++) {
                    ring_[(pos - run_ - 1 + j + kDelay * 4) % kDelay] = lastGood_ + step * static_cast<float>(j);
                }
                clicks++;
                run_ = 0;
            }
            lastGood_ = x;
            if (warm_ >= 96) { env_ += (a - env_) * (1.0f / 128.0f); }
        }
        const float out = ring_[(pos + 1) % kDelay];  // the oldest sample in the line
        ring_[pos] = x;
        w_ = (pos + 1) % kDelay;
        env_ = flush(env_);
        return out;
    }

private:
    std::array<float, kDelay> ring_{};
    int w_ = 0, run_ = 0, warm_ = 0;
    float env_ = 0.0f, lastGood_ = 0.0f;
};

// ---- 4th-order Butterworth low-pass (two biquads), one channel ---------------------------------------------------------
struct BiquadCoef { float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };

inline BiquadCoef lowpass(double fs, double fc, double q) {
    const double w = 2.0 * 3.14159265358979323846 * fc / fs;
    const double cw = std::cos(w), alpha = std::sin(w) / (2.0 * q);
    const double a0 = 1.0 + alpha;
    BiquadCoef c;
    c.b0 = static_cast<float>((1.0 - cw) / 2.0 / a0);
    c.b1 = static_cast<float>((1.0 - cw) / a0);
    c.b2 = c.b0;
    c.a1 = static_cast<float>(-2.0 * cw / a0);
    c.a2 = static_cast<float>((1.0 - alpha) / a0);
    return c;
}

struct Biquad {
    float z1 = 0, z2 = 0;
    float run(const BiquadCoef& c, float x) {
        const float y = c.b0 * x + z1;
        z1 = flush(c.b1 * x - c.a1 * y + z2);
        z2 = flush(c.b2 * x - c.a2 * y);
        return y;
    }
};

}  // namespace detail

class NoiseReducer {
public:
    static constexpr int kFft = 1024;
    static constexpr int kHop = kFft / 4;
    static constexpr int kBins = kFft / 2 + 1;
    static constexpr int kLearnFrames = 48;  // about a quarter of a second at 48 kHz

    explicit NoiseReducer(double sampleRate = 48000.0) {
        for (int j = 0; j < kFft; j++) { win_[j] = std::sin(detail::kPi * (static_cast<float>(j) + 0.5f) / kFft); }
        setSampleRate(sampleRate);
        reset();
    }

    // ---- settings (any thread) ----------------------------------------------------------------------------------------
    void setEnabled(bool on) { enabled_.store(on, std::memory_order_relaxed); }
    bool enabled() const { return enabled_.load(std::memory_order_relaxed); }
    void setSettings(const Settings& s) {
        hiss_.store(std::clamp(s.hissPercent, 0, 100), std::memory_order_relaxed);
        blank_.store(std::clamp(s.blankerPercent, 0, 100), std::memory_order_relaxed);
        cut_.store(s.trebleCutHz <= 0 ? 0 : std::clamp(s.trebleCutHz, kMinTrebleCutHz, kMaxTrebleCutHz), std::memory_order_relaxed);
        notch_.store(s.autoNotch, std::memory_order_relaxed);
    }
    Settings settings() const {
        return Settings{ hiss_.load(std::memory_order_relaxed), blank_.load(std::memory_order_relaxed),
                         cut_.load(std::memory_order_relaxed), notch_.load(std::memory_order_relaxed) };
    }

    // ---- not concurrent with process() ---------------------------------------------------------------------------------
    void setSampleRate(double sr) {
        sr_ = sr > 8000.0 ? sr : 48000.0;
        cutAppliedHz_ = -1;  // coefficients are rebuilt on the next block
    }

    void reset() {
        blankL_.reset(); blankR_.reset();
        resetSpectral();
        for (auto& b : cutL_) { b = {}; }
        for (auto& b : cutR_) { b = {}; }
        wasBlank_ = wasSpectral_ = wasCut_ = false;
        reductionDbX10_.store(0, std::memory_order_relaxed);
        notchHz_.store(0, std::memory_order_relaxed);
    }

    // Samples of delay with the current settings (0 when the stage that delays is off).
    int latencySamples() const {
        const Settings s = settings();
        int n = 0;
        if (enabled() && s.blankerPercent > 0) { n += detail::ClickBlanker::kDelay - 1; }
        if (enabled() && (s.hissPercent > 0 || s.autoNotch)) { n += kFft; }
        return n;
    }

    // ---- readouts (any thread) ----------------------------------------------------------------------------------------
    float reductionDb() const { return static_cast<float>(reductionDbX10_.load(std::memory_order_relaxed)) / 10.0f; }
    uint32_t clicksRemoved() const { return clicks_.load(std::memory_order_relaxed); }
    int notchedHz() const { return notchHz_.load(std::memory_order_relaxed); }

    // `in` and `out` hold `frames` interleaved stereo frames (l, r); they may be the same buffer.
    void process(const float* in, float* out, int frames) {
        const Settings s = settings();
        if (frames <= 0) { return; }
        if (!enabled() || !s.any()) {
            wasBlank_ = wasSpectral_ = wasCut_ = false;
            if (in != out) { std::memmove(out, in, sizeof(float) * 2 * static_cast<size_t>(frames)); }
            return;
        }
        const bool doBlank = s.blankerPercent > 0;
        const bool doSpectral = s.hissPercent > 0 || s.autoNotch;
        const bool doCut = s.trebleCutHz > 0;
        // A stage that was off starts clean: no stale state from before it was last on.
        if (doBlank && !wasBlank_) { blankL_.reset(); blankR_.reset(); }
        if (doSpectral && !wasSpectral_) { resetSpectral(); }
        if (doCut && !wasCut_) { for (auto& b : cutL_) { b = {}; } for (auto& b : cutR_) { b = {}; } }
        wasBlank_ = doBlank; wasSpectral_ = doSpectral; wasCut_ = doCut;
        if (doCut && cutAppliedHz_ != s.trebleCutHz) {
            const double fc = (std::min<double>)(s.trebleCutHz, sr_ * 0.45);
            cutCoef_[0] = detail::lowpass(sr_, fc, 0.5411961);
            cutCoef_[1] = detail::lowpass(sr_, fc, 1.3065630);
            cutAppliedHz_ = s.trebleCutHz;
        }
        const float clickK = 12.0f - 7.0f * static_cast<float>(s.blankerPercent) / 100.0f;  // 12 (gentle) .. 5 (eager) times the level
        // Hiss: over-subtraction 1..2, deepest cut 4..21 dB.
        hissOver_ = 1.0f + static_cast<float>(s.hissPercent) / 100.0f;
        const float floorDb = -(4.0f + 0.17f * static_cast<float>(s.hissPercent));
        hissFloor_ = std::pow(10.0f, floorDb / 20.0f);
        hissOn_ = s.hissPercent > 0;
        notchOn_ = s.autoNotch;
        riseFactor_ = std::pow(10.0f, (0.8f + 0.012f * static_cast<float>(s.hissPercent)) / 10.0f / (static_cast<float>(sr_) / kHop));
        uint32_t clicks = 0;

        for (int i = 0; i < frames; i++) {
            float l = detail::sanitize(in[2 * i]);
            float r = detail::sanitize(in[2 * i + 1]);
            if (doBlank) {
                l = blankL_.process(l, clickK, clicks);
                r = blankR_.process(r, clickK, clicks);
            }
            if (doSpectral) { spectralPush(l, r); }
            if (doCut) {
                for (int b = 0; b < 2; b++) { l = cutL_[b].run(cutCoef_[b], l); r = cutR_[b].run(cutCoef_[b], r); }
            }
            out[2 * i] = std::isfinite(l) ? l : 0.0f;
            out[2 * i + 1] = std::isfinite(r) ? r : 0.0f;
        }
        if (clicks) { clicks_.fetch_add(clicks, std::memory_order_relaxed); }
    }

private:
    // ---- the spectral stage ---------------------------------------------------------------------------------------------
    void resetSpectral() {
        inL_.fill(0.0f); inR_.fill(0.0f); ola_.fill(std::complex<float>{});
        inPos_ = 0; sinceFrame_ = 0; olaRead_ = 0;
        smooth_.fill(0.0f); noise_.fill(0.0f); tonal_.fill(0.0f); gain_.fill(1.0f); ratio_.fill(0.0f); nbr_.fill(1.0f); cleanPrev_.fill(0.0f);
        frames_ = 0; jumpFrames_ = 0; reductionAvg_ = 0.0f;
    }

    // One sample in, one (delayed by kFft) sample out. A frame is computed every kHop samples.
    void spectralPush(float& l, float& r) {
        inL_[inPos_] = l;
        inR_[inPos_] = r;
        inPos_ = (inPos_ + 1) % kFft;
        // The oldest finished sample (zero until the first frames have been added).
        const std::complex<float> o = ola_[olaRead_];
        ola_[olaRead_] = {};
        olaRead_ = (olaRead_ + 1) % kFft;
        if (++sinceFrame_ >= kHop) {
            sinceFrame_ = 0;
            frame();
        }
        l = o.real();
        r = o.imag();
    }

    void frame() {
        // Windowed frame of the last kFft samples: left in the real part, right in the imaginary part.
        for (int j = 0; j < kFft; j++) {
            const int p = (inPos_ + j) % kFft;  // inPos_ is the oldest sample
            z_[j] = { inL_[p] * win_[j], inR_[p] * win_[j] };
        }
        fft_.run(z_.data(), false);

        // Mid-channel power per bin (the gain mask is shared by both channels, so it is judged on their sum).
        float total = 0.0f;
        for (int k = 0; k < kBins; k++) {
            const std::complex<float> a = z_[k], b = std::conj(z_[(kFft - k) & (kFft - 1)]);
            const std::complex<float> xl = (a + b) * 0.5f;
            const std::complex<float> xr = (a - b) * std::complex<float>(0.0f, -0.5f);  // (a - b) / 2i
            const std::complex<float> m = (xl + xr) * 0.5f;
            pow_[k] = std::norm(m) + 1e-18f;
            total += pow_[k];
        }
        const bool silent = total < 1e-9f;  // a closed squelch or digital silence: hold what was learned, pass it on
        const float gMin = hissFloor_;

        // Gains start at 1.
        for (int k = 0; k < kBins; k++) { tmp_[k] = 1.0f; notchG_[k] = 1.0f; }

        if (!silent) {
            if (hissOn_) { hissGains(gMin); }
            if (notchOn_) { notchGains(); } else { notchHz_.store(0, std::memory_order_relaxed); }
        }

        // Smooth the hiss gains over frequency (3 taps), put the notch on top (never smoothed: it is a narrow cut), smooth in
        // time, and apply to the whole spectrum, symmetric so the inverse stays complex (l + j r).
        float red = 0.0f;
        for (int k = 0; k < kBins; k++) {
            const float lo = tmp_[k > 0 ? k - 1 : 0], hi = tmp_[k < kBins - 1 ? k + 1 : kBins - 1];
            const float g = (hissOn_ ? 0.25f * lo + 0.5f * tmp_[k] + 0.25f * hi : 1.0f) * notchG_[k];
            // Time smoothing: opens quickly (so a syllable is not clipped), closes a little slower (so there is no flutter).
            const float prev = gain_[k];
            gain_[k] = silent ? 1.0f : flushGain(g > prev ? prev + 0.7f * (g - prev) : prev + 0.35f * (g - prev));
            red += gain_[k] * gain_[k];
            cleanPrev_[k] = flush2(gain_[k] * gain_[k] * pow_[k]);  // what the decision-directed estimate remembers
            z_[k] *= gain_[k];
            if (k > 0 && k < kFft / 2) { z_[kFft - k] *= gain_[k]; }
        }
        if (!silent) {
            const float db = -10.0f * std::log10((std::max)(red / kBins, 1e-6f));
            reductionAvg_ += 0.1f * (db - reductionAvg_);
        }
        reductionDbX10_.store(static_cast<int>(std::lround(std::clamp(reductionAvg_, 0.0f, 60.0f) * 10.0f)), std::memory_order_relaxed);

        fft_.run(z_.data(), true);
        // Overlap-add the windowed result; olaRead_ is the oldest slot, which the oldest sample of this frame maps to.
        for (int j = 0; j < kFft; j++) {
            const int p = (olaRead_ + j) % kFft;
            ola_[p] += z_[j] * (win_[j] * 0.5f);
        }
        frames_++;
    }

    static float flushGain(float g) { return std::fabs(g) < 1e-12f ? 0.0f : g; }

    void hissGains(float gMin) {
        const bool learning = frames_ < kLearnFrames;
        int above = 0;
        for (int k = 0; k < kBins; k++) {
            float& s = smooth_[k];
            s = frames_ == 0 ? pow_[k] : 0.6f * s + 0.4f * pow_[k];
            float& n = noise_[k];
            if (learning) {
                n = frames_ == 0 ? s : n + (s - n) / static_cast<float>(frames_ + 1);  // a running average while learning
            } else if (s < n) {
                n = flushNoise(0.5f * n + 0.5f * s);
            } else {
                n = (std::min)(n * riseFactor_, s);
                if (s > 4.0f * n) { above++; }
            }
        }
        // The whole floor jumped up (a new station, the gain changed): learn it again rather than creep up to it.
        if (!learning) {
            jumpFrames_ = above > (kBins * 8) / 10 ? jumpFrames_ + 1 : 0;
            if (jumpFrames_ > 60) {
                for (int k = 0; k < kBins; k++) { noise_[k] = smooth_[k]; }
                jumpFrames_ = 0;
            }
        }
        // Decision-directed Wiener gain (Ephraim and Malah): the "a priori" signal-to-noise ratio leans on what the last frame
        // kept, so a lone noisy bin does not open the gate (no musical noise), while speech opens it at once.
        for (int k = 0; k < kBins; k++) {
            if (learning) { tmp_[k] = 1.0f; continue; }
            const float nest = noise_[k] * 1.3f * hissOver_;
            const float gamma = pow_[k] / nest;
            const float xi = 0.92f * cleanPrev_[k] / nest + 0.08f * (std::max)(gamma - 1.0f, 0.0f);
            tmp_[k] = (std::max)(xi / (1.0f + xi), gMin);
        }
    }

    static float flush2(float v) { return v < 1e-30f ? 0.0f : v; }

    static float flushNoise(float n) { return n < 1e-16f ? 1e-16f : n; }

    void notchGains() {
        // A slow average of every bin; a steady tone stays far above the bins around it, speech does not.
        for (int k = 0; k < kBins; k++) { tonal_[k] = detail::flush(tonal_[k] + 0.02f * (pow_[k] - tonal_[k])); }
        if (frames_ < 24) { return; }
        constexpr int kSpan = 8, kSkip = 2;
        // Prefix sums of the slow average, to take the mean of the bins around k, skipping the three nearest.
        prefix_[0] = 0.0f;
        for (int k = 0; k < kBins; k++) { prefix_[k + 1] = prefix_[k] + tonal_[k]; }
        auto sum = [&](int a, int b) {  // bins a..b inclusive, clipped
            a = (std::max)(a, 1); b = (std::min)(b, kBins - 1);
            return a > b ? 0.0f : prefix_[b + 1] - prefix_[a];
        };
        auto cnt = [&](int a, int b) { a = (std::max)(a, 1); b = (std::min)(b, kBins - 1); return a > b ? 0 : b - a + 1; };
        const float mean = prefix_[kBins] / kBins;  // a tone must matter against the whole spectrum, not stand out of a near-empty corner of it
        for (int k = 3; k < kBins - 1; k++) {
            const int n = cnt(k - kSpan, k - kSkip - 1) + cnt(k + kSkip + 1, k + kSpan);
            if (n == 0) { ratio_[k] = 0.0f; continue; }
            const float nbr = (sum(k - kSpan, k - kSkip - 1) + sum(k + kSkip + 1, k + kSpan)) / static_cast<float>(n) + 1e-18f;
            ratio_[k] = tonal_[k] > 0.1f * mean ? tonal_[k] / nbr : 0.0f;
            nbr_[k] = nbr;
        }
        constexpr float kTonal = 16.0f;  // 12 dB above the bins around it
        int strongest = 0;
        float strongestRatio = 0.0f;
        for (int k = 3; k < kBins - 1; k++) {
            if (ratio_[k] <= kTonal) { continue; }
            if (ratio_[k] > strongestRatio) { strongestRatio = ratio_[k]; strongest = k; }
            for (int d = -3; d <= 3; d++) {  // the tone and the bins its window leaks into
                const int b = k + d;
                if (b < 1 || b >= kBins || tonal_[b] < 2.0f * nbr_[b]) { continue; }
                const float g = (std::max)(std::sqrt((std::min)(1.0f, 0.4f * nbr_[b] / tonal_[b])), 0.03f);
                notchG_[b] = (std::min)(notchG_[b], g);
            }
        }
        notchHz_.store(strongest > 0 ? static_cast<int>(std::lround(strongest * sr_ / kFft)) : 0, std::memory_order_relaxed);
    }

    // ---- state ----------------------------------------------------------------------------------------------------------
    std::atomic<bool> enabled_{ false };
    std::atomic<int> hiss_{ 0 }, blank_{ 0 }, cut_{ 0 };
    std::atomic<bool> notch_{ false };
    std::atomic<int> reductionDbX10_{ 0 }, notchHz_{ 0 };
    std::atomic<uint32_t> clicks_{ 0 };

    double sr_ = 48000.0;
    bool wasBlank_ = false, wasSpectral_ = false, wasCut_ = false;
    int cutAppliedHz_ = -1;
    std::array<detail::BiquadCoef, 2> cutCoef_{};
    std::array<detail::Biquad, 2> cutL_{}, cutR_{};
    detail::ClickBlanker blankL_, blankR_;

    detail::Fft<kFft> fft_;
    std::array<float, kFft> win_{};
    std::array<float, kFft> inL_{}, inR_{};
    std::array<std::complex<float>, kFft> ola_{}, z_{};
    int inPos_ = 0, sinceFrame_ = 0, olaRead_ = 0;
    std::array<float, kBins> pow_{}, smooth_{}, noise_{}, tonal_{}, gain_{}, tmp_{}, ratio_{}, nbr_{}, notchG_{}, cleanPrev_{};
    std::array<float, kBins + 1> prefix_{};
    int frames_ = 0, jumpFrames_ = 0;
    float reductionAvg_ = 0.0f;
    float hissOver_ = 1.0f, hissFloor_ = 0.3f, riseFactor_ = 1.0f;
    bool hissOn_ = false, notchOn_ = false;
};

}  // namespace zeesdr::nr
