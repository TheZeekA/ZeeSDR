// SPDX-License-Identifier: GPL-3.0-or-later
#include "rs.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace lrpt {

namespace {

constexpr int kFcr = 112;  // first consecutive root, as a power of (alpha^kPrim)
constexpr int kPrim = 11;  // root step

struct Gf {
    std::array<uint8_t, 512> exp{};
    std::array<int, 256> log{};
    std::array<uint8_t, 33> gen{};  // highest degree first
    std::array<uint8_t, 256> toDual{}, fromDual{};
    Gf() {
        int x = 1;
        for (int i = 0; i < 255; i++) {
            exp[i] = static_cast<uint8_t>(x);
            log[x] = i;
            x <<= 1;
            if (x & 0x100) x ^= 0x187;
        }
        for (int i = 255; i < 512; i++) exp[i] = exp[i - 255];
        log[0] = -1;
        // g(x) = prod_{j=0}^{31} (x + alpha^(kPrim * (kFcr + j))); g[0] is the constant term while building
        std::array<uint8_t, 33> g{};
        g[0] = 1;
        int deg = 0;
        for (int j = 0; j < kRsParity; j++) {
            const uint8_t root = exp[(kPrim * (kFcr + j)) % 255];
            for (int k = deg + 1; k >= 0; k--) {
                const uint8_t hi = k > 0 ? g[k - 1] : 0;
                g[k] = static_cast<uint8_t>(hi ^ (k <= deg ? mul(g[k], root) : 0));
            }
            deg++;
        }
        for (int i = 0; i <= 32; i++) gen[i] = g[32 - i];
        // Berlekamp dual basis (CCSDS 131.0-B Annex F): input bit k selects tal[7 - k]
        static const uint8_t tal[8] = { 0x8d, 0xef, 0xec, 0x86, 0xfa, 0x99, 0xaf, 0x7b };
        for (int i = 0; i < 256; i++) {
            uint8_t v = 0;
            for (int k = 0; k < 8; k++)
                if (i & (1 << k)) v ^= tal[7 - k];
            toDual[i] = v;
            fromDual[v] = static_cast<uint8_t>(i);
        }
    }
    uint8_t mul(uint8_t a, uint8_t b) const { return (a && b) ? exp[log[a] + log[b]] : 0; }
};
const Gf& gf() {
    static const Gf g;
    return g;
}

uint8_t gdiv(const Gf& g, uint8_t a, uint8_t b) {  // b != 0
    if (!a) return 0;
    return g.exp[(g.log[a] - g.log[b] + 255) % 255];
}

}  // namespace

uint8_t gfExp(int i) { return gf().exp[((i % 255) + 255) % 255]; }
int gfLog(uint8_t x) { return gf().log[x]; }
const uint8_t* rsGenerator() { return gf().gen.data(); }
const uint8_t* rsToDualBasis() { return gf().toDual.data(); }
const uint8_t* rsFromDualBasis() { return gf().fromDual.data(); }

void rsEncode(uint8_t* cw) {
    const Gf& g = gf();
    uint8_t par[kRsParity] = {};
    for (int i = 0; i < kRsK; i++) {
        const uint8_t fb = static_cast<uint8_t>(cw[i] ^ par[0]);
        std::memmove(par, par + 1, kRsParity - 1);
        par[kRsParity - 1] = 0;
        if (fb)
            for (int j = 0; j < kRsParity; j++) par[j] ^= g.mul(fb, g.gen[j + 1]);
    }
    std::memcpy(cw + kRsK, par, kRsParity);
}

int rsDecode(uint8_t* cw) {
    const Gf& g = gf();
    // syndromes S_j = r(alpha^(kPrim * (kFcr + j))); cw[0] is the coefficient of x^254
    uint8_t S[kRsParity];
    bool clean = true;
    for (int j = 0; j < kRsParity; j++) {
        const uint8_t root = g.exp[(kPrim * (kFcr + j)) % 255];
        uint8_t acc = 0;
        for (int i = 0; i < kRsN; i++) acc = static_cast<uint8_t>(g.mul(acc, root) ^ cw[i]);
        S[j] = acc;
        if (acc) clean = false;
    }
    if (clean) return 0;

    // Berlekamp-Massey
    uint8_t lambda[kRsParity + 1] = { 1 }, prev[kRsParity + 1] = { 1 };
    int L = 0, m = 1;
    uint8_t b = 1;
    for (int n = 0; n < kRsParity; n++) {
        uint8_t d = S[n];
        for (int i = 1; i <= L; i++) d ^= g.mul(lambda[i], S[n - i]);
        if (d == 0) {
            m++;
            continue;
        }
        uint8_t tmp[kRsParity + 1];
        std::memcpy(tmp, lambda, sizeof tmp);
        const uint8_t coef = gdiv(g, d, b);
        for (int i = 0; i + m <= kRsParity; i++) lambda[i + m] ^= g.mul(coef, prev[i]);
        if (2 * L <= n) {
            L = n + 1 - L;
            std::memcpy(prev, tmp, sizeof prev);
            b = d;
            m = 1;
        } else {
            m++;
        }
    }
    if (L > kRsMaxErrors) return -1;

    // Chien search: an error at degree p when lambda(X^-1) = 0 with X = alpha^(kPrim * p)
    int pos[kRsMaxErrors + 1], cnt = 0;
    for (int p = 0; p < kRsN; p++) {
        const int e = (255 - (kPrim * p) % 255) % 255;  // exponent of X^-1
        uint8_t acc = 0;
        for (int i = L; i >= 0; i--) acc = static_cast<uint8_t>(g.mul(acc, g.exp[e]) ^ lambda[i]);
        if (acc == 0) {
            if (cnt >= kRsMaxErrors) return -1;
            pos[cnt++] = p;
        }
    }
    if (cnt != L) return -1;

    // omega(x) = S(x) * lambda(x) mod x^32
    uint8_t omega[kRsParity] = {};
    for (int i = 0; i < kRsParity; i++)
        for (int k = 0; k <= L && k <= i; k++) omega[i] ^= g.mul(lambda[k], S[i - k]);

    uint8_t fixedCw[kRsN];
    std::memcpy(fixedCw, cw, kRsN);
    for (int k = 0; k < cnt; k++) {
        const int p = pos[k];
        const int xlog = (kPrim * p) % 255;      // log X
        const int xinvLog = (255 - xlog) % 255;  // log X^-1
        uint8_t om = 0;
        for (int i = kRsParity - 1; i >= 0; i--) om = static_cast<uint8_t>(g.mul(om, g.exp[xinvLog]) ^ omega[i]);
        // lambda'(x) = sum over odd i of lambda_i x^(i-1)
        uint8_t den = 0;
        for (int i = 1; i <= L; i += 2) den ^= g.mul(lambda[i], g.exp[(xinvLog * (i - 1)) % 255]);
        if (den == 0) return -1;
        // e = X^(1 - fcr) * omega(X^-1) / lambda'(X^-1)
        const int scale = (((1 - kFcr) * xlog) % 255 + 255) % 255;
        const uint8_t val = g.mul(g.exp[scale], gdiv(g, om, den));
        fixedCw[kRsN - 1 - p] ^= val;
    }
    // verify: every syndrome of the corrected word must vanish
    for (int j = 0; j < kRsParity; j++) {
        const uint8_t root = g.exp[(kPrim * (kFcr + j)) % 255];
        uint8_t acc = 0;
        for (int i = 0; i < kRsN; i++) acc = static_cast<uint8_t>(g.mul(acc, root) ^ fixedCw[i]);
        if (acc) return -1;
    }
    std::memcpy(cw, fixedCw, kRsN);
    return cnt;
}

int rsDecodeInterleaved(uint8_t* vcdu) {
    int total = 0;
    bool bad = false;
    for (int b = 0; b < kRsInterleave; b++) {
        uint8_t cw[kRsN];
        for (int i = 0; i < kRsN; i++) cw[i] = vcdu[i * kRsInterleave + b];
        const int r = rsDecode(cw);
        if (r < 0) {
            bad = true;
            continue;
        }
        total += r;
        for (int i = 0; i < kRsN; i++) vcdu[i * kRsInterleave + b] = cw[i];
    }
    return bad ? -1 : total;
}

void rsEncodeInterleaved(uint8_t* vcdu) {
    for (int b = 0; b < kRsInterleave; b++) {
        uint8_t cw[kRsN] = {};
        for (int i = 0; i < kRsK; i++) cw[i] = vcdu[i * kRsInterleave + b];
        rsEncode(cw);
        for (int i = 0; i < kRsN; i++) vcdu[i * kRsInterleave + b] = cw[i];
    }
}

}  // namespace lrpt
