// SPDX-License-Identifier: GPL-3.0-or-later
// Lock-free FFT spectrum ring shared in-process between the engine (single writer) and any number of readers
// (the Phase 1 Direct3D waterfall renderer reads it directly). The C part of this header is an ABI: it must
// stay C-compatible and its layout must not change without bumping ZSE_FFT_VERSION.
//
// Memory layout of one allocation (64-byte aligned):
//   [0, 64)                       zse_fft_ring header (32 bytes used, rest zero)
//   [64 + i*slot_stride_bytes)    slot i, i in [0, slot_count): zse_fft_slot_header (64 bytes) followed by
//                                 `bins` floats (dBFS), so every slot's floats start 64-byte aligned.
//                                 slot_stride_bytes = round_up(64 + max_bins*4, 64).
//
// Frame numbering: frames get consecutive numbers n = 0, 1, 2, ... for the lifetime of the ring (numbering
// continues across reallocations). Frame n lives in slot n % slot_count.
//
// Seqlock encoding of zse_fft_slot_header.seq:
//   0          slot never written in this allocation
//   2n + 1     frame n is being written (odd = unstable, do not trust the contents)
//   2n + 2     frame n is complete and stable
// write_seq is the number n of the last completed frame in this allocation, or -1 if none yet.
//
// Writer (FftRing::beginWrite/endWrite): store seq = 2n+1 (relaxed) + release fence; write header fields and
// floats; store seq = 2n+2 (release); store write_seq = n (release).
// Reader of frame n (FftRing::readFrom does exactly this):
//   locate the slot from a header pointer r; s1 = acquire-load slot.seq; reject unless s1 == 2n+2;
//   load bins (relaxed); reject if bins == 0 or bins > r->max_bins (the same header r, never another one);
//   copy header fields and `bins` floats; acquire fence; s2 = relaxed-load slot.seq; reject unless s2 == s1.
// A rejected read means the frame is not written yet, was overwritten (the writer lapped the reader), or is
// being written; the reader simply moves on to a newer frame.
// C/C++ readers should access the volatile seq/write_seq/generation fields with atomic loads
// (std::atomic_ref, or InterlockedCompareExchange64/__iso_volatile_load64 in C).
//
// Reallocation: when the maximum bin count changes the engine allocates a new ring, bumps `generation` in both
// the new header and the retired one, and publishes the new header (zse_fft_attach, Task 8). Retired
// allocations are never freed: the process-wide fftRing() is deliberately leaked, so not even process detach
// frees them, and a reader holding an old header pointer never faults. It detects the reallocation by
// seeing `generation` differ from the value it attached with, and re-attaches.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define ZSE_FFT_MAGIC 0x5446465Au   /* 'ZFFT' */
#define ZSE_FFT_VERSION 1u
#define ZSE_FFT_SLOT_COUNT 32u
#define ZSE_FFT_SLOTS_OFFSET 64u    /* byte offset of slot 0 from the zse_fft_ring header */
#define ZSE_FFT_SLOT_DATA_OFFSET 64u /* byte offset of a slot's floats from its zse_fft_slot_header */

typedef struct zse_fft_slot_header {
    volatile int64_t seq;      /* even = stable, odd = being written (seqlock); see encoding above */
    uint32_t bins; uint32_t _pad;
    double center_hz; double sample_rate; int64_t timestamp_ns;  /* QPC-based */
    uint8_t _reserved[24];     /* zero; pads the header to 64 bytes so the floats are 64-byte aligned */
} zse_fft_slot_header;         /* 64 bytes; followed by `bins` floats (dBFS) at offset 64 */

typedef struct zse_fft_ring {
    uint32_t magic, version, slot_count /*32*/, max_bins;
    volatile int64_t write_seq;     /* seq of last completed frame, -1 if none */
    volatile uint32_t generation;   /* bumped when the ring is reallocated */
    uint32_t slot_stride_bytes;     /* header + max_bins*4, 64-byte aligned */
    /* slots follow at offset 64 */
} zse_fft_ring;

#ifdef __cplusplus
static_assert(sizeof(zse_fft_slot_header) == 64 && sizeof(zse_fft_slot_header) == ZSE_FFT_SLOT_DATA_OFFSET,
              "zse_fft_slot_header is ABI; the floats start at slot offset 64");
static_assert(offsetof(zse_fft_slot_header, bins) == 8 && offsetof(zse_fft_slot_header, center_hz) == 16 &&
              offsetof(zse_fft_slot_header, sample_rate) == 24 && offsetof(zse_fft_slot_header, timestamp_ns) == 32 &&
              offsetof(zse_fft_slot_header, _reserved) == 40,
              "zse_fft_slot_header is ABI");
static_assert(offsetof(zse_fft_ring, write_seq) == 16 && offsetof(zse_fft_ring, generation) == 24 &&
              offsetof(zse_fft_ring, slot_stride_bytes) == 28, "zse_fft_ring is ABI");
static_assert(sizeof(zse_fft_ring) <= ZSE_FFT_SLOTS_OFFSET, "zse_fft_ring header must fit before the slots");
#define ZSE_FFT_INLINE inline
#else
_Static_assert(sizeof(zse_fft_slot_header) == 64, "zse_fft_slot_header is ABI");
_Static_assert(sizeof(zse_fft_ring) <= ZSE_FFT_SLOTS_OFFSET, "zse_fft_ring header must fit before the slots");
#define ZSE_FFT_INLINE static inline
#endif

/* Slot holding frame `seq`: slot index = (uint64_t)seq % slot_count, so the result always lies inside the ring, even
 * for a negative seq (write_seq is -1 before the first frame). There is no frame with a negative number: readers
 * must not read one (check write_seq >= 0 first; FftRing::readFrom rejects seq < 0). */
ZSE_FFT_INLINE const zse_fft_slot_header* zse_fft_slot(const zse_fft_ring* r, int64_t seq) {
    return (const zse_fft_slot_header*)((const unsigned char*)r + ZSE_FFT_SLOTS_OFFSET +
                                        (size_t)((uint64_t)seq % r->slot_count) * r->slot_stride_bytes);
}
/* The dBFS floats following a slot header. */
ZSE_FFT_INLINE const float* zse_fft_slot_data(const zse_fft_slot_header* s) {
    return (const float*)((const unsigned char*)s + ZSE_FFT_SLOT_DATA_OFFSET);
}

// The C++ owner class below needs engine-internal headers (zeesdr/api.h, events/signal.h) that are not installed.
// Consumers of the installed/abi headers (zeesdr::abi defines ZSE_FFT_RING_NO_CXX) see only the C part above,
// which is self-contained (<stddef.h>, <stdint.h>) in C and in C++.
#if defined(__cplusplus) && !defined(ZSE_FFT_RING_NO_CXX)
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>
#include <zeesdr/api.h>
#include <zeesdr/events/signal.h>

namespace zeesdr {

// Owner of the FFT ring. Threading: one writer thread calls beginWrite/endWrite (the IQ front end FFT thread);
// resize() may be called from any thread (it waits for an in-progress frame); read/readFrom/header from any
// thread, any number of readers, never blocking the writer.
class ZEESDR_API FftRing {
public:
    explicit FftRing(uint32_t maxBins = 0);
    ~FftRing();
    FftRing(const FftRing&) = delete;
    FftRing& operator=(const FftRing&) = delete;

    // Reallocates for `maxBins` if it differs from the current max_bins: the old allocation is retired (kept
    // until destruction), generation is bumped in old and new header, then onGenerationChanged(new generation)
    // is emitted. No-op if maxBins equals the current max_bins.
    void resize(uint32_t maxBins);
    // resize() without the signal: returns the new generation, or 0 if nothing changed. For callers that must
    // emit onGenerationChanged themselves after releasing their own locks (Engine::setFFTSize).
    uint32_t reallocate(uint32_t maxBins);

    // Starts the next frame and returns where to write its `bins` floats, or nullptr (nothing started) if
    // bins == 0 or bins > max_bins. A non-null result must be followed by endWrite() on the same thread.
    float* beginWrite(uint32_t bins, double centerHz, double sampleRate);
    // Publishes the frame started by beginWrite. Ignored if no frame is in progress (e.g. beginWrite failed).
    void endWrite();

    // Current allocation (never null). Stays valid until the FftRing is destroyed, also after a resize.
    const zse_fft_ring* header() const;

    // Copies frame `seq` from the current allocation. False if it is not (or no longer, or not yet completely)
    // in the ring. On success out holds hdr.bins floats and hdr.seq == 2*seq + 2.
    bool read(int64_t seq, std::vector<float>& out, zse_fft_slot_header& hdr) const;
    // Same, from any allocation (e.g. a retired header a reader still holds).
    static bool readFrom(const zse_fft_ring* ring, int64_t seq, std::vector<float>& out, zse_fft_slot_header& hdr);

    // Emitted (outside internal locks) after resize() reallocated, and by the engine after its own reallocate()
    // calls; argument is the new generation.
    // Task 8 turns this into ZSE_EVT_FFT_RING_CHANGED.
    Signal<uint32_t> onGenerationChanged;

private:
    struct AlignedFree { void operator()(unsigned char* p) const; };
    using Block = std::unique_ptr<unsigned char[], AlignedFree>;
    static Block allocate(uint32_t maxBins, uint32_t generation);

    std::atomic<zse_fft_ring*> cur_{nullptr};
    std::vector<Block> blocks_;   // current + retired allocations; guarded by writeMtx_
    std::mutex writeMtx_;         // held from beginWrite to endWrite, and by resize
    int64_t nextSeq_ = 0;         // writer-owned (under writeMtx_)
    zse_fft_ring* writing_ = nullptr;          // allocation of the frame in progress, null if none
    zse_fft_slot_header* writingSlot_ = nullptr;
};

// Process-wide ring fed by the engine's IQ front end (lives in zeesdr_core.dll).
ZEESDR_API FftRing& fftRing();

}  // namespace zeesdr
#endif
