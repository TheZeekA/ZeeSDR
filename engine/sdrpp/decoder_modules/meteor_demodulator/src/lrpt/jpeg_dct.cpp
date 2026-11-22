// SPDX-License-Identifier: GPL-3.0-or-later
#include "jpeg_dct.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#include "huffman_tables.h"

namespace lrpt {

namespace {

// T.81 Table K.1 luminance quantisation table, raster order
constexpr int kBaseQ[64] = { 16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56,
                             14, 17, 22, 29, 51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92,
                             49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99 };

// zigzag order: index k -> raster position (T.81 Figure A.6)
constexpr uint8_t kZz[64] = { 0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48,
                              41, 34, 27, 20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22,
                              15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };

struct AcLookup {
    std::vector<int16_t> idx;  // indexed by the next 16 bits
    AcLookup() : idx(65536, -1) {
        for (int i = 0; i < 162; i++) {
            const AcCode& c = kAcCodes[i];
            const uint32_t base = static_cast<uint32_t>(c.code) << (16 - c.len);
            const uint32_t span = 1u << (16 - c.len);
            for (uint32_t k = 0; k < span; k++) idx[base + k] = static_cast<int16_t>(i);
        }
    }
};
const AcLookup& acLookup() {
    static const AcLookup t;
    return t;
}

struct Cosines {
    float c[8][8];  // c[x][u] = C(u) / 2 * cos((2x + 1) u pi / 16)
    Cosines() {
        const double pi = 3.14159265358979323846;
        for (int x = 0; x < 8; x++)
            for (int u = 0; u < 8; u++)
                c[x][u] = static_cast<float>((u == 0 ? std::sqrt(0.5) : 1.0) * 0.5 * std::cos((2 * x + 1) * u * pi / 16.0));
    }
};
const Cosines& cosines() {
    static const Cosines t;
    return t;
}

class Bits {
public:
    Bits(const uint8_t* d, size_t n) : d_(d), nbits_(n * 8) {}
    size_t left() const { return nbits_ - pos_; }
    uint32_t peek16() const {  // next 16 bits, zero padded past the end
        uint32_t v = 0;
        for (int i = 0; i < 3; i++) {
            const size_t byte = pos_ / 8 + i;
            v = (v << 8) | (byte < nbits_ / 8 ? d_[byte] : 0u);
        }
        return (v >> (8 - (pos_ % 8))) & 0xFFFFu;
    }
    void skip(size_t n) { pos_ += n; }
    bool read(int n, int32_t& out) {  // n <= 16
        if (static_cast<size_t>(n) > left()) return false;
        out = static_cast<int32_t>(peek16() >> (16 - n));
        pos_ += n;
        return true;
    }

private:
    const uint8_t* d_;
    size_t nbits_;
    size_t pos_ = 0;
};

int32_t extend(int32_t v, int size) { return size == 0 ? 0 : (v < (1 << (size - 1)) ? v - ((1 << size) - 1) : v); }

}  // namespace

void quantTable(int qf, int out[64]) {
    float f = (qf >= 20 && qf < 50) ? 5000.0f / static_cast<float>(qf) : 200.0f - 2.0f * static_cast<float>(qf);
    for (int i = 0; i < 64; i++) out[i] = std::max(1, static_cast<int>(f / 100.0f * static_cast<float>(kBaseQ[i]) + 0.5f));
}

const uint8_t* zigzagToRaster() { return kZz; }

void idct8x8(const float coef[64], uint8_t out[64]) {
    const Cosines& cs = cosines();
    float tmp[64];
    for (int v = 0; v < 8; v++)  // rows of coefficients -> horizontal
        for (int x = 0; x < 8; x++) {
            float s = 0;
            for (int u = 0; u < 8; u++) s += cs.c[x][u] * coef[v * 8 + u];
            tmp[v * 8 + x] = s;
        }
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            float s = 0;
            for (int v = 0; v < 8; v++) s += cs.c[y][v] * tmp[v * 8 + x];
            const int p = static_cast<int>(std::lround(s)) + 128;
            out[y * 8 + x] = static_cast<uint8_t>(std::clamp(p, 0, 255));
        }
}

int decodeMcus(const uint8_t* data, size_t n, int qf, uint8_t* pixels) {
    std::fill(pixels, pixels + kStripPixels, uint8_t(0));
    int q[64];
    quantTable(qf, q);
    const AcLookup& ac = acLookup();
    Bits bits(data, n);
    int32_t lastDc = 0;
    int done = 0;
    for (int blk = 0; blk < kMcuPerPacket; blk++) {
        float coef[64] = {};
        // DC: category code, then `category` value bits
        const uint32_t pk = bits.peek16();
        int cat = -1;
        for (int c = 0; c < 12; c++) {
            const DcCode& d = kDcCodes[c];
            if ((pk >> (16 - d.len)) == d.code && bits.left() >= d.len) {
                cat = c;
                break;
            }
        }
        if (cat < 0) break;
        bits.skip(kDcCodes[cat].len);
        int32_t raw = 0;
        if (!bits.read(cat, raw)) break;
        lastDc += extend(raw, cat);
        coef[0] = static_cast<float>(lastDc) * static_cast<float>(q[0]);
        // AC
        bool ok = true;
        int k = 1;
        while (k < 64) {
            const int16_t i = ac.idx[bits.peek16()];
            if (i < 0 || bits.left() < kAcCodes[i].len) {
                ok = false;
                break;
            }
            const AcCode& c = kAcCodes[i];
            bits.skip(c.len);
            if (c.run == 0 && c.size == 0) break;  // end of block
            if (c.run == 15 && c.size == 0) {      // 16 zeros
                k += 16;
                continue;
            }
            k += c.run;
            int32_t v = 0;
            if (k > 63 || !bits.read(c.size, v)) {
                ok = false;
                break;
            }
            const int r = kZz[k];
            coef[r] = static_cast<float>(extend(v, c.size)) * static_cast<float>(q[r]);
            k++;
        }
        if (!ok) break;
        uint8_t px[64];
        idct8x8(coef, px);
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++) pixels[y * kStripWidth + blk * 8 + x] = px[y * 8 + x];
        done++;
    }
    return done;
}

}  // namespace lrpt
