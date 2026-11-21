// SPDX-License-Identifier: GPL-3.0-or-later
// Recorder pure logic (engine/sdrpp/misc_modules/recorder/src/recorder_logic.h): file names (rulings I2 and P8),
// labels, templates, parts and sizes.
#include <gtest/gtest.h>
#include "recorder_logic.h"
#include "wav_file.h"
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

using namespace zeesdr::rec;

namespace {
std::tm fixedTime() {
    std::tm t{};
    t.tm_year = 2026 - 1900;
    t.tm_mon = 10;  // November
    t.tm_mday = 20;
    t.tm_hour = 14;
    t.tm_min = 3;
    t.tm_sec = 22;
    return t;
}
NameFields fields(const std::string& label, const std::string& type = "audio") {
    return NameFields{type, 100300000.0, fixedTime(), label};
}
}  // namespace

TEST(RecorderLogic, ExpandsTokens) {
    EXPECT_EQ(expandName(kDefaultTemplate, fields("Radio Hauraki")), "audio_2026-11-20_14-03-22_100300000Hz_Radio Hauraki");
    EXPECT_EQ(expandName("$t-$f", fields("", "baseband")), "baseband-100300000Hz");
    EXPECT_EQ(expandName("x$qy$", fields("")), "x_qy_") << "an unknown token stays literal ($ becomes _)";
}

TEST(RecorderLogic, EmptyLabelDropsSeparator) {
    EXPECT_EQ(expandName(kDefaultTemplate, fields("")), "audio_2026-11-20_14-03-22_100300000Hz");
    EXPECT_EQ(expandName("$n_$t", fields("")), "audio") << "no separator before: the one after goes";
    EXPECT_EQ(expandName("$t-$n-x", fields("")), "audio-x");
}

TEST(RecorderLogic, SanitisesPathCharacters) {
    EXPECT_EQ(expandName("a/b:c*?", fields("")), "a_b_c__");
    EXPECT_EQ(expandName("$n", fields("\xC3\xA9t\xC3\xA9")), "__t__") << "non-ASCII bytes become _";
    EXPECT_EQ(expandName(std::string(300, 'a'), fields("")).size(), kMaxNameChars);
}

TEST(RecorderLogic, LabelRules) {
    EXPECT_EQ(sanitizeLabel("Radio Hauraki"), "Radio Hauraki");
    EXPECT_EQ(sanitizeLabel("100300000Hz FM"), "FM") << "a frequency in Hz is stripped (it is $f already)";
    EXPECT_EQ(sanitizeLabel("ZB 1251hz"), "ZB");
    EXPECT_EQ(sanitizeLabel("a/b\\c:d  e"), "abcd e");
    EXPECT_EQ(sanitizeLabel(std::string(60, 'x')).size(), kMaxLabelChars);
    EXPECT_EQ(sanitizeLabel("  "), "");
    EXPECT_EQ(sanitizeLabel("Channel 16"), "Channel 16") << "digits without Hz stay";
}

TEST(RecorderLogic, TemplateValidation) {
    EXPECT_TRUE(templateValid(kDefaultTemplate));
    EXPECT_FALSE(templateValid(""));
    EXPECT_FALSE(templateValid("a/b"));
    EXPECT_FALSE(templateValid("a:b"));
    EXPECT_FALSE(templateValid("a\x01"));
    EXPECT_FALSE(templateValid(std::string(201, 'a')));
}

TEST(RecorderLogic, EnsuresFrequencyToken) {
    EXPECT_EQ(ensureFrequencyToken("$t_$h"), "$t_$h_$f");
    EXPECT_EQ(ensureFrequencyToken(kDefaultTemplate), kDefaultTemplate);
}

// Ruling I2: reserved device names get "_", trailing dots and spaces are trimmed.
TEST(RecorderLogic, ReservedNames) {
    EXPECT_EQ(safeFileName("CON"), "_CON");
    EXPECT_EQ(safeFileName("nul.x"), "_nul.x");
    EXPECT_EQ(safeFileName("Com3"), "_Com3");
    EXPECT_EQ(safeFileName("LPT9"), "_LPT9");
    EXPECT_EQ(safeFileName("COM10"), "COM10");
    EXPECT_EQ(safeFileName("console"), "console");
    EXPECT_EQ(safeFileName("NUL .x"), "_NUL .x") << "Windows trims spaces before the extension";
    EXPECT_EQ(safeFileName("CONIN$"), "_CONIN$");
    EXPECT_EQ(safeFileName("conout$.log"), "_conout$.log");
    EXPECT_EQ(safeFileName("name. . "), "name");
    EXPECT_EQ(safeFileName(" . "), "recording");
    EXPECT_EQ(expandName("$n", fields("AUX")), "_AUX");
    EXPECT_EQ(expandName("$n", fields("")), "recording");
}

TEST(RecorderLogic, PartAndUniqueNames) {
    EXPECT_EQ(partName("audio_x", 1), "audio_x");
    EXPECT_EQ(partName("audio_x", 2), "audio_x_part2");
    EXPECT_EQ(uniqueName("audio_x", 1), "audio_x");
    EXPECT_EQ(uniqueName("audio_x", 3), "audio_x (3)");
}

TEST(RecorderLogic, BytesPerSecond) {
    EXPECT_EQ(bytesPerSecond(2.4e6, 2, SampleType::Int16), 9600000u);
    EXPECT_EQ(bytesPerSecond(48000, 1, SampleType::Float32), 192000u);
    EXPECT_EQ(bytesPerSecond(0, 2, SampleType::Int16), 0u);
}

// Review M3: when the name is too long, literal template text is cut, never the expanded frequency or time.
TEST(RecorderLogic, LongTemplateKeepsTokens) {
    const std::string name = expandName(std::string(300, 'a') + "_$f_$h", fields(""));
    EXPECT_LE(name.size(), kMaxNameChars);
    EXPECT_NE(name.find("100300000Hz"), std::string::npos) << name;
    EXPECT_EQ(name.substr(name.size() - 3), "_14") << name;
}

// ---- The WAV writer (wav_file.h) ----

namespace {
std::filesystem::path tempWav(const char* tag) {
    return std::filesystem::temp_directory_path() /
           ("zeesdr_wav_" + std::string(tag) + "_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".wav");
}
std::vector<unsigned char> readAll(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<unsigned char>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
template <class T>
T at(const std::vector<unsigned char>& b, size_t off) {
    T v{};
    std::memcpy(&v, b.data() + off, sizeof v);
    return v;
}
}  // namespace

// Review M7: int16 saturates (volk) and NaN/infinity become 0.
TEST(RecorderWav, Int16ClipsAndZeroesNaN) {
    const auto p = tempWav("i16");
    {
        WavFile w;
        ASSERT_EQ(w.open(p, 48000, 2, SampleType::Int16), WavFile::OpenResult::Ok);
        const float s[] = {2.0f, -2.0f, NAN, INFINITY, 0.5f, -0.5f};
        ASSERT_TRUE(w.write(s, 3));
        EXPECT_EQ(w.dataBytes(), 12u);
    }
    const auto b = readAll(p);
    ASSERT_EQ(b.size(), 44u + 12u);
    EXPECT_EQ(at<uint16_t>(b, 20), 1);   // PCM
    EXPECT_EQ(at<uint16_t>(b, 32), 4);   // align: 2 channels x 2 bytes
    EXPECT_EQ(at<uint32_t>(b, 40), 12u);
    EXPECT_EQ(at<int16_t>(b, 44), 32767);
    EXPECT_LE(at<int16_t>(b, 46), -32767);
    EXPECT_EQ(at<int16_t>(b, 48), 0) << "NaN";
    EXPECT_EQ(at<int16_t>(b, 50), 0) << "infinity";
    EXPECT_NEAR(at<int16_t>(b, 52), 16384, 1);
    EXPECT_NEAR(at<int16_t>(b, 54), -16384, 1);
    std::filesystem::remove(p);
}

TEST(RecorderWav, Float32HeaderAndNaN) {
    const auto p = tempWav("f32");
    {
        WavFile w;
        ASSERT_EQ(w.open(p, 1024000, 2, SampleType::Float32), WavFile::OpenResult::Ok);
        const float s[] = {0.25f, NAN, -1.5f, 0.0f};
        ASSERT_TRUE(w.write(s, 2));
    }
    const auto b = readAll(p);
    ASSERT_EQ(b.size(), 44u + 16u);
    EXPECT_EQ(at<uint16_t>(b, 20), 3);   // IEEE float
    EXPECT_EQ(at<uint16_t>(b, 22), 2);
    EXPECT_EQ(at<uint32_t>(b, 24), 1024000u);
    EXPECT_EQ(at<uint32_t>(b, 28), 1024000u * 8);
    EXPECT_EQ(at<uint16_t>(b, 32), 8);   // align
    EXPECT_EQ(at<uint16_t>(b, 34), 32);  // bits
    EXPECT_EQ(at<float>(b, 44), 0.25f);
    EXPECT_EQ(at<float>(b, 48), 0.0f) << "NaN";
    EXPECT_EQ(at<float>(b, 52), -1.5f) << "float32 keeps values beyond full scale";
    std::filesystem::remove(p);
}

TEST(RecorderWav, NeverReplacesAnExistingFile) {
    const auto p = tempWav("exists");
    { std::ofstream(p, std::ios::binary) << "keep"; }
    WavFile w;
    EXPECT_EQ(w.open(p, 48000, 1, SampleType::Int16), WavFile::OpenResult::Exists);
    EXPECT_EQ(readAll(p).size(), 4u);
    std::filesystem::remove(p);
}

// Review I2: a path past MAX_PATH works through the \\?\ prefix.
TEST(RecorderWav, LongPath) {
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "zeesdr_long";
    while (dir.wstring().size() < 300) dir /= std::wstring(40, L'd');
    std::error_code ec;
    std::filesystem::create_directories(WavFile::longPath(dir), ec);
    ASSERT_FALSE(ec) << ec.message();
    const auto p = dir / "a_long_recording_name_part2.wav";
    {
        WavFile w;
        ASSERT_EQ(w.open(p, 48000, 1, SampleType::Int16), WavFile::OpenResult::Ok);
        const float s[] = {0.1f, 0.2f};
        EXPECT_TRUE(w.write(s, 2));
    }
    EXPECT_TRUE(std::filesystem::exists(WavFile::longPath(p)));
    std::filesystem::remove_all(WavFile::longPath(std::filesystem::temp_directory_path() / "zeesdr_long"), ec);
}
