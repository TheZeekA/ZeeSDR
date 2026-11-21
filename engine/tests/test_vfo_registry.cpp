// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>
#include <zeesdr/view/vfo_registry.h>
#include <string>
#include <vector>

using namespace zeesdr;

namespace {
VfoState vfo(const std::string& name, double offset = 0, double bw = 200000) {
    VfoState s;
    s.name = name;
    s.offsetHz = offset;
    s.bandwidthHz = bw;
    s.minBw = 1000;
    s.maxBw = 250000;
    s.snapInterval = 100000;
    s.reference = VfoRef::Center;
    return s;
}
struct Recorder {
    std::vector<std::string> names;
    uint64_t id = 0;
    VfoRegistry* reg = nullptr;
    explicit Recorder(VfoRegistry& r) : reg(&r) {
        id = r.onChanged.subscribe([this](const std::string& n) { names.push_back(n); });
    }
    ~Recorder() { reg->onChanged.unsubscribe(id); }
};
}  // namespace

TEST(VfoRegistry, AddListAndFirstIsSelected) {
    VfoRegistry reg;
    Recorder rec(reg);
    reg.add(vfo("Radio", 1000));
    reg.add(vfo("Radio 2", -5000));
    auto l = reg.list();
    ASSERT_EQ(l.size(), 2u);
    EXPECT_EQ(l[0].name, "Radio");
    EXPECT_EQ(l[0].offsetHz, 1000);
    EXPECT_EQ(l[1].name, "Radio 2");
    EXPECT_EQ(reg.selected(), std::optional<std::string>("Radio"));
    EXPECT_EQ(rec.names, (std::vector<std::string>{"Radio", "Radio 2"}));
}

TEST(VfoRegistry, AddExistingReplacesStateAndKeepsPosition) {
    VfoRegistry reg;
    reg.add(vfo("A"));
    reg.add(vfo("B"));
    Recorder rec(reg);
    reg.add(vfo("A", 42));
    auto l = reg.list();
    ASSERT_EQ(l.size(), 2u);
    EXPECT_EQ(l[0].name, "A");
    EXPECT_EQ(l[0].offsetHz, 42);
    EXPECT_EQ(rec.names, std::vector<std::string>{"A"});
    reg.add(vfo("A", 42));  // identical: no event
    EXPECT_EQ(rec.names.size(), 1u);
}

TEST(VfoRegistry, SetOffsetFiresWithName) {
    VfoRegistry reg;
    reg.add(vfo("Radio"));
    Recorder rec(reg);
    reg.setOffset("Radio", 12500);
    EXPECT_EQ(reg.get("Radio")->offsetHz, 12500);
    EXPECT_EQ(rec.names, std::vector<std::string>{"Radio"});
    reg.setOffset("Radio", 12500);  // unchanged: no event
    reg.setOffset("Nope", 1);       // unknown: ignored
    EXPECT_EQ(rec.names.size(), 1u);
    EXPECT_FALSE(reg.get("Nope").has_value());
}

TEST(VfoRegistry, SetBandwidthClampsAndRespectsLock) {
    VfoRegistry reg;
    reg.add(vfo("Radio"));
    Recorder rec(reg);
    reg.setBandwidth("Radio", 12500);
    EXPECT_EQ(reg.get("Radio")->bandwidthHz, 12500);
    reg.setBandwidth("Radio", 1e9);  // clamped to maxBw
    EXPECT_EQ(reg.get("Radio")->bandwidthHz, 250000);
    reg.setBandwidth("Radio", 10);   // clamped to minBw
    EXPECT_EQ(reg.get("Radio")->bandwidthHz, 1000);
    EXPECT_EQ(rec.names, (std::vector<std::string>{"Radio", "Radio", "Radio"}));

    VfoState locked = vfo("Locked");
    locked.bandwidthLocked = true;
    reg.add(locked);
    reg.setBandwidth("Locked", 5000);
    EXPECT_EQ(reg.get("Locked")->bandwidthHz, 200000);
}

TEST(VfoRegistry, RemoveFiresAndMovesSelection) {
    VfoRegistry reg;
    reg.add(vfo("A"));
    reg.add(vfo("B"));
    Recorder rec(reg);
    reg.remove("A");
    EXPECT_EQ(reg.list().size(), 1u);
    EXPECT_EQ(reg.selected(), std::optional<std::string>("B"));
    EXPECT_EQ(rec.names, std::vector<std::string>{"A"});
    reg.remove("A");  // already gone: no event
    EXPECT_EQ(rec.names.size(), 1u);
    reg.remove("B");
    EXPECT_FALSE(reg.selected().has_value());
    EXPECT_TRUE(reg.list().empty());
}

TEST(VfoRegistry, SelectKnownFiresUnknownIgnored) {
    VfoRegistry reg;
    reg.add(vfo("A"));
    reg.add(vfo("B"));
    Recorder rec(reg);
    reg.select("B");
    EXPECT_EQ(reg.selected(), std::optional<std::string>("B"));
    EXPECT_EQ(rec.names, (std::vector<std::string>{"A", "B"}));  // ABI v3: the old selection, then the new
    reg.select("Unknown");  // documented: ignored, selection unchanged, no event
    reg.select("B");        // already selected: no event
    EXPECT_EQ(reg.selected(), std::optional<std::string>("B"));
    EXPECT_EQ(rec.names.size(), 2u);
}

TEST(VfoRegistry, HandlerMayCallBackIn) {
    VfoRegistry reg;
    reg.add(vfo("A"));
    std::vector<double> seen;
    uint64_t id = reg.onChanged.subscribe([&](const std::string& n) { seen.push_back(reg.get(n)->offsetHz); });
    reg.setOffset("A", 7);
    reg.onChanged.unsubscribe(id);
    EXPECT_EQ(seen, std::vector<double>{7});
}

TEST(VfoRegistry, GlobalInstanceIsSingleton) {
    EXPECT_EQ(&vfos(), &vfos());
}

TEST(VfoRegistry, SetCenterLockedEmitsOnlyOnChange) {
    VfoRegistry reg;
    std::vector<bool> seen;
    reg.onCenterLockChanged.subscribe([&](const bool& b) { seen.push_back(b); });
    reg.setCenterLocked(false);  // already false
    reg.setCenterLocked(true);
    reg.setCenterLocked(true);
    EXPECT_TRUE(reg.centerFrequencyLocked.load());
    reg.setCenterLocked(false);
    EXPECT_EQ(seen, (std::vector<bool>{true, false}));
    EXPECT_EQ(reg.viewOffsetHz.load(), 0);
    EXPECT_EQ(reg.viewSpanHz.load(), 0);  // default view: the full band
}
