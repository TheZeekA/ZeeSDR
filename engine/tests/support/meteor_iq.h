// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic Meteor-M baseband for module tests (Phase 4b): QPSK or OQPSK symbols pulse-shaped with a root raised cosine,
// at any sample rate (the symbol clock does not divide it), with a carrier offset and Gaussian noise. Pure code; every
// symbol comes from the test's own encoder (support/lrpt_encoder.h).
#pragma once
#include <cmath>
#include <complex>
#include <cstdint>
#include <random>
#include <vector>

namespace zeesdr::test {

// Root raised cosine impulse response at x = t / T (T = the symbol period), roll-off beta.
inline double rrc(double x, double beta) {
    const double pi = 3.14159265358979323846;
    if (std::abs(x) < 1e-9) return 1.0 + beta * (4.0 / pi - 1.0);
    if (std::abs(std::abs(x) - 1.0 / (4.0 * beta)) < 1e-9)
        return beta / std::sqrt(2.0) * ((1 + 2 / pi) * std::sin(pi / (4 * beta)) + (1 - 2 / pi) * std::cos(pi / (4 * beta)));
    return (std::sin(pi * x * (1 - beta)) + 4 * beta * x * std::cos(pi * x * (1 + beta))) /
           (pi * x * (1 - (4 * beta * x) * (4 * beta * x)));
}

// `soft` holds I, Q soft pairs (sign = the bit; the QPSK point is +-1/sqrt(2) on each axis). Returns the baseband at
// `fs` for the whole stream plus half a second of silence-plus-noise at the start. OQPSK delays Q by half a symbol.
inline std::vector<std::complex<float>> lrptQpskIq(const std::vector<int8_t>& soft, double symbolRate, double fs, double carrierHz,
                                                   double noiseSigma, uint32_t seed, bool oqpsk = false, double beta = 0.6) {
    const double pi = 3.14159265358979323846;
    const size_t nSyms = soft.size() / 2;
    const double T = 1.0 / symbolRate;
    const size_t lead = static_cast<size_t>(0.25 * fs);
    const size_t n = lead + static_cast<size_t>(static_cast<double>(nSyms + 16) * T * fs);
    std::vector<std::complex<float>> out(n);
    std::mt19937 rng(seed);
    std::normal_distribution<double> gauss(0.0, 1.0);
    const double amp = 0.35 * std::sqrt(0.5);
    const int span = 8;
    for (size_t i = 0; i < n; i++) {
        double re = 0, im = 0;
        if (i >= lead) {
            const double t = static_cast<double>(i - lead) / fs;
            const long k0 = static_cast<long>(std::floor(t / T));
            for (long k = k0 - span; k <= k0 + span + 1; k++) {
                if (k < 0 || static_cast<size_t>(k) >= nSyms) continue;
                const double ci = soft[2 * k] > 0 ? 1.0 : -1.0, cq = soft[2 * k + 1] > 0 ? 1.0 : -1.0;
                re += ci * rrc(t / T - static_cast<double>(k), beta);
                im += cq * rrc(t / T - static_cast<double>(k) - (oqpsk ? 0.5 : 0.0), beta);
            }
            re *= amp;
            im *= amp;
        }
        if (noiseSigma > 0) {
            re += gauss(rng) * noiseSigma;
            im += gauss(rng) * noiseSigma;
        }
        const double ph = 2 * pi * carrierHz * static_cast<double>(i) / fs;
        const double c = std::cos(ph), s = std::sin(ph);
        out[i] = std::complex<float>(static_cast<float>(re * c - im * s), static_cast<float>(re * s + im * c));
    }
    return out;
}

}  // namespace zeesdr::test
