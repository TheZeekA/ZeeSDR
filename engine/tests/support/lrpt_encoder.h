// SPDX-License-Identifier: GPL-3.0-or-later
// Test-side LRPT encoder (Phase 4b): packets -> M_PDU frames (VCDUs) -> Reed-Solomon -> randomiser -> marker ->
// convolutional code -> QPSK soft symbols, plus a baseline-JPEG style strip encoder (forward DCT, quantiser, Huffman)
// for the MSU-MR layer. It uses the production tables, so it proves the layers are consistent with each other, not
// that they match the satellite (Review Focus 5 of the plan); the hand-pinned literals in the tests and the real-pass
// hardware check are the evidence for that.
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>
#include "lrpt/cadu.h"
#include "lrpt/derand.h"
#include "lrpt/huffman_tables.h"
#include "lrpt/jpeg_dct.h"
#include "lrpt/mpdu.h"
#include "lrpt/msumr.h"
#include "lrpt/rs.h"
#include "lrpt/sync.h"
#include "lrpt/viterbi.h"

namespace lrpttest {

struct Pkt {
    uint16_t apid = 0;
    uint16_t seq = 0;
    std::vector<uint8_t> data;
};
using Vcdu = std::array<uint8_t, 1020>;

inline std::vector<uint8_t> packetBytes(const Pkt& p) {
    std::vector<uint8_t> b(6);
    b[0] = static_cast<uint8_t>((p.apid >> 8) & 7);
    b[1] = static_cast<uint8_t>(p.apid & 0xFF);
    b[2] = static_cast<uint8_t>(0xC0 | ((p.seq >> 8) & 0x3F));  // unsegmented
    b[3] = static_cast<uint8_t>(p.seq & 0xFF);
    const size_t len = p.data.size() - 1;
    b[4] = static_cast<uint8_t>(len >> 8);
    b[5] = static_cast<uint8_t>(len & 0xFF);
    b.insert(b.end(), p.data.begin(), p.data.end());
    return b;
}

// One frame from a zone of 882 bytes and a first header pointer.
inline Vcdu makeVcdu(const uint8_t* zone, int fhp, uint32_t counter, uint8_t vcid = lrpt::kImageVcid, uint16_t scid = 0x2B) {
    Vcdu v{};
    v[0] = static_cast<uint8_t>(0x40 | (scid >> 2));
    v[1] = static_cast<uint8_t>(((scid & 3) << 6) | (vcid & 0x3F));
    v[2] = static_cast<uint8_t>(counter >> 16);
    v[3] = static_cast<uint8_t>(counter >> 8);
    v[4] = static_cast<uint8_t>(counter);
    v[5] = 0;
    v[6] = v[7] = 0;
    v[8] = static_cast<uint8_t>((fhp >> 8) & 7);
    v[9] = static_cast<uint8_t>(fhp & 0xFF);
    std::copy(zone, zone + lrpt::kPacketZoneBytes, v.begin() + lrpt::kPacketZoneOffset);
    lrpt::rsEncodeInterleaved(v.data());
    return v;
}

// Packs packets into frames; the last frame is filled with an idle packet (APID 2047).
inline std::vector<Vcdu> makeVcdus(const std::vector<Pkt>& pkts, uint32_t firstCounter, uint8_t vcid = lrpt::kImageVcid) {
    std::vector<uint8_t> stream;
    std::vector<size_t> starts;
    for (const Pkt& p : pkts) {
        starts.push_back(stream.size());
        auto b = packetBytes(p);
        stream.insert(stream.end(), b.begin(), b.end());
    }
    const size_t zone = lrpt::kPacketZoneBytes;
    size_t rem = stream.size() % zone;
    if (rem != 0) {
        size_t pad = zone - rem;
        if (pad < 7) pad += zone;
        Pkt idle;
        idle.apid = 0x7FF;
        idle.data.assign(pad - 6, 0x55);
        starts.push_back(stream.size());
        auto b = packetBytes(idle);
        stream.insert(stream.end(), b.begin(), b.end());
    }
    std::vector<Vcdu> out;
    size_t si = 0;
    for (size_t f = 0; f * zone < stream.size(); f++) {
        const size_t lo = f * zone, hi = lo + zone;
        while (si < starts.size() && starts[si] < lo) si++;
        const int fhp = (si < starts.size() && starts[si] < hi) ? static_cast<int>(starts[si] - lo) : 2047;
        out.push_back(makeVcdu(stream.data() + lo, fhp, firstCounter + static_cast<uint32_t>(f), vcid));
    }
    return out;
}

struct Channel {
    int hypothesis = 0;     // the distortion applied to the symbols (the receiver must undo it)
    double noise = 0.0;     // standard deviation of Gaussian noise, in soft units (signal amplitude is 100)
    uint32_t seed = 1;
    size_t leadSyms = 0;    // random symbols before the first frame
    size_t tailSyms = 100;  // random symbols after the last frame
};

// CADUs (marker + randomised frame) -> convolutional code -> soft symbols (G1 then G2 per symbol).
inline std::vector<int8_t> encodeCadus(const std::vector<Vcdu>& frames, const Channel& ch = Channel()) {
    std::mt19937 rng(ch.seed);
    std::normal_distribution<double> gauss(0.0, 1.0);
    auto soft = [&](int bit) {
        double v = (bit ? 100.0 : -100.0) + (ch.noise > 0 ? gauss(rng) * ch.noise : 0.0);
        return static_cast<int8_t>(std::clamp(static_cast<int>(std::lround(v)), -127, 127));
    };
    auto junk = [&](size_t nSyms, std::vector<int8_t>& out) {
        for (size_t i = 0; i < nSyms * 2; i++) out.push_back(static_cast<int8_t>(static_cast<int>(rng() % 255) - 127));
    };
    std::vector<int8_t> clean;
    junk(ch.leadSyms, clean);
    uint32_t state = 0;
    for (const Vcdu& f : frames) {
        uint8_t bytes[lrpt::kFrameBytes];
        bytes[0] = 0x1A; bytes[1] = 0xCF; bytes[2] = 0xFC; bytes[3] = 0x1D;
        std::copy(f.begin(), f.end(), bytes + 4);
        lrpt::derandomise(bytes + 4, lrpt::kVcduBytes);
        std::vector<uint8_t> bits(lrpt::kFrameBytes * 8), coded(bits.size() * 2);
        for (size_t i = 0; i < lrpt::kFrameBytes; i++)
            for (int k = 0; k < 8; k++) bits[i * 8 + k] = (bytes[i] >> (7 - k)) & 1;
        lrpt::convEncode(bits.data(), bits.size(), coded.data(), state);
        for (uint8_t c : coded) clean.push_back(soft(c));
    }
    junk(ch.tailSyms, clean);
    std::vector<int8_t> out(clean.size());
    for (size_t i = 0; i + 1 < clean.size(); i += 2) lrpt::applyHypothesis(ch.hypothesis, clean[i], clean[i + 1], out[i], out[i + 1]);
    return out;
}

// ---- MSU-MR strip encoder ----

struct BitWriter {
    std::vector<uint8_t> bytes;
    int used = 0;
    void put(uint32_t value, int n) {
        for (int i = n - 1; i >= 0; i--) {
            if (used == 0) bytes.push_back(0);
            if ((value >> i) & 1u) bytes.back() = static_cast<uint8_t>(bytes.back() | (0x80 >> used));
            used = (used + 1) % 8;
        }
    }
};

inline int category(int v) {
    int a = std::abs(v), c = 0;
    while (a) { c++; a >>= 1; }
    return c;
}
inline uint32_t valueBits(int v, int cat) { return static_cast<uint32_t>(v >= 0 ? v : v + (1 << cat) - 1); }

inline void putAc(BitWriter& w, int run, int size, int value) {
    for (const auto& c : lrpt::kAcCodes)
        if (c.run == run && c.size == size) {
            w.put(c.code, c.len);
            if (size) w.put(valueBits(value, size), size);
            return;
        }
}

// Forward DCT of one 8 x 8 block of pixels, quantised, in zigzag order.
inline void forwardBlock(const uint8_t* px, int stride, const int* q, int out[64]) {
    const double pi = 3.14159265358979323846;
    double f[64];
    for (int v = 0; v < 8; v++)
        for (int u = 0; u < 8; u++) {
            double s = 0;
            for (int y = 0; y < 8; y++)
                for (int x = 0; x < 8; x++)
                    s += (px[y * stride + x] - 128.0) * std::cos((2 * x + 1) * u * pi / 16) * std::cos((2 * y + 1) * v * pi / 16);
            f[v * 8 + u] = 0.25 * (u ? 1 : std::sqrt(0.5)) * (v ? 1 : std::sqrt(0.5)) * s;
        }
    for (int k = 0; k < 64; k++) {
        const int r = lrpt::zigzagToRaster()[k];
        out[k] = static_cast<int>(std::lround(f[r] / q[r]));
    }
}

// Data of one image packet: the 14-byte header and the Huffman coded blocks of a strip (8 rows x 112 pixels).
inline std::vector<uint8_t> encodeStripData(const uint8_t* px, int column, int qf, uint32_t ms = 0) {
    std::vector<uint8_t> d = { 0, 0, uint8_t(ms >> 24), uint8_t(ms >> 16), uint8_t(ms >> 8), uint8_t(ms), 0, 0,
                               uint8_t(column * lrpt::kMcuPerPacket), 0, 0, 0xFF, 0xF0, uint8_t(qf) };
    int q[64];
    lrpt::quantTable(qf, q);
    BitWriter w;
    int lastDc = 0;
    for (int blk = 0; blk < lrpt::kMcuPerPacket; blk++) {
        int c[64];
        forwardBlock(px + blk * 8, lrpt::kStripWidth, q, c);
        const int diff = c[0] - lastDc;
        lastDc = c[0];
        const int cat = category(diff);
        w.put(lrpt::kDcCodes[cat].code, lrpt::kDcCodes[cat].len);
        if (cat) w.put(valueBits(diff, cat), cat);
        int last = 63;
        while (last > 0 && c[last] == 0) last--;
        int run = 0;
        for (int k = 1; k <= last; k++) {
            if (c[k] == 0) { run++; continue; }
            while (run > 15) { putAc(w, 15, 0, 0); run -= 16; }
            const int size = category(c[k]);
            putAc(w, run, size, c[k]);
            run = 0;
        }
        if (last < 63) putAc(w, 0, 0, 0);  // end of block
    }
    d.insert(d.end(), w.bytes.begin(), w.bytes.end());
    return d;
}

}  // namespace lrpttest
