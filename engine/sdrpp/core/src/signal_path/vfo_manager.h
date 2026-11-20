#pragma once
#include "../dsp/channel/rx_vfo.h"
#include <cstdint>
#include <map>
#include <string>
#include <utils/event.h>

class VFOManager {
public:
    VFOManager();
    ~VFOManager();

    class VFO {
    public:
        // ZeeSDR: selectable = false for a decoder's VFO (zeesdr::VfoState::selectable, Phase 4a ruling I3)
        VFO(std::string name, int reference, double offset, double bandwidth, double sampleRate, double minBandwidth, double maxBandwidth, bool bandwidthLocked, bool selectable = true);
        ~VFO();

        void setOffset(double offset);
        double getOffset();
        void setCenterOffset(double offset);
        void setBandwidth(double bandwidth, bool updateWaterfall = true);
        void setSampleRate(double sampleRate, double bandwidth);
        void setReference(int ref);
        void setSnapInterval(double interval);
        void setBandwidthLimits(double minBandwidth, double maxBandwidth, bool bandwidthLocked);
        bool getBandwidthChanged(bool erase = true);
        double getBandwidth();
        int getReference();
        void setColor(uint32_t color);
        std::string getName();

        dsp::stream<dsp::complex_t>* output;

        friend class VFOManager;

        dsp::channel::RxVFO* dspVFO;

    private:
        std::string name;
        double _bandwidth;

        // ZeeSDR: geometry formerly kept in ImGui::WaterfallVFO, mirrored to zeesdr::vfos().
        // reference uses SDR++ numbering (0=lower, 1=center, 2=upper).
        void geomSetOffset(double offset);
        void geomSetCenterOffset(double offset);
        void geomSetBandwidth(double bw);
        void publish();
        double generalOffset = 0, centerOffset = 0, lowerOffset = 0, upperOffset = 0;
        double wfBandwidth = 0;
        double snapInterval = 5000;
        double minBandwidth = 0, maxBandwidth = 0;
        int reference = 1;
        bool bandwidthLocked = false;
        bool bandwidthChanged = false;
        bool selectable = true;  // ZeeSDR
        uint32_t color = 0;
    };

    // ZeeSDR: selectable = false for a decoder's VFO (never picked by the selection fallbacks)
    VFOManager::VFO* createVFO(std::string name, int reference, double offset, double bandwidth, double sampleRate, double minBandwidth, double maxBandwidth, bool bandwidthLocked, bool selectable = true);
    void deleteVFO(VFOManager::VFO* vfo);

    void setOffset(std::string name, double offset);
    double getOffset(std::string name);
    void setCenterOffset(std::string name, double offset);
    void setBandwidth(std::string name, double bandwidth, bool updateWaterfall = true);
    void setSampleRate(std::string name, double sampleRate, double bandwidth);
    void setReference(std::string name, int ref);
    void setBandwidthLimits(std::string name, double minBandwidth, double maxBandwidth, bool bandwidthLocked);
    bool getBandwidthChanged(std::string name, bool erase = true);
    double getBandwidth(std::string name);
    void setColor(std::string name, uint32_t color);
    std::string getName();
    int getReference(std::string name);
    bool vfoExists(std::string name);

    Event<VFOManager::VFO*> onVfoCreated;
    Event<VFOManager::VFO*> onVfoDelete;
    Event<std::string> onVfoDeleted;

private:
    void applyRegistryState(const std::string& name);  // ZeeSDR: UI edits via zeesdr::vfos() -> DSP
    uint64_t registrySub = 0;
    std::map<std::string, VFO*> vfos;
};