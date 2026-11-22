// SPDX-License-Identifier: GPL-3.0-or-later
// Test-side SSTV encoder (Phase 4b Task 5). Writes the numbers of the public mode tables itself (it does not include
// engine/zeesdr_modules/sstv_decoder/src/modes.h), so a typo in either shows up as a failed round trip. It renders a
// synthetic test card, never a real picture. Audio is 12 kS/s; fmModulate() turns it into baseband IQ.
#pragma once
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <vector>

namespace sstvtest {

constexpr double kFs = 12000.0;
constexpr double kPi = 3.14159265358979323846;

struct Img {
    int w = 0, h = 0;
    std::vector<uint8_t> rgb;  // w x h x 3
    const uint8_t* px(int x, int y) const { return &rgb[(static_cast<size_t>(y) * w + x) * 3]; }
};

// R: a smooth left-to-right ramp; G: bands of 16 rows; B: bands of 32 rows. Chroma is constant over pairs of rows.
inline Img testCard(int w, int h) {
    Img im;
    im.w = w;
    im.h = h;
    im.rgb.resize(static_cast<size_t>(w) * h * 3);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t* p = &im.rgb[(static_cast<size_t>(y) * w + x) * 3];
            p[0] = static_cast<uint8_t>(30 + x * 190 / (w - 1));
            p[1] = static_cast<uint8_t>(50 + 50 * ((y / 16) % 4));
            p[2] = static_cast<uint8_t>(((y / 32) % 2) ? 190 : 70);
        }
    return im;
}

struct Tone {
    double hz, ms;
};

class Builder {
public:
    void tone(double hz, double ms) { t_.push_back({ hz, ms }); }
    // n pixels over ms, each pixel the frequency of its value 0..255
    void pixels(const std::vector<double>& v, double ms) {
        for (double x : v) tone(1500.0 + x / 255.0 * 800.0, ms / static_cast<double>(v.size()));
    }
    std::vector<float> render(double amp = 0.6) const {
        double total = 0;
        for (const Tone& t : t_) total += t.ms;
        const size_t n = static_cast<size_t>(total * kFs / 1000.0) + static_cast<size_t>(0.25 * kFs);  // a quarter second of silence after the last tone (a decoder needs a little signal past the last line)
        std::vector<float> out(n);
        size_t idx = 0;
        double end = t_.empty() ? 0 : t_[0].ms, ph = 0;
        for (size_t i = 0; i < n; i++) {
            const double ms = static_cast<double>(i) * 1000.0 / kFs;
            while (ms >= end && idx + 1 < t_.size()) end += t_[++idx].ms;
            if (ms >= end) {  // past the last tone
                out[i] = 0.0f;
                continue;
            }
            ph += 2 * kPi * t_[idx].hz / kFs;
            out[i] = static_cast<float>(amp * std::sin(ph));
        }
        return out;
    }

private:
    std::vector<Tone> t_;
};

inline void vis(Builder& b, int code, bool badParity = false) {
    b.tone(1900, 300);
    b.tone(1200, 10);
    b.tone(1900, 300);
    b.tone(1200, 30);
    int ones = 0;
    for (int i = 0; i < 7; i++) {
        const int bit = (code >> i) & 1;
        ones += bit;
        b.tone(bit ? 1100 : 1300, 30);
    }
    const int parity = (ones & 1) ^ (badParity ? 1 : 0);
    b.tone(parity ? 1100 : 1300, 30);
    b.tone(1200, 30);
}

inline double luma(const uint8_t* p) { return 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]; }
inline double cb(const uint8_t* p) { return 128 + (-0.168736 * p[0] - 0.331264 * p[1] + 0.5 * p[2]); }
inline double cr(const uint8_t* p) { return 128 + (0.5 * p[0] - 0.418688 * p[1] - 0.081312 * p[2]); }

inline std::vector<double> row(const Img& im, int y, int sub, double (*f)(const uint8_t*)) {
    std::vector<double> v;
    for (int x = 0; x < im.w; x += sub) {
        double s = 0;
        for (int k = 0; k < sub; k++) s += f(im.px(x + k, y));
        v.push_back(std::clamp(s / sub, 0.0, 255.0));
    }
    return v;
}
inline double rr(const uint8_t* p) { return p[0]; }
inline double gg(const uint8_t* p) { return p[1]; }
inline double bb(const uint8_t* p) { return p[2]; }

// `lines` limits how many picture lines are sent (a short, truncated picture for tests that do not need all of it).
inline std::vector<float> martinM1(const Img& im, int lines, int visCode = 44) {
    Builder b;
    b.tone(0, 500);  // 0 Hz = silence-ish lead (a tone far outside the band)
    vis(b, visCode);
    for (int y = 0; y < lines; y++) {
        b.tone(1200, 4.862);
        b.tone(1500, 0.572);
        b.pixels(row(im, y, 1, gg), 146.432);
        b.tone(1500, 0.572);
        b.pixels(row(im, y, 1, bb), 146.432);
        b.tone(1500, 0.572);
        b.pixels(row(im, y, 1, rr), 146.432);
        b.tone(1500, 0.572);
    }
    return b.render();
}

inline std::vector<float> scottieS1(const Img& im, int lines, int visCode = 60) {
    Builder b;
    b.tone(0, 500);
    vis(b, visCode);
    for (int y = 0; y < lines; y++) {
        b.tone(1500, 1.5);
        b.pixels(row(im, y, 1, gg), 138.24);
        b.tone(1500, 1.5);
        b.pixels(row(im, y, 1, bb), 138.24);
        b.tone(1200, 9.0);
        b.tone(1500, 1.5);
        b.pixels(row(im, y, 1, rr), 138.24);
    }
    return b.render();
}

inline std::vector<float> robot36(const Img& im, int lines, int visCode = 8) {
    Builder b;
    b.tone(0, 500);
    vis(b, visCode);
    for (int y = 0; y < lines; y++) {
        b.tone(1200, 9.0);
        b.tone(1500, 3.0);
        b.pixels(row(im, y, 1, luma), 88.0);
        const bool even = (y % 2) == 0;
        b.tone(even ? 1500 : 2300, 4.5);
        b.tone(1900, 1.5);
        b.pixels(row(im, y, 2, even ? cr : cb), 44.0);
    }
    return b.render();
}

// PD120 and PD180 differ only in the scan time
inline std::vector<float> pd(const Img& im, int lines, double scanMs, int visCode) {
    Builder b;
    b.tone(0, 500);
    vis(b, visCode);
    for (int y = 0; y + 1 < lines + 1 && y < lines; y += 2) {
        b.tone(1200, 20.0);
        b.tone(1500, 2.08);
        b.pixels(row(im, y, 1, luma), scanMs);
        // chroma is the average of the two rows of the pair
        std::vector<double> r0 = row(im, y, 1, cr), r1 = row(im, y + 1, 1, cr), c0 = row(im, y, 1, cb), c1 = row(im, y + 1, 1, cb);
        for (size_t i = 0; i < r0.size(); i++) {
            r0[i] = (r0[i] + r1[i]) / 2;
            c0[i] = (c0[i] + c1[i]) / 2;
        }
        b.pixels(r0, scanMs);
        b.pixels(c0, scanMs);
        b.pixels(row(im, y + 1, 1, luma), scanMs);
    }
    return b.render();
}
inline std::vector<float> pd120(const Img& im, int lines, int visCode = 95) { return pd(im, lines, 121.6, visCode); }
inline std::vector<float> pd180(const Img& im, int lines, int visCode = 97) { return pd(im, lines, 183.04, visCode); }

// Baseband IQ of an FM carrier at `offsetHz` modulated by `audio` (12 kS/s) with `devHz` peak deviation, at `fs` (a
// multiple of 12 000). Plus a lead and a tail of unmodulated carrier.
inline std::vector<std::complex<float>> fmModulate(const std::vector<float>& audio, double fs, double offsetHz, double devHz,
                                                   double noiseSigma = 0, unsigned seed = 1) {
    const int up = static_cast<int>(fs / kFs);
    std::vector<std::complex<float>> out;
    out.reserve(audio.size() * up);
    double ph = 0;
    uint32_t s = seed;
    auto rnd = [&]() {  // cheap Gaussian-ish noise: the sum of 4 uniforms
        double a = 0;
        for (int k = 0; k < 4; k++) {
            s = s * 1664525u + 1013904223u;
            a += (static_cast<double>(s >> 8) / 16777216.0 - 0.5);
        }
        return a * 1.7320508;  // unit variance
    };
    for (float a : audio)
        for (int k = 0; k < up; k++) {
            ph += 2 * kPi * (offsetHz + devHz * a) / fs;
            if (ph > 2 * kPi) ph -= 2 * kPi;
            if (ph < -2 * kPi) ph += 2 * kPi;
            std::complex<float> z(static_cast<float>(0.5 * std::cos(ph)), static_cast<float>(0.5 * std::sin(ph)));
            if (noiseSigma > 0) z += std::complex<float>(static_cast<float>(rnd() * noiseSigma), static_cast<float>(rnd() * noiseSigma));
            out.push_back(z);
        }
    return out;
}

}  // namespace sstvtest
