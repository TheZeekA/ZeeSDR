// SPDX-License-Identifier: GPL-3.0-or-later
#include "cadu.h"

namespace lrpt {

VcduHeader parseVcdu(const uint8_t* v) {
    VcduHeader h;
    h.version = static_cast<uint8_t>(v[0] >> 6);
    h.scid = static_cast<uint16_t>(((v[0] & 0x3F) << 2) | (v[1] >> 6));
    h.vcid = static_cast<uint8_t>(v[1] & 0x3F);
    h.counter = (uint32_t(v[2]) << 16) | (uint32_t(v[3]) << 8) | v[4];
    h.firstHeaderPointer = ((v[8] & 0x07) << 8) | v[9];
    h.valid = h.version == 1;
    return h;
}

uint32_t VcduTracker::onFrame(uint32_t counter) {
    uint32_t gap = 0;
    if (have_) gap = (counter - last_ - 1) & 0xFFFFFFu;
    have_ = true;
    last_ = counter & 0xFFFFFFu;
    frames_++;
    lost_ += gap;
    return gap;
}

}  // namespace lrpt
