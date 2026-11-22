// SPDX-License-Identifier: GPL-3.0-or-later
#include "sync.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include "derand.h"
#include "rs.h"

namespace lrpt {

namespace {

constexpr int kTemplateFirst = 6;   // marker bit 6 onwards depends only on marker bits
constexpr int kTemplateLen = 26;    // symbols 6..31
constexpr int kSearchThreshold = 60;  // percent, first marker of a candidate
constexpr int kVerifyThreshold = 45;  // percent, the two following markers
constexpr int kSlipThreshold = 55;
constexpr size_t kTailSyms = 48;      // symbols after the frame, so the traceback of its last bits is reliable
constexpr size_t kSlipMax = 4;
constexpr size_t kHistory = 16;       // symbols kept before the read position for slip recovery

struct Template {
    int8_t t0[kTemplateLen], t1[kTemplateLen];
    Template() {
        uint8_t bits[32], coded[64];
        for (int i = 0; i < 32; i++) bits[i] = static_cast<uint8_t>((kMarker >> (31 - i)) & 1u);
        uint32_t st = 0;
        convEncode(bits, 32, coded, st);
        for (int k = 0; k < kTemplateLen; k++) {
            t0[k] = coded[2 * (kTemplateFirst + k)] ? 1 : -1;
            t1[k] = coded[2 * (kTemplateFirst + k) + 1] ? 1 : -1;
        }
    }
};
const Template& tmpl() {
    static const Template t;
    return t;
}

int8_t neg(int8_t x) { return x == -128 ? 127 : static_cast<int8_t>(-x); }

}  // namespace

void applyHypothesis(int h, int8_t a, int8_t b, int8_t& oa, int8_t& ob) {
    if (h & 4) std::swap(a, b);
    switch (h & 3) {
        case 0: oa = a; ob = b; break;
        case 1: oa = neg(b); ob = a; break;
        case 2: oa = neg(a); ob = neg(b); break;
        default: oa = b; ob = neg(a); break;
    }
}

LinkDecoder::LinkDecoder(FrameFn onFrame) : onFrame_(std::move(onFrame)) {}

void LinkDecoder::reset() {
    buf_.clear();
    pos_ = 0;
    locked_ = false;
    misses_ = 0;
}

int LinkDecoder::score(const int8_t* p, int h, int& energy) const {
    const Template& t = tmpl();
    long sum = 0, en = 0;
    for (int k = 0; k < kTemplateLen; k++) {
        int8_t a, b;
        applyHypothesis(h, p[2 * k], p[2 * k + 1], a, b);
        sum += t.t0[k] * a + t.t1[k] * b;
        en += std::abs(static_cast<int>(a)) + std::abs(static_cast<int>(b));
    }
    energy = static_cast<int>(en);
    return en > 0 ? static_cast<int>(sum * 100 / en) : 0;
}

void LinkDecoder::push(const int8_t* soft, size_t n) {
    buf_.insert(buf_.end(), soft, soft + n);
    for (;;) {
        const size_t before = pos_;
        const bool wasLocked = locked_;
        if (locked_) decodeFrames();
        else search();
        if (pos_ == before && wasLocked == locked_) break;
    }
    compact();
}

void LinkDecoder::compact() {
    const size_t keep = kHistory * 2;
    if (pos_ > keep + (1u << 17)) {
        const size_t drop = pos_ - keep;
        buf_.erase(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(drop));
        pos_ -= drop;
    }
}

void LinkDecoder::search() {
    // needs offsets 0..8191 with markers 1 and 2 frames later
    const size_t need = (kFrameSyms + 2 * kFrameSyms + 32) * 2;
    if (buf_.size() - pos_ < need) return;
    const int8_t* base = buf_.data() + pos_;
    int bestH = -1, bestScore = 0;
    size_t bestO = 0;
    for (size_t o = 0; o < kFrameSyms; o++) {
        const int8_t* p0 = base + 2 * (o + kTemplateFirst);
        for (int h = 0; h < kHypotheses; h++) {
            int en;
            const int s0 = score(p0, h, en);
            if (s0 < kSearchThreshold) continue;
            int e1, e2;
            const int s1 = score(p0 + 2 * kFrameSyms, h, e1);
            if (s1 < kVerifyThreshold) continue;
            const int s2 = score(p0 + 4 * kFrameSyms, h, e2);
            if (s2 < kVerifyThreshold) continue;
            const int total = s0 + s1 + s2;
            if (total > bestScore) {
                bestScore = total;
                bestH = h;
                bestO = o;
            }
        }
    }
    if (bestH >= 0) {
        locked_ = true;
        hyp_ = bestH;
        misses_ = 0;
        pos_ += 2 * bestO;
        stats_.locks++;
        return;
    }
    pos_ += 2 * kFrameSyms;  // every offset of the dropped symbols was tried
}

void LinkDecoder::decodeFrames() {
    const size_t frameVals = kFrameSyms * 2;
    const size_t need = frameVals + (kTailSyms + kSlipMax) * 2;
    while (locked_ && buf_.size() - pos_ >= need) {
        // slip recovery: a missing or extra symbol moves the marker a little; look around the expected place
        {
            int en;
            const int s0 = score(buf_.data() + pos_ + 2 * kTemplateFirst, hyp_, en);
            if (s0 < kVerifyThreshold) {
                int bestScore = s0;
                int bestD = 0;
                for (int d = -static_cast<int>(kSlipMax); d <= static_cast<int>(kSlipMax); d++) {
                    if (d == 0) continue;
                    const long off = static_cast<long>(pos_) + 2L * (kTemplateFirst + d);
                    if (off < 0) continue;
                    const int s = score(buf_.data() + off, hyp_, en);
                    if (s > bestScore && s >= kSlipThreshold) {
                        bestScore = s;
                        bestD = d;
                    }
                }
                if (bestD != 0 && static_cast<long>(pos_) + 2L * bestD >= 0) pos_ = static_cast<size_t>(static_cast<long>(pos_) + 2L * bestD);
            }
        }
        if (buf_.size() - pos_ < frameVals + kTailSyms * 2) break;
        const size_t nSyms = kFrameSyms + kTailSyms;
        tmp_.resize(nSyms * 2);
        const int8_t* src = buf_.data() + pos_;
        for (size_t i = 0; i < nSyms; i++) applyHypothesis(hyp_, src[2 * i], src[2 * i + 1], tmp_[2 * i], tmp_[2 * i + 1]);
        bits_.resize(nSyms);
        viterbi_.decode(tmp_.data(), nSyms, bits_.data());
        uint8_t bytes[kFrameBytes];
        for (size_t i = 0; i < kFrameBytes; i++) {
            uint8_t b = 0;
            for (int k = 0; k < 8; k++) b = static_cast<uint8_t>((b << 1) | bits_[i * 8 + k]);
            bytes[i] = b;
        }
        uint32_t marker = (uint32_t(bytes[0]) << 24) | (uint32_t(bytes[1]) << 16) | (uint32_t(bytes[2]) << 8) | bytes[3];
        const int markerErrors = std::popcount(marker ^ kMarker);
        const bool markerOk = markerErrors <= 6;
        derandomise(bytes + 4, kVcduBytes);
        const int rs = rsDecodeInterleaved(bytes + 4);
        if (rs >= 0) {
            stats_.framesGood++;
            if (rs > 0) stats_.framesRepaired++;
            Frame f;
            std::memcpy(f.vcdu, bytes + 4, kVcduBytes);
            f.corrected = rs;
            f.hypothesis = hyp_;
            if (onFrame_) onFrame_(f);
        } else {
            stats_.framesBad++;
        }
        if (!markerOk) stats_.markerMisses++;
        if (markerOk || rs >= 0) {
            misses_ = 0;
        } else if (++misses_ >= kDropMisses) {
            locked_ = false;
            stats_.losses++;
            misses_ = 0;
        }
        pos_ += frameVals;
    }
}

}  // namespace lrpt
