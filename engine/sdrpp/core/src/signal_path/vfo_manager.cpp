#include <signal_path/vfo_manager.h>
#include <signal_path/signal_path.h>
#include <zeesdr/view/vfo_registry.h>

// ZeeSDR: VFO geometry used to live in ImGui::WaterfallVFO (owned by gui::waterfall). It is now kept here
// and mirrored to zeesdr::vfos(); UI edits come back through VFOManager::applyRegistryState().
namespace {
    // SDR++ reference numbering, as in ImGui::WaterfallVFO; identical to zeesdr::VfoRef
    enum { REF_LOWER = zeesdr::VfoRef::Lower, REF_CENTER = zeesdr::VfoRef::Center, REF_UPPER = zeesdr::VfoRef::Upper, _REF_COUNT };
}

VFOManager::VFO::VFO(std::string name, int reference, double offset, double bandwidth, double sampleRate, double minBandwidth, double maxBandwidth, bool bandwidthLocked, bool selectable) {
    this->name = name;
    _bandwidth = bandwidth;
    dspVFO = sigpath::iqFrontEnd.addVFO(name, sampleRate, bandwidth, offset);
    if (reference >= 0 && reference < _REF_COUNT) { this->reference = reference; }
    geomSetBandwidth(bandwidth);
    geomSetOffset(offset);
    this->minBandwidth = minBandwidth;
    this->maxBandwidth = maxBandwidth;
    this->bandwidthLocked = bandwidthLocked;
    this->selectable = selectable;  // ZeeSDR
    output = &dspVFO->out;
    publish();
}

VFOManager::VFO::~VFO() {
    dspVFO->stop();
    zeesdr::vfos().remove(name);
    sigpath::iqFrontEnd.removeVFO(name);
}

// Same arithmetic as ImGui::WaterfallVFO::setOffset/setCenterOffset/setBandwidth
void VFOManager::VFO::geomSetOffset(double offset) {
    generalOffset = offset;
    if (reference == REF_CENTER) {
        centerOffset = offset;
        lowerOffset = offset - (wfBandwidth / 2.0);
        upperOffset = offset + (wfBandwidth / 2.0);
    }
    else if (reference == REF_LOWER) {
        lowerOffset = offset;
        centerOffset = offset + (wfBandwidth / 2.0);
        upperOffset = offset + wfBandwidth;
    }
    else if (reference == REF_UPPER) {
        upperOffset = offset;
        centerOffset = offset - (wfBandwidth / 2.0);
        lowerOffset = offset - wfBandwidth;
    }
}

void VFOManager::VFO::geomSetCenterOffset(double offset) {
    if (reference == REF_CENTER) { generalOffset = offset; }
    else if (reference == REF_LOWER) { generalOffset = offset - (wfBandwidth / 2.0); }
    else if (reference == REF_UPPER) { generalOffset = offset + (wfBandwidth / 2.0); }
    centerOffset = offset;
    lowerOffset = offset - (wfBandwidth / 2.0);
    upperOffset = offset + (wfBandwidth / 2.0);
}

void VFOManager::VFO::geomSetBandwidth(double bw) {
    if (wfBandwidth == bw || bw < 0) { return; }
    wfBandwidth = bw;
    if (reference == REF_CENTER) {
        lowerOffset = centerOffset - (wfBandwidth / 2.0);
        upperOffset = centerOffset + (wfBandwidth / 2.0);
    }
    else if (reference == REF_LOWER) {
        centerOffset = lowerOffset + (wfBandwidth / 2.0);
        upperOffset = lowerOffset + wfBandwidth;
    }
    else if (reference == REF_UPPER) {
        centerOffset = upperOffset - (wfBandwidth / 2.0);
        lowerOffset = upperOffset - wfBandwidth;
    }
    bandwidthChanged = true;
}

void VFOManager::VFO::publish() {
    zeesdr::VfoState st;
    st.name = name;
    st.offsetHz = generalOffset;
    st.bandwidthHz = wfBandwidth;
    st.minBw = minBandwidth;
    st.maxBw = maxBandwidth;
    st.snapInterval = snapInterval;
    st.reference = reference;
    st.bandwidthLocked = bandwidthLocked;
    st.selectable = selectable;  // ZeeSDR
    zeesdr::vfos().add(st);
}

void VFOManager::VFO::setOffset(double offset) {
    geomSetOffset(offset);
    dspVFO->setOffset(centerOffset);
    publish();
}

double VFOManager::VFO::getOffset() {
    return generalOffset;
}

void VFOManager::VFO::setCenterOffset(double offset) {
    geomSetCenterOffset(offset);
    dspVFO->setOffset(offset);
    publish();
}

void VFOManager::VFO::setBandwidth(double bandwidth, bool updateWaterfall) {
    if (_bandwidth == bandwidth) { return; }
    _bandwidth = bandwidth;
    if (updateWaterfall) {
        double oldCenter = centerOffset;
        geomSetBandwidth(bandwidth);
        if (centerOffset != oldCenter) { dspVFO->setOffset(centerOffset); }
        publish();
    }
    dspVFO->setBandwidth(bandwidth);
}

void VFOManager::VFO::setSampleRate(double sampleRate, double bandwidth) {
    dspVFO->setOutSamplerate(sampleRate, bandwidth);
    double oldCenter = centerOffset;
    geomSetBandwidth(bandwidth);
    if (centerOffset != oldCenter) { dspVFO->setOffset(centerOffset); }
    publish();
}

void VFOManager::VFO::setReference(int ref) {
    if (reference == ref || ref < 0 || ref >= _REF_COUNT) { return; }
    reference = ref;
    double oldCenter = centerOffset;
    geomSetOffset(generalOffset);
    if (centerOffset != oldCenter) { dspVFO->setOffset(centerOffset); }
    publish();
}

void VFOManager::VFO::setSnapInterval(double interval) {
    snapInterval = interval;
    publish();
}

void VFOManager::VFO::setBandwidthLimits(double minBandwidth, double maxBandwidth, bool bandwidthLocked) {
    this->minBandwidth = minBandwidth;
    this->maxBandwidth = maxBandwidth;
    this->bandwidthLocked = bandwidthLocked;
    publish();
}

bool VFOManager::VFO::getBandwidthChanged(bool erase) {
    bool val = bandwidthChanged;
    if (erase) { bandwidthChanged = false; }
    return val;
}

double VFOManager::VFO::getBandwidth() {
    return wfBandwidth;
}

int VFOManager::VFO::getReference() {
    return reference;
}

void VFOManager::VFO::setColor(uint32_t color) {
    this->color = color;
}

std::string VFOManager::VFO::getName() {
    return name;
}

VFOManager::VFOManager() {
    registrySub = zeesdr::vfos().onChanged.subscribe([this](const std::string& name) { applyRegistryState(name); });
}

VFOManager::~VFOManager() {
    zeesdr::vfos().onChanged.unsubscribe(registrySub);
}

// Replaces updateFromWaterfall(): apply offset/bandwidth edits made through zeesdr::vfos() (the UI).
// A bandwidth edit only flags getBandwidthChanged(); the owning module applies it, as with the waterfall.
void VFOManager::applyRegistryState(const std::string& name) {
    auto it = vfos.find(name);
    if (it == vfos.end()) { return; }
    std::optional<zeesdr::VfoState> st = zeesdr::vfos().get(name);
    if (!st) { return; }
    VFO* vfo = it->second;
    double oldCenter = vfo->centerOffset;
    if (st->bandwidthHz != vfo->wfBandwidth) { vfo->geomSetBandwidth(st->bandwidthHz); }
    if (st->offsetHz != vfo->generalOffset) { vfo->geomSetOffset(st->offsetHz); }
    if (vfo->centerOffset != oldCenter) { vfo->dspVFO->setOffset(vfo->centerOffset); }
}

VFOManager::VFO* VFOManager::createVFO(std::string name, int reference, double offset, double bandwidth, double sampleRate, double minBandwidth, double maxBandwidth, bool bandwidthLocked, bool selectable) {
    if (vfos.find(name) != vfos.end() || name == "") {
        return NULL;
    }
    VFOManager::VFO* vfo = new VFO(name, reference, offset, bandwidth, sampleRate, minBandwidth, maxBandwidth, bandwidthLocked, selectable);
    vfos[name] = vfo;
    onVfoCreated.emit(vfo);
    return vfo;
}

void VFOManager::deleteVFO(VFOManager::VFO* vfo) {
    std::string name = "";
    for (auto const& [_name, _vfo] : vfos) {
        if (_vfo == vfo) {
            name = _name;
            break;
        }
    }
    if (name == "") {
        return;
    }
    onVfoDelete.emit(vfo);
    vfos.erase(name);
    delete vfo;
    onVfoDeleted.emit(name);
}

void VFOManager::setOffset(std::string name, double offset) {
    if (vfos.find(name) == vfos.end()) {
        return;
    }
    vfos[name]->setOffset(offset);
}

double VFOManager::getOffset(std::string name) {
    if (vfos.find(name) == vfos.end()) {
        return 0;
    }
    return vfos[name]->getOffset();
}

void VFOManager::setCenterOffset(std::string name, double offset) {
    if (vfos.find(name) == vfos.end()) {
        return;
    }
    vfos[name]->setCenterOffset(offset);
}

void VFOManager::setBandwidth(std::string name, double bandwidth, bool updateWaterfall) {
    if (vfos.find(name) == vfos.end()) {
        return;
    }
    vfos[name]->setBandwidth(bandwidth, updateWaterfall);
}

void VFOManager::setSampleRate(std::string name, double sampleRate, double bandwidth) {
    if (vfos.find(name) == vfos.end()) {
        return;
    }
    vfos[name]->setSampleRate(sampleRate, bandwidth);
}

void VFOManager::setReference(std::string name, int ref) {
    if (vfos.find(name) == vfos.end()) {
        return;
    }
    vfos[name]->setReference(ref);
}

void VFOManager::setBandwidthLimits(std::string name, double minBandwidth, double maxBandwidth, bool bandwidthLocked) {
    if (vfos.find(name) == vfos.end()) {
        return;
    }
    vfos[name]->setBandwidthLimits(minBandwidth, maxBandwidth, bandwidthLocked);
}

bool VFOManager::getBandwidthChanged(std::string name, bool erase) {
    if (vfos.find(name) == vfos.end()) {
        return false;
    }
    return vfos[name]->getBandwidthChanged(erase);
}

double VFOManager::getBandwidth(std::string name) {
    if (vfos.find(name) == vfos.end()) {
        return NAN;
    }
    return vfos[name]->getBandwidth();
}

int VFOManager::getReference(std::string name) {
    if (vfos.find(name) == vfos.end()) {
        return -1;
    }
    return vfos[name]->getReference();
}

void VFOManager::setColor(std::string name, uint32_t color) {
    if (vfos.find(name) == vfos.end()) {
        return;
    }
    return vfos[name]->setColor(color);
}

bool VFOManager::vfoExists(std::string name) {
    return (vfos.find(name) != vfos.end());
}
