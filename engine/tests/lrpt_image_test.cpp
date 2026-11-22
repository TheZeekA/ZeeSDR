// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4b Task 2: M_PDU packet reassembly and the MSU-MR image layer on synthetic data. The strip encoder is the
// test's own (support/lrpt_encoder.h), so these tests prove the layers agree with each other and survive damage; the
// hand-pinned bit strings pin the Huffman and quantiser rules.
#include <gtest/gtest.h>
#include <algorithm>
#include <random>
#include <string>
#include "support/lrpt_encoder.h"

using namespace lrpttest;

namespace {

std::vector<uint8_t> bitsToBytes(const std::string& s) {
    BitWriter w;
    for (char c : s)
        if (c == '0' || c == '1') w.put(c == '1', 1);
    return w.bytes;
}

struct CollectSink : lrpt::MsuMrImage::Sink {
    std::vector<uint8_t> ch[6];      // rows of the current picture per channel
    std::vector<uint8_t> prev[6];    // the picture before the last newPicture
    int pictures = 1;
    void newPicture() override {
        for (int c = 0; c < 6; c++) {
            prev[c] = ch[c];
            ch[c].clear();
        }
        pictures++;
    }
    void rows(int c, const uint8_t* px, int n) override { ch[c].insert(ch[c].end(), px, px + static_cast<size_t>(n) * lrpt::kImageWidth); }
    int rowCount(int c) const { return static_cast<int>(ch[c].size() / lrpt::kImageWidth); }
};

uint8_t pix(int slot, int line, int x, int y) { return static_cast<uint8_t>(20 + 35 * slot + x / 20 + y * 2 + (line * 5) % 40); }

std::vector<Pkt> linePackets(int line, int slots = 3, int qf = 90, int skipColumn = -1, uint32_t seqBase = 0) {
    std::vector<Pkt> out;
    for (int s = 0; s < slots; s++)
        for (int m = 0; m < 14; m++) {
            if (m == skipColumn) continue;
            uint8_t px[lrpt::kStripPixels];
            for (int y = 0; y < 8; y++)
                for (int x = 0; x < lrpt::kStripWidth; x++) px[y * lrpt::kStripWidth + x] = pix(s, line, m * lrpt::kStripWidth + x, y);
            Pkt p;
            p.apid = static_cast<uint16_t>(64 + s);
            p.seq = static_cast<uint16_t>((seqBase + 43u * line + 14u * s + m) & 0x3FFF);
            p.data = encodeStripData(px, m, qf);
            out.push_back(std::move(p));
        }
    Pkt tlm;  // the telemetry packet that completes the 43-packet loop
    tlm.apid = 70;
    tlm.seq = static_cast<uint16_t>((seqBase + 43u * line + 42) & 0x3FFF);
    tlm.data.assign(20, 0);
    out.push_back(std::move(tlm));
    return out;
}

lrpt::Packet toPacket(const Pkt& p) {
    lrpt::Packet q;
    q.apid = p.apid;
    q.seq = p.seq;
    q.data = p.data;
    return q;
}

void feedFrames(lrpt::PacketAssembler& pa, const std::vector<Vcdu>& frames) {
    lrpt::VcduTracker t;
    for (const auto& f : frames) pa.push(f.data(), t.onFrame(lrpt::parseVcdu(f.data()).counter));
}

int maxDiff(const uint8_t* a, const uint8_t* b, size_t n) {
    int m = 0;
    for (size_t i = 0; i < n; i++) m = std::max(m, std::abs(int(a[i]) - int(b[i])));
    return m;
}

}  // namespace

TEST(LrptImage, PinnedDcOnlyBlocks) {
    // 14 blocks at quality 100 (quantiser all ones). Block 0: DC difference +80 = category 7 (code 11110) with the
    // value bits 1010000, then end of block (1010). Every other block: difference 0 (code 00) and end of block.
    std::string bits = "11110" "1010000" "1010";
    for (int i = 1; i < 14; i++) bits += "00" "1010";
    const auto data = bitsToBytes(bits);
    uint8_t px[lrpt::kStripPixels];
    EXPECT_EQ(lrpt::decodeMcus(data.data(), data.size(), 100, px), 14);
    for (int i = 0; i < lrpt::kStripPixels; i++) EXPECT_EQ(px[i], 138) << i;  // 128 + 80 / 8
    // a negative difference: -40 = category 6 (code 1110), value bits = -40 + 63 = 23 = 010111
    std::string bits2 = "1110" "010111" "1010";
    for (int i = 1; i < 14; i++) bits2 += "00" "1010";
    const auto d2 = bitsToBytes(bits2);
    EXPECT_EQ(lrpt::decodeMcus(d2.data(), d2.size(), 100, px), 14);
    EXPECT_EQ(px[0], 123);  // 128 - 40 / 8
}

TEST(LrptImage, QuantiserScaling) {
    int q[64];
    lrpt::quantTable(100, q);
    for (int i = 0; i < 64; i++) EXPECT_EQ(q[i], 1);
    lrpt::quantTable(50, q);  // 200 - 100 = 100 percent of the table: 16, 11, 10, ...
    EXPECT_EQ(q[0], 16);
    EXPECT_EQ(q[1], 11);
    EXPECT_EQ(q[63], 99);
    lrpt::quantTable(25, q);  // 5000 / 25 = 200 percent
    EXPECT_EQ(q[0], 32);
}

TEST(LrptImage, RoundTripKnownBlocks) {
    for (int qf : { 70, 90 }) {
        uint8_t px[lrpt::kStripPixels];
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < lrpt::kStripWidth; x++) px[y * lrpt::kStripWidth + x] = pix(1, 3, x + 224, y);
        const auto d = encodeStripData(px, 2, qf);
        lrpt::Packet p;
        p.apid = 65;
        p.data = d;
        lrpt::ImageStrip s;
        ASSERT_EQ(lrpt::parseImagePacket(p, s), lrpt::ImageDrop::None);
        EXPECT_EQ(s.column, 2);
        EXPECT_EQ(s.blocks, 14);
        EXPECT_LE(maxDiff(px, s.pixels, lrpt::kStripPixels), 8) << "quality " << qf;
    }
    // a hard test card: flat levels, a ramp and noise-free edges
    uint8_t px[lrpt::kStripPixels];
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < lrpt::kStripWidth; x++) px[y * lrpt::kStripWidth + x] = static_cast<uint8_t>((x / 8) % 2 ? 200 : 50);
    const auto d = encodeStripData(px, 0, 95);
    lrpt::Packet p;
    p.apid = 64;
    p.data = d;
    lrpt::ImageStrip s;
    ASSERT_EQ(lrpt::parseImagePacket(p, s), lrpt::ImageDrop::None);
    EXPECT_LE(maxDiff(px, s.pixels, lrpt::kStripPixels), 6);
}

TEST(LrptImage, BadHuffmanCodeStopsWithoutReadingPastTheEnd) {
    std::vector<uint8_t> ones(40, 0xFF);  // 111111111... is no DC code
    uint8_t px[lrpt::kStripPixels];
    EXPECT_EQ(lrpt::decodeMcus(ones.data(), ones.size(), 80, px), 0);
    for (uint8_t v : px) EXPECT_EQ(v, 0);
    // truncated after two blocks: two decoded, the rest black, nothing past the data
    uint8_t card[lrpt::kStripPixels];
    std::fill(card, card + lrpt::kStripPixels, uint8_t(90));
    auto d = encodeStripData(card, 0, 80);
    const size_t headerLen = 14;
    std::vector<uint8_t> body(d.begin() + headerLen, d.begin() + headerLen + 3);
    const int got = lrpt::decodeMcus(body.data(), body.size(), 80, px);
    EXPECT_LT(got, 14);
    EXPECT_EQ(lrpt::decodeMcus(body.data(), 0, 80, px), 0);
}

TEST(LrptImage, BadQuantDropped) {
    uint8_t card[lrpt::kStripPixels];
    std::fill(card, card + lrpt::kStripPixels, uint8_t(100));
    auto base = encodeStripData(card, 1, 80);
    lrpt::ImageStrip s;
    auto make = [&](auto mutate) {
        lrpt::Packet p;
        p.apid = 64;
        p.data = base;
        mutate(p.data);
        return p;
    };
    EXPECT_EQ(lrpt::parseImagePacket(make([](auto&) {}), s), lrpt::ImageDrop::None);
    EXPECT_EQ(lrpt::parseImagePacket(make([](auto& d) { d[13] = 0; }), s), lrpt::ImageDrop::BadQuant);
    EXPECT_EQ(lrpt::parseImagePacket(make([](auto& d) { d[13] = 101; }), s), lrpt::ImageDrop::BadQuant);
    EXPECT_EQ(lrpt::parseImagePacket(make([](auto& d) { d[9] = 3; }), s), lrpt::ImageDrop::BadHeader);   // table id
    EXPECT_EQ(lrpt::parseImagePacket(make([](auto& d) { d[11] = 0; }), s), lrpt::ImageDrop::BadHeader);
    EXPECT_EQ(lrpt::parseImagePacket(make([](auto& d) { d[8] = 15; }), s), lrpt::ImageDrop::BadMcu);     // not a multiple of 14
    EXPECT_EQ(lrpt::parseImagePacket(make([](auto& d) { d[8] = 196; }), s), lrpt::ImageDrop::BadMcu);    // past column 13
    EXPECT_EQ(lrpt::parseImagePacket(make([](auto& d) { d.resize(10); }), s), lrpt::ImageDrop::TooShort);
    EXPECT_EQ(lrpt::parseImagePacket(make([](auto& d) { d.resize(14); }), s), lrpt::ImageDrop::TooShort);
    // through the image layer: dropped and counted, nothing drawn
    CollectSink sink;
    lrpt::MsuMrImage img(sink);
    img.onPacket(make([](auto& d) { d[13] = 0; }));
    img.onPacket(make([](auto& d) { d[8] = 15; }));
    img.flush();
    EXPECT_EQ(img.stats().dropped, 2u);
    EXPECT_EQ(img.stats().strips, 0u);
    EXPECT_EQ(sink.rowCount(0), 0);
}

TEST(LrptImage, PacketsSpanFrames) {
    std::vector<Pkt> pkts;
    std::mt19937 rng(8);
    for (int len : { 100, 900, 2500, 7, 882 }) {
        Pkt p;
        p.apid = static_cast<uint16_t>(64 + pkts.size());
        p.seq = static_cast<uint16_t>(1000 + pkts.size());
        p.data.resize(len);
        for (auto& b : p.data) b = static_cast<uint8_t>(rng());
        pkts.push_back(p);
    }
    const auto frames = makeVcdus(pkts, 50);
    std::vector<lrpt::Packet> got;
    lrpt::PacketAssembler pa([&](const lrpt::Packet& p) { got.push_back(p); });
    feedFrames(pa, frames);
    ASSERT_EQ(got.size(), pkts.size());
    for (size_t i = 0; i < pkts.size(); i++) {
        EXPECT_EQ(got[i].apid, pkts[i].apid);
        EXPECT_EQ(got[i].seq, pkts[i].seq);
        EXPECT_EQ(got[i].data, pkts[i].data) << i;
    }
    EXPECT_EQ(pa.dropped(), 0u);
}

TEST(LrptImage, OversizedPacketLengthDropped) {
    // frame 1: a header at offset 800 that claims 600 data bytes (only 76 fit); frame 2 says a new packet starts at 20,
    // so the claim was false: the packet is dropped and counted and the packet at 20 is still assembled
    uint8_t zone1[lrpt::kPacketZoneBytes] = {}, zone2[lrpt::kPacketZoneBytes] = {};
    Pkt big;
    big.apid = 64;
    big.data.assign(600, 0x11);
    auto bb = packetBytes(big);
    std::copy(bb.begin(), bb.begin() + (lrpt::kPacketZoneBytes - 800), zone1 + 800);
    Pkt good;
    good.apid = 65;
    good.seq = 7;
    good.data.assign(30, 0x22);
    auto gb = packetBytes(good);
    std::copy(gb.begin(), gb.end(), zone2 + 20);
    const Vcdu f1 = makeVcdu(zone1, 800, 10), f2 = makeVcdu(zone2, 20, 11);
    std::vector<lrpt::Packet> got;
    lrpt::PacketAssembler pa([&](const lrpt::Packet& p) { got.push_back(p); });
    pa.push(f1.data(), 0);
    pa.push(f2.data(), 0);
    std::vector<lrpt::Packet> mine;  // the zeros after the good packet parse as 1-byte filler packets of APID 0
    for (const auto& p : got) if (p.apid == 64 || p.apid == 65) mine.push_back(p);
    ASSERT_EQ(mine.size(), 1u);
    EXPECT_EQ(mine[0].apid, 65);
    EXPECT_EQ(mine[0].data, good.data);
    EXPECT_GE(pa.dropped(), 1u);
    // a frame whose pointer points outside the zone is dropped whole
    const Vcdu f3 = makeVcdu(zone2, 900, 12);
    const uint64_t before = pa.dropped();
    const size_t afterGood = got.size();
    pa.push(f3.data(), 0);
    EXPECT_GT(pa.dropped(), before);
    EXPECT_EQ(got.size(), afterGood);
}

TEST(LrptImage, FrameGapResetsPartialPacket) {
    Pkt a;
    a.apid = 64;
    a.data.assign(3000, 0x33);
    Pkt b;
    b.apid = 65;
    b.seq = 9;
    b.data.assign(40, 0x44);
    auto frames = makeVcdus({ a, b }, 0);
    ASSERT_GE(frames.size(), 3u);
    std::vector<lrpt::Packet> got;
    lrpt::PacketAssembler pa([&](const lrpt::Packet& p) { got.push_back(p); });
    pa.push(frames[0].data(), 0);
    pa.push(frames[2].data(), 1);  // frame 1 never arrived
    // packet a is lost (it needed frame 1), packet b starts inside frame 1 or 2: nothing may be invented from the gap
    for (const auto& p : got) EXPECT_NE(p.data, a.data);
    EXPECT_GE(pa.dropped(), 1u);
}

TEST(LrptImage, MissingStripsKeepAlignment) {
    CollectSink sink;
    lrpt::MsuMrImage img(sink);
    for (int line : { 0, 1, 3 })  // line 2 is missing for both channels
        for (const Pkt& p : linePackets(line, 2)) img.onPacket(toPacket(p));
    img.flush();
    ASSERT_EQ(sink.rowCount(0), 32);
    ASSERT_EQ(sink.rowCount(1), 32);
    for (int c : { 0, 1 }) {
        const uint8_t* rows = sink.ch[c].data();
        // rows 16-23 black, 24-31 present
        for (int r = 16; r < 24; r++)
            for (int x = 0; x < lrpt::kImageWidth; x++) ASSERT_EQ(rows[r * lrpt::kImageWidth + x], 0);
        long sum = 0;
        for (int x = 0; x < lrpt::kImageWidth; x++) sum += rows[28 * lrpt::kImageWidth + x];
        EXPECT_GT(sum / lrpt::kImageWidth, 20);
        // and the lines around the gap hold the right pictures
        for (int line : { 0, 1, 3 }) {
            const int dst = line == 3 ? 3 : line;
            EXPECT_LE(std::abs(int(rows[(dst * 8 + 3) * lrpt::kImageWidth + 700]) - int(pix(c, line, 700, 3))), 8);
        }
    }
    EXPECT_EQ(img.stats().filledLines, 2u);  // one per channel
    EXPECT_EQ(sink.pictures, 1);
}

TEST(LrptImage, StripJumpCapped) {
    CollectSink sink;
    lrpt::MsuMrImage img(sink);
    for (int line = 0; line < 3; line++)
        for (const Pkt& p : linePackets(line, 1)) img.onPacket(toPacket(p));
    // the strip number jumps by thousands: a new picture, not thousands of black rows
    for (const Pkt& p : linePackets(5000 % 380 + 300, 1)) img.onPacket(toPacket(p));  // ~ +300 lines
    img.flush();
    EXPECT_EQ(sink.pictures, 2);
    EXPECT_EQ(img.stats().newPictures, 1u);
    EXPECT_LE(sink.rowCount(0), 16);  // only the new line (+ the flush of it), no black allocation
    EXPECT_EQ(sink.prev[0].size() / lrpt::kImageWidth, 24u);  // the three lines before the jump are intact
    EXPECT_EQ(img.stats().filledLines, 0u);
    // a jump just inside the cap is filled with black instead
    CollectSink s2;
    lrpt::MsuMrImage i2(s2);
    for (const Pkt& p : linePackets(0, 1)) i2.onPacket(toPacket(p));
    for (const Pkt& p : linePackets(33, 1)) i2.onPacket(toPacket(p));  // gap of 32 lines
    i2.flush();
    EXPECT_EQ(s2.pictures, 1);
    EXPECT_EQ(s2.rowCount(0), 34 * 8);
}

TEST(LrptImage, CapStartsNewPicture) {
    CollectSink sink;
    lrpt::MsuMrImage img(sink, 64);  // 8 lines per picture
    for (int line = 0; line < 12; line++)
        for (const Pkt& p : linePackets(line, 2)) img.onPacket(toPacket(p));
    img.flush();
    EXPECT_EQ(sink.pictures, 2);
    EXPECT_EQ(sink.prev[0].size() / lrpt::kImageWidth, 64u);
    EXPECT_EQ(sink.prev[1].size() / lrpt::kImageWidth, 64u);
    EXPECT_GT(sink.rowCount(0), 0);
    EXPECT_LE(sink.rowCount(0), 64);
}

TEST(LrptImage, SequenceCounterRolloverAndLateStrips) {
    CollectSink sink;
    lrpt::MsuMrImage img(sink);
    // lines whose sequence counters wrap past 16383: no new picture, no gap
    const uint32_t base = 16384 - 43 * 3 - 5;
    for (int line = 0; line < 8; line++)
        for (const Pkt& p : linePackets(line, 1, 90, -1, base)) img.onPacket(toPacket(p));
    // a packet from an earlier line is late and dropped
    const auto old = linePackets(6, 1, 90, -1, base);
    img.onPacket(toPacket(old[3]));
    img.flush();
    EXPECT_EQ(sink.pictures, 1);
    EXPECT_EQ(sink.rowCount(0), 64);
    EXPECT_GE(img.stats().late, 1u);
}

TEST(LrptImage, WholeChainFromSoftSymbols) {
    // image packets -> frames -> symbols with noise and a rotated, swapped carrier -> link -> packets -> image
    std::vector<Pkt> pkts;
    for (int line = 0; line < 6; line++) {
        auto l = linePackets(line, 3);
        pkts.insert(pkts.end(), l.begin(), l.end());
    }
    const auto frames = makeVcdus(pkts, 0);
    Channel ch;
    ch.hypothesis = 5;
    ch.noise = 25;
    ch.leadSyms = 3001;
    const auto soft = encodeCadus(frames, ch);
    CollectSink sink;
    lrpt::MsuMrImage img(sink);
    lrpt::PacketAssembler pa([&](const lrpt::Packet& p) { img.onPacket(p); });
    lrpt::VcduTracker tr;
    lrpt::LinkDecoder dec([&](const lrpt::LinkDecoder::Frame& f) {
        const auto h = lrpt::parseVcdu(f.vcdu);
        if (!h.valid || h.vcid != lrpt::kImageVcid) return;
        pa.push(f.vcdu, tr.onFrame(h.counter));
    });
    for (size_t i = 0; i < soft.size(); i += 6000) dec.push(soft.data() + i, std::min<size_t>(6000, soft.size() - i));
    img.flush();
    ASSERT_EQ(sink.rowCount(0), 48);
    for (int c = 0; c < 3; c++) {
        ASSERT_EQ(sink.rowCount(c), 48);
        for (int line = 0; line < 6; line++)
            for (int x : { 10, 800, 1500 })
                EXPECT_LE(std::abs(int(sink.ch[c][(line * 8 + 2) * lrpt::kImageWidth + x]) - int(pix(c, line, x, 2))), 10) << c << " " << line << " " << x;
    }
    EXPECT_EQ(tr.lost(), 0u);
}
