// SPDX-License-Identifier: GPL-3.0-or-later
#include "msumr.h"
#include <algorithm>
#include <cstring>

namespace lrpt {

namespace {
constexpr size_t kHeaderBytes = 14;
constexpr int kLoopPackets = 43;

int64_t floorDiv(int64_t a, int64_t b) {
    int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) q--;
    return q;
}
}  // namespace

ImageDrop parseImagePacket(const Packet& p, ImageStrip& out) {
    const std::vector<uint8_t>& d = p.data;
    if (d.size() <= kHeaderBytes) return ImageDrop::TooShort;
    const int mcuN = d[8];
    if (mcuN % kMcuPerPacket != 0 || mcuN > 13 * kMcuPerPacket) return ImageDrop::BadMcu;
    const int qt = d[9];
    const int dcac = d[10];
    const int qfm = (d[11] << 8) | d[12];
    if (qt != 0 || dcac != 0 || qfm != 0xFFF0) return ImageDrop::BadHeader;
    const int qf = d[13];
    if (qf < 1 || qf > 100) return ImageDrop::BadQuant;
    out.apid = p.apid;
    out.column = mcuN / kMcuPerPacket;
    out.seq = p.seq;
    out.blocks = decodeMcus(d.data() + kHeaderBytes, d.size() - kHeaderBytes, qf, out.pixels);
    return out.blocks > 0 ? ImageDrop::None : ImageDrop::NoBlocks;
}

void MsuMrImage::onPacket(const Packet& p) {
    if (p.apid < kFirstApid || p.apid >= kFirstApid + kChannels) return;
    ImageStrip s;
    if (parseImagePacket(p, s) != ImageDrop::None) {
        stats_.dropped++;
        return;
    }
    place(s, p.apid - kFirstApid, p, false);
}

bool MsuMrImage::flushLine(int c) {
    Chan& ch = ch_[c];
    if (!ch.open) return true;
    if (ch.rows + kLineRows > maxRows_) {
        if (resetting_) {  // the picture is ending anyway: the line that does not fit is dropped
            ch.open = false;
            return true;
        }
        return false;
    }
    sink_.rows(c, ch.line.data(), kLineRows);
    ch.rows += kLineRows;
    ch.lastFlushed = ch.curLine;
    ch.open = false;
    ch.colMask = 0;
    ch.line.fill(0);
    return true;
}

void MsuMrImage::startNewPicture() {
    if (resetting_) return;
    resetting_ = true;
    for (int c = 0; c < kChannels; c++) flushLine(c);
    sink_.newPicture();
    for (int c = 0; c < kChannels; c++) {
        Chan& ch = ch_[c];
        ch.have = false;
        ch.open = false;
        ch.rows = 0;
        ch.colMask = 0;
        ch.lastFlushed = -1;
        ch.line.fill(0);
    }
    stats_.newPictures++;
    resetting_ = false;
}

void MsuMrImage::place(const ImageStrip& s, int c, const Packet& p, bool retried) {
    Chan& ch = ch_[c];
    const int seq = p.seq & 0x3FFF;
    int64_t uw;
    if (!ch.have) {
        ch.have = true;
        ch.rollover = 0;
        ch.lastSeq = seq;
        uw = seq;
        ch.key0 = uw - s.column;
        ch.open = false;
        ch.lastFlushed = -1;
    } else {
        if (ch.lastSeq > seq && ch.lastSeq - seq > 8192) ch.rollover += 16384;
        ch.lastSeq = seq;
        uw = seq + ch.rollover;
    }
    const int64_t key = uw - s.column;
    const int64_t line = floorDiv(key - ch.key0 + kLoopPackets / 2, kLoopPackets);
    if (line <= ch.lastFlushed || (ch.open && line < ch.curLine)) {
        stats_.late++;
        return;
    }
    if (!ch.open || line > ch.curLine) {
        if (ch.open && !flushLine(c)) {  // cap: end the picture here, this packet starts the next one
            startNewPicture();
            if (!retried) place(s, c, p, true);
            return;
        }
        const int64_t gap = line - ch.lastFlushed - 1;
        if (gap > kMaxGapLines) {
            startNewPicture();
            if (!retried) place(s, c, p, true);
            return;
        }
        static const std::array<uint8_t, kImageWidth * kLineRows> kBlack{};
        for (int64_t g = 0; g < gap; g++) {
            if (ch.rows + kLineRows > maxRows_) {
                startNewPicture();
                if (!retried) place(s, c, p, true);
                return;
            }
            sink_.rows(c, kBlack.data(), kLineRows);
            ch.rows += kLineRows;
            stats_.filledLines++;
        }
        ch.lastFlushed = line - 1;
        ch.open = true;
        ch.curLine = line;
        ch.colMask = 0;
        ch.line.fill(0);
    }
    for (int r = 0; r < kLineRows; r++)
        std::memcpy(ch.line.data() + r * kImageWidth + s.column * kStripWidth, s.pixels + r * kStripWidth, kStripWidth);
    ch.colMask |= 1u << s.column;
    stats_.strips++;
}

void MsuMrImage::flush() {
    for (int c = 0; c < kChannels; c++)
        if (!flushLine(c)) startNewPicture();
}

void MsuMrImage::reset() {
    for (int c = 0; c < kChannels; c++) {
        Chan& ch = ch_[c];
        ch = Chan();
    }
}

int MsuMrImage::maxRowsSeen() const {
    int m = 0;
    for (const Chan& c : ch_) m = std::max(m, c.rows);
    return m;
}

uint32_t MsuMrImage::channelMask() const {
    uint32_t m = 0;
    for (int c = 0; c < kChannels; c++)
        if (ch_[c].rows > 0) m |= 1u << c;
    return m;
}

}  // namespace lrpt
