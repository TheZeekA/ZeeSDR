// SPDX-License-Identifier: GPL-3.0-or-later
// Bundled decoders start off (Phase 4a Task 1, rulings B2, M1) and decoder VFOs are never picked by the selection
// fallbacks (ruling I3). Pure: config functions and a local VfoRegistry.
#include <gtest/gtest.h>
#include <zeesdr/config_repair.h>
#include <zeesdr/view/vfo_registry.h>
#include <algorithm>
#include <string>

using nlohmann::json;
using namespace zeesdr;

namespace {

const char* const kDecoderModuleNames[] = {"pager_decoder", "meteor_demodulator", "vor_receiver", "sstv_decoder", "aprs_decoder"};

bool isDecoder(const std::string& module) {
    return std::any_of(std::begin(kDecoderModuleNames), std::end(kDecoderModuleNames), [&](const char* d) { return module == d; });
}

std::vector<config::BundledModule> withFakeDecoder() {
    auto list = config::bundledModules();
    list.push_back({"fake_decoder.dll", "fake_decoder", "Fake Decoder", false});
    return list;
}

VfoState vfo(const char* name, bool selectable = true) {
    VfoState v;
    v.name = name;
    v.bandwidthHz = 12500;
    v.selectable = selectable;
    return v;
}

}  // namespace

TEST(Decoders, BundledDisabledByDefault) {
    // Every bundled decoder row is off by default; every other bundled module is on
    // (the Signal Finder, Phase 5a, and the Satellite Predictor, Phase 4c, are bundled off too, but they are no decoders: the next test pins that)
    for (const auto& b : config::bundledModules()) EXPECT_EQ(b.enabledByDefault, !isDecoder(b.module) && b.module != "signal_finder" && b.module != "satellite_predictor") << b.module;
    // A fresh config: the row's instance exists, disabled, and its file is loaded
    const auto list = withFakeDecoder();
    json fresh = config::defaultConfigWith(list);
    EXPECT_EQ(fresh["moduleInstances"]["Fake Decoder"], (json{{"module", "fake_decoder"}, {"enabled", false}}));
    EXPECT_EQ(fresh["moduleInstances"]["Scanner"], (json{{"module", "scanner"}, {"enabled", true}}));
    EXPECT_NE(std::find(fresh["modules"].begin(), fresh["modules"].end(), json("fake_decoder.dll")), fresh["modules"].end());
    // An existing config without it gains it, disabled
    json old = config::defaultConfig();
    ASSERT_FALSE(old["moduleInstances"].contains("Fake Decoder"));
    EXPECT_TRUE(config::ensureBundledModulesWith(old, list));
    EXPECT_EQ(old["moduleInstances"]["Fake Decoder"], (json{{"module", "fake_decoder"}, {"enabled", false}}));
    EXPECT_FALSE(config::ensureBundledModulesWith(old, list)) << "idempotent";
    // The defaults list the same modules as the bundled list, in order
    json def = config::defaultConfig();
    const auto bundled = config::bundledModules();
    ASSERT_EQ(def["modules"].size(), bundled.size());
    for (size_t i = 0; i < bundled.size(); i++) EXPECT_EQ(def["modules"][i], bundled[i].file);
}

// Ruling B2: whatever the config says, decoder instances start off
TEST(Decoders, DecodersStartOff) {
    json conf = {{"moduleInstances",
                  {{"Pager Decoder", {{"module", "pager_decoder"}, {"enabled", true}}},
                   {"Second Pager", {{"module", "pager_decoder"}, {"enabled", false}}},
                   {"VOR Receiver", {{"module", "vor_receiver"}, {"enabled", "yes"}}},
                   {"Meteor Decoder", {{"module", "meteor_demodulator"}}},
                   {"Radio", {{"module", "radio"}, {"enabled", true}}}}}};
    EXPECT_TRUE(config::decodersStartOff(conf));
    const json& mi = conf["moduleInstances"];
    EXPECT_EQ(mi["Pager Decoder"]["enabled"], false);
    EXPECT_EQ(mi["Second Pager"]["enabled"], false);
    EXPECT_EQ(mi["VOR Receiver"]["enabled"], false);
    EXPECT_EQ(mi["Meteor Decoder"]["enabled"], false);
    EXPECT_EQ(mi["Radio"]["enabled"], true) << "only decoders";
    EXPECT_FALSE(config::decodersStartOff(conf)) << "idempotent";
    json odd = json::array();
    EXPECT_FALSE(config::decodersStartOff(odd));
}

// Ruling I3: a decoder VFO is never the selection fallback; only an explicit select() picks it
TEST(Decoders, DecoderVfoNeverSelected) {
    VfoRegistry reg;
    reg.add(vfo("Decoder", false));
    EXPECT_FALSE(reg.selected().has_value()) << "the first VFO added is a decoder's: nothing is selected";
    reg.add(vfo("Radio"));
    EXPECT_EQ(reg.selected(), "Radio");
    reg.add(vfo("Radio 2"));
    reg.remove("Radio");
    EXPECT_EQ(reg.selected(), "Radio 2") << "the fallback skips the decoder VFO listed first";
    reg.remove("Radio 2");
    EXPECT_FALSE(reg.selected().has_value()) << "only a decoder VFO is left: none";
    reg.select("Decoder");
    EXPECT_EQ(reg.selected(), "Decoder") << "an explicit selection is allowed";
    auto listed = reg.get("Decoder");
    ASSERT_TRUE(listed.has_value());
    EXPECT_FALSE(listed->selectable);
}

// Phase 5a (ruling I8 / B2 of the polish plan): the Signal Finder is bundled off, but unlike a decoder it keeps what the
// user chose: a start-up never forces it off
TEST(Decoders, SignalFinderKeepsItsEnabledState) {
    json def = config::defaultConfig();
    EXPECT_EQ(def["moduleInstances"]["Signal Finder"], (json{{"module", "signal_finder"}, {"enabled", false}}));
    EXPECT_FALSE(isDecoder("signal_finder"));
    json conf = {{"moduleInstances", {{"Signal Finder", {{"module", "signal_finder"}, {"enabled", true}}}}}};
    EXPECT_FALSE(config::decodersStartOff(conf));
    EXPECT_EQ(conf["moduleInstances"]["Signal Finder"]["enabled"], true);
}
