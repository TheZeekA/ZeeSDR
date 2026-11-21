// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4b Task 2: M_PDU reassembly. The packet zone of every frame of virtual channel 5 holds pieces of CCSDS source
// packets (CCSDS 133.0-B); the M_PDU first-header pointer says where the first packet that starts in the frame
// begins (2047: none starts here, the whole zone continues one packet). Everything here comes from the air, so every
// length is checked before it indexes and a damaged frame drops the packet in progress instead of guessing.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace lrpt {

constexpr size_t kMaxPacketData = 65536;  // CCSDS: 16-bit length field + 1

struct Packet {
    uint16_t apid = 0;
    uint16_t seq = 0;  // 14-bit sequence count
    uint8_t seqFlags = 0;
    std::vector<uint8_t> data;  // the bytes after the 6-byte primary header
};

class PacketAssembler {
public:
    using PacketFn = std::function<void(const Packet&)>;
    explicit PacketAssembler(PacketFn onPacket) : onPacket_(std::move(onPacket)) {}

    // `vcdu` is the 1 020-byte frame (header, insert zone, M_PDU header, packet zone). `lostFrames` is how many
    // frames of this channel were missed before it (VcduTracker): a packet in progress is then dropped.
    void push(const uint8_t* vcdu, uint32_t lostFrames);
    void reset();
    uint64_t packets() const { return packets_; }
    uint64_t dropped() const { return dropped_; }  // damaged, oversized or interrupted packets

private:
    void drop();
    void finishIfComplete();

    PacketFn onPacket_;
    uint8_t hdr_[6] = {};
    size_t hdrHave_ = 0;
    bool inPacket_ = false;
    Packet cur_;
    size_t need_ = 0;  // data bytes still missing
    uint64_t packets_ = 0, dropped_ = 0;
};

}  // namespace lrpt
