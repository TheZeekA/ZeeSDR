// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>
#include <zeesdr/fft/fft_ring.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <chrono>
#include <thread>
#include <vector>

using namespace zeesdr;

namespace {
// Writes one frame of `bins` values all equal to `value`; returns false if the ring refused it.
bool writeFrame(FftRing& ring, uint32_t bins, float value, double centerHz = 100e6, double sampleRate = 2.4e6) {
    float* p = ring.beginWrite(bins, centerHz, sampleRate);
    if (!p) return false;
    std::fill(p, p + bins, value);
    ring.endWrite();
    return true;
}

int64_t writeSeq(const zse_fft_ring* h) {
    return std::atomic_ref<int64_t>(const_cast<int64_t&>(h->write_seq)).load(std::memory_order_acquire);
}
uint32_t generation(const zse_fft_ring* h) {
    return std::atomic_ref<uint32_t>(const_cast<uint32_t&>(h->generation)).load(std::memory_order_acquire);
}
}  // namespace

TEST(FftRing, LayoutIsAbi) {
    EXPECT_EQ(sizeof(zse_fft_slot_header), 64u);  // ABI v1: padded so the floats start 64-byte aligned
    EXPECT_EQ(offsetof(zse_fft_slot_header, _reserved), 40u);
    EXPECT_EQ(offsetof(zse_fft_ring, write_seq), 16u);
    EXPECT_EQ(offsetof(zse_fft_ring, generation), 24u);
    EXPECT_EQ(offsetof(zse_fft_ring, slot_stride_bytes), 28u);
    EXPECT_LE(sizeof(zse_fft_ring), (size_t)ZSE_FFT_SLOTS_OFFSET);

    FftRing ring(1000);
    const zse_fft_ring* h = ring.header();
    ASSERT_NE(h, nullptr);
    EXPECT_EQ(h->magic, ZSE_FFT_MAGIC);
    EXPECT_EQ(h->version, ZSE_FFT_VERSION);
    EXPECT_EQ(h->slot_count, 32u);
    EXPECT_EQ(h->max_bins, 1000u);
    EXPECT_EQ(h->slot_stride_bytes % 64, 0u);
    EXPECT_GE(h->slot_stride_bytes, 64u + 1000u * 4u);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(h) % 64, 0u);
    EXPECT_EQ(writeSeq(h), -1);
}

TEST(FftRing, WriteThenReadLatest) {
    FftRing ring(4096);
    ASSERT_TRUE(writeFrame(ring, 4096, -50.0f, 101.1e6, 2.048e6));
    ASSERT_TRUE(writeFrame(ring, 2048, -60.0f, 102.2e6, 2.4e6));
    const zse_fft_ring* h = ring.header();
    ASSERT_EQ(writeSeq(h), 1);

    std::vector<float> out;
    zse_fft_slot_header hdr{};
    ASSERT_TRUE(ring.read(1, out, hdr));
    EXPECT_EQ(hdr.bins, 2048u);
    EXPECT_EQ(out.size(), 2048u);
    EXPECT_DOUBLE_EQ(hdr.center_hz, 102.2e6);
    EXPECT_DOUBLE_EQ(hdr.sample_rate, 2.4e6);
    EXPECT_GT(hdr.timestamp_ns, 0);
    EXPECT_TRUE(std::all_of(out.begin(), out.end(), [](float v) { return v == -60.0f; }));

    // The slot is also reachable through the C layout (what the renderer uses)
    const auto* slot = zse_fft_slot(h, 1);
    EXPECT_EQ(slot->bins, 2048u);
    EXPECT_EQ(zse_fft_slot_data(slot)[0], -60.0f);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(zse_fft_slot_data(slot)) % 64, 0u);
    EXPECT_EQ(reinterpret_cast<const unsigned char*>(zse_fft_slot_data(slot)) - reinterpret_cast<const unsigned char*>(slot), 64);

    zse_fft_slot_header hdr0{};
    ASSERT_TRUE(ring.read(0, out, hdr0));
    EXPECT_EQ(hdr0.bins, 4096u);
    EXPECT_LT(hdr0.timestamp_ns, hdr.timestamp_ns + 1);
    EXPECT_FALSE(ring.read(2, out, hdr));   // not written yet
    EXPECT_FALSE(ring.read(-1, out, hdr));
}

TEST(FftRing, WrapAroundOverwritesOldest) {
    FftRing ring(256);
    for (int i = 0; i < 40; i++) ASSERT_TRUE(writeFrame(ring, 256, (float)i));
    EXPECT_EQ(writeSeq(ring.header()), 39);

    std::vector<float> out;
    zse_fft_slot_header hdr{};
    EXPECT_FALSE(ring.read(0, out, hdr));
    EXPECT_FALSE(ring.read(7, out, hdr));   // 7 + 32 = 39 overwrote it
    EXPECT_TRUE(ring.read(8, out, hdr));    // oldest surviving frame
    EXPECT_EQ(out[0], 8.0f);
    ASSERT_TRUE(ring.read(39, out, hdr));
    EXPECT_EQ(out[0], 39.0f);
}

TEST(FftRing, TornReadDetected) {
    FftRing ring(128);
    ASSERT_TRUE(writeFrame(ring, 128, 1.0f));
    float* p = ring.beginWrite(128, 1e6, 1e6);  // frame 1, never ended
    ASSERT_NE(p, nullptr);
    std::fill(p, p + 64, 2.0f);

    std::vector<float> out;
    zse_fft_slot_header hdr{};
    EXPECT_FALSE(ring.read(1, out, hdr));
    EXPECT_EQ(writeSeq(ring.header()), 0);
    EXPECT_TRUE(ring.read(0, out, hdr));

    ring.endWrite();
    EXPECT_TRUE(ring.read(1, out, hdr));
}

TEST(FftRing, RejectsOversizedFrameAndUnpairedEndIsNoop) {
    FftRing ring(128);
    EXPECT_EQ(ring.beginWrite(129, 0, 0), nullptr);
    EXPECT_EQ(ring.beginWrite(0, 0, 0), nullptr);
    ring.endWrite();  // no frame in progress: ignored
    EXPECT_EQ(writeSeq(ring.header()), -1);
    EXPECT_TRUE(writeFrame(ring, 128, 3.0f));
    EXPECT_EQ(writeSeq(ring.header()), 0);
}

TEST(FftRing, ResizeBumpsGeneration) {
    FftRing ring(1024);
    ASSERT_TRUE(writeFrame(ring, 1024, 5.0f));
    const zse_fft_ring* old = ring.header();
    const uint32_t gen0 = generation(old);

    uint32_t notified = 0;
    ring.onGenerationChanged.subscribe([&](const uint32_t& g) { notified = g; });
    ring.resize(8192);

    const zse_fft_ring* cur = ring.header();
    ASSERT_NE(cur, old);
    EXPECT_EQ(cur->max_bins, 8192u);
    EXPECT_EQ(generation(cur), gen0 + 1);
    EXPECT_EQ(notified, gen0 + 1);
    EXPECT_GE(cur->slot_stride_bytes, 64u + 8192u * 4u);

    // The retired allocation stays readable; its generation tells a stale reader to re-attach
    EXPECT_EQ(old->magic, ZSE_FFT_MAGIC);
    EXPECT_EQ(generation(old), gen0 + 1);
    std::vector<float> out;
    zse_fft_slot_header hdr{};
    EXPECT_TRUE(FftRing::readFrom(old, 0, out, hdr));
    EXPECT_EQ(out[0], 5.0f);

    // Frame numbering continues across generations
    EXPECT_EQ(writeSeq(cur), -1);
    ASSERT_TRUE(writeFrame(ring, 8192, 6.0f));
    EXPECT_EQ(writeSeq(cur), 1);
    ASSERT_TRUE(ring.read(1, out, hdr));
    EXPECT_EQ(out.size(), 8192u);
    EXPECT_EQ(out[8191], 6.0f);

    ring.resize(8192);  // same size: no reallocation
    EXPECT_EQ(ring.header(), cur);
    EXPECT_EQ(generation(cur), gen0 + 1);

    // reallocate(): same reallocation, no signal; returns the new generation (0 when unchanged)
    notified = 0;
    EXPECT_EQ(ring.reallocate(8192), 0u);
    EXPECT_EQ(ring.reallocate(16384), gen0 + 2);
    EXPECT_EQ(notified, 0u);
    EXPECT_EQ(ring.header()->max_bins, 16384u);
}

TEST(FftRing, ConcurrentReaderWriter) {
    constexpr uint32_t kBins = 8192;
    constexpr int kFrames = 10000;
    FftRing ring(kBins);
    std::atomic<bool> done{false};
    std::atomic<int> mixed{0}, good{0};

    std::thread reader([&] {
        std::vector<float> out;
        zse_fft_slot_header hdr{};
        while (!done.load(std::memory_order_acquire)) {
            // Alternate between the latest frame and the oldest one the writer overwrites next (it is writing
            // write_seq + 1 and then starts write_seq + 2 = q + 32 in the same slot), to provoke torn copies.
            for (int64_t back : {0, 30, 30, 29}) {
                const int64_t q = writeSeq(ring.header()) - back;
                if (q < 0 || !ring.read(q, out, hdr)) continue;
                const float k = (float)q;
                bool ok = out.size() == kBins && hdr.bins == kBins &&
                          std::all_of(out.begin(), out.end(), [k](float v) { return v == k; });
                (ok ? good : mixed).fetch_add(1);
            }
        }
    });

    // No ASSERT inside the loop: returning early would destroy the joinable reader thread
    int refused = 0;
    for (int i = 0; i < kFrames; i++) refused += writeFrame(ring, kBins, (float)i) ? 0 : 1;
    // On a loaded runner the writer can finish before the reader is first scheduled; give it a bounded
    // window to observe the (now stable) final frame so good > 0 is deterministic.
    for (int i = 0; i < 2000 && good.load() == 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    done.store(true, std::memory_order_release);
    reader.join();

    EXPECT_EQ(refused, 0);
    EXPECT_EQ(mixed.load(), 0);
    EXPECT_GT(good.load(), 0);
    EXPECT_EQ(writeSeq(ring.header()), kFrames - 1);
}

// zse_fft_slot never points outside the allocation, also for a negative seq (e.g. write_seq == -1 before the first
// frame): the index is computed as an unsigned remainder.
TEST(FftRing, SlotOfNegativeSeqStaysInsideTheRing) {
    FftRing ring(1024);
    const zse_fft_ring* h = ring.header();
    const auto* base = reinterpret_cast<const unsigned char*>(h);
    const unsigned char* end = base + ZSE_FFT_SLOTS_OFFSET + (size_t)h->slot_count * h->slot_stride_bytes;
    for (int64_t seq : {int64_t(-1), int64_t(-31), int64_t(-32), int64_t(-33), INT64_MIN, int64_t(0), INT64_MAX}) {
        const auto* s = reinterpret_cast<const unsigned char*>(zse_fft_slot(h, seq));
        EXPECT_GE(s, base + ZSE_FFT_SLOTS_OFFSET) << seq;
        EXPECT_LT(s, end) << seq;
        EXPECT_EQ((size_t)(s - base - ZSE_FFT_SLOTS_OFFSET) % h->slot_stride_bytes, 0u) << seq;
    }
    std::vector<float> out;
    zse_fft_slot_header hdr{};
    EXPECT_FALSE(FftRing::readFrom(h, -1, out, hdr));
}
