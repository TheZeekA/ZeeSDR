// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/ring_reader.h"

#include <gtest/gtest.h>

#include <vector>

#include "support/fake_ring.h"

using zsr::FrameView;
using zsr::RingReader;
using zsr_test::FakeRing;

namespace {
std::vector<float> frame(size_t bins, float base) {
    std::vector<float> v(bins);
    for (size_t i = 0; i < bins; ++i) v[i] = base + static_cast<float>(i);
    return v;
}
std::vector<int64_t> pollSeqs(RingReader& r, size_t max = 32) {
    std::vector<int64_t> out;
    r.poll([&](const FrameView& f) { out.push_back(f.seq); }, max);
    return out;
}
}  // namespace

TEST(RingReader, DeliversInOrder) {
    FakeRing ring(1024);
    RingReader rd;
    std::string err;
    ASSERT_TRUE(rd.attach(ring.header(), err)) << err;
    for (int i = 0; i < 3; ++i) ring.write(frame(100, static_cast<float>(i * 1000)), 100e6 + i, 2.4e6, 50 + i);
    std::vector<FrameView> got;
    std::vector<std::vector<float>> data;
    size_t n = rd.poll([&](const FrameView& f) {
        got.push_back(f);
        data.emplace_back(f.data, f.data + f.bins);
    });
    ASSERT_EQ(n, 3u);
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(got[i].seq, i);
        EXPECT_EQ(got[i].bins, 100u);
        EXPECT_DOUBLE_EQ(got[i].centerHz, 100e6 + i);
        EXPECT_DOUBLE_EQ(got[i].spanHz, 2.4e6);
        EXPECT_EQ(got[i].timestampNs, 50 + i);
        EXPECT_EQ(data[i], frame(100, static_cast<float>(i * 1000)));
    }
    EXPECT_TRUE(pollSeqs(rd).empty());
    EXPECT_EQ(rd.dropped(), 0u);
}

TEST(RingReader, EmptyRingDeliversNothing) {
    FakeRing ring(1024);
    RingReader rd;
    std::string err;
    ASSERT_TRUE(rd.attach(ring.header(), err));
    EXPECT_EQ(ring.header()->write_seq, -1);
    EXPECT_TRUE(pollSeqs(rd).empty());
    EXPECT_EQ(rd.dropped(), 0u);
}

TEST(RingReader, LappedCountsDropped) {
    FakeRing ring(256);
    RingReader rd;
    std::string err;
    ASSERT_TRUE(rd.attach(ring.header(), err));
    ring.write(frame(16, 0), 1, 2, 3);
    EXPECT_EQ(pollSeqs(rd), (std::vector<int64_t>{0}));
    for (int i = 1; i <= 40; ++i) ring.write(frame(16, static_cast<float>(i)), 1, 2, 3);
    auto s = pollSeqs(rd);
    ASSERT_EQ(s.size(), 32u);
    EXPECT_EQ(s.front(), 9);
    EXPECT_EQ(s.back(), 40);
    EXPECT_EQ(rd.dropped(), 8u);
}

TEST(RingReader, FirstPollAfterBacklogCountsNoDrops) {
    FakeRing ring(256);
    RingReader rd;
    std::string err;
    ASSERT_TRUE(rd.attach(ring.header(), err));
    for (int i = 0; i < 40; ++i) ring.write(frame(16, static_cast<float>(i)), 1, 2, 3);
    auto s = pollSeqs(rd);
    ASSERT_EQ(s.size(), 32u);
    EXPECT_EQ(s.front(), 8);
    EXPECT_EQ(s.back(), 39);
    EXPECT_EQ(rd.dropped(), 0u);
}

TEST(RingReader, ReattachAfterReallocationCountsNoDrops) {
    FakeRing ring(4096, 32, 5000);
    RingReader rd;
    std::string err;
    ASSERT_TRUE(rd.attach(ring.header(), err));
    EXPECT_TRUE(pollSeqs(rd).empty());
    for (int i = 0; i < 3; ++i) ring.write(frame(64, static_cast<float>(i)), 1, 2, 3);
    EXPECT_EQ(pollSeqs(rd), (std::vector<int64_t>{5000, 5001, 5002}));
    EXPECT_EQ(rd.dropped(), 0u);
}

TEST(RingReader, ReattachResetsToUnstarted) {
    FakeRing a(256), b(256, 32, 9000);
    RingReader rd;
    std::string err;
    ASSERT_TRUE(rd.attach(a.header(), err));
    a.write(frame(8, 0), 1, 2, 3);
    EXPECT_EQ(pollSeqs(rd).size(), 1u);
    ASSERT_TRUE(rd.attach(b.header(), err));
    b.write(frame(8, 0), 1, 2, 3);
    EXPECT_EQ(pollSeqs(rd), (std::vector<int64_t>{9000}));
    EXPECT_EQ(rd.dropped(), 0u);
}

TEST(RingReader, TornFrameSkipped) {
    FakeRing ring(256);
    RingReader rd;
    std::string err;
    ASSERT_TRUE(rd.attach(ring.header(), err));
    ring.write(frame(16, 0), 1, 2, 3);
    ring.write(frame(16, 1), 1, 2, 3);
    int64_t n = ring.beginTornWrite(frame(16, 2), 1, 2, 3);
    EXPECT_EQ(pollSeqs(rd), (std::vector<int64_t>{0, 1}));
    EXPECT_EQ(ring.slot(n)->seq & 1, 1);
    ring.finishTornWrite(n);
    EXPECT_EQ(pollSeqs(rd), (std::vector<int64_t>{2}));
    EXPECT_EQ(rd.dropped(), 0u);
}

TEST(RingReader, GenerationChangeDetected) {
    FakeRing ring(256);
    RingReader rd;
    std::string err;
    ASSERT_TRUE(rd.attach(ring.header(), err));
    EXPECT_FALSE(rd.generationChanged());
    ring.bumpGeneration();
    EXPECT_TRUE(rd.generationChanged());
    ASSERT_TRUE(rd.attach(ring.header(), err));
    EXPECT_FALSE(rd.generationChanged());
}

TEST(RingReader, RejectsBadHeader) {
    std::string err;
    {
        FakeRing r(256);
        r.header()->magic = 0;
        RingReader rd;
        EXPECT_FALSE(rd.attach(r.header(), err));
        EXPECT_FALSE(err.empty());
        EXPECT_FALSE(rd.attached());
    }
    {
        FakeRing r(256);
        r.header()->version = 2;
        RingReader rd;
        EXPECT_FALSE(rd.attach(r.header(), err));
    }
    {
        FakeRing r(1u << 20, 2);
        RingReader rd;
        EXPECT_FALSE(rd.attach(r.header(), err));
    }
    {
        FakeRing r(256);
        r.header()->max_bins = 0;
        RingReader rd;
        EXPECT_FALSE(rd.attach(r.header(), err));
    }
    {
        FakeRing r(256);
        r.header()->slot_count = 0;
        RingReader rd;
        EXPECT_FALSE(rd.attach(r.header(), err));
    }
    {
        FakeRing r(256);
        r.header()->slot_stride_bytes = 64 + 256 * 4 - 4;
        RingReader rd;
        EXPECT_FALSE(rd.attach(r.header(), err));
    }
    FakeRing ok(256);
    RingReader rd;
    ASSERT_TRUE(rd.attach(ok.header(), err));
    EXPECT_TRUE(rd.attached());
    EXPECT_TRUE(rd.attach(nullptr, err));  // detach
    EXPECT_FALSE(rd.attached());
}

TEST(RingReader, BinsAboveMaxRejected) {
    FakeRing ring(256);
    RingReader rd;
    std::string err;
    ASSERT_TRUE(rd.attach(ring.header(), err));
    ring.write(frame(16, 0), 1, 2, 3);
    ring.slot(0)->bins = 257;
    EXPECT_TRUE(pollSeqs(rd).empty());
    ring.write(frame(16, 0), 1, 2, 3);
    ring.slot(1)->bins = 0;
    EXPECT_TRUE(pollSeqs(rd).empty());
    EXPECT_EQ(rd.dropped(), 1u);  // frame 0 was skipped during the first catch-up, frame 1 after start
}


TEST(RingReader, CorruptHeaderAfterAttachPollStaysInBounds) {
    FakeRing ring(256);
    RingReader rd;
    std::string err;
    ASSERT_TRUE(rd.attach(ring.header(), err));
    ring.write(frame(16, 0), 1, 2, 3);
    zse_fft_slot_header* s0 = ring.slot(0);
    ring.write(frame(16, 1), 1, 2, 3);
    s0->bins = 100000;  // above the cached max_bins and the reader buffer
    ring.header()->max_bins = 1u << 30;
    ring.header()->slot_count = 0;
    ring.header()->slot_stride_bytes = 0;
    EXPECT_EQ(pollSeqs(rd), (std::vector<int64_t>{1}));
}

TEST(RingReader, FailedAttachDetaches) {
    FakeRing good(256), bad(256);
    bad.header()->magic = 0;
    RingReader rd;
    std::string err;
    ASSERT_TRUE(rd.attach(good.header(), err));
    good.write(frame(16, 0), 1, 2, 3);
    EXPECT_FALSE(rd.attach(bad.header(), err));
    EXPECT_FALSE(rd.attached());
    EXPECT_TRUE(pollSeqs(rd).empty());
    EXPECT_FALSE(rd.generationChanged());
}

TEST(RingReader, OddSeqEndsPollWithoutDrop) {
    // Cannot happen with a correct writer (a slot is odd only for a frame newer than write_seq), but the rule is
    // pinned: a slot still being written ends the poll, is not a drop, and is retried.
    FakeRing ring(256);
    RingReader rd;
    std::string err;
    ASSERT_TRUE(rd.attach(ring.header(), err));
    for (int i = 0; i < 3; ++i) ring.write(frame(16, static_cast<float>(i)), 1, 2, 3);
    ring.slot(1)->seq = 2 * 1 + 1;
    EXPECT_EQ(pollSeqs(rd), (std::vector<int64_t>{0}));
    EXPECT_EQ(rd.dropped(), 0u);
    ring.slot(1)->seq = 2 * 1 + 2;
    EXPECT_EQ(pollSeqs(rd), (std::vector<int64_t>{1, 2}));
    EXPECT_EQ(rd.dropped(), 0u);
}

TEST(RingReader, RejectionAfterStartCountsAsDrop) {
    FakeRing ring(256);
    RingReader rd;
    std::string err;
    ASSERT_TRUE(rd.attach(ring.header(), err));
    ring.write(frame(16, 0), 1, 2, 3);
    EXPECT_EQ(pollSeqs(rd).size(), 1u);
    ring.write(frame(16, 1), 1, 2, 3);
    ring.write(frame(16, 2), 1, 2, 3);
    ring.slot(1)->seq = 2 * (1 + 32) + 2;  // overwritten by a newer lap
    EXPECT_EQ(pollSeqs(rd), (std::vector<int64_t>{2}));
    EXPECT_EQ(rd.dropped(), 1u);
}

TEST(RingReader, HugeWriteSeqDeliversNothing) {
    FakeRing ring(256);
    RingReader rd;
    std::string err;
    ASSERT_TRUE(rd.attach(ring.header(), err));
    ring.header()->write_seq = INT64_MAX / 2;
    EXPECT_TRUE(pollSeqs(rd).empty());
    ring.header()->write_seq = INT64_MAX;
    EXPECT_TRUE(pollSeqs(rd).empty());
    EXPECT_EQ(rd.dropped(), 0u);
}

// Final review item 8: the header must describe the engine's layout exactly (fft_ring.h): slot_count <= 65536 and
// slot_stride_bytes == round_up(64 + max_bins * 4, 64). A larger stride or slot count would make the reader walk past
// the allocation.
TEST(RingReader, HeaderBoundsMatchEngineLayout) {
    std::string err;
    {
        FakeRing r(256, 2);
        r.header()->slot_count = 65537;
        RingReader rd;
        EXPECT_FALSE(rd.attach(r.header(), err));
        EXPECT_NE(err.find("slot_count"), std::string::npos) << err;
    }
    {
        FakeRing r(256, 2);
        r.header()->slot_count = 65536;  // the largest allowed (attach only validates; nothing is polled)
        RingReader rd;
        EXPECT_TRUE(rd.attach(r.header(), err)) << err;
    }
    {
        FakeRing r(256, 2);
        r.header()->slot_stride_bytes = 64 + 256 * 4 + 64;  // one cache line more than the rule
        RingReader rd;
        EXPECT_FALSE(rd.attach(r.header(), err));
        EXPECT_NE(err.find("stride"), std::string::npos) << err;
    }
    {
        FakeRing r(250, 2);  // 64 + 1000 = 1064 -> 1088
        EXPECT_EQ(r.header()->slot_stride_bytes, 1088u);
        RingReader rd;
        EXPECT_TRUE(rd.attach(r.header(), err)) << err;
        r.header()->slot_stride_bytes = 1064;  // unaligned, although large enough
        EXPECT_FALSE(rd.attach(r.header(), err));
    }
}
