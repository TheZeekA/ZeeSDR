// SPDX-License-Identifier: GPL-3.0-or-later
#include <zeesdr/fft/fft_ring.h>

#include <chrono>
#include <cstring>
#include <new>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace zeesdr {

namespace {

constexpr size_t kAlign = 64;

// Shared fields sit at 8-byte multiples from a 64-byte aligned base (slot stride is a multiple of 64).
static_assert(std::atomic_ref<int64_t>::required_alignment <= 8 && std::atomic_ref<uint32_t>::required_alignment <= 4);
static_assert(ZSE_FFT_SLOTS_OFFSET % kAlign == 0);

// The C struct marks the shared fields volatile; all C++ access goes through atomic_ref on the non-volatile view.
std::atomic_ref<int64_t> atomic(volatile int64_t& v) { return std::atomic_ref<int64_t>(const_cast<int64_t&>(v)); }
std::atomic_ref<uint32_t> atomic(volatile uint32_t& v) { return std::atomic_ref<uint32_t>(const_cast<uint32_t&>(v)); }
int64_t loadAcquire(const volatile int64_t& v) { return atomic(const_cast<volatile int64_t&>(v)).load(std::memory_order_acquire); }

uint32_t strideFor(uint32_t maxBins) {
    size_t bytes = sizeof(zse_fft_slot_header) + (size_t)maxBins * sizeof(float);
    return (uint32_t)((bytes + kAlign - 1) / kAlign * kAlign);
}

zse_fft_slot_header* slotAt(zse_fft_ring* r, int64_t seq) { return const_cast<zse_fft_slot_header*>(zse_fft_slot(r, seq)); }

int64_t nowNs() {
#ifdef _WIN32
    static const int64_t freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (int64_t)f.QuadPart; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    const int64_t t = c.QuadPart;
    return (t / freq) * 1000000000LL + (t % freq) * 1000000000LL / freq;
#else
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}

}  // namespace

void FftRing::AlignedFree::operator()(unsigned char* p) const { ::operator delete[](p, std::align_val_t{kAlign}); }

FftRing::Block FftRing::allocate(uint32_t maxBins, uint32_t generation) {
    const uint32_t stride = strideFor(maxBins);
    const size_t total = ZSE_FFT_SLOTS_OFFSET + (size_t)ZSE_FFT_SLOT_COUNT * stride;
    Block b(static_cast<unsigned char*>(::operator new[](total, std::align_val_t{kAlign})));
    std::memset(b.get(), 0, total);  // every slot seq = 0: never written
    auto* h = reinterpret_cast<zse_fft_ring*>(b.get());
    h->magic = ZSE_FFT_MAGIC;
    h->version = ZSE_FFT_VERSION;
    h->slot_count = ZSE_FFT_SLOT_COUNT;
    h->max_bins = maxBins;
    h->write_seq = -1;
    h->generation = generation;
    h->slot_stride_bytes = stride;
    return b;
}

FftRing::FftRing(uint32_t maxBins) {
    blocks_.push_back(allocate(maxBins, 0));
    cur_.store(reinterpret_cast<zse_fft_ring*>(blocks_.back().get()), std::memory_order_release);
}

FftRing::~FftRing() = default;

uint32_t FftRing::reallocate(uint32_t maxBins) {
    std::lock_guard<std::mutex> lk(writeMtx_);  // waits for a frame in progress
    zse_fft_ring* old = cur_.load(std::memory_order_relaxed);
    if (old->max_bins == maxBins) { return 0; }
    const uint32_t newGen = old->generation + 1;
    blocks_.push_back(allocate(maxBins, newGen));
    cur_.store(reinterpret_cast<zse_fft_ring*>(blocks_.back().get()), std::memory_order_release);
    // Tell readers still holding the retired header to re-attach. The retired block stays allocated.
    atomic(old->generation).store(newGen, std::memory_order_release);
    return newGen;
}

void FftRing::resize(uint32_t maxBins) {
    if (uint32_t newGen = reallocate(maxBins)) { onGenerationChanged.emit(newGen); }
}

float* FftRing::beginWrite(uint32_t bins, double centerHz, double sampleRate) {
    writeMtx_.lock();
    zse_fft_ring* r = cur_.load(std::memory_order_relaxed);
    if (bins == 0 || bins > r->max_bins) {
        writeMtx_.unlock();
        return nullptr;
    }
    const int64_t n = nextSeq_;
    zse_fft_slot_header* s = slotAt(r, n);
    atomic(s->seq).store(2 * n + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    std::atomic_ref<uint32_t>(s->bins).store(bins, std::memory_order_relaxed);
    s->center_hz = centerHz;
    s->sample_rate = sampleRate;
    s->timestamp_ns = nowNs();
    writing_ = r;
    writingSlot_ = s;
    return const_cast<float*>(zse_fft_slot_data(s));  // mutex stays held until endWrite
}

void FftRing::endWrite() {
    if (!writing_) { return; }  // beginWrite failed or was not called: nothing to publish
    const int64_t n = nextSeq_++;
    atomic(writingSlot_->seq).store(2 * n + 2, std::memory_order_release);
    atomic(writing_->write_seq).store(n, std::memory_order_release);
    writing_ = nullptr;
    writingSlot_ = nullptr;
    writeMtx_.unlock();
}

const zse_fft_ring* FftRing::header() const { return cur_.load(std::memory_order_acquire); }

bool FftRing::read(int64_t seq, std::vector<float>& out, zse_fft_slot_header& hdr) const {
    return readFrom(header(), seq, out, hdr);
}

bool FftRing::readFrom(const zse_fft_ring* ring, int64_t seq, std::vector<float>& out, zse_fft_slot_header& hdr) {
    if (!ring || seq < 0) { return false; }
    const zse_fft_slot_header* s = zse_fft_slot(ring, seq);
    const int64_t expected = 2 * seq + 2;
    const int64_t s1 = loadAcquire(s->seq);
    if (s1 != expected) { return false; }
    const uint32_t bins = std::atomic_ref<uint32_t>(const_cast<uint32_t&>(s->bins)).load(std::memory_order_relaxed);
    // Validate against max_bins of the same header the slot was located from (bins could be torn/stale).
    if (bins == 0 || bins > ring->max_bins) { return false; }
    // Seqlock copy: the writer may overwrite the slot concurrently; the re-check of seq below discards torn copies.
    // The plain (non-atomic) copy is formally a data race in the C++ model; this is standard seqlock practice.
    hdr = zse_fft_slot_header{};  // _pad/_reserved zero
    hdr.bins = bins;
    hdr.center_hz = s->center_hz;
    hdr.sample_rate = s->sample_rate;
    hdr.timestamp_ns = s->timestamp_ns;
    out.resize(bins);
    std::memcpy(out.data(), zse_fft_slot_data(s), (size_t)bins * sizeof(float));
    std::atomic_thread_fence(std::memory_order_acquire);
    const int64_t s2 = atomic(const_cast<volatile int64_t&>(s->seq)).load(std::memory_order_relaxed);
    if (s2 != s1) { return false; }
    hdr.seq = s1;
    return true;
}

FftRing& fftRing() {
    // Deliberately leaked: blocks must never be freed while a reader (e.g. the renderer DLL during process
    // detach) might still hold a header pointer.
    static FftRing* ring = new FftRing;
    return *ring;
}

}  // namespace zeesdr
