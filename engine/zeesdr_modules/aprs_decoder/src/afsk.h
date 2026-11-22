// SPDX-License-Identifier: GPL-3.0-or-later
// AFSK 1200 baud (Bell 202) demodulator for APRS, ZeeSDR-own (Phase 4b Task 8). Pure code.
//
// Input is the FM discriminator's audio at 24 kS/s: 1200 Hz is the mark tone, 2200 Hz the space tone, 20 samples a bit.
// Two correlators (one tone each, a sliding window of exactly one bit) give the energy of each tone; the difference of
// the two energies, each scaled by its own slowly decaying peak (so a transmitter that pre-emphasises the high tone
// still decides fairly), is the bit decision. A digital phase-locked loop recovers the bit clock: it free-runs at 1200
// baud and every change of the decision nudges its phase towards the middle between two sampling instants, so a clock
// that is 200 ppm (or a few thousand ppm) off is followed. The output is the NRZI-decoded bit stream (no change of
// tone = 1, a change = 0), which is what HDLC wants (hdlc.h).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>

namespace aprs {

constexpr double kAudioRate = 24000.0;
constexpr int kSamplesPerBit = 20;

class AfskDemod {
public:
    std::function<void(int bit)> onBit;

    void reset() {
        *this = AfskDemod(onBit);
    }
    explicit AfskDemod(std::function<void(int)> cb = nullptr) : onBit(std::move(cb)) {}

    void push(const float* x, size_t n) {
        const double pi = 3.14159265358979323846;
        const double wm = 2 * pi * 1200.0 / kAudioRate, ws = 2 * pi * 2200.0 / kAudioRate;
        for (size_t i = 0; i < n; i++) {
            const double v = std::isfinite(x[i]) ? x[i] : 0.0;
            // products of this sample with both tones; the window sums drop the sample from one bit ago
            const double pm_c = v * std::cos(phM_), pm_s = v * std::sin(phM_);
            const double ps_c = v * std::cos(phS_), ps_s = v * std::sin(phS_);
            phM_ += wm;
            phS_ += ws;
            if (phM_ > 2 * pi) phM_ -= 2 * pi;
            if (phS_ > 2 * pi) phS_ -= 2 * pi;
            const int k = pos_;
            sumMc_ += pm_c - bMc_[k]; bMc_[k] = pm_c;
            sumMs_ += pm_s - bMs_[k]; bMs_[k] = pm_s;
            sumSc_ += ps_c - bSc_[k]; bSc_[k] = ps_c;
            sumSs_ += ps_s - bSs_[k]; bSs_[k] = ps_s;
            pos_ = (pos_ + 1) % kSamplesPerBit;
            if (++sinceRefresh_ >= 4096) refreshSums();
            const double em = sumMc_ * sumMc_ + sumMs_ * sumMs_;
            const double es = sumSc_ * sumSc_ + sumSs_ * sumSs_;
            peakM_ = std::max(em, peakM_ * 0.9998);
            peakS_ = std::max(es, peakS_ * 0.9998);
            const double d = em / (peakM_ + 1e-12) - es / (peakS_ + 1e-12);
            const int sign = d > 0 ? 1 : 0;
            // clock recovery: a change of decision happens mid-bit when the clock is right (the window straddles the
            // boundary), so pull the phase to 0.5 there; sampling is at the wrap
            if (sign != lastSign_) {
                phase_ += (0.5 - phase_) * 0.25;
            }
            lastSign_ = sign;
            phase_ += 1.0 / kSamplesPerBit;
            if (phase_ >= 1.0) {
                phase_ -= 1.0;
                const int bit = sign == prevTone_ ? 1 : 0;  // NRZI: no change = 1
                prevTone_ = sign;
                if (onBit) onBit(bit);
            }
        }
    }

private:
    void refreshSums() {  // the running sums are exact to ~1e-12 per sample; recompute now and then to stop any drift
        sumMc_ = sumMs_ = sumSc_ = sumSs_ = 0;
        for (int i = 0; i < kSamplesPerBit; i++) {
            sumMc_ += bMc_[i];
            sumMs_ += bMs_[i];
            sumSc_ += bSc_[i];
            sumSs_ += bSs_[i];
        }
        sinceRefresh_ = 0;
    }

    double phM_ = 0, phS_ = 0;
    double bMc_[kSamplesPerBit] = {}, bMs_[kSamplesPerBit] = {}, bSc_[kSamplesPerBit] = {}, bSs_[kSamplesPerBit] = {};
    double sumMc_ = 0, sumMs_ = 0, sumSc_ = 0, sumSs_ = 0;
    int pos_ = 0, sinceRefresh_ = 0;
    double peakM_ = 0, peakS_ = 0;
    int lastSign_ = 0, prevTone_ = 0;
    double phase_ = 0;
};

}  // namespace aprs
