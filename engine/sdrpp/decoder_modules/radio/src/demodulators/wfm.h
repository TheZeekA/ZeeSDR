#pragma once
#include "../demod.h"
#include <dsp/demod/broadcast_fm.h>
#include "../rds_demod.h"
// ZeeSDR: <gui/widgets/symbol_diagram.h> removed (RDS constellation display, ImGui)
#include <fstream>
#include <rds.h>
#include "../rds_region.h"
#include <atomic>    // ZeeSDR
#include <iterator>  // ZeeSDR: std::size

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
            rdsRegions.define("eu", "Most of the world (RDS)", RDS_REGION_EUROPE);
            rdsRegions.define("na", "North America (RBDS)", RDS_REGION_NORTH_AMERICA);

            // ZeeSDR: the FFT draw handler (RDS text overlay on the waterfall, ImGui) is not registered

            // Default. ZeeSDR (beta.6): from the Windows region (RBDS in the US, Canada and Mexico), not always "eu"
            std::string rdsRegionStr = zeesdr::rds_region::systemDefault();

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
            syncTickFlags();  // ZeeSDR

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
            // ZeeSDR: help rewritten for beginners (what the extra information is, and that it needs a strong station)
            adv.help = { "Show extra RDS details: the kind of programme, the station's coverage area and its call sign.",
                         "Besides the station name and text, RDS can tell you the kind of programme (news, pop music, "
                         "sports, ...), whether the station is local, regional, national or international, and in "
                         "North America the station's call sign. These details only come through from a strong, clear "
                         "station; a weak or noisy one may show nothing.",
                         "Adds Programme type, Coverage area and (with the North America region) Call sign to the "
                         "station readouts while the station sends them. Uses a little more processing power; the "
                         "sound is not affected.",
                         "Turn it on when you want to know more about the station you are hearing; leave it off "
                         "otherwise." };
            adv.related = { "rds", "rdsRegion" };
            d.push_back(adv);

            SettingDescriptor region;
            region.key = "rdsRegion";
            region.group = "Demodulator";
            region.label = "RDS region";
            region.type = SettingType::Enum;
            region.options = { { "eu", "Most of the world (RDS)", "Europe, Asia, Africa, Oceania (New Zealand, Australia) and South America" },
                               { "na", "North America (RBDS)", "The United States, Canada and Mexico" } };
            region.defaultValue = zeesdr::rds_region::systemDefault();  // ZeeSDR (beta.6): from the Windows region
            region.tier = Tier::Advanced;
            region.visibleWhen = "rds";
            region.help = { "Which variant of RDS the stations around you send, so programme types are named correctly.",
                            "RDS is used almost everywhere, including Europe, New Zealand and Australia. The United "
                            "States, Canada and Mexico use RBDS, a variant with different programme type names and "
                            "station call signs. ZeeSDR picks the right one from your Windows region.",
                            "Changes how programme types and station codes are named; reception is not affected.",
                            "Only if the programme types look wrong, for example after moving to or from North America." };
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
                const bool wasOn = _rds;
                _rds = value.get<bool>();
                // ZeeSDR (crash fix): turning RDS on starts its demodulator from a clean state (AGC gain, Costas loops,
                // clock recovery), not from whatever it held when it last ran or was built
                if (_rds && !wasOn) rdsDemod.reset();
                demod.setRDSOut(_rds);
                settings::save(_config, name, getName(), "rds", _rds);
                syncTickFlags();  // ZeeSDR
                return true;
            }
            if (key == "rdsIncremental") {
                _rdsIncremental = value.get<bool>();
                settings::save(_config, name, getName(), "rdsIncremental", _rdsIncremental);
                syncTickFlags();  // ZeeSDR
                return true;
            }
            if (key == "rdsAdvanced") {
                setAdvancedRds(value.get<bool>());
                settings::save(_config, name, getName(), "rdsInfo", _rdsInfo);
                syncTickFlags();  // ZeeSDR
                return true;
            }
            if (key == "rdsRegion") {
                const std::string k = value.get<std::string>();
                if (!rdsRegions.keyExists(k)) { return false; }
                rdsRegionId = rdsRegions.keyId(k);
                rdsRegion = rdsRegions.value(rdsRegionId);
                settings::save(_config, name, getName(), "rdsRegion", rdsRegions.key(rdsRegionId));
                syncTickFlags();  // ZeeSDR
                return true;
            }
            return false;
        }

        // ZeeSDR: RDS readouts (replace the waterfall overlay and the RDS info table), each present only while RDS is
        // enabled and the decoder holds a valid value:
        //  - rdsPI (hex, "C201"), rdsPS (station name, 8 characters, omitted while blank), rdsRT (radio text); PS/RT
        //    follow the rdsIncremental setting as the overlay did.
        //  - with Advanced RDS info on: rdsProgramType (programme type name from the decoder's tables, European or North
        //    American list by rdsRegion), rdsCoverage (coverage area of the PI code: "Local", "National", ...) and, in
        //    the North America region, rdsCallsign (call sign derived from the PI code).
        // Called from the radio's telemetry tick (another thread than applySetting): reads only the atomic mirrors of
        // the settings (syncTickFlags) and the decoder's internally locked getters.
        // ZeeSDR: a retune clears the RDS readouts at once (the decoder reports nothing valid until its DSP thread has
        // reset it), so a new station's first segments are not mixed with the old station's name.
        void onRetune() override { rdsDecode.requestReset(); }
        // ZeeSDR: the radio's Debug-build test hook (see rds::Decoder::injectForTest)
        void injectRdsForTest(uint16_t pi, const std::string& ps) { rdsDecode.injectForTest(pi, ps); }

        nlohmann::json telemetry() {
            nlohmann::json t = nlohmann::json::object();
            if (!tickRds.load()) { return t; }
            const bool incremental = tickRdsIncremental.load();
            if (rdsDecode.piCodeValid()) {
                char pi[8];
                snprintf(pi, sizeof(pi), "%04X", (unsigned)rdsDecode.getPICode());
                t["rdsPI"] = pi;
            }
            if (rdsDecode.PSNameValid()) {
                std::string ps = rdsText(rdsDecode.getPSName(incremental), false);
                if (ps.find_first_not_of(' ') != std::string::npos) { t["rdsPS"] = ps; }
            }
            if (rdsDecode.radioTextValid()) {
                std::string rt = rdsText(rdsDecode.getRadioText(incremental), true);
                if (!rt.empty()) { t["rdsRT"] = rt; }
            }
            if (!tickRdsInfo.load()) { return t; }
            const bool na = tickRegionNA.load();
            if (rdsDecode.programTypeValid()) {
                const unsigned pty = (unsigned)rdsDecode.getProgramType();
                if (na && pty < std::size(rds::PROGRAM_TYPE_US_TO_STR)) {
                    t["rdsProgramType"] = rds::PROGRAM_TYPE_US_TO_STR[pty];
                }
                else if (!na && pty < std::size(rds::PROGRAM_TYPE_EU_TO_STR)) {
                    t["rdsProgramType"] = rds::PROGRAM_TYPE_EU_TO_STR[pty];
                }
            }
            if (rdsDecode.piCodeValid()) {
                const unsigned cov = (unsigned)rdsDecode.getProgramCoverage();
                if (cov < std::size(rds::AREA_COVERAGE_TO_STR)) { t["rdsCoverage"] = rds::AREA_COVERAGE_TO_STR[cov]; }
                if (na) {
                    std::string call = rdsText(rdsDecode.getCallsign(), true);
                    if (!call.empty()) { t["rdsCallsign"] = call; }
                }
            }
            return t;
        }

        // ZeeSDR: RDS characters are raw bytes in the RDS character set, not UTF-8 (JSON needs valid UTF-8): keep
        // printable ASCII, replace anything else with a space. Radio text ends at a carriage return (0x0D) and its
        // trailing padding is trimmed; the station name keeps its fixed 8 characters.
        static std::string rdsText(const std::string& raw, bool radioText) {
            std::string s;
            for (char c : raw) {
                if (radioText && c == '\r') { break; }
                s += (c >= 0x20 && c <= 0x7E) ? c : ' ';
            }
            if (radioText) {
                while (!s.empty() && s.back() == ' ') { s.pop_back(); }
            }
            return s;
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

        // ZeeSDR: copies of the RDS settings for telemetry() (read on the radio's telemetry thread)
        void syncTickFlags() {
            tickRds.store(_rds);
            tickRdsIncremental.store(_rdsIncremental);
            tickRdsInfo.store(_rdsInfo);
            tickRegionNA.store(rdsRegion == RDS_REGION_NORTH_AMERICA);
        }
        std::atomic<bool> tickRds{ false }, tickRdsIncremental{ true }, tickRdsInfo{ false }, tickRegionNA{ false };
    };
}