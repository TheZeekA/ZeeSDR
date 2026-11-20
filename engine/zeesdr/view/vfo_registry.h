// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <vector>
#include <zeesdr/api.h>
#include <zeesdr/events/signal.h>

namespace zeesdr {

// VfoState::reference values. Same numbering as SDR++'s ImGui::WaterfallVFO::REF_LOWER/REF_CENTER/REF_UPPER
// and VFOManager's int reference, so ported modules map REF_* 1:1 to VfoRef::*.
enum VfoRef : int { Lower = 0, Center = 1, Upper = 2 };

struct VfoState {
    std::string name;
    double offsetHz = 0;     // offset of the reference point from the tuned centre frequency
    double bandwidthHz = 0;
    double minBw = 0, maxBw = 0;
    double snapInterval = 0;
    int reference = VfoRef::Center;  // VfoRef: 0=lower, 1=center, 2=upper
    bool bandwidthLocked = false;
    // Phase 4a ruling I3: false for decoder VFOs. The selection fallbacks (first VFO added, the selected VFO removed,
    // selectedVfo restored at start) never pick a non-selectable VFO; only an explicit select() does.
    bool selectable = true;
};

// Headless replacement for the VFO bookkeeping SDR++ kept in gui::waterfall.
// Thread-safe. onChanged is emitted after the internal lock is released (handlers may call back in).
//  - add(): inserts, or replaces the state of an existing VFO with the same name (keeps its list position).
//    A VFO with selectable == false (a decoder's) is never selected by the fallbacks below (Phase 4a ruling I3).
//    Emits onChanged(name) if anything changed. The first selectable VFO added while none is selected becomes selected.
//  - remove(): emits onChanged(name). If it was selected, the first remaining selectable VFO (or none) becomes selected.
//  - setOffset()/setBandwidth(): the UI entry points. Unknown names are ignored. setBandwidth is ignored for a
//    bandwidthLocked VFO and clamped to [minBw, maxBw] when maxBw > 0. Emit onChanged(name) only on change.
//  - select(): unknown names are ignored (selection unchanged). When the selection changes, emits onChanged for the
//    previously selected VFO (if any), then onChanged(name), so both VFOs' "selected" flags are re-read (ABI v3).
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
    // (core::setInputSampleRate, sourceManager.onRetune), read by modules/UI and the FFT thread, hence atomic.
    // Plain assignment and implicit conversion to double still work; use .load() where a template needs a double.
    std::atomic<double> viewCenterHz{0}, viewBandwidthHz{0};

    // Replaces gui::waterfall.centerFrequencyLocked: set by a source whose centre frequency cannot be changed (the
    // file source: a recording is played at the frequency it was made at). The source calls setCenterLocked(true) on
    // select and setCenterLocked(false) on deselect; read the flag directly, but always WRITE it through
    // setCenterLocked so ZSE_EVT_FREQUENCY_CHANGED {"locked"} follows. While it is set, Engine::tune returns
    // ERR_CENTER_LOCKED (zse_tune: ZSE_ERR_REJECTED, nothing changes), Engine::tuneVfo only moves VFOs inside the band,
    // and Engine::init skips its start-up retune, so the view stays on the source's centre. The UI should also not
    // offer to retune the centre (e.g. by dragging the waterfall), as upstream.
    std::atomic<bool> centerFrequencyLocked{false};
    // Stores centerFrequencyLocked; emits onCenterLockChanged(locked) (after storing, no lock held) only on a change.
    void setCenterLocked(bool locked);
    Signal<bool> onCenterLockChanged;

    // Renderer zoom window (replaces gui::waterfall's view offset/bandwidth): centre offset from viewCenterHz and width
    // in Hz. viewSpanHz 0 = the full band (also the default). Written only by Engine::setView / Engine::tuneVfo (API
    // mutex held), which keep the window inside the band; read the effective window with Engine::view().
    std::atomic<double> viewOffsetHz{0}, viewSpanHz{0};

private:
    mutable std::mutex mtx_;
    std::vector<VfoState> vfos_;  // insertion order
    std::optional<std::string> selected_;
};

ZEESDR_API VfoRegistry& vfos();  // process-wide instance (lives in zeesdr_core.dll)

}  // namespace zeesdr
