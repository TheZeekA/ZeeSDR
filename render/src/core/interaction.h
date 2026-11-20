// SPDX-License-Identifier: GPL-3.0-or-later
// The interaction state machine (Task 12, P14, P15): pointer, manipulation and key input -> the local view, VFO drag
// previews, the splitter, the band hover card and the host requests. Pure C++ (no D3D, no Win32 calls); it lives on the
// rendering thread only, so it needs no lock. Coordinates are target (physical) pixels; times are seconds.
#pragma once
#include <cstdint>
#include <deque>
#include <limits>
#include <cmath>
#include <map>
#include <string>
#include <vector>

#include "core/host_data.h"
#include "core/layout.h"
#include "core/motion.h"
#include "core/passband.h"
#include "core/view.h"
#include "zeesdr_render.h"

namespace zsr {

struct Request {
    int kind;  // zsr_request_kind
    std::string vfo;
    double a = 0, b = 0;
};

// What Interaction needs of the frame being built. The pointers may be null (no VFOs / bookmarks / band strip).
// layout is computed with Interaction::split(). bookmarks/bands are given only while their feature is on.
struct InputContext {
    double centerHz = 0, bandSpanHz = 0;
    uint32_t bins = 0;
    Layout layout{};
    float dpiScale = 1.0f;
    const std::vector<VfoInfo>* vfos = nullptr;
    const std::vector<Bookmark>* bookmarks = nullptr;
    const std::vector<BandSegment>* bands = nullptr;
    PlacedRects placed{};      // what the text layer placed in the last frame
    double doubleClickSec = 0.5;
    double doubleClickPx = 4;  // SM_CXDOUBLECLK * scale: the click must stay within +-doubleClickPx/2
    float split = 0.3f;        // the host's split (zsr_set_display)
};

class Interaction {
public:
    // Events. Requests are appended to `out`; the renderer delivers them after the frame (P12).
    void pointer(const zsr_pointer_event&, const InputContext&, std::vector<Request>& out);
    // A pinch / two-finger pan delta since the previous call: zoom by `scale` around (cx, cy), then translate by dx.
    void manipulation(float scale, float dx, float cx, float cy, const InputContext&, std::vector<Request>& out);
    void key(int vk, bool down, uint32_t mods, const InputContext&, std::vector<Request>& out);

    // The host's view (zsr_set_view) at frame time nowSec (NaN = the last tick's time). Never echoes a VIEW request. A
    // host view equal to a VIEW request sent in the last second and not yet acknowledged is the engine echoing it back
    // late: it is ignored and acknowledges that request and every older one (FIFO), so a later genuine view with the
    // same value is applied.
    void setHostView(View v, bool animate, double nowSec = std::numeric_limits<double>::quiet_NaN());
    // The host's VFO list: displayed offsets spring to new values (tune transitions, P14). A drag preview wins over it;
    // after UP the preview is held until the list shows the last value sent (+-1 Hz) or 1 s of tick time has passed.
    void setHostVfos(const std::vector<VfoInfo>&);
    // Animations, inertia and the coalesced drag requests. At most one VIEW request per tick, and always one with the
    // final view when local motion settles. Returns view().
    View tick(double nowSec, const InputContext&, std::vector<Request>& out);

    // The displayed view, clamped to the context's band ({0, band} until a view exists; {0, 0} without a band).
    View view() const;
    // True while something moves on its own (animation, inertia, VFO spring): the renderer keeps drawing.
    bool animating() const;
    // The displayed offset of a VFO: the drag preview, else its spring; NaN for an unknown name.
    double displayedVfoOffset(const std::string& name) const;
    // `host` with the displayed offsets and bandwidths (drag previews, tune transitions) applied.
    std::vector<VfoInfo> displayedVfos(const std::vector<VfoInfo>& host) const;
    // True when displayedVfos() can differ from the host list.
    bool overridesVfos() const;
    // The split to lay out with: the splitter drag's value while dragging (and after UP until the host's split changes,
    // at most 1 s of tick time), else the host's.
    float split() const;
    // ABI v3 (zsr_set_wheel_mode): ZSR_WHEEL_TUNE (the plain wheel tunes, Ctrl+wheel zooms) or ZSR_WHEEL_ZOOM (swapped)
    void setWheelMode(int mode) { wheelMode_ = mode; }
    // Owner bug (beta.5, "the wheel doesn't move in real time"): with a wheel step (Hz, zsr_set_wheel_step) the selected
    // VFO is drawn at (round(current / step) + notches) * step at once (a held preview, as after a drag) when that stays
    // inside the view; TUNE_STEP is sent as always. 0 = no preview.
    void setWheelStep(double hz) { wheelStepHz_ = std::isfinite(hz) && hz > 0 ? hz : 0; }
    void setHostSplit(float hostSplit);

    struct Hover {
        // 0 none, 1 a band of the band strip (its hover card is shown), 2 a bookmark chip (ABI v3: its card shows after
        // the pointer rested on the chip for kChipHoverSec of tick time)
        int region = 0;
        float x = 0, y = 0;  // where the card is anchored (the cursor's last position over the band)
        int bandIndex = -1;  // into InputContext::bands
        // The hovered band as it was when hovered (final review item 12): the host may replace the list meanwhile, so the
        // index alone can point at another band.
        double bandStartHz = 0, bandEndHz = 0;
        std::string bandName;
        // Region 2: the chip (index into InputContext::bookmarks and placed.bookmarkChips), its rect, and the bookmark as
        // it was when hovered
        int chipIndex = -1;
        Rect chipRect{};
        double chipHz = 0;
        std::string chipName;
        bool overTuneButton = false;
    };
    Hover hover() const { return hover_; }
    static constexpr double kChipHoverSec = 0.4;

private:
    enum class Press { None, Pan, VfoBody, VfoEdge, Splitter, Button, Chip, VfoChip, Inert };
    struct PressState {
        Press kind = Press::None;
        uint32_t pointerId = 0;
        float downX = 0, downY = 0;
        bool dragging = false;
        View startView{0, 0};
        std::string vfo;
        VfoGeom startGeom{};
        Edge edge = Edge::High;
        double hzPerPx = 0;
        int chip = -1;
        // Captured at DOWN (final review item 12): UP acts on these, not on an index into a list the host may have replaced.
        double chipHz = 0;
        double bandStartHz = 0, bandEndHz = 0;
        bool buttonIsChip = false;  // Button: the card is a bookmark chip's (tune to chipHz), not a band's
        bool vfoSelected = true;    // VfoBody / VfoChip: the VFO was the selected one at DOWN (ABI v3 SELECT_VFO)
        Rect vfoChipRect{};         // VfoChip: the chip pressed
    };
    struct VfoAnim {
        Spring spring;
        double hostOffset = 0;  // the host's last value (a released preview springs back to it)
    };
    struct SentView {
        View v;
        double t;
    };

    void syncContext(const InputContext&);
    View currentView() const;  // clamped to the last context's band
    void ensureView();         // the animator holds a view (full band until one exists)
    double widthPx() const { return layout_.freqAxis.w; }
    void zoomBy(double factor, double anchorPx);
    void panBySteps(double steps);  // +1 = 10 % of the span towards higher frequencies, animated
    void localMotion() { localMotion_ = true; }
    void updateHover(float x, float y, const InputContext&);
    void updateCursor(const InputContext&, std::vector<Request>& out);
    int desiredCursor(const InputContext&) const;
    // The VFO under (x, y) in the spectrum or the waterfall (displayed geometry); -1 for none.
    int hitVfo(float x, float y, const InputContext&, VfoHit& hit) const;
    const VfoInfo* selectedVfo(const InputContext&) const;
    // TUNE for the selected VFO (or "" without one); nothing when its name is truncated (R27).
    void tune(double absHz, const InputContext&, std::vector<Request>& out);
    // ABI v3: TUNE_STEP for whole notches of the wheel (fractions accumulate)
    void tuneSteps(double notches, const InputContext&, std::vector<Request>& out);
    // A double-click: TUNE with b = 1 (exact) on the snap grid when that is within 4 DIP, else on a grid finer than a pixel
    void tuneClicked(double absHz, double hzPerPx, const InputContext&, std::vector<Request>& out);
    void pressDown(float x, float y, double t, uint32_t pointerId, const InputContext&, std::vector<Request>& out);
    void dragTo(float x, float y);  // applies a drag (past the threshold) at the pointer position
    void endPress(bool cancelled, float x, float y, double t, const InputContext&, std::vector<Request>& out);
    // VFO_OFFSET / VFO_BANDWIDTH for the preview when it differs from the last value sent.
    void emitVfoPreview(Press kind, std::vector<Request>& out);
    void releasePreview();  // the host's VFO is shown again

    // Context of the last call.
    Layout layout_{};
    double band_ = 0, minSpan_ = 0;
    float dpiScale_ = 1.0f;
    float hostSplit_ = 0.3f;

    ViewAnimator anim_;
    bool haveView_ = false;
    Inertia inertia_;
    bool localMotion_ = false;
    View hostKnown_{0, 0};  // the last view the host was told about or told us
    bool haveHostKnown_ = false;
    std::deque<SentView> sent_;  // unacknowledged VIEW requests of the last second (echo filter)
    double now_ = 0;             // the last tick's time
    bool haveTick_ = false;

    PressState press_;
    // Double-click: the last click's down position and time (event clock), valid while lastClickValid_.
    bool lastClickValid_ = false;
    float lastClickX_ = 0, lastClickY_ = 0;
    double lastClickT_ = 0;

    std::map<std::string, VfoAnim> vfoAnims_;
    // Drag preview (and after UP until the host's next VFO list): offset and bandwidth of one VFO.
    bool previewOn_ = false;
    bool previewEdge_ = false;  // the preview is an edge drag (VFO_BANDWIDTH)
    bool previewHeld_ = false;  // after UP: waiting for the host to show the last value sent
    double heldSince_ = 0;      // tick time of the UP
    std::string previewVfo_;
    double previewOffset_ = 0, previewBw_ = 0;
    // Coalesced drag requests: the last value sent, so a tick sends only a change.
    bool vfoSentValid_ = false;
    double vfoSentA_ = 0, vfoSentB_ = 0;

    bool splitOverride_ = false;
    float splitValue_ = 0.3f, splitHostAtUp_ = 0.3f;
    double splitSince_ = 0;  // tick time of the splitter UP

    Hover hover_;
    // ABI v3 chip card: the chip under the pointer and since when (tick time), until its card shows
    int chipPending_ = -1;
    int wheelMode_ = ZSR_WHEEL_TUNE;  // ABI v3
    double wheelAcc_ = 0;             // fractions of a notch not sent yet (TUNE_STEP)
    double wheelStepHz_ = 0;          // zsr_set_wheel_step (0: TUNE_STEP)
    double chipPendingSince_ = 0;
    bool cursorIn_ = false;
    float cursorX_ = 0, cursorY_ = 0;
    int lastCursor_ = -1;  // the last CURSOR sent; -1 = none (re-sent after LEAVE)
};

}  // namespace zsr
