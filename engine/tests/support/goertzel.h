// SPDX-License-Identifier: GPL-3.0-or-later
// Tone measurements for golden audio tests (header-only).
//  - tonePowerDb: power A^2/2 of the sinusoid at `hz` (Goertzel, Hann window) in dB, so a sine of amplitude 1
//    gives -3.01 dB.
//  - snrDb: signal-to-noise ratio of the tone at `hz` in the usual sense (IEEE 1241): DC, the tone and its
//    harmonics below sr/2 (up to the 10th) are fitted by least squares; SNR = tone power / power of what is left.
//    Harmonic distortion is not noise and is excluded (see sinadDb).
//  - sinadDb: signal to noise-and-distortion ratio: like snrDb but only DC and the tone are fitted, so harmonics
//    count against it.
//  - dominantToneHz: frequency of the strongest tone between loHz and hiHz (Goertzel scan, then refinement).
#pragma once
#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace zeesdr::test {

namespace detail {

// |X(hz)|^2 of x windowed by w (Goertzel), normalised so that a sine of amplitude A gives A^2/2 (with the
// window's coherent gain compensated).
inline double goertzelPower(const std::vector<float>& x, const std::vector<double>& w, double sr, double hz) {
    const double k = 2.0 * std::cos(2.0 * std::numbers::pi * hz / sr);
    double s1 = 0, s2 = 0, wsum = 0;
    for (size_t n = 0; n < x.size(); n++) {
        const double s0 = x[n] * w[n] + k * s1 - s2;
        s2 = s1;
        s1 = s0;
        wsum += w[n];
    }
    const double re = s1 - s2 * std::cos(2.0 * std::numbers::pi * hz / sr);
    const double im = s2 * std::sin(2.0 * std::numbers::pi * hz / sr);
    if (wsum <= 0) return 0;
    const double amp = 2.0 * std::sqrt(re * re + im * im) / wsum;
    return amp * amp / 2.0;
}

inline std::vector<double> hann(size_t n) {
    std::vector<double> w(n);
    for (size_t i = 0; i < n; i++) w[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / (n > 1 ? n - 1 : 1));
    return w;
}

// Least-squares fit of DC + cos/sin at hz*1..hz*harmonics. Returns {power of the fundamental, residual power}.
inline std::pair<double, double> fitTone(const std::vector<float>& x, double sr, double hz, int harmonics) {
    const size_t n = x.size();
    int h = 1;
    while (h < harmonics && (h + 1) * hz < sr / 2) h++;
    const int p = 1 + 2 * h;  // DC, then (cos, sin) per harmonic
    auto basis = [&](int j, size_t i) {
        if (j == 0) return 1.0;
        const int k = (j + 1) / 2;
        const double ph = 2.0 * std::numbers::pi * hz * k * static_cast<double>(i) / sr;
        return (j % 2) ? std::cos(ph) : std::sin(ph);
    };
    // Normal equations A c = b
    std::vector<double> a(p * p, 0.0), b(p, 0.0), row(p);
    for (size_t i = 0; i < n; i++) {
        for (int j = 0; j < p; j++) row[j] = basis(j, i);
        for (int j = 0; j < p; j++) {
            b[j] += row[j] * x[i];
            for (int k = j; k < p; k++) a[j * p + k] += row[j] * row[k];
        }
    }
    for (int j = 0; j < p; j++)
        for (int k = 0; k < j; k++) a[j * p + k] = a[k * p + j];
    // Gaussian elimination with partial pivoting
    for (int c = 0; c < p; c++) {
        int piv = c;
        for (int r = c + 1; r < p; r++)
            if (std::abs(a[r * p + c]) > std::abs(a[piv * p + c])) piv = r;
        if (a[piv * p + c] == 0) return {0, 1};
        if (piv != c) {
            for (int k = 0; k < p; k++) std::swap(a[c * p + k], a[piv * p + k]);
            std::swap(b[c], b[piv]);
        }
        for (int r = c + 1; r < p; r++) {
            const double f = a[r * p + c] / a[c * p + c];
            for (int k = c; k < p; k++) a[r * p + k] -= f * a[c * p + k];
            b[r] -= f * b[c];
        }
    }
    std::vector<double> coef(p);
    for (int r = p - 1; r >= 0; r--) {
        double s = b[r];
        for (int k = r + 1; k < p; k++) s -= a[r * p + k] * coef[k];
        coef[r] = s / a[r * p + r];
    }
    double sig = 0, res = 0;
    for (size_t i = 0; i < n; i++) {
        double fit = 0;
        for (int j = 0; j < p; j++) fit += coef[j] * basis(j, i);
        const double fund = coef[1] * basis(1, i) + coef[2] * basis(2, i);
        const double r = x[i] - fit;
        sig += fund * fund;
        res += r * r;
    }
    return {sig, res};
}

}  // namespace detail

inline double tonePowerDb(const std::vector<float>& mono, double sr, double hz) {
    if (mono.empty()) return -400;
    const double p = detail::goertzelPower(mono, detail::hann(mono.size()), sr, hz);
    return 10.0 * std::log10(p + 1e-40);
}

inline double snrDb(const std::vector<float>& mono, double sr, double hz) {
    if (mono.size() < 64) return -400;
    auto [sig, res] = detail::fitTone(mono, sr, hz, 10);
    return 10.0 * std::log10((sig + 1e-40) / (res + 1e-40));
}

inline double sinadDb(const std::vector<float>& mono, double sr, double hz) {
    if (mono.size() < 64) return -400;
    auto [sig, res] = detail::fitTone(mono, sr, hz, 1);
    return 10.0 * std::log10((sig + 1e-40) / (res + 1e-40));
}

inline double dominantToneHz(const std::vector<float>& mono, double sr, double loHz, double hiHz) {
    if (mono.empty()) return 0;
    const std::vector<double> w = detail::hann(mono.size());
    auto peak = [&](double lo, double hi, double step) {
        double best = lo, bestP = -1;
        for (double f = lo; f <= hi; f += step) {
            const double p = detail::goertzelPower(mono, w, sr, f);
            if (p > bestP) {
                bestP = p;
                best = f;
            }
        }
        return best;
    };
    const double coarse = peak(loHz, hiHz, 5.0);
    return peak(coarse - 5.0, coarse + 5.0, 0.1);
}

}  // namespace zeesdr::test
