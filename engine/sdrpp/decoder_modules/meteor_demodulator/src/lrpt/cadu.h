// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4b Task 1: the VCDU inside a CADU (CCSDS 732.0-B AOS space data link, as Meteor-M uses it). The frame the
// link layer hands over is the 1 020 bytes after the marker: a 6-byte VCDU primary header, a 2-byte insert zone, a
// 2-byte M_PDU header, 882 bytes of packet zone and 128 bytes of Reed-Solomon parity.
#pragma once
#include <cstddef>
#include <cstdint>

namespace lrpt {

constexpr size_t kInsertZoneBytes = 2;
constexpr size_t kPacketZoneOffset = 6 + kInsertZoneBytes + 2;  // 10
constexpr size_t kPacketZoneBytes = 882;
constexpr uint8_t kImageVcid = 5;  // MSU-MR image data

struct VcduHeader {
    uint8_t version = 0;    // 2 bits, 1 for AOS frames
    uint16_t scid = 0;      // spacecraft id (8 bits)
    uint8_t vcid = 0;       // virtual channel (6 bits)
    uint32_t counter = 0;   // 24 bits
    int firstHeaderPointer = 0;  // 11 bits; 2047 = no packet starts in this frame
    bool valid = false;     // version 1
};

VcduHeader parseVcdu(const uint8_t* vcdu1020);

// Counts frames and lost frames on one virtual channel.
class VcduTracker {
public:
    // Returns the number of frames missing since the previous frame of this virtual channel (0 when in sequence or
    // for the first one).
    uint32_t onFrame(uint32_t counter);
    uint64_t frames() const { return frames_; }
    uint64_t lost() const { return lost_; }
    void reset() { have_ = false; frames_ = 0; lost_ = 0; }

private:
    bool have_ = false;
    uint32_t last_ = 0;
    uint64_t frames_ = 0, lost_ = 0;
};

}  // namespace lrpt
