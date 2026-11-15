#pragma once
#include "../demod.h"
#include <dsp/demod/broadcast_fm.h>
#include "../rds_demod.h"
// ZeeSDR: <gui/widgets/symbol_diagram.h> removed (RDS constellation display, ImGui)
#include <fstream>
#include <rds.h>

namespace demod {
    enum RDSRegion {
        RDS_REGION_EUROPE,
        RDS_REGION_NORTH_AMERICA
    };

    class WFM : public Demodulator {
    public:
        WFM() {}

        WFM(std::string name, ConfigManager* config, dsp::stream<dsp::complex_t>* input, double bandwidth, double audioSR) {
            init(name, config, input, bandwidth, audioSR);
        }

        ~WFM() {
            stop();
            // ZeeSDR: no waterfall FFT-redraw handler to unbind (the RDS overlay was ImGui)
        }

        void init(std::string name, ConfigManager* config, dsp::stream<dsp::complex_t>* input, double bandwidth, double audioSR) {
            this->name = name;
            _config = config;

            // Define RDS regions
            rdsRegions.define("eu", "Europe", RDS_REGION_EUROPE);
            rdsRegions.define("na", "North America", RDS_REGION_NORTH_AMERICA);

            // ZeeSDR: the FFT draw handler (RDS text overlay on the waterfall, ImGui) is not registered

            // Default
            std::string rdsRegionStr = "eu";

            // Load config
            _config->acquire();
            bool modified = false;
            if (config->conf[name][getName()].contains("stereo")) {
                _stereo = config->conf[name][getName()]["stereo"];
            }
            if (config->conf[name][getName()].contains("lowPass")) {
                _lowPass = config->conf[name][getName()]["lowPass"];
            }
            if (config->conf[name][getName()].contains("rds")) {
                _rds = config->conf[name][getName()]["rds"];
            }
            if (config->conf[name][getName()].contains("rdsIncremental")) {
                _rdsIncremental = config->conf[name][getName()]["rdsIncremental"];
            }
            if (config->conf[name][getName()].contains("rdsInfo")) {
                _rdsInfo = config->conf[name][getName()]["rdsInfo"];
            }
            if (config->conf[name][getName()].contains("rdsRegion")) {
                rdsRegionStr = config->conf[name][getName()]["rdsRegion"];
            }
            _config->release(modified);

            // Load RDS region
            if (rdsRegions.keyExists(rdsRegionStr)) {
                rdsRegionId = rdsRegions.keyId(rdsRegionStr);
                rdsRegion = rdsRegions.value(rdsRegionId);
            }
            else {
                rdsRegion = RDS_REGION_EUROPE;
                rdsRegionId = rdsRegions.valueId(rdsRegion);
            }

            // Init DSP
            demod.init(input, bandwidth / 2.0f, getIFSampleRate(), _stereo, _lowPass, _rds);
            rdsDemod.init(&demod.rdsOut, _rdsInfo);
            hs.init(&rdsDemod.out, rdsHandler, this);
            reshape.init(&rdsDemod.soft, 4096, (1187 / 30) - 4096);
            diagHandler.init(&reshape.out, _diagHandler, this);

            // ZeeSDR: no RDS symbol diagram to initialise (ImGui display)
        }

        void start() {
            demod.start();
            rdsDemod.start();
            hs.start();
            reshape.start();
            diagHandler.start();
        }

        void stop() {
            demod.stop();
            rdsDemod.stop();
            hs.stop();
            reshape.stop();
            diagHandler.stop();
        }

        // ZeeSDR: showMenu() -> settings. The checkboxes (Low Pass, Stereo, Decode RDS, RDS Incremental Update,
        // Advanced RDS Info) and the RDS region combo are settings. The RDS info table and symbol diagram were
        // displays, not options; they have no headless equivalent yet (the decoder keeps running).
        std::vector<zeesdr::SettingDescriptor> describe() {
            using zeesdr::SettingDescriptor;
            using zeesdr::SettingType;
            using zeesdr::Tier;
            std::vector<SettingDescriptor> d;
            d.push_back(settings::lowPass());

            SettingDescriptor stereo;
            stereo.key = "stereo";
            stereo.group = "Demodulator";
            stereo.label = "Stereo";
            stereo.type = SettingType::Bool;
            stereo.defaultValue = false;
            stereo.tier = Tier::Advanced;
            stereo.help = { "Play FM broadcasts in stereo (separate left and right channels).",
                            "Broadcast FM stations send stereo as an extra signal above the normal audio.",
                            "On: stereo sound when the station sends it. Weak stations get noticeably more hiss in "
                            "stereo than in mono.",
                            "Turn it off if a weak station sounds hissy; turn it on for strong music stations." };
            d.push_back(stereo);

            SettingDescriptor rds;
            rds.key = "rds";
            rds.group = "Demodulator";
            rds.label = "Decode RDS";
            rds.type = SettingType::Bool;
            rds.defaultValue = false;
            rds.tier = Tier::Advanced;
            rds.help = { "Decode RDS, the station name and text that many FM broadcast stations send.",
                         "RDS (Radio Data System) is a slow digital signal sent alongside the audio.",
                         "Adds a little CPU load. The sound is not affected.",
                         "Turn it on to see station names and song titles from FM broadcast stations." };
            rds.related = { "rdsIncremental", "rdsAdvanced", "rdsRegion" };
            d.push_back(rds);

            SettingDescriptor inc;
            inc.key = "rdsIncremental";
            inc.group = "Demodulator";
            inc.label = "RDS incremental update";
            inc.type = SettingType::Bool;
            inc.defaultValue = true;
            inc.tier = Tier::Advanced;
            inc.visibleWhen = "rds";
            inc.help = { "Show RDS text piece by piece as it arrives, instead of only complete messages.",
                         "RDS text arrives a few characters at a time.",
                         "On: text appears sooner but can be briefly mixed up while it changes. Off: text changes "
                         "only once a whole message has been received.",
                         "Turn it off if the station name or text flickers." };
            inc.related = { "rds" };
            d.push_back(inc);

            SettingDescriptor adv;
            adv.key = "rdsAdvanced";  // config key "rdsInfo"
            adv.group = "Demodulator";
            adv.label = "Advanced RDS info";
            adv.type = SettingType::Bool;
            adv.defaultValue = false;
            adv.tier = Tier::Advanced;
            adv.visibleWhen = "rds";
            adv.help = { "Also decode the extra RDS details: programme code, country, programme type and signal quality.",
                         "These details are mostly of interest when identifying distant stations.",
                         "Adds a little CPU load.",
                         "Turn it on when you want to identify a station; leave it off otherwise." };
            adv.related = { "rds", "rdsRegion" };
            d.push_back(adv);

            SettingDescriptor region;
            region.key = "rdsRegion";
            region.group = "Demodulator";
            region.label = "RDS region";
            region.type = SettingType::Enum;
            region.options = { { "eu", "Europe", "RDS as used in Europe and most of the world" },
                               { "na", "North America", "RBDS: North American programme types and call signs" } };
            region.defaultValue = "eu";
            region.tier = Tier::Advanced;
            region.visibleWhen = "rds";
            region.help = { "Where you are, so RDS codes are shown with the right meaning.",
                            "North America uses a variant of RDS (RBDS) with different programme type names and "
                            "station call signs.",
                            "Changes how programme types and station codes are named; reception is not affected.",
                            "Set it to North America in the USA, Canada or Mexico; Europe everywhere else." };
            region.related = { "rds", "rdsAdvanced" };
            d.push_back(region);
            return d;
        }

        nlohmann::json settingValues() {
            return { { "lowPass", _lowPass }, { "stereo", _stereo }, { "rds", _rds }, { "rdsIncremental", _rdsIncremental },
                     { "rdsAdvanced", _rdsInfo }, { "rdsRegion", rdsRegions.key(rdsRegionId) } };
        }

        bool applySetting(const std::string& key, const nlohmann::json& value) {
            if (key == "lowPass") {
                _lowPass = value.get<bool>();
                demod.setLowPass(_lowPass);
                settings::save(_config, name, getName(), "lowPass", _lowPass);
                return true;
            }
            if (key == "stereo") {
                setStereo(value.get<bool>());
                settings::save(_config, name, getName(), "stereo", _stereo);
                return true;
            }
            if (key == "rds") {
                _rds = value.get<bool>();
                demod.setRDSOut(_rds);
                settings::save(_config, name, getName(), "rds", _rds);
                return true;
            }
            if (key == "rdsIncremental") {
                _rdsIncremental = value.get<bool>();
                settings::save(_config, name, getName(), "rdsIncremental", _rdsIncremental);
                return true;
            }
            if (key == "rdsAdvanced") {
                setAdvancedRds(value.get<bool>());
                settings::save(_config, name, getName(), "rdsInfo", _rdsInfo);
                return true;
            }
            if (key == "rdsRegion") {
                const std::string k = value.get<std::string>();
                if (!rdsRegions.keyExists(k)) { return false; }
                rdsRegionId = rdsRegions.keyId(k);
                rdsRegion = rdsRegions.value(rdsRegionId);
                settings::save(_config, name, getName(), "rdsRegion", rdsRegions.key(rdsRegionId));
                return true;
            }
            return false;
        }

        void setBandwidth(double bandwidth) {
            demod.setDeviation(bandwidth / 2.0f);
        }

        void setInput(dsp::stream<dsp::complex_t>* input) {
            demod.setInput(input);
        }

        void AFSampRateChanged(double newSR) {}

        // ============= INFO =============

        const char* getName() { return "WFM"; }
        double getIFSampleRate() { return 250000.0; }
        double getAFSampleRate() { return getIFSampleRate(); }
        double getDefaultBandwidth() { return 150000.0; }
        double getMinBandwidth() { return 50000.0; }
        double getMaxBandwidth() { return getIFSampleRate(); }
        bool getBandwidthLocked() { return false; }
        double getDefaultSnapInterval() { return 100000.0; }
        int getVFOReference() { return zeesdr::VfoRef::Center; }
        bool getDeempAllowed() { return true; }
        bool getPostProcEnabled() { return true; }
        int getDefaultDeemphasisMode() { return DEEMP_MODE_50US; }
        bool getFMIFNRAllowed() { return true; }
        bool getNBAllowed() { return false; }
        bool getHighPassAllowed() { return true; }
        bool getSquelchAllowed() { return true; }
        dsp::stream<dsp::stereo_t>* getOutput() { return &demod.out; }

        // ============= DEDICATED FUNCTIONS =============

        void setStereo(bool stereo) {
            _stereo = stereo;
            demod.setStereo(_stereo);
        }

        void setAdvancedRds(bool enabled) {
            rdsDemod.setSoftEnabled(enabled);
            _rdsInfo = enabled;
        }

    private:
        static void rdsHandler(uint8_t* data, int count, void* ctx) {
            WFM* _this = (WFM*)ctx;
            _this->rdsDecode.process(data, count);
        }

        static void _diagHandler(float* data, int count, void* ctx) {
            // ZeeSDR: fed the RDS symbol diagram (ImGui display); nothing consumes the symbols headless yet
        }

        // ZeeSDR: fftRedraw() (RDS station name and text drawn on the waterfall, ImGui) removed

        dsp::demod::BroadcastFM demod;
        RDSDemod rdsDemod;
        dsp::sink::Handler<uint8_t> hs;

        dsp::buffer::Reshaper<float> reshape;
        dsp::sink::Handler<float> diagHandler;

        rds::Decoder rdsDecode;

        ConfigManager* _config = NULL;

        bool _stereo = false;
        bool _lowPass = true;
        bool _rds = false;
        bool _rdsInfo = false;
        bool _rdsIncremental = true;
        float muGain = 0.01;
        float omegaGain = (0.01*0.01)/4.0;

        int rdsRegionId = 0;
        RDSRegion rdsRegion = RDS_REGION_EUROPE;

        OptionList<std::string, RDSRegion> rdsRegions;


        std::string name;
    };
}