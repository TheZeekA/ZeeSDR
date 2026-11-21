// SPDX-License-Identifier: GPL-3.0-or-later
#include <zeesdr/view/vfo_registry.h>

#include <algorithm>
#include <utility>

namespace zeesdr {

namespace {
bool sameState(const VfoState& a, const VfoState& b) {
    return a.name == b.name && a.offsetHz == b.offsetHz && a.bandwidthHz == b.bandwidthHz && a.minBw == b.minBw &&
           a.maxBw == b.maxBw && a.snapInterval == b.snapInterval && a.reference == b.reference &&
           a.bandwidthLocked == b.bandwidthLocked && a.selectable == b.selectable;
}
}  // namespace

void VfoRegistry::add(const VfoState& state) {
    if (state.name.empty()) return;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        auto it = std::find_if(vfos_.begin(), vfos_.end(), [&](const VfoState& v) { return v.name == state.name; });
        if (it == vfos_.end()) {
            vfos_.push_back(state);
            changed = true;
        }
        else if (!sameState(*it, state)) {
            *it = state;
            changed = true;
        }
        if (!selected_ && state.selectable) selected_ = state.name;
    }
    if (changed) onChanged.emit(state.name);
}

void VfoRegistry::remove(const std::string& name) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        auto it = std::find_if(vfos_.begin(), vfos_.end(), [&](const VfoState& v) { return v.name == name; });
        if (it == vfos_.end()) return;
        vfos_.erase(it);
        if (selected_ == name) {
            // The first remaining selectable VFO, or none: a decoder VFO is never the fallback (ruling I3)
            auto next = std::find_if(vfos_.begin(), vfos_.end(), [](const VfoState& v) { return v.selectable; });
            if (next == vfos_.end()) selected_.reset();
            else selected_ = next->name;
        }
    }
    onChanged.emit(name);
}

void VfoRegistry::setOffset(const std::string& name, double hz) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        auto it = std::find_if(vfos_.begin(), vfos_.end(), [&](const VfoState& v) { return v.name == name; });
        if (it == vfos_.end() || it->offsetHz == hz) return;
        it->offsetHz = hz;
    }
    onChanged.emit(name);
}

void VfoRegistry::setBandwidth(const std::string& name, double hz) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        auto it = std::find_if(vfos_.begin(), vfos_.end(), [&](const VfoState& v) { return v.name == name; });
        if (it == vfos_.end() || it->bandwidthLocked || hz < 0) return;
        if (it->maxBw > 0) hz = std::clamp(hz, std::min(it->minBw, it->maxBw), it->maxBw);
        if (it->bandwidthHz == hz) return;
        it->bandwidthHz = hz;
    }
    onChanged.emit(name);
}

std::vector<VfoState> VfoRegistry::list() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return vfos_;
}

std::optional<VfoState> VfoRegistry::get(const std::string& name) const {
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& v : vfos_)
        if (v.name == name) return v;
    return std::nullopt;
}

std::optional<std::string> VfoRegistry::selected() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return selected_;
}

void VfoRegistry::select(const std::string& name) {
    std::optional<std::string> previous;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        bool known = std::any_of(vfos_.begin(), vfos_.end(), [&](const VfoState& v) { return v.name == name; });
        if (!known || selected_ == name) return;
        previous = std::exchange(selected_, name);
    }
    if (previous) onChanged.emit(*previous);  // its "selected" flag went false (ABI v3)
    onChanged.emit(name);
}

void VfoRegistry::setCenterLocked(bool locked) {
    if (centerFrequencyLocked.exchange(locked) != locked) onCenterLockChanged.emit(locked);
}

VfoRegistry& vfos() {
    static VfoRegistry instance;
    return instance;
}

}  // namespace zeesdr
