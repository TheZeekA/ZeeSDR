#pragma once
#include "../demod.h"
#include <dsp/demod/cw.h>

namespace demod {
    class CW : public Demodulator {
    public:
        CW() {}

        CW(std::string name, ConfigManager* config, dsp::stream<dsp::complex_t>* input, double bandwidth, double audioSR) {
            init(name, config, input, bandwidth, audioSR);
        }

        ~CW() {
            stop();
        }

        void init(std::string name, ConfigManager* config, dsp::stream<dsp::complex_t>* input, double bandwidth, double audioSR) {
            this->name = name;
            this->_config = config;
            this->afbwChangeHandler = afbwChangeHandler;

            // Load config
            config->acquire();
            if (config->conf[name][getName()].contains("agcAttack")) {
                agcAttack = config->conf[name][getName()]["agcAttack"];
            }
            if (config->conf[name][getName()].contains("agcDecay")) {
                agcDecay = config->conf[name][getName()]["agcDecay"];
            }
            if (config->conf[name][getName()].contains("tone")) {
                tone = config->conf[name][getName()]["tone"];
            }
            config->release();

            // Define structure
            demod.init(input, tone, agcAttack / getIFSampleRate(), agcDecay / getIFSampleRate(), getIFSampleRate());
        }

        void start() { demod.start(); }

        void stop() { demod.stop(); }

        // ZeeSDR: showMenu() (AGC Attack/Decay sliders, Tone Frequency input) -> settings
        std::vector<zeesdr::SettingDescriptor> describe() {
            zeesdr::SettingDescriptor toneDesc;
            toneDesc.key = "cwTone";  // config key "tone"
            toneDesc.group = "Demodulator";
            toneDesc.label = "Tone frequency";
            toneDesc.unit = "Hz";
            toneDesc.type = zeesdr::SettingType::Int;
            toneDesc.min = 250;
            toneDesc.max = 1250;
            toneDesc.step = 10;
            toneDesc.defaultValue = 800;
            toneDesc.tier = zeesdr::Tier::Advanced;
            toneDesc.help = { "Pitch of the beep you hear for a Morse code (CW) signal.",
                              "A Morse signal is a carrier switched on and off; the receiver turns it into a beep "
                              "of this pitch.",
                              "Higher values give a higher beep. The signal itself is not changed.",
                              "Pick the pitch you find easiest to listen to; many operators like 600 to 800 Hz." };
            return { settings::agcAttack(100.0), settings::agcDecay(5.0), toneDesc };
        }

        nlohmann::json settingValues() { return { { "agcAttack", agcAttack }, { "agcDecay", agcDecay }, { "cwTone", tone } }; }

        bool applySetting(const std::string& key, const nlohmann::json& value) {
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
            if (key == "cwTone") {
                tone = std::clamp<int>(value.get<int>(), 250, 1250);
                demod.setTone(tone);
                settings::save(_config, name, getName(), "tone", tone);
                return true;
            }
            return false;
        }

        void setBandwidth(double bandwidth) {}

        void setInput(dsp::stream<dsp::complex_t>* input) { demod.setInput(input); }

        void AFSampRateChanged(double newSR) {}

        // ============= INFO =============

        const char* getName() { return "CW"; }
        double getIFSampleRate() { return 3000.0; }
        double getAFSampleRate() { return getIFSampleRate(); }
        double getDefaultBandwidth() { return 200.0; }
        double getMinBandwidth() { return 50.0; }
        double getMaxBandwidth() { return 500.0; }
        bool getBandwidthLocked() { return false; }
        double getDefaultSnapInterval() { return 10.0; }
        int getVFOReference() { return zeesdr::VfoRef::Center; }
        bool getDeempAllowed() { return false; }
        bool getPostProcEnabled() { return true; }
        int getDefaultDeemphasisMode() { return DEEMP_MODE_NONE; }
        bool getFMIFNRAllowed() { return false; }
        bool getNBAllowed() { return false; }
        bool getHighPassAllowed() { return false; }
        bool getSquelchAllowed() { return false; }
        dsp::stream<dsp::stereo_t>* getOutput() { return &demod.out; }

    private:
        ConfigManager* _config = NULL;
        dsp::demod::CW<dsp::stereo_t> demod;

        std::string name;

        float agcAttack = 100.0f;
        float agcDecay = 5.0f;
        int tone = 800;

        EventHandler<float> afbwChangeHandler;
    };
}