// SPDX-License-Identifier: GPL-3.0-or-later
// rigctl protocol (engine/sdrpp/misc_modules/rigctl_server/src/rigctl_proto.h): parsing, upstream reply bytes, the
// Phase 3b byte rules, and seeded fuzz tests (std::mt19937 rng(0x3B); a failure prints the seed and the input in hex).
#include <gtest/gtest.h>
#include "rigctl_proto.h"
#include <algorithm>
#include <cmath>
#include <random>
#include <sstream>

using namespace zeesdr::rigctl;

namespace {

Request one(std::string_view line) {
    auto r = parseLine(line);
    EXPECT_EQ(r.size(), 1u) << line;
    return r.empty() ? Request{} : r[0];
}

std::vector<std::pair<LineSplitter::Kind, std::string>> split(std::string_view bytes) {
    LineSplitter s;
    std::vector<std::pair<LineSplitter::Kind, std::string>> out;
    s.feed(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()), out);
    return out;
}

std::string hex(std::string_view s) {
    std::ostringstream o;
    for (unsigned char c : s) o << std::hex << (c < 16 ? "0" : "") << int(c);
    return o.str();
}

// Upstream's \dump_state text, copied from engine/sdrpp/misc_modules/rigctl_server/src/main.cpp.
const char* const kUpstreamDumpState =
    "0\n2\n1\n0.000000 10000000000.000000 0x2ef -1 -1 0x1 0x0\n0 0 0 0 0 0 0\n0 0 0 0 0 0 0\n0xef 1\n0xef 0\n0 0\n"
    "0x82 500\n0x82 200\n0x82 2000\n0x221 10000\n0x221 5000\n0x221 20000\n0x0c 2700\n0x0c 1400\n0x0c 3900\n"
    "0x40 160000\n0x40 120000\n0x40 200000\n0 0\n0\n0\n0\n0\n0\n0\n0\n0\n0x40000020\n0x20\n0\n0\n";

}  // namespace

TEST(RigctlProto, ParsesUpstreamCommandSet) {
    EXPECT_EQ(one("F 145800000").op, Op::SetFreq);
    EXPECT_EQ(one("\\set_freq 145800000").op, Op::SetFreq);
    EXPECT_DOUBLE_EQ(one("F 145800000").hz, 145800000.0);
    EXPECT_DOUBLE_EQ(one("F 14074000.000000").hz, 14074000.0);
    EXPECT_EQ(one("f").op, Op::GetFreq);
    EXPECT_EQ(one("\\get_freq").op, Op::GetFreq);
    EXPECT_EQ(one("f extra args").op, Op::GetFreq) << "gets ignore extra arguments";
    Request m = one("M USB 2400");
    EXPECT_EQ(m.op, Op::SetMode);
    EXPECT_EQ(m.mode, "USB");
    EXPECT_EQ(m.bandwidth, 2400);
    EXPECT_EQ(one("\\set_mode FM 12500").mode, "NFM");
    EXPECT_EQ(one("M FM 0").bandwidth, 0);
    EXPECT_EQ(one("M FM -1").bandwidth, 0) << "-1 keeps the bandwidth";
    EXPECT_EQ(one("M FM -5").op, Op::SetMode) << "any negative keeps it (documented deviation)";
    EXPECT_EQ(one("M FM -5").bandwidth, 0);
    EXPECT_EQ(one("M ?").op, Op::ModeQuery);
    EXPECT_EQ(one("\\set_mode ?").op, Op::ModeQuery);
    EXPECT_EQ(one("m").op, Op::GetMode);
    EXPECT_EQ(one("\\get_mode").op, Op::GetMode);
    EXPECT_EQ(one("V VFO").op, Op::SetVfo);
    EXPECT_EQ(one("V ?").op, Op::GetVfo);
    EXPECT_EQ(one("V VFOB").op, Op::Invalid);
    EXPECT_EQ(one("V").op, Op::Invalid);
    EXPECT_EQ(one("v").op, Op::GetVfo);
    EXPECT_EQ(one("\\get_vfo").op, Op::GetVfo);
    EXPECT_EQ(one("\\chk_vfo").op, Op::ChkVfo);
    EXPECT_EQ(one("s").op, Op::GetSplit);
    EXPECT_EQ(one("S 0 VFOA").op, Op::SetSplit);
    EXPECT_EQ(one("AOS").op, Op::RecorderStart);
    EXPECT_EQ(one("\\recorder_start").op, Op::RecorderStart);
    EXPECT_EQ(one("LOS").op, Op::RecorderStop);
    EXPECT_EQ(one("\\recorder_stop").op, Op::RecorderStop);
    EXPECT_EQ(one("q").op, Op::Quit);
    EXPECT_EQ(one("\\quit").op, Op::Quit);
    EXPECT_EQ(one("\\start").op, Op::Start);
    EXPECT_EQ(one("\\stop").op, Op::Stop);
    EXPECT_EQ(one("\\dump_state").op, Op::DumpState);
    EXPECT_EQ(one("\\get_powerstat").op, Op::GetPowerstat);
    EXPECT_EQ(one("\\nonsense").op, Op::Invalid);
    EXPECT_EQ(one("X").op, Op::Invalid);
    EXPECT_TRUE(parseLine("").empty());
    EXPECT_TRUE(parseLine("   ").empty());
}

TEST(RigctlProto, CompoundExpands) {
    auto r = parseLine("fm");
    ASSERT_EQ(r.size(), 2u);
    EXPECT_EQ(r[0].op, Op::GetFreq);
    EXPECT_EQ(r[1].op, Op::GetMode);
    auto v = parseLine("fmv");
    ASSERT_EQ(v.size(), 3u);
    EXPECT_EQ(v[2].op, Op::GetVfo);
}

TEST(RigctlProto, CompoundOverLimitInvalid) {
    auto r = parseLine("fmfmfmfmf");  // 9 letters
    ASSERT_EQ(r.size(), 1u);
    EXPECT_EQ(r[0].op, Op::Invalid);
    EXPECT_EQ(parseLine("fmfmfmfm").size(), 8u);
}

// Minor byte rule: F with a part count other than 2 is RPRT 1.
TEST(RigctlProto, SetFreqNeedsExactlyOneArgument) {
    EXPECT_EQ(one("F").op, Op::Invalid);
    EXPECT_EQ(one("F 1 2").op, Op::Invalid);
    EXPECT_EQ(reply(one("F").op, 0, "", 0, 0), "RPRT 1\n");
}

TEST(RigctlProto, ExtremeNumbersRefused) {
    for (const char* l : {"F 1e400", "F nan", "F inf", "F -5", "F 0", "F 1e13", "F 1000000000001", "F 12abc", "F 1e6",
                          "F .5", "F +5", "F 0x10", "M FM 99999999999", "M FM 1.5", "M FM 1000001", "M FM 5-", "M FM --5",
                          "M XYZ 100", "M fm 100"})
        EXPECT_EQ(one(l).op, Op::Invalid) << l;
    EXPECT_EQ(one("F 1000000000000").op, Op::SetFreq) << "1e12 itself is allowed";
    EXPECT_EQ(one("M FM 1000000").op, Op::SetMode);
}

TEST(RigctlProto, OverlongLineDiscarded) {
    auto out = split(std::string(5000, 'a') + "\nf\n");
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[0].first, LineSplitter::Kind::Overlong);
    EXPECT_EQ(out[1].first, LineSplitter::Kind::Line);
    EXPECT_EQ(out[1].second, "f");
}

TEST(RigctlProto, CrLfAndSpaces) {
    auto out = split("  F   145800000 \r\n");
    ASSERT_EQ(out.size(), 1u);
    Request r = one(out[0].second);
    EXPECT_EQ(r.op, Op::SetFreq);
    EXPECT_DOUBLE_EQ(r.hz, 145800000.0);
    LineSplitter s;
    std::vector<std::pair<LineSplitter::Kind, std::string>> o;
    const std::string part = "f";
    s.feed(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(part.data()), part.size()), o);
    EXPECT_TRUE(o.empty());
    EXPECT_TRUE(s.hasPartial()) << "a started line is pending (ruling I5)";
    s.dropPartial();
    EXPECT_FALSE(s.hasPartial());
    auto nul = split(std::string("f\0m\n", 4));
    ASSERT_EQ(nul.size(), 1u);
    EXPECT_EQ(nul[0].second.size(), 3u) << "NUL ends nothing";
}

TEST(RigctlProto, RepliesMatchUpstreamBytes) {
    EXPECT_EQ(reply(Op::GetFreq, 145800000.0, "", 0, 0), "145800000\n");
    EXPECT_EQ(reply(Op::GetFreq, 145800000.9, "", 0, 0), "145800000\n") << "truncates to uint64_t";
    EXPECT_EQ(reply(Op::GetMode, 0, "FM", 12500, 0), "FM\n12500\n");
    EXPECT_EQ(reply(Op::SetFreq, 0, "", 0, 0), "RPRT 0\n");
    EXPECT_EQ(reply(Op::SetMode, 0, "", 0, 1), "RPRT 1\n");
    EXPECT_EQ(reply(Op::Invalid, 0, "", 0, 0), "RPRT 1\n");
    EXPECT_EQ(reply(Op::DumpState, 0, "", 0, 0), kUpstreamDumpState);
    EXPECT_EQ(reply(Op::GetPowerstat, 0, "", 0, 0), "1\n");
    EXPECT_EQ(reply(Op::ModeQuery, 0, "", 0, 0), "FM WFM AM DSB USB CW LSB RAW\n");
    EXPECT_EQ(reply(Op::GetVfo, 0, "", 0, 0), "VFO\n");
    EXPECT_EQ(reply(Op::ChkVfo, 0, "", 0, 0), "CHKVFO 0\n");
    EXPECT_EQ(reply(Op::GetSplit, 0, "", 0, 0), "0\nVFOA\n");
    EXPECT_EQ(reply(Op::SetSplit, 0, "", 0, 0), "RPRT 0\n");
    EXPECT_EQ(reply(Op::SetVfo, 0, "", 0, 0), "RPRT 0\n");
    EXPECT_EQ(reply(Op::RecorderStart, 0, "", 0, 0), "RPRT 0\n");
    // Minor byte rule: \start, \stop and q send no reply
    EXPECT_EQ(reply(Op::Start, 0, "", 0, 0), "");
    EXPECT_EQ(reply(Op::Stop, 0, "", 0, 0), "");
    EXPECT_EQ(reply(Op::Quit, 0, "", 0, 0), "");
}

TEST(RigctlProto, ModeMapping) {
    EXPECT_EQ(modeToRig("NFM"), "FM");
    for (const char* m : {"WFM", "AM", "DSB", "USB", "CW", "LSB", "RAW"}) {
        EXPECT_EQ(modeToRig(m), m);
        EXPECT_EQ(modeFromRig(m), std::optional<std::string>(m));
    }
    EXPECT_EQ(modeFromRig("FM"), std::optional<std::string>("NFM"));
    EXPECT_EQ(modeFromRig("NFM"), std::nullopt) << "rigctl calls it FM";
    EXPECT_EQ(modeToRig("XYZ"), "");
}

TEST(RigctlReply, ParsesFreqAndReport) {
    EXPECT_EQ(parseFreqReply("14074000"), std::optional<double>(14074000.0));
    EXPECT_EQ(parseFreqReply("14074000.000000\r"), std::optional<double>(14074000.0));
    EXPECT_EQ(parseFreqReply("0"), std::nullopt);
    EXPECT_EQ(parseFreqReply("abc"), std::nullopt);
    EXPECT_EQ(parseFreqReply("1e400"), std::nullopt);
    EXPECT_EQ(parseReport("RPRT 0"), std::optional<int>(0));
    EXPECT_EQ(parseReport("RPRT -1\r"), std::optional<int>(-1));
    EXPECT_EQ(parseReport("RPRT"), std::nullopt);
    EXPECT_EQ(parseReport("RPRT x"), std::nullopt);
    EXPECT_EQ(parseReport("RPRT 99999999999"), std::nullopt);
}

TEST(RigctlProto, FuzzNeverCrashes) {
    std::mt19937 rng(0x3B);
    const std::vector<std::string> valid = {"F 145800000\n", "f\n", "M USB 2400\n", "m\n", "V VFO\n", "\\dump_state\n",
                                            "fm\n", "AOS\n", "\\get_powerstat\n", "M ?\n", "q\n"};
    for (int iter = 0; iter < 200000; iter++) {
        std::string in;
        switch (iter % 4) {
            case 0: {  // random bytes up to 2 KiB
                in.resize(rng() % 2048);
                for (char& c : in) c = static_cast<char>(rng());
                break;
            }
            case 1: {  // mutations of valid lines
                in = valid[rng() % valid.size()];
                const int muts = 1 + static_cast<int>(rng() % 4);
                for (int k = 0; k < muts && !in.empty(); k++) in[rng() % in.size()] = static_cast<char>(rng());
                break;
            }
            case 2: {  // NUL, 0xFF and UTF-16 pairs mixed into commands
                in = valid[rng() % valid.size()];
                const std::string junk[] = {std::string("\0", 1), "\xFF", "F\0 \0", std::string("\0f\0\n", 4), "\xFE\xFF"};
                in.insert(rng() % (in.size() + 1), junk[rng() % 5]);
                break;
            }
            default: {  // truncations and extreme numbers
                const std::string nums[] = {"1e308", "1e-308", "99999999999999999999999999", "-0", "0.0000001", "18446744073709551616",
                                            "nan", "inf", "1.", std::string(200, '9')};
                in = std::string(rng() % 2 ? "F " : "M FM ") + nums[rng() % 10] + "\n";
                in.resize(rng() % (in.size() + 1));
                break;
            }
        }
        // Fed in random chunk sizes, with random dropPartial calls between chunks (security review)
        LineSplitter s;
        std::vector<std::pair<LineSplitter::Kind, std::string>> lines;
        for (size_t at = 0; at < in.size();) {
            const size_t chunk = std::min<size_t>(in.size() - at, 1 + rng() % 300);
            s.feed(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(in.data()) + at, chunk), lines);
            at += chunk;
            if (rng() % 8 == 0) s.dropPartial();
        }
        for (const auto& [kind, line] : lines) {
            ASSERT_LE(line.size(), kMaxLine) << "seed 0x3B, iteration " << iter << ", input " << hex(in);
            if (kind != LineSplitter::Kind::Line) continue;
            const auto reqs = parseLine(line);
            ASSERT_LE(reqs.size(), kMaxCompound) << "seed 0x3B, iteration " << iter << ", input " << hex(in);
            for (const Request& r : reqs) {
                ASSERT_TRUE(std::isfinite(r.hz)) << "seed 0x3B, iteration " << iter << ", input " << hex(in);
                if (r.op == Op::SetFreq) ASSERT_TRUE(r.hz > 0 && r.hz <= 1e12) << hex(in);
                if (r.op == Op::SetMode) ASSERT_TRUE(r.bandwidth >= 0 && r.bandwidth <= kMaxBandwidth) << hex(in);
                (void)reply(r.op, r.hz, modeToRig(r.mode), r.bandwidth, 0);
            }
        }
    }
}

TEST(RigctlReply, FuzzNeverCrashes) {
    std::mt19937 rng(0x3B);
    for (int iter = 0; iter < 100000; iter++) {
        std::string in;
        if (iter % 2) {
            in.resize(rng() % 300);
            for (char& c : in) c = static_cast<char>(rng());
        }
        else {
            in = (rng() % 2 ? "RPRT " : "") + std::to_string(rng()) + (rng() % 2 ? ".5" : "");
            if (!in.empty()) in[rng() % in.size()] = static_cast<char>(rng());
        }
        const auto f = parseFreqReply(in);
        if (f) ASSERT_TRUE(std::isfinite(*f) && *f > 0 && *f <= 1e12) << "seed 0x3B, iteration " << iter << ", input " << hex(in);
        (void)parseReport(in);
    }
}

// Security review: dropping a partial line does not end the discarding of an over-long one, so its tail is never read.
TEST(RigctlProto, DropPartialKeepsDiscardingOverlong) {
    LineSplitter s;
    std::vector<std::pair<LineSplitter::Kind, std::string>> out;
    const std::string big(2000, 'a');
    s.feed(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(big.data()), big.size()), out);
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].first, LineSplitter::Kind::Overlong);
    s.dropPartial();
    const std::string tail = "\\stop\nf\n";
    s.feed(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(tail.data()), tail.size()), out);
    ASSERT_EQ(out.size(), 2u) << "the tail \"\\stop\" belongs to the over-long line";
    EXPECT_EQ(out[1].second, "f");
}
