// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>
#include <core.h>
#include <signal_path/signal_path.h>
#include <zeesdr/config_repair.h>
#include <zeesdr/engine.h>
#include <zeesdr/fft/fft_ring.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/view/vfo_registry.h>
#include <algorithm>
#include <atomic>
#include <iterator>
#include <chrono>
#include <thread>
#include <vector>
#include <filesystem>
#include <fstream>
#include <json.hpp>

namespace fs = std::filesystem;

namespace {
fs::path uniqueTempDir(const char* tag) {
    auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    return fs::temp_directory_path() / ("zeesdr_" + std::string(tag) + "_" + std::to_string(stamp));
}
}  // namespace

// Single test: Engine is one-shot per process (SDR++ modules cannot be unloaded), so failed init, init,
// shutdown and re-init are checked in order here.
TEST(Engine, InitWritesConfigShutdownAndRejectsSecondInit) {
    const fs::path root = uniqueTempDir("engine");
    const fs::path configDir = root / "config";   // does not exist yet: init must create it
    const fs::path modulesDir = root / "modules";
    fs::create_directories(modulesDir);           // empty: every default module is skipped

    // A config "dir" that is a file fails with ERR_CONFIG_DIR and leaves the engine unused (retry allowed)
    const fs::path notADir = root / "file.txt";
    { std::ofstream(notADir) << "x"; }
    EXPECT_EQ(zeesdr::Engine::init(notADir, modulesDir), zeesdr::Engine::ERR_CONFIG_DIR);

    ASSERT_EQ(zeesdr::Engine::init(configDir, modulesDir), 0);

    const fs::path configFile = configDir / "config.json";
    ASSERT_TRUE(fs::is_regular_file(configFile));
    EXPECT_DOUBLE_EQ(zeesdr::vfos().viewBandwidthHz, 8000000.0);
    EXPECT_DOUBLE_EQ(zeesdr::vfos().viewCenterHz, 100000000.0);

    // FFT output goes to the process-wide ring, sized for the configured fftSize (default 65536)
    {
        const zse_fft_ring* h = zeesdr::fftRing().header();
        EXPECT_EQ(h->max_bins, 65536u);
        const uint32_t gen = h->generation;
        EXPECT_EQ(zeesdr::Engine::setFFTSize(1000), zeesdr::Engine::ERR_INVALID_ARG);  // not a power of two
        // onGenerationChanged fires after engineMtx is released, so a handler may call back into the engine
        int reentrant = 1;
        uint64_t sub = zeesdr::fftRing().onGenerationChanged.subscribe([&](const uint32_t&) { reentrant = zeesdr::Engine::setFFTSize(2048); });
        EXPECT_EQ(zeesdr::Engine::setFFTSize(131072), zeesdr::Engine::OK);           // grows: reallocates
        zeesdr::fftRing().onGenerationChanged.unsubscribe(sub);
        EXPECT_EQ(reentrant, zeesdr::Engine::OK);
        EXPECT_EQ(zeesdr::fftRing().header()->max_bins, 131072u);
        EXPECT_EQ(zeesdr::fftRing().header()->generation, gen + 1);
        EXPECT_EQ(zeesdr::Engine::setFFTSize(4096), zeesdr::Engine::OK);             // fits: no reallocation
        EXPECT_EQ(zeesdr::fftRing().header()->generation, gen + 1);
    }

    // Retuning moves viewCenterHz (sourceManager.onRetune) and FFT frames carry the new centre and DSP rate
    {
        dsp::stream<dsp::complex_t> srcStream;
        SourceManager::SourceHandler src{};
        src.stream = &srcStream;
        src.menuHandler = src.selectHandler = src.deselectHandler = src.startHandler = src.stopHandler = [](void*) {};
        src.tuneHandler = [](double, void*) {};
        sigpath::sourceManager.registerSource("FakeSource", &src);
        sigpath::sourceManager.selectSource("FakeSource");
        core::setInputSampleRate(48000);  // 2400 samples per FFT frame at the default 20 FPS

        std::atomic<bool> stopFeed{false};
        std::thread feeder([&] {
            while (!stopFeed.load()) {
                for (int i = 0; i < 2400; i++) srcStream.writeBuf[i] = {0.1f, 0.0f};
                if (!srcStream.swap(2400)) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });

        // Waits for a frame published after `afterSeq` and returns its header (bins == 0 on timeout)
        auto nextFrame = [](int64_t afterSeq) {
            std::vector<float> out;
            zse_fft_slot_header hdr{};
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (std::chrono::steady_clock::now() < deadline) {
                int64_t s = std::atomic_ref<int64_t>(const_cast<int64_t&>(zeesdr::fftRing().header()->write_seq)).load();
                if (s > afterSeq && zeesdr::fftRing().read(s, out, hdr)) return hdr;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            return zse_fft_slot_header{};
        };
        auto latestSeq = [] {
            return std::atomic_ref<int64_t>(const_cast<int64_t&>(zeesdr::fftRing().header()->write_seq)).load();
        };

        for (double f : {145.0e6, 433.5e6}) {
            sigpath::sourceManager.tune(f);
            EXPECT_DOUBLE_EQ(zeesdr::vfos().viewCenterHz, f);
            // Skip a frame that may have been labelled while tune() ran, then check the next one
            zse_fft_slot_header first = nextFrame(latestSeq());
            zse_fft_slot_header hdr = nextFrame(first.bins ? (first.seq - 2) / 2 : latestSeq());
            EXPECT_EQ(hdr.bins, 4096u) << "no FFT frame within the timeout";  // EXPECT: the feeder must be joined
            EXPECT_DOUBLE_EQ(hdr.center_hz, f);
            EXPECT_DOUBLE_EQ(hdr.sample_rate, 48000.0);
        }

        // Changing the FFT size while frames flow never mislabels a frame. The input is DC and the front end's
        // window alternates sign, so a correctly labelled frame of N bins peaks at bin N/2; a frame written with
        // one size but labelled with another peaks elsewhere (or is one of the wrong sizes).
        {
            const uint32_t sizes[] = {1024, 2048, 4096, 8192};
            sigpath::iqFrontEnd.setFFTRate(1000);  // many frames per size change (48 samples per frame)
            std::atomic<bool> stopCheck{false};
            std::atomic<int> checked{0}, bad{0};
            std::thread checker([&] {
                std::vector<float> out;
                zse_fft_slot_header hdr{};
                int64_t last = -1;
                while (!stopCheck.load()) {
                    int64_t s = latestSeq();
                    if (s == last || !zeesdr::fftRing().read(s, out, hdr)) { std::this_thread::yield(); continue; }
                    last = s;
                    bool sizeOk = std::find(std::begin(sizes), std::end(sizes), hdr.bins) != std::end(sizes) && out.size() == hdr.bins;
                    size_t peak = std::max_element(out.begin(), out.end()) - out.begin();
                    if (!sizeOk || peak != hdr.bins / 2) bad.fetch_add(1);
                    checked.fetch_add(1);
                }
            });
            for (int i = 0; i < 200; i++) {
                EXPECT_EQ(zeesdr::Engine::setFFTSize((int)sizes[i % 4]), zeesdr::Engine::OK);
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            stopCheck.store(true);
            checker.join();
            EXPECT_EQ(bad.load(), 0) << "of " << checked.load() << " frames";
            EXPECT_GT(checked.load(), 200);
        }

        stopFeed.store(true);
        feeder.join();
        sigpath::sourceManager.unregisterSource("FakeSource");
        // Restore the state the rest of this test (and Engine::init) started from
        EXPECT_EQ(zeesdr::Engine::setFFTSize(4096), zeesdr::Engine::OK);
        sigpath::iqFrontEnd.setFFTRate(20);
        core::setInputSampleRate(8000000);
    }

    // core::args is defined as in sdrpp_main (modules read root/server); root is the config directory
    EXPECT_EQ(fs::path(core::args["root"].s()), fs::absolute(configDir));
    EXPECT_FALSE(core::args["server"].b());

    // VFOManager mirrors VFOs into zeesdr::vfos() and applies UI edits back (replaces gui::waterfall)
    {
        constexpr int SDRPP_REF_LOWER = 0;  // ImGui::WaterfallVFO::REF_LOWER
        VFOManager::VFO* vfo = sigpath::vfoManager.createVFO("T", SDRPP_REF_LOWER, 1000, 10000, 48000, 1000, 20000, false);
        ASSERT_NE(vfo, nullptr);
        auto st = zeesdr::vfos().get("T");
        ASSERT_TRUE(st.has_value());
        EXPECT_EQ(st->offsetHz, 1000);
        EXPECT_EQ(st->bandwidthHz, 10000);
        EXPECT_EQ(st->reference, zeesdr::VfoRef::Lower);  // same numbering, no conversion
        EXPECT_EQ(SDRPP_REF_LOWER, zeesdr::VfoRef::Lower);
        EXPECT_EQ(st->maxBw, 20000);

        vfo->getBandwidthChanged();          // clear the flag set on creation (as upstream)
        zeesdr::vfos().setOffset("T", 5000); // UI drag
        EXPECT_EQ(vfo->getOffset(), 5000);
        zeesdr::vfos().setBandwidth("T", 12000);
        EXPECT_EQ(vfo->getBandwidth(), 12000);
        EXPECT_TRUE(vfo->getBandwidthChanged());  // module applies it, as with the waterfall

        vfo->setOffset(-3000);  // module side
        EXPECT_EQ(zeesdr::vfos().get("T")->offsetHz, -3000);
        sigpath::vfoManager.deleteVFO(vfo);
        EXPECT_FALSE(zeesdr::vfos().get("T").has_value());
    }

    // Stream volume/mute/sink are settings of owner "core" (replaces the ImGui volume slider and sink selector)
    {
        dsp::stream<dsp::stereo_t> audio;
        EventHandler<float> srHandler([](float, void*) {}, nullptr);
        SinkManager::Stream stream(&audio, &srHandler, 48000);
        sigpath::sinkManager.registerStream("T", &stream);
        auto& reg = zeesdr::settings();
        EXPECT_EQ(reg.get("core", "stream.T.volume").value(), 1.0);
        EXPECT_EQ(reg.get("core", "stream.T.muted").value(), false);
        EXPECT_EQ(reg.get("core", "stream.T.sink").value(), "None");  // no "Audio" provider in this test
        nlohmann::json schema = nlohmann::json::array();  // the stream's settings (owner "core" also has fft.*)
        const nlohmann::json full = reg.schema("core");
        for (auto& s : full["settings"])
            if (s["key"].get<std::string>().rfind("stream.T.", 0) == 0) schema.push_back(s);
        ASSERT_EQ(schema.size(), 3u);
        for (auto& s : schema) {
            EXPECT_EQ(s["tier"], "simple");
            for (const char* f : {"short", "detail", "effect", "whenToChange"}) EXPECT_FALSE(s["help"][f].get<std::string>().empty()) << f;
        }
        EXPECT_EQ(reg.set("core", "stream.T.volume", 0.25), zeesdr::SetResult::Ok);
        EXPECT_FLOAT_EQ(stream.getVolume(), 0.25f);
        EXPECT_EQ(reg.set("core", "stream.T.muted", true), zeesdr::SetResult::Ok);
        EXPECT_EQ(reg.set("core", "stream.T.volume", 2.0), zeesdr::SetResult::OutOfRange);
        EXPECT_EQ(reg.set("core", "stream.T.sink", "None"), zeesdr::SetResult::Ok);
        EXPECT_EQ(reg.set("core", "stream.T.sink", "Audio"), zeesdr::SetResult::OutOfRange);  // not registered
        sigpath::sinkManager.unregisterStream("T");
        EXPECT_FALSE(reg.get("core", "stream.T.volume").has_value());
    }

    zeesdr::Engine::shutdown();
    zeesdr::Engine::shutdown();  // idempotent
    EXPECT_EQ(zeesdr::Engine::setFFTSize(4096), zeesdr::Engine::ERR_NOT_RUNNING);

    nlohmann::json conf;
    {
        std::ifstream f(configFile);
        ASSERT_NO_THROW(f >> conf);
    }
    EXPECT_EQ(conf["modules"], nlohmann::json({"file_source.dll", "rtl_sdr_source.dll", "radio.dll", "audio_sink.dll", "rtl_tcp_source.dll", "recorder.dll", "scanner.dll", "rigctl_server.dll", "pager_decoder.dll", "vor_receiver.dll", "meteor_demodulator.dll", "network_sink.dll", "signal_finder.dll", "iq_exporter.dll", "sstv_decoder.dll", "aprs_decoder.dll", "satellite_predictor.dll"}));
    // Migration step turns string instances into {module, enabled}
    EXPECT_EQ(conf["moduleInstances"]["Radio"]["module"], "radio");
    EXPECT_EQ(conf["moduleInstances"]["Radio"]["enabled"], true);
    EXPECT_EQ(conf["moduleInstances"]["RTL-SDR Source"]["module"], "rtl_sdr_source");
    EXPECT_EQ(fs::path(conf["modulesDirectory"].get<std::string>()), fs::absolute(modulesDir));

    // Re-initialisation is not supported (documented in engine.h)
    EXPECT_EQ(zeesdr::Engine::init(configDir, modulesDir), zeesdr::Engine::ERR_ALREADY_USED);

    std::error_code ec;
    fs::remove_all(root, ec);
}


// Phase 5a: the Signal Finder is a bundled module, listed last and off by default
TEST(EngineInit, ModuleListIncludesSignalFinder) {
    const auto def = zeesdr::config::defaultConfig();
    ASSERT_TRUE(def["modules"].is_array());
    EXPECT_EQ(def["modules"][def["modules"].size() - 5], "signal_finder.dll");  // the IQ exporter (3c), the SSTV and APRS decoders (4b) and the Satellite Predictor (4c) are bundled after it
    EXPECT_EQ(def["moduleInstances"]["Signal Finder"]["module"], "signal_finder");
    EXPECT_EQ(def["moduleInstances"]["Signal Finder"]["enabled"], false);
}

// Phase 4b: the Meteor picture decoder is a bundled module, listed with the decoders and off by default
TEST(EngineInit, ModuleListIncludesMeteor) {
    const auto def = zeesdr::config::defaultConfig();
    ASSERT_TRUE(def["modules"].is_array());
    EXPECT_NE(std::find(def["modules"].begin(), def["modules"].end(), nlohmann::json("meteor_demodulator.dll")), def["modules"].end());
    EXPECT_EQ(def["moduleInstances"]["Meteor Decoder"]["module"], "meteor_demodulator");
    EXPECT_EQ(def["moduleInstances"]["Meteor Decoder"]["enabled"], false);
}

// Phase 4c: the Satellite Predictor is a bundled module, listed last and off by default (it has no thread, VFO or DSP block)
TEST(EngineInit, ModuleListIncludesSatellitePredictor) {
    const auto def = zeesdr::config::defaultConfig();
    ASSERT_TRUE(def["modules"].is_array());
    EXPECT_EQ(def["modules"].back(), "satellite_predictor.dll");
    EXPECT_EQ(def["moduleInstances"]["Satellite Predictor"]["module"], "satellite_predictor");
    EXPECT_EQ(def["moduleInstances"]["Satellite Predictor"]["enabled"], false);
    bool bundledOff = false;
    for (const auto& b : zeesdr::config::bundledModules())
        if (b.module == "satellite_predictor") bundledOff = !b.enabledByDefault && b.file == "satellite_predictor.dll";
    EXPECT_TRUE(bundledOff);
}
