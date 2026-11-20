#pragma once
#include <dsp/stream.h>
#include <dsp/types.h>
#include <config.h>
#include <utils/event.h>
// ZeeSDR: <gui/widgets/waterfall.h> removed. The VFO reference constants (ImGui::WaterfallVFO::REF_*) are
// zeesdr::VfoRef::* (same numbers), and settings descriptors replace the ImGui menus.
#include <json.hpp>
#include <string>
#include <vector>
#include <zeesdr/settings/descriptor.h>
#include <zeesdr/view/vfo_registry.h>

enum DeemphasisMode {
    DEEMP_MODE_22US,
    DEEMP_MODE_50US,
    DEEMP_MODE_75US,
    DEEMP_MODE_NONE,
    _DEEMP_MODE_COUNT
};

enum IFNRPreset {
    IFNR_PRESET_NOAA_APT,
    IFNR_PRESET_VOICE,
    IFNR_PRESET_NARROW_BAND,
    IFNR_PRESET_BROADCAST
};

enum SquelchMode {
    SQUELCH_MODE_OFF,
    SQUELCH_MODE_POWER,
    SQUELCH_MODE_SNR,
    SQUELCH_MODE_CTCSS_MUTE,
    SQUELCH_MODE_CTCSS_DECODE,
    SQUELCH_MODE_DCS_MUTE,
    SQUELCH_MODE_DCS_DECODE,
};

namespace demod {
    class Demodulator {
    public:
        virtual ~Demodulator() {}
        virtual void init(std::string name, ConfigManager* config, dsp::stream<dsp::complex_t>* input, double bandwidth, double audioSR) = 0;
        virtual void start() = 0;
        virtual void stop() = 0;
        // ZeeSDR: showMenu() (ImGui) replaced by settings. describe() lists the demodulator's own settings (keys
        // local to the radio's owner; the radio adds visibleWhen for the modes that have them), settingValues()
        // their current values, applySetting() does what the menu did when a control changed (apply + save
        // config). applySetting returns false for keys the demodulator does not have. The value is already type-
        // and range-checked against the descriptor.
        virtual std::vector<zeesdr::SettingDescriptor> describe() { return {}; }
        virtual nlohmann::json settingValues() { return nlohmann::json::object(); }
        virtual bool applySetting(const std::string& key, const nlohmann::json& value) { return false; }
        // ZeeSDR: demodulator-specific readouts (telemetry keys of the radio's owner, e.g. WFM's rdsPS); a key is
        // present only while its value is valid. Called from the radio's telemetry tick on a DSP thread, with the
        // radio's telemetryMtx held (the demodulator is never swapped or deleted while it is held), concurrently with
        // applySetting and the demodulator's own DSP threads: read only atomics and internally locked state. Must not
        // block.
        virtual nlohmann::json telemetry() { return nlohmann::json::object(); }
        // ZeeSDR: the receiver was retuned (or the centre moved): forget decoded station data such as RDS. Same thread
        // and rules as telemetry(); lock-free (the decoder's DSP thread does the actual clearing).
        virtual void onRetune() {}
        virtual void setBandwidth(double bandwidth) = 0;
        virtual void setInput(dsp::stream<dsp::complex_t>* input) = 0;
        virtual void AFSampRateChanged(double newSR) = 0;
        virtual const char* getName() = 0;
        virtual double getIFSampleRate() = 0;
        virtual double getAFSampleRate() = 0;
        virtual double getDefaultBandwidth() = 0;
        virtual double getMinBandwidth() = 0;
        virtual double getMaxBandwidth() = 0;
        virtual bool getBandwidthLocked() = 0;
        virtual double getDefaultSnapInterval() = 0;
        virtual int getVFOReference() = 0;
        virtual bool getDeempAllowed() = 0;
        virtual bool getPostProcEnabled() = 0;
        virtual int getDefaultDeemphasisMode() = 0;
        virtual bool getFMIFNRAllowed() = 0;
        virtual bool getNBAllowed() = 0;
        virtual bool getHighPassAllowed() = 0;
        virtual bool getSquelchAllowed() = 0;
        virtual dsp::stream<dsp::stereo_t>* getOutput() = 0;
    };

    // ZeeSDR: descriptors shared by several demodulators (same key, same meaning).
    namespace settings {
        // ZeeSDR: the radio merges agcAttack/agcDecay into one descriptor that carries a single default, so the help
        // states every mode's own starting values (the defaults passed by am/usb/lsb/dsb/cw.h describe()).
        inline const char* agcDefaultsText() {
            return "Starting values: AM, USB, LSB and DSB use attack 50 and decay 5; CW uses attack 100 and decay 5.";
        }

        inline zeesdr::SettingDescriptor agcAttack(double def) {
            zeesdr::SettingDescriptor d;
            d.key = "agcAttack";
            d.group = "Demodulator";
            d.label = "AGC attack";
            d.type = zeesdr::SettingType::Float;
            d.min = 1.0;
            d.max = 200.0;
            d.defaultValue = def;
            d.tier = zeesdr::Tier::Advanced;
            d.help = { "How fast the automatic volume control turns the sound down when the signal gets louder.",
                       std::string("AGC (automatic gain control) keeps the audio at a steady level while signals fade "
                                   "in and out. Each mode remembers its own value. ") + agcDefaultsText(),
                       "Higher values react faster to sudden loud signals, so they do not blast you; very high values "
                       "can make the sound pump. Lower values react more slowly.",
                       "Leave it alone unless loud bursts are too loud (raise it) or the volume jumps around (lower it)." };
            d.related = { "agcDecay" };
            return d;
        }

        inline zeesdr::SettingDescriptor agcDecay(double def) {
            zeesdr::SettingDescriptor d;
            d.key = "agcDecay";
            d.group = "Demodulator";
            d.label = "AGC decay";
            d.type = zeesdr::SettingType::Float;
            d.min = 1.0;
            d.max = 20.0;
            d.defaultValue = def;
            d.tier = zeesdr::Tier::Advanced;
            d.help = { "How fast the automatic volume control turns the sound back up after the signal gets quieter.",
                       std::string("Part of the automatic gain control (AGC). Each mode remembers its own value. ") +
                           agcDefaultsText(),
                       "Higher values bring quiet signals and background noise back up quickly; lower values keep the "
                       "level steady through short pauses in speech.",
                       "Lower it if noise rushes up between words; raise it if weak signals stay too quiet after a "
                       "loud one." };
            d.related = { "agcAttack" };
            return d;
        }

        inline zeesdr::SettingDescriptor lowPass() {
            zeesdr::SettingDescriptor d;
            d.key = "lowPass";
            d.group = "Demodulator";
            d.label = "Low pass";
            d.type = zeesdr::SettingType::Bool;
            d.defaultValue = true;
            d.tier = zeesdr::Tier::Advanced;
            d.help = { "Filter out hiss above the range of speech and music.",
                       "Removes audio frequencies above what the station transmits (about 15 kHz for broadcast FM, "
                       "less for narrow FM).",
                       "Sounds less hissy; turning it off can let high-pitched noise through.",
                       "Leave it on unless you are listening to data signals that need the full audio range." };
            return d;
        }

        // Stores a demodulator setting in the radio's config (config[instance][demodulator][key]), as the menus did.
        inline void save(ConfigManager* config, const std::string& name, const char* demodName, const char* key, const nlohmann::json& value) {
            config->acquire();
            config->conf[name][demodName][key] = value;
            config->release(true);
        }
    }
}

#include "demodulators/wfm.h"
#include "demodulators/nfm.h"
#include "demodulators/am.h"
#include "demodulators/usb.h"
#include "demodulators/lsb.h"
#include "demodulators/dsb.h"
#include "demodulators/cw.h"
#include "demodulators/raw.h"
