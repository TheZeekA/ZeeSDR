// SPDX-License-Identifier: GPL-3.0-or-later
// HDLC framing for AX.25 (ZeeSDR-own, Phase 4b Task 8). Pure code.
//   bits (already NRZI-decoded) -> flag 0x7E detection -> bit unstuffing (a 0 after five 1s is dropped) -> bytes
//   (least significant bit first) -> CRC-16/X.25 check -> frame bytes without the CRC.
// Seven or more 1s in a row abort the frame. Frames under 18 or over 330 bytes (CRC included) are dropped and counted,
// and nothing here allocates more than 330 bytes per frame whatever arrives.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace aprs {

constexpr size_t kMinFrameBytes = 18;   // 7 + 7 address bytes, control, PID, 2 CRC bytes
constexpr size_t kMaxFrameBytes = 330;  // CRC included

// CRC-16/X.25: polynomial 0x1021 reflected (0x8408), initial 0xFFFF, final xor 0xFFFF. The check value of "123456789"
// is 0x906E (the published catalogue value). A frame carries it low byte first.
inline uint16_t crc16x25(const uint8_t* d, size_t n) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < n; i++) {
        crc ^= d[i];
        for (int b = 0; b < 8; b++) crc = (crc & 1) ? static_cast<uint16_t>((crc >> 1) ^ 0x8408) : static_cast<uint16_t>(crc >> 1);
    }
    return static_cast<uint16_t>(crc ^ 0xFFFF);
}

struct HdlcStats {
    uint64_t good = 0, badCrc = 0, tooShort = 0, tooLong = 0, aborted = 0;
};

class HdlcDecoder {
public:
    std::function<void(const uint8_t* frame, size_t n)> onFrame;  // CRC checked, CRC bytes removed

    void reset() {
        inFrame_ = false;
        clearFrame();
        ones_ = 0;
    }
    const HdlcStats& stats() const { return stats_; }

    void bit(int b) {
        if (b) {
            if (++ones_ >= 7) {  // abort or idle line: no frame in progress
                if (inFrame_) stats_.aborted++;
                inFrame_ = false;
                clearFrame();
                ones_ = 7;
                return;
            }
            push(1);
            return;
        }
        if (ones_ == 6) {  // flag: the 0 before it and its six 1s were pushed as data; take them back
            if (inFrame_) {
                if (nbits_ >= 7) nbits_ -= 7;
                endFrame();
            }
            inFrame_ = true;
            clearFrame();
            ones_ = 0;
            return;
        }
        if (ones_ == 5) {  // stuffed zero
            ones_ = 0;
            return;
        }
        push(0);
        ones_ = 0;
    }

private:
    void clearFrame() {
        nbits_ = 0;
        overflow_ = false;
        for (auto& b : buf_) b = 0;
    }
    void push(int b) {
        if (!inFrame_ || overflow_) return;
        if (nbits_ >= (kMaxFrameBytes + 1) * 8) {  // one byte too many is enough to know the frame is too long
            overflow_ = true;
            return;
        }
        if (b) buf_[nbits_ / 8] = static_cast<uint8_t>(buf_[nbits_ / 8] | (1u << (nbits_ % 8)));
        nbits_++;
    }
    void endFrame() {
        if (overflow_) {
            stats_.tooLong++;
            return;
        }
        if (nbits_ == 0) return;  // two flags in a row
        if (nbits_ % 8 != 0) {    // not a whole number of bytes
            stats_.badCrc++;
            return;
        }
        const size_t n = nbits_ / 8;
        if (n < kMinFrameBytes) {
            stats_.tooShort++;
            return;
        }
        if (n > kMaxFrameBytes) {
            stats_.tooLong++;
            return;
        }
        const uint16_t want = static_cast<uint16_t>(buf_[n - 2] | (buf_[n - 1] << 8));
        if (crc16x25(buf_, n - 2) != want) {
            stats_.badCrc++;
            return;
        }
        stats_.good++;
        if (onFrame) onFrame(buf_, n - 2);
    }

    HdlcStats stats_;
    bool inFrame_ = false, overflow_ = false;
    int ones_ = 0;
    size_t nbits_ = 0;
    uint8_t buf_[kMaxFrameBytes + 2] = {};
};

}  // namespace aprs
