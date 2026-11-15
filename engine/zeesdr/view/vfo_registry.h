// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <mutex>
#include <optional>
#include <string>
#include <vector>
#include <zeesdr/api.h>
#include <zeesdr/events/signal.h>

namespace zeesdr {

// VfoState::reference values. NOTE: these differ from SDR++'s ImGui::WaterfallVFO::REF_* (LOWER=0,
// CENTER=1, UPPER=2); VFOManager (engine/sdrpp/core/src/signal_path/vfo_manager.cpp) converts.
enum VfoReference : int { VFO_REF_CENTER = 0, VFO_REF_LOWER = 1, VFO_REF_UPPER = 2 };

struct VfoState {
    std::string name;
    double offsetHz = 0;     // offset of the reference point from the tuned centre frequency
    double bandwidthHz = 0;
    double minBw = 0, maxBw = 0;
    double snapInterval = 0;
    int reference = VFO_REF_CENTER;  // 0=center,1=lower,2=upper
    bool bandwidthLocked = false;
};

// Headless replacement for the VFO bookkeeping SDR++ kept in gui::waterfall.
// Thread-safe. onChanged is emitted after the internal lock is released (handlers may call back in).
//  - add(): inserts, or replaces the state of an existing VFO with the same name (keeps its list position).
//    Emits onChanged(name) if anything changed. The first VFO added while none is selected becomes selected.
//  - remove(): emits onChanged(name). If it was selected, the first remaining VFO (or none) becomes selected.
//  - setOffset()/setBandwidth(): the UI entry points. Unknown names are ignored. setBandwidth is ignored for a
//    bandwidthLocked VFO and clamped to [minBw, maxBw] when maxBw > 0. Emit onChanged(name) only on change.
//  - select(): unknown names are ignored (selection unchanged). Emits onChanged(name) when the selection changes.
class ZEESDR_API VfoRegistry {
public:
    void add(const VfoState& state);
    void remove(const std::string& name);
    void setOffset(const std::string& name, double hz);
    void setBandwidth(const std::string& name, double hz);
    std::vector<VfoState> list() const;
    std::optional<VfoState> get(const std::string& name) const;
    std::optional<std::string> selected() const;
    void select(const std::string& name);

    Signal<std::string> onChanged;  // VFO name

    // Replaces gui::waterfall centre/bandwidth used by modules. Written by the engine
    // (core::setInputSampleRate, tuning), read by modules/UI.
    double viewCenterHz = 0, viewBandwidthHz = 0;

private:
    mutable std::mutex mtx_;
    std::vector<VfoState> vfos_;  // insertion order
    std::optional<std::string> selected_;
};

ZEESDR_API VfoRegistry& vfos();  // process-wide instance (lives in zeesdr_core.dll)

}  // namespace zeesdr
