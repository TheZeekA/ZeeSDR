// SPDX-License-Identifier: GPL-3.0-or-later
#include "mpdu.h"
#include <algorithm>
#include <cstring>
#include "cadu.h"

namespace lrpt {

void PacketAssembler::reset() {
    hdrHave_ = 0;
    inPacket_ = false;
    need_ = 0;
    cur_ = Packet();
}

void PacketAssembler::drop() {
    if (inPacket_ || hdrHave_ > 0) dropped_++;
    reset();
}

namespace {
struct Hdr {
    uint8_t version;
    uint16_t apid;
    uint8_t seqFlags;
    uint16_t seq;
    size_t dataLen;
};
Hdr parseHdr(const uint8_t* h) {
    Hdr r;
    r.version = static_cast<uint8_t>(h[0] >> 5);
    r.apid = static_cast<uint16_t>(((h[0] & 0x07) << 8) | h[1]);
    r.seqFlags = static_cast<uint8_t>(h[2] >> 6);
    r.seq = static_cast<uint16_t>(((h[2] & 0x3F) << 8) | h[3]);
    r.dataLen = static_cast<size_t>(((h[4] << 8) | h[5])) + 1;
    return r;
}
}  // namespace


void PacketAssembler::finishIfComplete() {
    if (inPacket_ && need_ == 0) {
        inPacket_ = false;
        packets_++;
        if (cur_.apid != 0x7FF && onPacket_) onPacket_(cur_);  // 2047 = idle packet, fill
        cur_ = Packet();
    }
}

void PacketAssembler::push(const uint8_t* vcdu, uint32_t lostFrames) {
    if (lostFrames > 0) drop();
    const VcduHeader h = parseVcdu(vcdu);
    const uint8_t* zone = vcdu + kPacketZoneOffset;
    const size_t n = kPacketZoneBytes;
    const int fhp = h.firstHeaderPointer;
    if (fhp != 2047 && static_cast<size_t>(fhp) >= n) {
        drop();
        dropped_++;  // the frame itself is damaged
        return;
    }
    const size_t contBytes = fhp == 2047 ? n : static_cast<size_t>(fhp);

    auto consume = [&](const uint8_t* p, size_t len, bool allowStart) {
        while (len > 0) {
            if (inPacket_) {
                const size_t take = std::min(len, need_);
                cur_.data.insert(cur_.data.end(), p, p + take);
                need_ -= take;
                p += take;
                len -= take;
                finishIfComplete();
            } else if (hdrHave_ > 0 || allowStart) {
                const size_t take = std::min(len, sizeof(hdr_) - hdrHave_);
                std::memcpy(hdr_ + hdrHave_, p, take);
                hdrHave_ += take;
                p += take;
                len -= take;
                if (hdrHave_ == sizeof(hdr_)) {
                    const Hdr hd = parseHdr(hdr_);
                    hdrHave_ = 0;
                    if (hd.version != 0 || hd.dataLen > kMaxPacketData) {
                        dropped_++;
                        return;  // the framing can't be trusted: wait for the next frame's pointer
                    }
                    cur_ = Packet();
                    cur_.apid = hd.apid;
                    cur_.seq = hd.seq;
                    cur_.seqFlags = hd.seqFlags;
                    cur_.data.reserve(std::min<size_t>(hd.dataLen, 4096));
                    need_ = hd.dataLen;
                    inPacket_ = true;
                }
            } else {
                return;  // continuation bytes of a packet we never saw the start of
            }
        }
    };

    consume(zone, contBytes, false);
    if (fhp == 2047) return;
    // a new packet starts at the pointer, so whatever was still open ended there
    if (inPacket_ || hdrHave_ > 0) drop();
    consume(zone + fhp, n - static_cast<size_t>(fhp), true);
}

}  // namespace lrpt
