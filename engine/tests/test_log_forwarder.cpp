// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>
#include <zeesdr/events/log_forwarder.h>
#include <utils/flog.h>
#include <string>
#include <vector>

using namespace zeesdr;
using Clock = std::chrono::steady_clock;

namespace {
struct Got {
    std::string level, message;
    uint64_t suppressed;
};
}

TEST(LogForwarder, IgnoresInfoAndDebug) {
    std::vector<Got> got;
    LogForwarder f([&](const std::string& l, const std::string& m, uint64_t s) { got.push_back({l, m, s}); });
    f.onLog(flog::TYPE_DEBUG, "d");
    f.onLog(flog::TYPE_INFO, "i");
    EXPECT_TRUE(got.empty());
}

TEST(LogForwarder, ForwardsWarningAndError) {
    std::vector<Got> got;
    LogForwarder f([&](const std::string& l, const std::string& m, uint64_t s) { got.push_back({l, m, s}); });
    f.onLog(flog::TYPE_WARNING, "w");
    f.onLog(flog::TYPE_ERROR, "e");
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[0].level, "warning");
    EXPECT_EQ(got[0].message, "w");
    EXPECT_EQ(got[1].level, "error");
    EXPECT_EQ(got[1].suppressed, 0u);
}

TEST(LogForwarder, FloodIsThrottled) {
    std::vector<Got> got;
    auto now = Clock::now();
    LogForwarder f([&](const std::string& l, const std::string& m, uint64_t s) { got.push_back({l, m, s}); },
                   [&] { return now; });
    for (int i = 0; i < 100; i++) f.onLog(flog::TYPE_WARNING, "flood");
    ASSERT_EQ(got.size(), 20u);
    for (auto& g : got) EXPECT_EQ(g.suppressed, 0u);
    now += std::chrono::seconds(1);
    f.onLog(flog::TYPE_WARNING, "after");
    ASSERT_EQ(got.size(), 21u);
    EXPECT_EQ(got.back().message, "after");
    EXPECT_EQ(got.back().suppressed, 80u);
}

TEST(LogForwarder, ReentrantCallIsDropped) {
    std::vector<Got> got;
    LogForwarder* self = nullptr;
    LogForwarder f([&](const std::string& l, const std::string& m, uint64_t s) {
        got.push_back({l, m, s});
        self->onLog(flog::TYPE_ERROR, "nested");
    });
    self = &f;
    f.onLog(flog::TYPE_WARNING, "outer");
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].message, "outer");
    f.onLog(flog::TYPE_WARNING, "again");  // guard released after the first call
    EXPECT_EQ(got.size(), 2u);
}

TEST(LogForwarder, TruncatesAtUtf8Boundary) {
    std::string s(1023, 'a');
    s += "\xC3\xA9";  // 2-byte char straddles the 1024 limit
    const std::string t = truncateUtf8(s, 1024);
    EXPECT_EQ(t, std::string(1023, 'a'));
    EXPECT_EQ(truncateUtf8("short", 1024), "short");
}
