#pragma once
#include "../demod.h"
#include <dsp/demod/am.h>

namespace demod {
    class AM : public Demodulator {
    public:
        AM() {}

        AM(std::string name, ConfigManager* config, dsp::stream<dsp::complex_t>* input, double bandwidth, double audioSR) {
            init(name, config, input, bandwidth, audioSR);
        }

        ~AM() { stop(); }

        void init(std::string name, ConfigManager* config, dsp::stream<dsp::complex_t>* input, double bandwidth, double audioSR) {
            this->name = name;
            _config = config;

            // Load config
            config->acquire();
            if (config->conf[name][getName()].contains("agcAttack")) {
                agcAttack = config->conf[name][getName()]["agcAttack"];
            }
            if (config->conf[name][getName()].contains("agcDecay")) {
                agcDecay = config->conf[name][getName()]["agcDecay"];
            }
            if (config->conf[name][getName()].contains("carrierAgc")) {
                carrierAgc = config->conf[name][getName()]["carrierAgc"];
            }
            config->release();

            // Define structure
            demod.init(input, carrierAgc ? dsp::demod::AM<dsp::stereo_t>::AGCMode::CARRIER : dsp::demod::AM<dsp::stereo_t>::AGCMode::AUDIO, bandwidth, agcAttack / getIFSampleRate(), agcDecay / getIFSampleRate(), 100.0 / getIFSampleRate(), getIFSampleRate());
        }

        void start() { demod.start(); }

        void stop() { demod.stop(); }

        // ZeeSDR: showMenu() (Carrier AGC checkbox, AGC Attack/Decay sliders) -> settings
        std::vector<zeesdr::SettingDescriptor> describe() {
            zeesdr::SettingDescriptor carrier;
            carrier.key = "carrierAgc";
            carrier.group = "Demodulator";
            carrier.label = "Carrier AGC";
            carrier.type = zeesdr::SettingType::Bool;
            carrier.defaultValue = false;
            carrier.tier = zeesdr::Tier::Advanced;
            carrier.help = { "Set the automatic volume from the station's carrier instead of from the sound.",
                             "An AM station sends a steady carrier under the audio. Following the carrier keeps the "
                             "volume natural: quiet passages stay quiet.",
                             "On: loud and quiet parts of the programme keep their difference, fading is still "
                             "evened out. Off: everything is brought to a similar loudness.",
                             "Turn it on for broadcast stations with a strong carrier; leave it off for weak or "
                             "fading signals." };
            carrier.related = { "agcAttack", "agcDecay" };
            return { carrier, settings::agcAttack(50.0), settings::agcDecay(5.0) };
        }

        nlohmann::json settingValues() {
            return { { "carrierAgc", carrierAgc }, { "agcAttack", agcAttack }, { "agcDecay", agcDecay } };
        }

        bool applySetting(const std::string& key, const nlohmann::json& value) {
            if (key == "carrierAgc") {
                carrierAgc = value.get<bool>();
                demod.setAGCMode(carrierAgc ? dsp::demod::AM<dsp::stereo_t>::AGCMode::CARRIER : dsp::demod::AM<dsp::stereo_t>::AGCMode::AUDIO);
                settings::save(_config, name, getName(), "carrierAgc", carrierAgc);
                return true;
            }
            if (key == "agcAttack") {
                agcAttack = std::clamp<float>(value.get<float>(), 1.0f, 200.0f);
                demod.setAGCAttack(agcAttack / getIFSampleRate());
                settings::save(_config, name, getName(), "agcAttack", agcAttack);
                return true;
            }
            if (key == "agcDecay") {
                agcDecay = std::clamp<float>(value.get<float>(), 1.0f, 20.0f);
                demod.setAGCDecay(agcDecay / getIFSampleRate());
                settings::save(_config, name, getName(), "agcDecay", agcDecay);
                return true;
            }
            return false;
        }

        void setBandwidth(double bandwidth) { demod.setBandwidth(bandwidth); }

        void setInput(dsp::stream<dsp::complex_t>* input) { demod.setInput(input); }

        void AFSampRateChanged(double newSR) {}

        // ============= INFO =============

        const char* getName() { return "AM"; }
        double getIFSampleRate() { return 15000.0; }
        double getAFSampleRate() { return getIFSampleRate(); }
        double getDefaultBandwidth() { return 10000.0; }
        double getMinBandwidth() { return 1000.0; }
        double getMaxBandwidth() { return getIFSampleRate(); }
        bool getBandwidthLocked() { return false; }
        double getDefaultSnapInterval() { return 1000.0; }
        int getVFOReference() { return zeesdr::VfoRef::Center; }
        bool getDeempAllowed() { return false; }
        bool getPostProcEnabled() { return true; }
        int getDefaultDeemphasisMode() { return DEEMP_MODE_NONE; }
        bool getFMIFNRAllowed() { return false; }
        bool getNBAllowed() { return false; }
        bool getHighPassAllowed() { return true; }
        bool getSquelchAllowed() { return true; }
        dsp::stream<dsp::stereo_t>* getOutput() { return &demod.out; }

    private:
        dsp::demod::AM<dsp::stereo_t> demod;

        ConfigManager* _config = NULL;

        float agcAttack = 50.0f;
        float agcDecay = 5.0f;
        bool carrierAgc = false;

        std::string name;
    };
}