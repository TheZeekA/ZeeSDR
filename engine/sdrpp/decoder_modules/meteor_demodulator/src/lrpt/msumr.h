// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4b Task 2: the Meteor-M MSU-MR image layer. APIDs 64-69 carry the six channels. One packet holds 14 blocks
// of 8 x 8 pixels (a strip of 8 rows x 112 pixels); 14 packets side by side make one 8-row line of 1 568 pixels.
//
// Packet data layout (after the 6-byte CCSDS primary header), per the community notes and SatDump's meteor_support:
//   0-1 day, 2-5 milliseconds of day, 6-7 microseconds, 8 MCU number (0, 14, ... 182: the strip's column x 14),
//   9 quantisation table id (0), 10 DC/AC table ids (0, 0), 11-12 0xFFF0, 13 quality factor, 14.. Huffman data.
// Where a packet sits in the picture: the packets of one APID repeat every 43 packets (14 per channel x 3 channels
// plus one telemetry packet), so "sequence count minus the strip's column" advances by 43 per line.
//
// Everything here is untrusted. A packet that fails a check is dropped and counted. A jump of more than 32 lines
// (256 rows) starts a new picture instead of allocating black rows; a picture ends at the row cap.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include "jpeg_dct.h"
#include "mpdu.h"

namespace lrpt {

constexpr int kImageWidth = 1568;      // 14 strips of 112 pixels
constexpr int kLineRows = 8;
constexpr int kMaxGapLines = 32;       // gaps up to this are black-filled
constexpr int kDefaultMaxRows = 8192;
constexpr int kFirstApid = 64;
constexpr int kChannels = 6;

struct ImageStrip {
    int apid = 0;
    int column = 0;       // 0-13
    int blocks = 0;       // blocks decoded (partial strips keep their black remainder)
    uint16_t seq = 0;
    uint8_t pixels[kStripPixels] = {};
};

enum class ImageDrop { None, TooShort, BadHeader, BadQuant, BadMcu, NoBlocks };

// Validates and decodes one image packet.
ImageDrop parseImagePacket(const Packet& p, ImageStrip& out);

class MsuMrImage {
public:
    class Sink {
    public:
        virtual ~Sink() = default;
        virtual void newPicture() = 0;                                              // every channel starts again
        virtual void rows(int channel, const uint8_t* px, int nRows) = 0;           // channel 0-5, nRows x 1568 pixels
    };
    struct Stats {
        uint64_t strips = 0;       // placed
        uint64_t dropped = 0;      // failed a check
        uint64_t late = 0;         // behind the line already written
        uint64_t newPictures = 0;  // gap or cap
        uint64_t filledLines = 0;
    };

    explicit MsuMrImage(Sink& sink, int maxRows = kDefaultMaxRows) : sink_(sink), maxRows_(maxRows) {}
    void onPacket(const Packet& p);
    // Writes the lines still open (end of a pass, idle, turn off). The next packet continues after them.
    void flush();
    // Forgets everything without writing (a new enable).
    void reset();
    void setMaxRows(int rows) { maxRows_ = rows; }
    const Stats& stats() const { return stats_; }
    int rows(int channel) const { return ch_[channel].rows; }
    int maxRowsSeen() const;
    uint32_t channelMask() const;  // bit c set when channel c has rows

private:
    struct Chan {
        bool have = false;
        int64_t key0 = 0;
        int64_t rollover = 0;
        int lastSeq = 0;
        bool open = false;
        int64_t curLine = 0;
        int64_t lastFlushed = -1;
        uint32_t colMask = 0;
        int rows = 0;
        std::array<uint8_t, kImageWidth * kLineRows> line{};
    };
    void place(const ImageStrip& s, int c, const Packet& p, bool retried);
    bool flushLine(int c);  // false when the cap was reached (the line is not written)
    void startNewPicture();

    Sink& sink_;
    int maxRows_;
    Chan ch_[kChannels];
    Stats stats_;
    bool resetting_ = false;
};

}  // namespace lrpt
