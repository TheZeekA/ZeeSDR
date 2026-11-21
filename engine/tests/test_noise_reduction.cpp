// SPDX-License-Identifier: GPL-3.0-or-later
// "Reduce hiss & static" DSP library (engine/zeesdr/audio_nr). Synthetic speech-like audio plus white noise, clicks and a
// whistle: the tests measure signal-to-noise improvement, damage to the wanted sound, latency, bit-exact bypass, and that
// process() allocates nothing and never produces NaN or denormals.
#include <gtest/gtest.h>
#include <zeesdr/audio_nr/noise_reduction.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>
#include <random>
#include <vector>

using namespace zeesdr::nr;

// ---- allocation counter: every operator new in this test program counts while g_countAllocs is set ------------------------
static std::atomic<bool> g_countAllocs{ false };
static std::atomic<long> g_allocs{ 0 };
void* operator new(std::size_t n) {
    if (g_countAllocs.load(std::memory_order_relaxed)) { g_allocs.fetch_add(1, std::memory_order_relaxed); }
    if (void* p = std::malloc(n ? n : 1)) { return p; }
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {

constexpr double kFs = 48000.0;
constexpr double kPi = 3.14159265358979323846;

struct Stereo { std::vector<float> l, r; };

// Voiced speech-like audio: 140 Hz harmonics with a falling spectrum up to 3.5 kHz, a slow vibrato, and a syllable rhythm
// (about 3 syllables a second with real pauses). Returns the mono signal.
std::vector<float> speechLike(int n, double rms = 0.08, double f0 = 140.0) {
    std::vector<float> x(static_cast<size_t>(n));
    double phase = 0.0, e = 0.0;
    for (int i = 0; i < n; i++) {
        const double t = i / kFs;
        const double f = f0 * (1.0 + 0.03 * std::sin(2 * kPi * 4.7 * t));
        phase += 2 * kPi * f / kFs;
        double v = 0.0;
        for (int h = 1; h * f < 3500.0; h++) { v += std::sin(h * phase) / h; }
        const double syl = std::max(0.0, std::sin(2 * kPi * 1.6 * t + 0.3));  // 0 in the pauses
        const double env = std::pow(syl, 0.7);
        x[static_cast<size_t>(i)] = static_cast<float>(v * env);
        e += v * env * v * env;
    }
    const double g = rms / std::sqrt(e / n);
    for (auto& v : x) { v = static_cast<float>(v * g); }
    return x;
}

std::vector<float> whiteNoise(int n, double sigma, unsigned seed) {
    std::mt19937 gen(seed);
    std::normal_distribution<float> d(0.0f, static_cast<float>(sigma));
    std::vector<float> x(static_cast<size_t>(n));
    for (auto& v : x) { v = d(gen); }
    return x;
}

// A mono signal on both channels, interleaved.
std::vector<float> interleave(const std::vector<float>& a, const std::vector<float>& b) {
    std::vector<float> o(a.size() * 2);
    for (size_t i = 0; i < a.size(); i++) { o[2 * i] = a[i]; o[2 * i + 1] = b[i]; }
    return o;
}

std::vector<float> run(NoiseReducer& nr, const std::vector<float>& in, int block = 1024) {
    std::vector<float> out(in.size());
    const int frames = static_cast<int>(in.size() / 2);
    for (int f = 0; f < frames; f += block) {
        const int n = std::min(block, frames - f);
        nr.process(in.data() + 2 * f, out.data() + 2 * f, n);
    }
    return out;
}

std::vector<float> channel(const std::vector<float>& il, int c) {
    std::vector<float> o(il.size() / 2);
    for (size_t i = 0; i < o.size(); i++) { o[i] = il[2 * i + static_cast<size_t>(c)]; }
    return o;
}

// Energy of (y[i + delay] - ref[i]) over [from, to) of ref's time base.
double errEnergy(const std::vector<float>& y, const std::vector<float>& ref, int delay, int from, int to) {
    double e = 0;
    for (int i = from; i < to; i++) {
        const double d = y[static_cast<size_t>(i + delay)] - ref[static_cast<size_t>(i)];
        e += d * d;
    }
    return e;
}

double energy(const std::vector<float>& x, int from, int to) {
    double e = 0;
    for (int i = from; i < to; i++) { e += static_cast<double>(x[static_cast<size_t>(i)]) * x[static_cast<size_t>(i)]; }
    return e;
}

// Power of one frequency (Goertzel), per sample.
double tonePower(const std::vector<float>& x, double hz, int from, int to) {
    double re = 0, im = 0;
    for (int i = from; i < to; i++) {
        const double a = 2 * kPi * hz * i / kFs;
        re += x[static_cast<size_t>(i)] * std::cos(a);
        im -= x[static_cast<size_t>(i)] * std::sin(a);
    }
    const double n = to - from;
    return (re * re + im * im) / (n * n);
}

double db(double ratio) { return 10.0 * std::log10(ratio); }

// The delay (in samples) at which y best matches ref, searched in [0, maxDelay].
int bestDelay(const std::vector<float>& y, const std::vector<float>& ref, int maxDelay, int from, int to) {
    int best = 0;
    double bestC = -1e30;
    for (int d = 0; d <= maxDelay; d++) {
        double c = 0;
        for (int i = from; i < to; i++) { c += static_cast<double>(y[static_cast<size_t>(i + d)]) * ref[static_cast<size_t>(i)]; }
        if (c > bestC) { bestC = c; best = d; }
    }
    return best;
}

// Speech-like + white noise at about 6 dB signal-to-noise (the speech has pauses, so it is lower still on average).
struct NoisyCase {
    int n;
    std::vector<float> clean, noise, in;
    NoisyCase(int seconds, double speechRms = 0.08, double sigma = 0.04) {
        n = static_cast<int>(kFs) * seconds;
        clean = speechLike(n, speechRms);
        noise = whiteNoise(n, sigma, 7);
        std::vector<float> mix(clean.size());
        for (size_t i = 0; i < mix.size(); i++) { mix[i] = clean[i] + noise[i]; }
        in = interleave(mix, mix);
    }
};

double snrGainDb(const Settings& s, int delayHint = -1) {
    NoisyCase c(8);
    NoiseReducer nr;
    nr.setSettings(s);
    nr.setEnabled(true);
    const std::vector<float> out = run(nr, c.in);
    const std::vector<float> y = channel(out, 0);
    const int lat = delayHint >= 0 ? delayHint : nr.latencySamples();
    const int from = static_cast<int>(kFs), to = c.n - 4096;  // after the learning
    const double before = energy(c.noise, from, to);
    const double after = errEnergy(y, c.clean, lat, from, to);
    return db(before / after);
}

}  // namespace

TEST(NoiseReduction, ProfilesGrowWithTheLevel) {
    for (Family f : { Family::Wfm, Family::Nfm, Family::Am, Family::Ssb }) {
        const Settings off = profile(f, Level::Off), cu = profile(f, Level::Custom);
        EXPECT_FALSE(off.any());
        EXPECT_FALSE(cu.any());
        const Settings a = profile(f, Level::Light), b = profile(f, Level::Medium), c = profile(f, Level::Strong);
        EXPECT_TRUE(a.any());
        EXPECT_LT(a.hissPercent, b.hissPercent);
        EXPECT_LT(b.hissPercent, c.hissPercent);
        EXPECT_LE(a.blankerPercent, b.blankerPercent);
        EXPECT_LE(b.blankerPercent, c.blankerPercent);
        EXPECT_LE(a.hissPercent, 100);
        for (const Settings& s : { a, b, c }) {
            EXPECT_TRUE(s.trebleCutHz == 0 || (s.trebleCutHz >= kMinTrebleCutHz && s.trebleCutHz <= kMaxTrebleCutHz));
        }
    }
    // WFM keeps its music: never cut below 9 kHz. Speech modes cut harder than WFM does at Strong.
    EXPECT_GE(profile(Family::Wfm, Level::Strong).trebleCutHz, 9000);
    EXPECT_LT(profile(Family::Ssb, Level::Strong).trebleCutHz, 3000 + 1);
    EXPECT_FALSE(profile(Family::Wfm, Level::Strong).autoNotch);
    EXPECT_TRUE(profile(Family::Ssb, Level::Medium).autoNotch);
}

TEST(NoiseReduction, LevelKeysRoundTrip) {
    for (Level l : { Level::Off, Level::Light, Level::Medium, Level::Strong, Level::Custom }) {
        Level back = Level::Off;
        ASSERT_TRUE(levelFromKey(levelKey(l), back));
        EXPECT_EQ(back, l);
    }
    Level x = Level::Light;
    EXPECT_FALSE(levelFromKey("loud", x));
    EXPECT_EQ(x, Level::Light);
}

TEST(NoiseReduction, BypassIsBitExactWhenOffOrAllStagesOff) {
    NoisyCase c(2);
    std::vector<float> in = c.in;
    in[10] = 3.5f;  // past the sanitiser's range: bypass must not touch it either
    for (int mode = 0; mode < 3; mode++) {
        NoiseReducer nr;
        if (mode == 0) { nr.setSettings(profile(Family::Nfm, Level::Strong)); nr.setEnabled(false); }  // everything on, switched off
        if (mode == 1) { nr.setSettings(Settings{}); nr.setEnabled(true); }                              // switched on, nothing to do
        if (mode == 2) { nr.setSettings(profile(Family::Nfm, Level::Strong)); nr.setEnabled(true); nr.setEnabled(false); }
        const std::vector<float> out = run(nr, in, 777);
        ASSERT_EQ(out.size(), in.size());
        EXPECT_EQ(std::memcmp(out.data(), in.data(), in.size() * sizeof(float)), 0) << "mode " << mode;
        // in place
        std::vector<float> same = in;
        nr.process(same.data(), same.data(), static_cast<int>(same.size() / 2));
        EXPECT_EQ(std::memcmp(same.data(), in.data(), in.size() * sizeof(float)), 0) << "in place, mode " << mode;
    }
    NoiseReducer nr;
    EXPECT_EQ(nr.latencySamples(), 0);
}

TEST(NoiseReduction, ReportedLatencyIsTheRealDelay) {
    // A speech-like signal with vibrato never repeats exactly, so the best-matching delay is the delay.
    const int n = static_cast<int>(kFs) * 3;
    const std::vector<float> tone = speechLike(n, 0.1);
    const std::vector<float> noise = whiteNoise(n, 0.002, 3);
    std::vector<float> mix(tone.size());
    for (size_t i = 0; i < mix.size(); i++) { mix[i] = tone[i] + noise[i]; }
    struct Case { Settings s; };
    Settings blank; blank.blankerPercent = 50;
    Settings hiss; hiss.hissPercent = 30;
    Settings both; both.hissPercent = 30; both.blankerPercent = 50;
    for (const Settings& s : { blank, hiss, both }) {
        NoiseReducer nr;
        nr.setSettings(s);
        nr.setEnabled(true);
        const std::vector<float> y = channel(run(nr, interleave(mix, mix), 480), 0);
        const int d = bestDelay(y, tone, 2000, 48000, n - 4000);
        EXPECT_EQ(d, nr.latencySamples()) << "hiss " << s.hissPercent << " blanker " << s.blankerPercent;
    }
}

TEST(NoiseReduction, HissReducerImprovesSignalToNoise) {
    Settings light; light.hissPercent = 20;
    Settings medium; medium.hissPercent = 50;
    Settings strong; strong.hissPercent = 80;
    const double a = snrGainDb(light), b = snrGainDb(medium), c = snrGainDb(strong);
    RecordProperty("light_db", std::to_string(a));
    RecordProperty("medium_db", std::to_string(b));
    RecordProperty("strong_db", std::to_string(c));
    std::printf("[ measured ] SNR gain: light %.1f dB, medium %.1f dB, strong %.1f dB\n", a, b, c);
    EXPECT_GT(a, 2.0);
    EXPECT_GT(b, 3.5);
    EXPECT_GT(c, 4.5);
    EXPECT_GT(b, a);
    EXPECT_GT(c, b);
}

TEST(NoiseReduction, SpeechSurvivesWithoutNoise) {
    // Clean speech through the strongest hiss reducer: the voice band is not destroyed (what is lost is small).
    const int n = static_cast<int>(kFs) * 8;
    const std::vector<float> clean = speechLike(n);
    NoiseReducer nr;
    Settings s; s.hissPercent = 100;
    nr.setSettings(s);
    nr.setEnabled(true);
    const std::vector<float> y = channel(run(nr, interleave(clean, clean)), 0);
    const int lat = nr.latencySamples();
    const int from = static_cast<int>(kFs), to = n - 4096;
    const double kept = db(energy(std::vector<float>(y.begin() + lat, y.end()), from, to) / energy(clean, from, to));
    const double err = db(errEnergy(y, clean, lat, from, to) / energy(clean, from, to));
    std::printf("[ measured ] clean speech at 100%%: energy kept %.2f dB, error %.1f dB\n", kept, err);
    EXPECT_GT(kept, -1.5);
    EXPECT_LT(err, -10.0);
}

TEST(NoiseReduction, AToneThatStartsLaterIsNotLearnedAsNoise) {
    const int n = static_cast<int>(kFs) * 6;
    std::vector<float> in(static_cast<size_t>(n));
    const std::vector<float> noise = whiteNoise(n, 0.01, 11);
    for (int i = 0; i < n; i++) {
        const double t = i / kFs;
        in[static_cast<size_t>(i)] = noise[static_cast<size_t>(i)] + (t > 2.0 ? 0.2f * static_cast<float>(std::sin(2 * kPi * 1000.0 * i / kFs)) : 0.0f);
    }
    NoiseReducer nr;
    Settings s; s.hissPercent = 60;
    nr.setSettings(s);
    nr.setEnabled(true);
    const std::vector<float> y = channel(run(nr, interleave(in, in)), 0);
    // 1 s .. 3 s after the tone began: it keeps within 1.5 dB of its level.
    const double pin = tonePower(in, 1000.0, 3 * 48000, 5 * 48000);
    const double pout = tonePower(y, 1000.0, 3 * 48000 + nr.latencySamples(), 5 * 48000);
    std::printf("[ measured ] tone after 1..3 s: %.2f dB\n", db(pout / pin));
    EXPECT_GT(db(pout / pin), -1.5);
}

TEST(NoiseReduction, NoiseOnlyIsReducedSteadily) {
    const int n = static_cast<int>(kFs) * 5;
    const std::vector<float> noise = whiteNoise(n, 0.03, 5);
    NoiseReducer nr;
    Settings s; s.hissPercent = 50;
    nr.setSettings(s);
    nr.setEnabled(true);
    const std::vector<float> y = channel(run(nr, interleave(noise, noise)), 0);
    const double cut = db(energy(noise, 2 * 48000, n - 2000) / energy(y, 2 * 48000 + 1024, n - 1000));
    std::printf("[ measured ] noise only at 50%%: %.1f dB quieter, readout %.1f dB\n", cut, nr.reductionDb());
    EXPECT_GT(cut, 6.0);
    EXPECT_GT(nr.reductionDb(), 6.0);
}

TEST(NoiseReduction, ALongPauseDoesNotForgetTheNoise) {
    // Noise, two seconds of exact silence (a closed squelch), noise again: the reduction is back at once.
    const int sec = static_cast<int>(kFs);
    std::vector<float> noise = whiteNoise(sec * 6, 0.03, 9);
    for (int i = 2 * sec; i < 4 * sec; i++) { noise[static_cast<size_t>(i)] = 0.0f; }
    NoiseReducer nr;
    Settings s; s.hissPercent = 50;
    nr.setSettings(s);
    nr.setEnabled(true);
    const std::vector<float> y = channel(run(nr, interleave(noise, noise)), 0);
    // The first 0.5 s after the silence, past the transform's own delay and the gain opening.
    const int from = 4 * sec + 2048, to = 4 * sec + sec / 2;
    const double cut = db(energy(noise, from - 1024, to - 1024) / energy(y, from, to));
    std::printf("[ measured ] 0.5 s after a 2 s silence: %.1f dB quieter\n", cut);
    EXPECT_GT(cut, 6.0);
}

TEST(NoiseReduction, StereoImageIsKept) {
    const int n = static_cast<int>(kFs) * 4;
    const std::vector<float> a = speechLike(n), noise1 = whiteNoise(n, 0.03, 21), noise2 = whiteNoise(n, 0.03, 22);
    std::vector<float> l(a.size()), r(a.size());
    for (size_t i = 0; i < a.size(); i++) { l[i] = a[i] + noise1[i]; r[i] = noise2[i] * 0.0f; }  // hard left
    NoiseReducer nr;
    Settings s; s.hissPercent = 70;
    nr.setSettings(s);
    nr.setEnabled(true);
    const std::vector<float> out = run(nr, interleave(l, r));
    EXPECT_LT(energy(channel(out, 1), 0, n), 1e-9) << "silent right channel stays silent";
    // The same on both channels stays the same on both channels.
    std::vector<float> m(a.size());
    for (size_t i = 0; i < a.size(); i++) { m[i] = a[i] + noise1[i]; }
    nr.reset();
    const std::vector<float> o2 = run(nr, interleave(m, m));
    double worst = 0;
    for (size_t i = 0; i < m.size(); i++) { worst = std::max<double>(worst, std::fabs(o2[2 * i] - o2[2 * i + 1])); }
    EXPECT_LT(worst, 1e-4);
}

TEST(NoiseReduction, StaticBlankerRemovesClicksAndLeavesSpeechAlone) {
    const int n = static_cast<int>(kFs) * 4;
    const std::vector<float> clean = speechLike(n);
    const std::vector<float> noise = whiteNoise(n, 0.01, 4);
    std::vector<float> mix(clean.size());
    std::vector<int> clickAt;
    for (size_t i = 0; i < mix.size(); i++) { mix[i] = clean[i] + noise[i]; }
    std::mt19937 gen(99);
    for (int p = 6000; p < n - 6000; p += 3000 + static_cast<int>(gen() % 1500)) {
        clickAt.push_back(p);
        const int w = 1 + static_cast<int>(gen() % 3);
        for (int j = 0; j < w; j++) { mix[static_cast<size_t>(p + j)] += (j % 2 ? -1.0f : 1.0f) * 1.4f; }
    }
    NoiseReducer nr;
    Settings s; s.blankerPercent = 60;
    nr.setSettings(s);
    nr.setEnabled(true);
    const std::vector<float> y = channel(run(nr, interleave(mix, mix)), 0);
    const int lat = nr.latencySamples();
    // Error against the clean+noise signal, over the click neighbourhoods and over everything.
    std::vector<float> ref(clean.size());
    for (size_t i = 0; i < ref.size(); i++) { ref[i] = clean[i] + noise[i]; }
    double errBefore = 0, errAfter = 0;
    for (int p : clickAt) {
        for (int i = p - 2; i < p + 8; i++) {
            const double b = mix[static_cast<size_t>(i)] - ref[static_cast<size_t>(i)];
            const double a = y[static_cast<size_t>(i + lat)] - ref[static_cast<size_t>(i)];
            errBefore += b * b;
            errAfter += a * a;
        }
    }
    std::printf("[ measured ] clicks: %zu removed, residual %.1f dB\n", clickAt.size(), db(errAfter / errBefore));
    EXPECT_LT(db(errAfter / errBefore), -15.0);
    EXPECT_GE(nr.clicksRemoved(), clickAt.size() * 8 / 10);
    // Without clicks the blanker leaves clean speech essentially untouched.
    NoiseReducer nr2;
    nr2.setSettings(s);
    nr2.setEnabled(true);
    const std::vector<float> y2 = channel(run(nr2, interleave(ref, ref)), 0);
    const double rel = db(errEnergy(y2, ref, nr2.latencySamples(), 2000, n - 2000) / energy(ref, 2000, n - 2000));
    std::printf("[ measured ] no clicks: change %.1f dB\n", rel);
    EXPECT_LT(rel, -30.0);
}

TEST(NoiseReduction, AutoNotchRemovesAWhistleAndKeepsTheVoice) {
    const int n = static_cast<int>(kFs) * 8;
    const std::vector<float> clean = speechLike(n);
    std::vector<float> mix(clean.size());
    for (int i = 0; i < n; i++) { mix[static_cast<size_t>(i)] = clean[static_cast<size_t>(i)] + 0.1f * static_cast<float>(std::sin(2 * kPi * 1500.0 * i / kFs)); }
    NoiseReducer nr;
    Settings s; s.autoNotch = true;
    nr.setSettings(s);
    nr.setEnabled(true);
    const std::vector<float> y = channel(run(nr, interleave(mix, mix)), 0);
    const int lat = nr.latencySamples();
    const int from = 4 * 48000, to = n - 4096;
    const double pin = tonePower(mix, 1500.0, from, to), pout = tonePower(y, 1500.0, from + lat, to + lat);
    std::printf("[ measured ] whistle: %.1f dB, notch at %d Hz\n", db(pout / pin), nr.notchedHz());
    EXPECT_LT(db(pout / pin), -15.0);
    EXPECT_NEAR(nr.notchedHz(), 1500, 100);
    // The voice is what remains once the whistle is subtracted: error against the clean voice is small.
    const double err = db(errEnergy(y, clean, lat, from, to) / energy(clean, from, to));
    std::printf("[ measured ] voice error after the notch: %.1f dB\n", err);
    EXPECT_LT(err, -6.0);
}

TEST(NoiseReduction, AutoNotchLeavesPlainVoiceAlone) {
    const int n = static_cast<int>(kFs) * 8;
    const std::vector<float> clean = speechLike(n);
    NoiseReducer nr;
    Settings s; s.autoNotch = true;
    nr.setSettings(s);
    nr.setEnabled(true);
    const std::vector<float> y = channel(run(nr, interleave(clean, clean)), 0);
    const int from = 2 * 48000, to = n - 4096;
    const double err = db(errEnergy(y, clean, nr.latencySamples(), from, to) / energy(clean, from, to));
    std::printf("[ measured ] plain voice through the notch: change %.1f dB\n", err);
    EXPECT_LT(err, -15.0);
}

TEST(NoiseReduction, TrebleCutPassesTheVoiceAndStopsTheTreble) {
    const int n = static_cast<int>(kFs) * 2;
    auto gainAt = [&](double hz, int cut) {
        std::vector<float> x(static_cast<size_t>(n));
        for (int i = 0; i < n; i++) { x[static_cast<size_t>(i)] = 0.3f * static_cast<float>(std::sin(2 * kPi * hz * i / kFs)); }
        NoiseReducer nr;
        Settings s; s.trebleCutHz = cut;
        nr.setSettings(s);
        nr.setEnabled(true);
        const std::vector<float> y = channel(run(nr, interleave(x, x)), 0);
        return db(tonePower(y, hz, 48000, n) / tonePower(x, hz, 48000, n));
    };
    EXPECT_NEAR(gainAt(1000.0, 4000), 0.0, 0.3);
    EXPECT_NEAR(gainAt(4000.0, 4000), -3.0, 0.7);
    EXPECT_LT(gainAt(10000.0, 4000), -25.0);
    EXPECT_NEAR(gainAt(8000.0, 15000), 0.0, 0.5);
}

TEST(NoiseReduction, NeverProducesNanOrDenormals) {
    const int n = static_cast<int>(kFs) * 12;
    std::vector<float> in(static_cast<size_t>(n) * 2, 0.0f);
    const std::vector<float> noise = whiteNoise(n, 0.2, 31);
    for (int i = 0; i < n; i++) {
        const double t = i / kFs;
        float v = t < 3.0 ? 0.8f * static_cast<float>(std::sin(2 * kPi * 440.0 * i / kFs)) + noise[static_cast<size_t>(i)] : 0.0f;  // then a long silence
        in[2 * static_cast<size_t>(i)] = v;
        in[2 * static_cast<size_t>(i) + 1] = v;
    }
    // Poison: NaN, infinities and huge values
    in[2000] = std::nanf("");
    in[2001] = INFINITY;
    in[5000] = -INFINITY;
    in[5001] = 1e30f;
    in[100000] = std::nanf("");
    Settings all; all.hissPercent = 100; all.blankerPercent = 100; all.trebleCutHz = 3000; all.autoNotch = true;
    NoiseReducer nr;
    nr.setSettings(all);
    nr.setEnabled(true);
    const std::vector<float> out = run(nr, in, 333);
    for (size_t i = 0; i < out.size(); i++) {
        ASSERT_TRUE(std::isfinite(out[i])) << "sample " << i;
        ASSERT_NE(std::fpclassify(out[i]), FP_SUBNORMAL) << "sample " << i;
    }
    // Eight seconds of silence at the end: the tail has died out completely.
    double tail = 0;
    for (size_t i = out.size() - 2 * 48000; i < out.size(); i++) { tail += std::fabs(out[i]); }
    EXPECT_LT(tail, 1e-6);
    EXPECT_TRUE(std::isfinite(nr.reductionDb()));
}

TEST(NoiseReduction, ProcessAllocatesNothing) {
    NoiseReducer nr;  // every buffer is allocated here (std::array members)
    NoisyCase c(1);
    Settings all; all.hissPercent = 60; all.blankerPercent = 60; all.trebleCutHz = 4000; all.autoNotch = true;
    nr.setSettings(all);
    nr.setEnabled(true);
    std::vector<float> out(c.in.size());
    g_allocs = 0;
    g_countAllocs = true;
    for (int rep = 0; rep < 3; rep++) {
        for (size_t f = 0; f < c.in.size() / 2; f += 480) {
            const int cnt = static_cast<int>(std::min<size_t>(480, c.in.size() / 2 - f));
            nr.process(c.in.data() + 2 * f, out.data() + 2 * f, cnt);
            if (f == 9600) { nr.setSettings(profile(Family::Am, Level::Light)); nr.setSampleRate(44100.0); }  // changing settings allocates nothing either
        }
    }
    nr.reset();
    g_countAllocs = false;
    EXPECT_EQ(g_allocs.load(), 0);
}

TEST(NoiseReduction, SettingsChangeWhileRunningIsSafe) {
    NoiseReducer nr;
    NoisyCase c(1);
    nr.setEnabled(true);
    std::vector<float> out(c.in.size());
    const Level levels[] = { Level::Light, Level::Off, Level::Strong, Level::Medium };
    for (int i = 0; i < 40; i++) {
        nr.setSettings(profile(Family::Nfm, levels[i % 4]));
        nr.process(c.in.data() + 2 * (i * 1000), out.data() + 2 * (i * 1000), 1000);
        for (int j = 0; j < 2000; j++) { ASSERT_TRUE(std::isfinite(out[static_cast<size_t>(i * 2000 + j)])); }
    }
}

TEST(NoiseReduction, CpuCostIsWellUnderRealTime) {
    NoisyCase c(4);
    Settings all; all.hissPercent = 60; all.blankerPercent = 60; all.trebleCutHz = 4000; all.autoNotch = true;
    NoiseReducer nr;
    nr.setSettings(all);
    nr.setEnabled(true);
    std::vector<float> out(c.in.size());
    const auto t0 = std::chrono::steady_clock::now();
    for (size_t f = 0; f < c.in.size() / 2; f += 1024) {
        const int cnt = static_cast<int>(std::min<size_t>(1024, c.in.size() / 2 - f));
        nr.process(c.in.data() + 2 * f, out.data() + 2 * f, cnt);
    }
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const double load = sec / 4.0;
    std::printf("[ measured ] all stages on: %.1f %% of one core (48 kHz stereo)%s\n", load * 100.0,
#ifdef NDEBUG
        " [release]"
#else
        " [debug build]"
#endif
    );
#ifdef NDEBUG
    EXPECT_LT(load, 0.10);
#else
    EXPECT_LT(load, 1.0);  // an unoptimised build still keeps up
#endif
}
