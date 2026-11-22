// SPDX-License-Identifier: GPL-3.0-or-later
// Analogue SSTV decoder core (ZeeSDR-own, Phase 4b Task 5). Pure code: no engine, no threads, no logging.
//
// Input is the FM discriminator's audio at 12 kS/s, so the SSTV tones (1100 to 2300 Hz) are an audio signal whose
// instantaneous frequency is what carries the picture. A carrier offset (Doppler) is a constant on the discriminator
// output and never reaches the tone band.
//   audio -> mix by 1700 Hz -> complex low-pass (+-900 Hz) -> z[n]; c[n] = z[n] * conj(z[n-1]); prefix sums of c.
//   The mean frequency of any window (fractional ends) is 1700 Hz + fs / (2 pi) * arg(sum of c over it): amplitude
//   weighted, so a weak or noisy stretch pulls the estimate less than a strong tone.
//   VIS: leader, break, leader, start bit, seven data bits, parity, stop (modes.h). Then per unit (a line, or a line
//   pair for PD): find the 1200 Hz sync pulse near where it should be (this follows clock drift and gives the slant
//   correction that costs nothing: each line is placed by its own sync), read each segment pixel by pixel, convert.
// Nothing here trusts the input: every index is bounded, every loop is bounded by the mode tables, noise cannot pass
// the VIS checks, and a lost signal ends the picture after 15 s of missing sync pulses.
#pragma once
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <functional>
#include <vector>
#include "modes.h"

namespace sstv {

struct Callbacks {
    std::function<void(const Mode&)> pictureStarted;         // a VIS code of a supported mode was heard
    std::function<void(const uint8_t* rgb, int rows)> rows;  // rows x kOutWidth x 3 bytes, in picture order
    std::function<void(int lines, bool complete)> pictureEnded;
    std::function<void()> unsupportedVis;                    // a well-formed VIS code of a mode we do not decode
};

class Decoder {
public:
    explicit Decoder(Callbacks cb) : cb_(std::move(cb)) {
        // Hamming-windowed sinc, cut-off 900 Hz: passes the mixed tone band (+-600 Hz), stops the image 2800 Hz away
        const double pi = 3.14159265358979323846;
        const double fc = 900.0 / kSampleRate;
        double sum = 0;
        for (int k = 0; k < kTaps; k++) {
            const double x = k - (kTaps - 1) / 2.0;
            const double s = std::abs(x) < 1e-9 ? 2 * fc : std::sin(2 * pi * fc * x) / (pi * x);
            taps_[k] = s * (0.54 - 0.46 * std::cos(2 * pi * k / (kTaps - 1)));
            sum += taps_[k];
        }
        for (double& t : taps_) t /= sum;
        reset();
    }

    void reset() {
        P_.assign(1, cd(0, 0));
        base_ = 0;
        std::fill(std::begin(buf_), std::end(buf_), cf(0, 0));
        bufPos_ = 0;
        zPrev_ = cf(0, 0);
        phase_ = 0;
        hopPos_ = 0;
        resetVis();
        pic_ = false;
        mode_ = nullptr;
        lines_ = 0;
    }

    void push(const float* x, size_t n) {
        for (size_t i = 0; i < n; i++) pushSample(std::isfinite(x[i]) ? x[i] : 0.0f);
        run();
        if (P_.size() > 160000) {  // keep the last 80 000 samples (6.7 s: more than a PD180 line pair)
            const size_t drop = P_.size() - 80000;
            P_.erase(P_.begin(), P_.begin() + static_cast<std::ptrdiff_t>(drop));
            base_ += static_cast<int64_t>(drop);
        }
    }

    // The picture in progress ends now (turn-off): the rows already given stay given.
    void abort() {
        if (pic_) endPicture(false);
    }

    bool inPicture() const { return pic_; }
    const Mode* mode() const { return mode_; }
    int lines() const { return lines_; }

private:
    using cf = std::complex<float>;
    using cd = std::complex<double>;
    static constexpr int kTaps = 41;
    static constexpr int kHop = 24;  // 2 ms
    static constexpr double kFs = kSampleRate;

    void pushSample(float x) {
        const double pi = 3.14159265358979323846;
        const float ph = static_cast<float>(phase_);
        phase_ += 2 * pi * 1700.0 / kFs;
        if (phase_ > 2 * pi) phase_ -= 2 * pi;
        buf_[bufPos_] = cf(x * std::cos(ph), -x * std::sin(ph));
        bufPos_ = (bufPos_ + 1) % kTaps;
        cf z(0, 0);
        for (int k = 0; k < kTaps; k++) z += static_cast<float>(taps_[k]) * buf_[(bufPos_ + kTaps - 1 - k) % kTaps];
        const cd c = cd(z) * std::conj(cd(zPrev_));
        zPrev_ = z;
        P_.push_back(P_.back() + c);
    }

    double head() const { return static_cast<double>(base_ + static_cast<int64_t>(P_.size()) - 1); }

    cd prefix(double x) const {
        const double idx = x - static_cast<double>(base_);
        if (idx <= 0) return P_.front();
        const double last = static_cast<double>(P_.size() - 1);
        if (idx >= last) return P_.back();
        const size_t i = static_cast<size_t>(idx);
        return P_[i] + (idx - static_cast<double>(i)) * (P_[i + 1] - P_[i]);
    }

    // Mean tone frequency over [a, b) in absolute sample positions; NaN when the window is not in memory or has no signal.
    double meanFreq(double a, double b) const {
        if (b - a < 1e-6 || a < static_cast<double>(base_) || b > head()) return std::nan("");
        const cd s = prefix(b) - prefix(a);
        if (std::abs(s) < 1e-12 * (b - a)) return std::nan("");
        return 1700.0 + kFs / (2 * 3.14159265358979323846) * std::arg(s);
    }

    static bool closeTo(double f, double target, double tol) { return std::isfinite(f) && std::abs(f - target) < tol; }

    // ---- VIS header ----
    enum class Vis { Search, Leader1, Break, Leader2, Wait };
    void resetVis() {
        vis_ = Vis::Search;
        run_ = 0;
        brkHops_ = 0;
        brkSeen1200_ = false;
    }

    void run() {
        for (;;) {
            if (pic_) {
                if (!stepUnit()) return;
            }
            else if (!stepVis()) {
                return;
            }
        }
    }

    bool stepVis() {
        if (vis_ == Vis::Wait) {
            if (head() < t0_ + 0.300 * kFs + 24) return false;
            evaluateVis();
            return true;
        }
        if (hopPos_ < static_cast<double>(base_)) hopPos_ = static_cast<double>(base_);
        if (hopPos_ + kHop > head()) return false;
        const double f = meanFreq(hopPos_, hopPos_ + kHop);
        const bool leader = closeTo(f, 1900, 90);
        switch (vis_) {
            case Vis::Search:
                run_ = leader ? run_ + 1 : 0;
                if (run_ >= 100) vis_ = Vis::Leader1;  // 200 ms of 1900 Hz
                break;
            case Vis::Leader1:
                if (!leader) {
                    vis_ = Vis::Break;
                    brkHops_ = 1;
                    brkSeen1200_ = closeTo(f, 1200, 160);
                }
                break;
            case Vis::Break:
                if (leader) {
                    if (brkSeen1200_ && brkHops_ >= 2) {
                        vis_ = Vis::Leader2;
                        run_ = 1;
                    }
                    else {
                        resetVis();
                    }
                }
                else if (++brkHops_ > 20) {  // a break lasts 10 ms
                    resetVis();
                }
                else if (closeTo(f, 1200, 160)) {
                    brkSeen1200_ = true;
                }
                break;
            case Vis::Leader2:
                if (leader) {
                    run_++;
                }
                else if (run_ >= 100) {
                    t0_ = hopPos_ + kHop * 0.5;  // the start bit begins about here
                    vis_ = Vis::Wait;
                }
                else {
                    resetVis();
                }
                break;
            default: break;
        }
        hopPos_ += kHop;
        return true;
    }

    void evaluateVis() {
        auto bitFreq = [&](int k) { return meanFreq(t0_ + (30.0 * k + 7.0) * kFs / 1000.0, t0_ + (30.0 * k + 23.0) * kFs / 1000.0); };
        bool ok = closeTo(bitFreq(0), 1200, 70) && closeTo(bitFreq(9), 1200, 70);  // start and stop
        int code = 0, ones = 0;
        for (int k = 1; ok && k <= 8; k++) {
            const double f = bitFreq(k);
            int bit;
            if (closeTo(f, 1100, 70)) bit = 1;
            else if (closeTo(f, 1300, 70)) bit = 0;
            else { ok = false; break; }
            if (k <= 7) code |= bit << (k - 1);
            ones += bit;
        }
        ok = ok && (ones % 2 == 0);  // even parity over the seven data bits and the parity bit
        const double after = t0_ + 0.300 * kFs;
        if (ok) {
            const Mode* m = modeForVis(code);
            if (m) {
                startPicture(*m, after);
                return;
            }
            if (cb_.unsupportedVis) cb_.unsupportedVis();
        }
        hopPos_ = ok ? after : t0_ + kHop;  // a valid-looking header of another mode is skipped whole
        resetVis();
    }

    // ---- picture ----
    void startPicture(const Mode& m, double imageStart) {
        mode_ = &m;
        pic_ = true;
        unit_ = 0;
        lines_ = 0;
        misses_ = 0;
        expected_ = imageStart;
        robotCr_.assign(160, 128);
        robotCb_.assign(160, 128);
        if (cb_.pictureStarted) cb_.pictureStarted(m);
    }

    void endPicture(bool complete) {
        const int lines = lines_;
        pic_ = false;
        mode_ = nullptr;
        hopPos_ = std::max(expected_, static_cast<double>(base_));
        resetVis();
        if (cb_.pictureEnded) cb_.pictureEnded(lines, complete);
    }

    // The start of the sync pulse (the 1200 Hz run nearest `expectedStart`), or NaN. The window from 0.15 L to 0.85 L
    // after p lies inside a pulse of length L (and reads 1200 Hz within 70 Hz) while p is within about 0.15 L of the
    // pulse start: the centre of that run of p is the pulse start. The first sync of a picture may merge with the 1200 Hz
    // stop bit of the VIS header before it, so there (`useEnd`) the end of the run is used instead.
    double findSync(double expectedStart, double lenMs, double winMs, bool useEnd) const {
        const double L = lenMs * kFs / 1000.0, W = winMs * kFs / 1000.0;
        double bestCentre = std::nan("");
        double bestDist = 1e18, runStart = 0;
        bool inRun = false;
        auto closeRun = [&](double endPos) {
            if (endPos - runStart + 1 < 0.1 * L) return;
            // The pulse is followed by the 1500 Hz porch, a 300 Hz jump, so the window's mean leaves the 70 Hz tolerance
            // when 23 % of it (0.163 L) is past the pulse end: the last good p is pulse end + 0.163 L - 0.85 L = start + 0.313 L.
            const double centre = useEnd ? endPos - 0.313 * L : (runStart + endPos) / 2;
            const double dist = std::abs(centre - expectedStart);
            if (dist < bestDist) {
                bestDist = dist;
                bestCentre = centre;
            }
        };
        double p = expectedStart - W;
        for (; p <= expectedStart + W; p += 1.0) {
            const double f = meanFreq(p + 0.15 * L, p + 0.85 * L);
            const bool ok = closeTo(f, 1200, 70);
            if (ok && !inRun) {
                inRun = true;
                runStart = p;
            }
            else if (!ok && inRun) {
                inRun = false;
                closeRun(p - 1.0);
            }
        }
        if (inRun) closeRun(p - 1.0);
        return bestCentre;
    }

    static uint8_t toByte(double v) { return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(v)), 0, 255)); }
    double toValue(double f) const { return std::isfinite(f) ? std::clamp((f - 1500.0) / 800.0 * 255.0, 0.0, 255.0) : 0.0; }

    void readSegment(const Segment& s, double unitStart, std::vector<double>& out) const {
        out.assign(static_cast<size_t>(s.pixels), 0.0);
        const double a = unitStart + s.startMs * kFs / 1000.0;
        const double w = s.lenMs * kFs / 1000.0 / s.pixels;
        for (int i = 0; i < s.pixels; i++) out[static_cast<size_t>(i)] = toValue(meanFreq(a + i * w, a + (i + 1) * w));
    }

    static void ycc(double y, double cb, double cr, uint8_t* rgb) {
        rgb[0] = toByte(y + 1.402 * (cr - 128));
        rgb[1] = toByte(y - 0.344136 * (cb - 128) - 0.714136 * (cr - 128));
        rgb[2] = toByte(y + 1.772 * (cb - 128));
    }

    bool stepUnit() {
        const Mode& m = *mode_;
        const double unitSamples = m.unitMs * kFs / 1000.0;
        if (head() < expected_ + unitSamples + 0.040 * kFs) return false;
        if (expected_ < static_cast<double>(base_)) {  // fell behind the memory (cannot happen with sane input): give up
            endPicture(false);
            return true;
        }
        double start = expected_;
        const double s = findSync(expected_ + m.syncStartMs * kFs / 1000.0, m.syncLenMs, unit_ == 0 ? 20.0 : 6.0, unit_ == 0);
        if (std::isfinite(s)) {
            start = s - m.syncStartMs * kFs / 1000.0;
            misses_ = 0;
        }
        else {
            misses_++;
        }
        decodeUnit(m, start);
        unit_++;
        lines_ += m.linesPerUnit;
        expected_ = start + unitSamples;
        if (misses_ * m.unitMs >= 15000.0) endPicture(false);  // no sync pulse for 15 s: the signal is gone
        else if (lines_ >= m.height) endPicture(true);
        return true;
    }

    void emit(const std::vector<uint8_t>& rgb, int rows) {
        if (cb_.rows) cb_.rows(rgb.data(), rows);
    }

    void decodeUnit(const Mode& m, double start) {
        std::vector<uint8_t> out;
        if (m.layout == Layout::Pd) {
            readSegment(m.seg[0], start, a_);
            readSegment(m.seg[1], start, b_);
            readSegment(m.seg[2], start, c_);
            readSegment(m.seg[3], start, d_);
            out.resize(2 * kOutWidth * 3);
            for (int x = 0; x < kOutWidth; x++) {
                ycc(a_[x], c_[x], b_[x], &out[3 * x]);                              // Y0, Cb, Cr
                ycc(d_[x], c_[x], b_[x], &out[3 * kOutWidth + 3 * x]);              // Y1, Cb, Cr
            }
            emit(out, 2);
        }
        else if (m.layout == Layout::RgbSequential) {
            readSegment(m.seg[0], start, a_);  // G
            readSegment(m.seg[1], start, b_);  // B
            readSegment(m.seg[2], start, c_);  // R
            out.resize(2 * kOutWidth * 3);
            for (int x = 0; x < kOutWidth; x++) {
                const int i = x / 2;
                const uint8_t px[3] = { toByte(c_[i]), toByte(a_[i]), toByte(b_[i]) };
                for (int k = 0; k < 3; k++) {
                    out[3 * x + k] = px[k];
                    out[3 * kOutWidth + 3 * x + k] = px[k];
                }
            }
            emit(out, 2);
        }
        else {  // Robot 36
            readSegment(m.seg[0], start, a_);  // Y
            readSegment(m.seg[1], start, b_);  // chroma, half width
            readSegment(m.seg[2], start, c_);  // separator
            const bool isCr = c_[0] < toValue(1900.0);  // 1500 Hz before R-Y, 2300 Hz before B-Y
            (isCr ? robotCr_ : robotCb_) = b_;
            out.resize(2 * kOutWidth * 3);
            for (int x = 0; x < kOutWidth; x++) {
                const int i = x / 2;
                ycc(a_[i], robotCb_[static_cast<size_t>(i / 2)], robotCr_[static_cast<size_t>(i / 2)], &out[3 * x]);
                for (int k = 0; k < 3; k++) out[3 * kOutWidth + 3 * x + k] = out[3 * x + k];
            }
            emit(out, 2);
        }
    }

    Callbacks cb_;
    double taps_[kTaps];
    cf buf_[kTaps];
    int bufPos_ = 0;
    cf zPrev_;
    double phase_ = 0;
    std::vector<cd> P_;  // P_[k] = sum of c[i] for i < k (absolute index base_ + k)
    int64_t base_ = 0;

    Vis vis_ = Vis::Search;
    int run_ = 0, brkHops_ = 0;
    bool brkSeen1200_ = false;
    double hopPos_ = 0, t0_ = 0;

    bool pic_ = false;
    const Mode* mode_ = nullptr;
    int unit_ = 0, lines_ = 0, misses_ = 0;
    double expected_ = 0;
    std::vector<double> a_, b_, c_, d_, robotCr_, robotCb_;
};

// 24 kS/s -> 12 kS/s: a 31-tap Hamming-windowed low-pass at 3.5 kHz, then every second sample.
class Decimator2 {
public:
    Decimator2() {
        const double pi = 3.14159265358979323846;
        const double fc = 3500.0 / 24000.0;
        double sum = 0;
        for (int k = 0; k < kTaps; k++) {
            const double x = k - (kTaps - 1) / 2.0;
            const double s = std::abs(x) < 1e-9 ? 2 * fc : std::sin(2 * pi * fc * x) / (pi * x);
            taps_[k] = static_cast<float>(s * (0.54 - 0.46 * std::cos(2 * pi * k / (kTaps - 1))));
            sum += taps_[k];
        }
        for (float& t : taps_) t = static_cast<float>(t / sum);
    }
    // Appends the 12 kS/s samples for `n` input samples to `out`
    void process(const float* in, size_t n, std::vector<float>& out) {
        for (size_t i = 0; i < n; i++) {
            hist_[pos_] = std::isfinite(in[i]) ? in[i] : 0.0f;
            pos_ = (pos_ + 1) % kTaps;
            if ((++count_ & 1) == 0) {
                float s = 0;
                for (int k = 0; k < kTaps; k++) s += taps_[k] * hist_[(pos_ + kTaps - 1 - k) % kTaps];
                out.push_back(s);
            }
        }
    }

private:
    static constexpr int kTaps = 31;
    float taps_[kTaps];
    float hist_[kTaps] = {};
    int pos_ = 0;
    uint64_t count_ = 0;
};

}  // namespace sstv
