// SPDX-License-Identifier: GPL-3.0-or-later
// Crash fix (Release self-test, 0xC0000005 in volk_32f_x2_dot_prod_32f inside the RDS demodulator's clock recovery):
// upstream SDR++'s MM clock recovery let a NaN through its error clamp, the NaN poisoned the loop phase and
// offset += floorf(NaN) read gigabytes before its buffer. Its interpolation history also started as dirty memory, and
// FastAGC's gain was clamped only from above. These tests feed the blocks non-finite samples and check that nothing is
// read out of range and the outputs stay finite.
#include <gtest/gtest.h>
#include <dsp/clock_recovery/fd.h>
#include <dsp/clock_recovery/mm.h>
#include <dsp/loop/fast_agc.h>
#include <cmath>
#include <limits>
#include <vector>

namespace {

// Exposes the protected state the guards protect
template <class T>
struct TestMM : dsp::clock_recovery::MM<T> {
    int offset() const { return this->MM<T>::offset; }
    T* history() { return this->buffer; }
    int taps() const { return this->_interpTapCount; }
};
struct TestFD : dsp::clock_recovery::FD {
    int offset() const { return this->FD::offset; }
};
struct TestAGC : dsp::loop::FastAGC<dsp::complex_t> {
    float gain() const { return this->_gain; }
};

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();

std::vector<float> rdsLike(int n, int seed) {
    std::vector<float> v(n);
    for (int i = 0; i < n; i++) v[i] = std::sin(0.75f * (i + seed)) + 0.1f * std::sin(0.13f * i);
    return v;
}

}  // namespace

TEST(DspGuards, MmFloatSurvivesNonFiniteSamplesAndDirtyHistory) {
    TestMM<float> mm;
    mm.init(nullptr, 5000.0 / (2375.0 / 2.0), 1e-6, 0.01, 0.01);  // the RDS demodulator's parameters
    for (int i = 0; i < mm.taps() - 1; i++) mm.history()[i] = kNaN;  // what dirty volk_malloc memory can hold
    std::vector<float> out(STREAM_BUFFER_SIZE);
    for (int block = 0; block < 200; block++) {
        auto in = rdsLike(2048, block * 2048);
        if (block % 3 == 0) in[block % 2048] = kNaN;
        if (block % 5 == 0) in[(block * 7) % 2048] = kInf;
        if (block % 7 == 0) in[(block * 11) % 2048] = -kInf;
        const int n = mm.process(static_cast<int>(in.size()), in.data(), out.data());
        ASSERT_GE(n, 0);
        ASSERT_LE(n, static_cast<int>(out.size()));
        for (int i = 0; i < n; i++) ASSERT_TRUE(std::isfinite(out[i])) << "block " << block << " sample " << i;
        ASSERT_GE(mm.offset(), 0) << "block " << block;
        ASSERT_LE(mm.offset(), STREAM_BUFFER_SIZE) << "block " << block;
    }
}

TEST(DspGuards, MmComplexSurvivesNonFiniteSamples) {
    TestMM<dsp::complex_t> mm;
    mm.init(nullptr, 4.0, 1e-6, 0.01, 0.01);
    std::vector<dsp::complex_t> in(1024), out(STREAM_BUFFER_SIZE);
    for (int block = 0; block < 100; block++) {
        for (int i = 0; i < 1024; i++) in[i] = { std::cos(0.7f * i), std::sin(0.7f * i) };
        in[block % 1024] = { kNaN, kInf };
        const int n = mm.process(1024, in.data(), out.data());
        for (int i = 0; i < n; i++) ASSERT_TRUE(std::isfinite(out[i].re) && std::isfinite(out[i].im));
        ASSERT_GE(mm.offset(), 0);
    }
}

TEST(DspGuards, FdSurvivesNonFiniteSamples) {
    TestFD fd;
    fd.init(nullptr, 4.0, 1e-6, 0.01, 0.01);
    std::vector<float> out(STREAM_BUFFER_SIZE);
    for (int block = 0; block < 100; block++) {
        auto in = rdsLike(1024, block);
        in[block % 1024] = (block & 1) ? kNaN : kInf;
        const int n = fd.process(1024, in.data(), out.data());
        for (int i = 0; i < n; i++) ASSERT_TRUE(std::isfinite(out[i]));
        ASSERT_GE(fd.offset(), 0);
    }
}

TEST(DspGuards, FastAgcGainStaysInRange) {
    TestAGC agc;
    agc.init(nullptr, 1.0, 1e6, 0.1);  // the RDS demodulator's AGC
    std::vector<dsp::complex_t> in(256), out(256);
    for (auto& v : in) v = { 0.0f, 0.0f };  // silence: the gain climbs to its maximum
    for (int i = 0; i < 100; i++) agc.process(256, in.data(), out.data());
    EXPECT_LE(agc.gain(), 1e6f);
    for (auto& v : in) v = { 1.0f, 0.0f };  // then a loud burst: it used to drive the gain negative
    agc.process(256, in.data(), out.data());
    EXPECT_GE(agc.gain(), 0.0f);
    in[10] = { kNaN, 0.0f };
    agc.process(256, in.data(), out.data());
    EXPECT_TRUE(std::isfinite(agc.gain()));
    EXPECT_GE(agc.gain(), 0.0f);
}
