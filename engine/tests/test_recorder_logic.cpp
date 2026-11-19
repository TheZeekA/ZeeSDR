// SPDX-License-Identifier: GPL-3.0-or-later
// Recorder pure logic (engine/sdrpp/misc_modules/recorder/src/recorder_logic.h): file names (rulings I2 and P8),
// labels, templates, parts and sizes.
#include <gtest/gtest.h>
#include "recorder_logic.h"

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
