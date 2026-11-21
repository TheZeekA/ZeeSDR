// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/interaction.h"

#include <algorithm>
#include <cmath>

namespace zsr {

namespace {

constexpr double kDragDip = 4.0;        // P14: a drag must move 4 DIP
constexpr double kPanFraction = 0.1;    // keys, Shift+wheel and HWHEEL: 10 % of the span per step
constexpr double kKeyZoomIn = 0.8, kKeyZoomOut = 1.25;
constexpr double kEchoWindowSec = 1.0;  // a host view equal to a VIEW sent this recently is an echo
constexpr size_t kMaxSentViews = 4096;  // safety bound only: the deque is sized by the 1 s window
constexpr double kHoldSec = 1.0;         // a drag preview / splitter override waits this long for the host
constexpr double kClickSnapPx = 4.0;     // DIP: a double-click this close to the snap grid lands on it (beta.6)
constexpr double kMaxTickDt = 0.1;      // a long gap between frames (idle) does not jump animations
constexpr double kVfoSpringTolHz = 0.05;
constexpr float kMinSplit = 0.1f, kMaxSplit = 0.8f;  // the range zsr_set_display accepts

// Windows virtual keys (no <windows.h> in core).
constexpr int kVkLeft = 0x25, kVkRight = 0x27, kVkAdd = 0x6B, kVkSubtract = 0x6D, kVkOemPlus = 0xBB,
              kVkOemMinus = 0xBD;

bool finiteF(float v) { return std::isfinite(v); }
bool sameView(const View& a, const View& b) { return a.offsetHz == b.offsetHz && a.spanHz == b.spanHz; }
bool nearView(const View& a, const View& b) {
    const double tol = 1e-6 * std::max(std::abs(b.spanHz), 1.0) + 1e-3;
    return std::abs(a.offsetHz - b.offsetHz) <= tol && std::abs(a.spanHz - b.spanHz) <= tol;
}
bool nonEmpty(const Rect& r) { return r.w > 0 && r.h > 0; }

}  // namespace

// ---- Context and view ------------------------------------------------------------------------------------------

void Interaction::syncContext(const InputContext& c) {
    layout_ = c.layout;
    dpiScale_ = c.dpiScale > 0 && std::isfinite(c.dpiScale) ? c.dpiScale : 1.0f;
    const double band = std::isfinite(c.bandSpanHz) && c.bandSpanHz > 0 ? c.bandSpanHz : 0.0;
    band_ = band;
    minSpan_ = band > 0 ? minSpanHz(band, c.bins) : 0.0;
    anim_.setBounds(band_, minSpan_);
    setHostSplit(c.split);
}

View Interaction::currentView() const {
    if (!(band_ > 0)) return haveView_ ? anim_.current() : View{0, 0};
    if (!haveView_) return View{0, band_};
    return clampView(anim_.current(), band_, minSpan_);
}

View Interaction::view() const { return currentView(); }

void Interaction::ensureView() {
    if (haveView_ || !(band_ > 0)) return;
    anim_.reset({0, band_});
    haveView_ = true;
}

void Interaction::zoomBy(double factor, double anchorPx) {
    const double w = widthPx();
    if (!(band_ > 0) || !(w > 0) || !std::isfinite(factor) || !(factor > 0) || !std::isfinite(anchorPx)) return;
    ensureView();
    // Compounds on the target span (a rapid wheel keeps zooming), anchored at the cursor of the current view (R33).
    const double span = clampView({0, anim_.target().spanHz * factor}, band_, minSpan_).spanHz;
    anim_.setTarget({std::numeric_limits<double>::quiet_NaN(), span}, std::clamp(anchorPx / w, 0.0, 1.0));
    localMotion();
}

void Interaction::panBySteps(double steps) {
    if (!(band_ > 0) || !std::isfinite(steps) || steps == 0) return;
    ensureView();
    const View t = anim_.target();
    anim_.setTarget(clampView({t.offsetHz + steps * kPanFraction * t.spanHz, t.spanHz}, band_, minSpan_));
    localMotion();
}

void Interaction::setHostView(View v, bool animate, double nowSec) {
    if (!std::isfinite(v.offsetHz) || !std::isfinite(v.spanHz) || !(v.spanHz > 0)) return;
    // The engine echoing one of our VIEW requests back (late): applying it would pull the motion back. Echoes come in
    // order, so a match acknowledges that request and every older one (FIFO); a later genuine host view with the same
    // value is then applied. Entries older than the window are dropped first.
    const double t = std::isfinite(nowSec) ? nowSec : now_;
    while (!sent_.empty() && t - sent_.front().t > kEchoWindowSec) sent_.pop_front();
    for (size_t i = 0; i < sent_.size(); ++i) {
        if (nearView(v, sent_[i].v)) {
            sent_.erase(sent_.begin(), sent_.begin() + static_cast<std::ptrdiff_t>(i) + 1);
            return;
        }
    }
    const View shown = band_ > 0 ? clampView(v, band_, minSpan_) : v;
    if (press_.kind == Press::Pan) press_ = PressState{};  // the host takes over from a pan drag
    inertia_.stop();
    localMotion_ = false;
    if (animate && haveView_) {
        anim_.setTarget(v);
    } else {
        anim_.reset(v);
    }
    haveView_ = true;
    hostKnown_ = shown;
    haveHostKnown_ = true;
}

void Interaction::setHostSplit(float hostSplit) {
    if (!std::isfinite(hostSplit)) return;
    if (splitOverride_ && press_.kind != Press::Splitter && hostSplit != splitHostAtUp_) splitOverride_ = false;
    hostSplit_ = hostSplit;
}

float Interaction::split() const { return splitOverride_ ? splitValue_ : hostSplit_; }

// ---- VFOs ------------------------------------------------------------------------------------------------------

void Interaction::setHostVfos(const std::vector<VfoInfo>& vfos) {
    std::map<std::string, VfoAnim> next;
    for (const VfoInfo& v : vfos) {
        if (!std::isfinite(v.geom.offsetHz)) continue;
        auto it = vfoAnims_.find(v.name);
        VfoAnim a;
        if (it != vfoAnims_.end()) {
            a = it->second;
            a.spring.setTarget(v.geom.offsetHz);
        } else {
            a.spring.reset(v.geom.offsetHz);
        }
        a.spring.setTolerance(kVfoSpringTolHz);
        a.hostOffset = v.geom.offsetHz;
        next[v.name] = a;
    }
    vfoAnims_.swap(next);
    // A held preview (after UP) lasts until the host shows the VFO at the last value sent (+-1 Hz), so an intermediate
    // echo of a coalesced request doesn't snap it back; tick() releases it after kHoldSec. A live drag's preview wins.
    if (previewHeld_) {
        auto it = std::find_if(vfos.begin(), vfos.end(), [&](const VfoInfo& v) { return v.name == previewVfo_; });
        bool done = it == vfos.end() || !vfoSentValid_;
        if (!done) {
            const VfoGeom& g = it->geom;
            done = previewEdge_ ? std::abs(g.bandwidthHz - vfoSentA_) <= 1.0 && std::abs(g.offsetHz - vfoSentB_) <= 1.0
                                : std::abs(g.offsetHz - vfoSentA_) <= 1.0;
        }
        if (done) releasePreview();
    }
}

void Interaction::releasePreview() {
    if (previewOn_) {
        auto it = vfoAnims_.find(previewVfo_);
        if (it != vfoAnims_.end()) {
            // From where the preview shows it (wherever the hidden spring was heading meanwhile), back to the host.
            it->second.spring.reset(previewOffset_);
            it->second.spring.setTarget(it->second.hostOffset);
        }
    }
    previewOn_ = false;
    previewHeld_ = false;
}

double Interaction::displayedVfoOffset(const std::string& name) const {
    if (previewOn_ && name == previewVfo_) return previewOffset_;
    auto it = vfoAnims_.find(name);
    if (it == vfoAnims_.end()) return std::numeric_limits<double>::quiet_NaN();
    return it->second.spring.value();
}

bool Interaction::overridesVfos() const {
    if (previewOn_) return true;
    for (const auto& [name, a] : vfoAnims_)
        if (!a.spring.settled()) return true;
    return false;
}

std::vector<VfoInfo> Interaction::displayedVfos(const std::vector<VfoInfo>& host) const {
    std::vector<VfoInfo> out = host;
    for (VfoInfo& v : out) {
        if (previewOn_ && v.name == previewVfo_) {
            v.geom.offsetHz = previewOffset_;
            v.geom.bandwidthHz = previewBw_;
            continue;
        }
        auto it = vfoAnims_.find(v.name);
        if (it != vfoAnims_.end()) v.geom.offsetHz = it->second.spring.value();
    }
    return out;
}

const VfoInfo* Interaction::selectedVfo(const InputContext& c) const {
    if (!c.vfos) return nullptr;
    for (const VfoInfo& v : *c.vfos)
        if (v.selected) return &v;
    return nullptr;
}

int Interaction::hitVfo(float x, float y, const InputContext& c, VfoHit& hit) const {
    hit = VfoHit::None;
    if (!c.vfos || !(layout_.spectrum.contains(x, y) || layout_.waterfall.contains(x, y))) return -1;
    const View v = currentView();
    const double w = widthPx();
    if (!(v.spanHz > 0) || !(w > 0)) return -1;
    const std::vector<VfoInfo> shown = displayedVfos(*c.vfos);
    // The selected VFO first (it is drawn on top), then list order; an edge beats a body.
    int best = -1;
    VfoHit bestHit = VfoHit::None;
    auto isEdge = [](VfoHit h) { return h == VfoHit::LowEdge || h == VfoHit::HighEdge; };
    auto consider = [&](size_t i) {
        const VfoHit h = hitTestVfo(shown[i].geom, x - layout_.freqAxis.x, v, w, dpiScale_);
        if (h == VfoHit::None) return;
        if (best < 0 || (isEdge(h) && !isEdge(bestHit))) {
            best = static_cast<int>(i);
            bestHit = h;
        }
    };
    for (size_t i = 0; i < shown.size(); ++i)
        if (shown[i].selected) consider(i);
    for (size_t i = 0; i < shown.size(); ++i)
        if (!shown[i].selected) consider(i);
    hit = bestHit;
    return best;
}

void Interaction::tune(double absHz, const InputContext& c, std::vector<Request>& out) {
    if (!std::isfinite(absHz)) return;
    const VfoInfo* sel = selectedVfo(c);
    if (sel && sel->nameTruncated) return;  // R27: never a request for a truncated name
    out.push_back({ZSR_REQ_TUNE, sel ? sel->name : std::string(), absHz, 0});
}

// Owner bug (beta.5: "when you double click on a frequency it misses it altogether and is a bit off to one side"): the
// engine rounded the clicked frequency to the VFO's snap interval (50 kHz for AM after the VOR preset, 100 kHz for
// WFM), up to half an interval away from the click. A double-click now lands where it was made: on the snap grid when
// that point is within kClickSnapPx of the click (a station on its channel), else on the finest 1-2-5 step that is no
// coarser than one pixel. It goes out as TUNE with b = 1: "exact", the host tunes without snapping.
static double clickGridHz(double hzPerPx) {
    if (!(hzPerPx > 1)) return 1;
    const double p = std::pow(10.0, std::floor(std::log10(hzPerPx)));
    for (double m : {5.0, 2.0, 1.0})
        if (m * p <= hzPerPx) return m * p;
    return p;
}

void Interaction::tuneClicked(double absHz, double hzPerPx, const InputContext& c, std::vector<Request>& out) {
    if (!std::isfinite(absHz) || !(hzPerPx > 0)) return;
    const VfoInfo* sel = selectedVfo(c);
    if (sel && sel->nameTruncated) return;  // R27
    double target = std::round(absHz / clickGridHz(hzPerPx)) * clickGridHz(hzPerPx);
    if (sel && sel->snapInterval > 0) {
        const double snapped = std::round(absHz / sel->snapInterval) * sel->snapInterval;
        if (std::abs(snapped - absHz) <= kClickSnapPx * dpiScale_ * hzPerPx) target = snapped;
    }
    out.push_back({ZSR_REQ_TUNE, sel ? sel->name : std::string(), target, 1.0});
}

// ABI v3: whole notches go out as TUNE_STEP; fractions (precision touchpads) add up, and a change of direction drops
// the leftover so a reversal answers at once.
void Interaction::tuneSteps(double notches, const InputContext& c, std::vector<Request>& out) {
    if (!std::isfinite(notches) || notches == 0) return;
    if ((notches > 0) != (wheelAcc_ > 0) && wheelAcc_ != 0) wheelAcc_ = 0;
    wheelAcc_ += notches;
    const double whole = std::trunc(wheelAcc_);
    if (whole == 0) return;
    wheelAcc_ -= whole;
    const VfoInfo* sel = selectedVfo(c);
    if (sel && sel->nameTruncated) return;  // R27: never a request for a truncated name
    if (wheelStepHz_ > 0 && sel && std::isfinite(c.centerHz) && press_.kind == Press::None) {
        // Owner bug (beta.5): no wait for the engine's round trip. TUNE_STEP goes out as before (the host steps on its own
        // grid and keeps one tune in flight), and the VFO is shown at once on the same grid while that stays inside the view (no centre retune or view move is expected then: the
        // engine's normal tuning only moves the VFO). Quick notches build on the preview, not on the late host value.
        const double shown = displayedVfoOffset(sel->name);
        const double current = c.centerHz + (std::isfinite(shown) ? shown : sel->geom.offsetHz);
        const double target = (std::round(current / wheelStepHz_) + whole) * wheelStepHz_;
        out.push_back({ZSR_REQ_TUNE_STEP, sel->name, whole, 0});
        const double off = target - c.centerHz, half = sel->geom.bandwidthHz / 2;
        const View v = currentView();
        if (off - half >= v.offsetHz - v.spanHz / 2 && off + half <= v.offsetHz + v.spanHz / 2) {
            previewOn_ = true;
            previewHeld_ = true;
            heldSince_ = now_;
            previewVfo_ = sel->name;
            previewEdge_ = false;
            previewOffset_ = off;
            previewBw_ = sel->geom.bandwidthHz;
            vfoSentValid_ = true;
            vfoSentA_ = off;
            vfoSentB_ = 0;
            if (auto it = vfoAnims_.find(sel->name); it != vfoAnims_.end()) it->second.spring.reset(off);
        }
        else releasePreview();  // the engine moves the band or the view: show what it reports
        return;
    }
    out.push_back({ZSR_REQ_TUNE_STEP, sel ? sel->name : std::string(), whole, 0});
}

void Interaction::emitVfoPreview(Press kind, std::vector<Request>& out) {
    if (!previewOn_) return;
    const bool edge = kind == Press::VfoEdge;
    const double a = edge ? previewBw_ : previewOffset_;
    const double b = edge ? previewOffset_ : 0.0;
    if (vfoSentValid_ && vfoSentA_ == a && vfoSentB_ == b) return;
    out.push_back({edge ? ZSR_REQ_VFO_BANDWIDTH : ZSR_REQ_VFO_OFFSET, previewVfo_, a, b});
    vfoSentValid_ = true;
    vfoSentA_ = a;
    vfoSentB_ = b;
}

// ---- Hover and cursor ------------------------------------------------------------------------------------------

void Interaction::updateHover(float x, float y, const InputContext& c) {
    const Rect& strip = layout_.bandStrip;
    const View v = currentView();
    const double w = widthPx();
    int band = -1;
    if (c.bands && nonEmpty(strip) && strip.contains(x, y) && v.spanHz > 0 && w > 0) {
        const double low = c.centerHz + v.offsetHz - v.spanHz / 2;
        // As the band labels are placed: clipped to the view, the last (topmost) segment wins.
        for (size_t i = 0; i < c.bands->size(); ++i) {
            const BandSegment& s = (*c.bands)[i];
            if (s.endHz <= low || s.startHz >= low + v.spanHz) continue;
            const double x0 = std::max(strip.x + (s.startHz - low) / v.spanHz * w, static_cast<double>(strip.x));
            const double x1 = std::min(strip.x + (s.endHz - low) / v.spanHz * w, static_cast<double>(strip.right()));
            if (x >= x0 && x < x1) band = static_cast<int>(i);
        }
    }
    if (band >= 0) {
        const BandSegment& s = (*c.bands)[static_cast<size_t>(band)];
        hover_.region = 1;
        hover_.bandIndex = band;
        hover_.bandStartHz = s.startHz;
        hover_.bandEndHz = s.endHz;
        hover_.bandName = s.name;
        hover_.x = x;
        hover_.y = y;
    } else if (hover_.region == 1) {
        // Keep the card while the cursor travels from the strip to it (P15): inside the corridor spanning the anchor
        // point in the strip and the card (which includes the card).
        const Rect& card = c.placed.hoverCard;
        bool keep = false;
        if (nonEmpty(card)) {
            const float x0 = std::min(hover_.x, card.x), x1 = std::max(hover_.x, card.right());
            const float y0 = std::min(strip.y, card.y), y1 = std::max(strip.bottom(), card.bottom());
            keep = x >= x0 && x <= x1 && y >= y0 && y <= y1;
        }
        if (!keep) hover_ = Hover{};
    } else if (hover_.region == 2) {
        // ABI v3 chip card: kept over the chip, and on the way from the chip to the card (the corridor spanning both)
        const Rect& card = c.placed.hoverCard;
        const Rect& chip = hover_.chipRect;
        bool keep = chip.contains(x, y);
        if (!keep && nonEmpty(card)) {
            const float x0 = std::min(chip.x, card.x), x1 = std::max(chip.right(), card.right());
            const float y0 = std::min(chip.y, card.y), y1 = std::max(chip.bottom(), card.bottom());
            keep = x >= x0 && x <= x1 && y >= y0 && y <= y1;
        }
        if (!keep) hover_ = Hover{};
    }
    // ABI v3: a bookmark chip under the pointer starts the hover timer (tick() shows its card after kChipHoverSec)
    if (hover_.region == 0) {
        int chip = -1;
        for (size_t i = 0; i < c.placed.bookmarkChips.size(); ++i)
            if (nonEmpty(c.placed.bookmarkChips[i]) && c.placed.bookmarkChips[i].contains(x, y)) chip = static_cast<int>(i);
        if (chip != chipPending_) {
            chipPending_ = chip;
            chipPendingSince_ = std::numeric_limits<double>::quiet_NaN();  // set by the next tick (tick clock)
        }
    } else {
        chipPending_ = -1;
    }
    hover_.overTuneButton = (hover_.region == 1 || hover_.region == 2) && nonEmpty(c.placed.tuneButton) &&
                            c.placed.tuneButton.contains(x, y);
}

int Interaction::desiredCursor(const InputContext& c) const {
    if (press_.dragging) {
        switch (press_.kind) {
            case Press::Pan:
            case Press::VfoBody: return ZSR_CURSOR_GRAB;
            case Press::VfoEdge: return ZSR_CURSOR_SIZE_WE;
            case Press::Splitter: return ZSR_CURSOR_SIZE_NS;
            default: break;
        }
    }
    const float x = cursorX_, y = cursorY_;
    if (hover_.overTuneButton) return ZSR_CURSOR_HAND;
    for (const Rect& r : c.placed.bookmarkChips)
        if (nonEmpty(r) && r.contains(x, y)) return ZSR_CURSOR_HAND;
    for (const Rect& r : c.placed.vfoChips)  // ABI v3: another VFO's chip selects it
        if (nonEmpty(r) && r.contains(x, y)) return ZSR_CURSOR_HAND;
    if (nonEmpty(c.placed.vfoChip) && c.placed.vfoChip.contains(x, y)) return ZSR_CURSOR_HAND;
    if (nonEmpty(layout_.splitterHit) && layout_.splitterHit.contains(x, y)) return ZSR_CURSOR_SIZE_NS;
    VfoHit hit = VfoHit::None;
    if (hitVfo(x, y, c, hit) >= 0 && (hit == VfoHit::LowEdge || hit == VfoHit::HighEdge)) return ZSR_CURSOR_SIZE_WE;
    return ZSR_CURSOR_CROSS;
}

void Interaction::updateCursor(const InputContext& c, std::vector<Request>& out) {
    if (!cursorIn_ && !press_.dragging) return;
    const int want = desiredCursor(c);
    if (want == lastCursor_) return;
    lastCursor_ = want;
    out.push_back({ZSR_REQ_CURSOR, std::string(), static_cast<double>(want), 0});
}

// ---- Events ----------------------------------------------------------------------------------------------------

void Interaction::dragTo(float x, float y) {
    const double dx = x - press_.downX;
    const double w = widthPx();
    switch (press_.kind) {
        case Press::Pan:
            if (band_ > 0 && w > 0) {
                anim_.reset(panByPx(press_.startView, dx, w, band_, minSpan_));
                localMotion();
            }
            break;
        case Press::VfoBody:
            previewOn_ = true;
            previewVfo_ = press_.vfo;
            previewOffset_ = press_.startGeom.offsetHz + dx * press_.hzPerPx;
            if (band_ > 0) {
                // As the engine clamps zse_vfo_set_offset (tuning::clampOffsetIntoBand): the whole passband stays in
                // the band, so the host's echo equals the value sent.
                VfoGeom g = press_.startGeom;
                g.offsetHz = previewOffset_;
                const double cOff = centerOffsetOf(g);
                const double bw = std::max(g.bandwidthHz, 0.0);
                const double limit = bw >= band_ ? 0.0 : (band_ - bw) / 2;
                previewOffset_ += std::clamp(cOff, -limit, limit) - cOff;
            }
            previewEdge_ = false;
            previewBw_ = press_.startGeom.bandwidthHz;
            break;
        case Press::VfoEdge: {
            // The edge moves with the pointer from where it was grabbed (no jump to the pointer).
            const Passband pb = passbandOf(press_.startGeom);
            const double edgeHz = (press_.edge == Edge::High ? pb.highHz : pb.lowHz) + dx * press_.hzPerPx;
            const EdgeDrag d = dragEdge(press_.startGeom, press_.edge, edgeHz);
            previewOn_ = true;
            previewEdge_ = true;
            previewVfo_ = press_.vfo;
            previewOffset_ = d.offsetHz;
            previewBw_ = d.bandwidthHz;
            break;
        }
        case Press::Splitter: {
            const float h = std::max(layout_.waterfall.bottom(), layout_.bandStrip.bottom());
            if (h > 0) {
                splitOverride_ = true;
                splitValue_ = std::clamp(y / h, kMinSplit, kMaxSplit);
            }
            break;
        }
        default: break;
    }
}

void Interaction::pressDown(float x, float y, double t, uint32_t pointerId, const InputContext& c,
                            std::vector<Request>& out) {
    inertia_.stop();
    const double w = widthPx();
    PressState p;
    p.pointerId = pointerId;
    p.downX = x;
    p.downY = y;
    p.startView = currentView();
    bool clickable = false;   // a click here may be half of a double-click
    bool truncated = false;   // the press is on a VFO whose name is truncated (R27)
    auto chipAt = [&]() {
        for (size_t i = 0; i < c.placed.bookmarkChips.size(); ++i) {
            const Rect& r = c.placed.bookmarkChips[i];
            if (nonEmpty(r) && r.contains(x, y)) return static_cast<int>(i);
        }
        return -1;
    };
    // Priority: the hover card's button, the card, bookmark chips, the VFO chip, the splitter, VFOs, empty space.
    // ABI v3: another VFO's chip (index-aligned with the VFO list); -1 for none, or for the selected / a truncated VFO
    auto otherVfoChipAt = [&]() {
        if (!c.vfos) return -1;
        for (size_t i = 0; i < c.placed.vfoChips.size() && i < c.vfos->size(); ++i) {
            const Rect& r = c.placed.vfoChips[i];
            if (nonEmpty(r) && r.contains(x, y)) {
                const VfoInfo& info = (*c.vfos)[i];
                return info.selected || info.nameTruncated ? -1 : static_cast<int>(i);
            }
        }
        return -1;
    };
    if (hover_.overTuneButton) {
        p.kind = Press::Button;
        p.buttonIsChip = hover_.region == 2;
        p.chipHz = hover_.chipHz;            // the chip whose card is shown (ABI v3) ...
        p.bandStartHz = hover_.bandStartHz;  // ... or the band whose card is shown
        p.bandEndHz = hover_.bandEndHz;
    } else if ((hover_.region == 1 || hover_.region == 2) && nonEmpty(c.placed.hoverCard) &&
               c.placed.hoverCard.contains(x, y)) {
        p.kind = Press::Inert;
    } else if (const int chip = chipAt(); chip >= 0) {
        p.kind = Press::Chip;
        p.chip = chip;
        if (c.bookmarks && static_cast<size_t>(chip) < c.bookmarks->size())
            p.chipHz = (*c.bookmarks)[static_cast<size_t>(chip)].hz;
        else
            p.kind = Press::Inert;  // a placed chip without a bookmark (stale rects): nothing to tune to
    } else if (const int vc = otherVfoChipAt(); vc >= 0) {
        p.kind = Press::VfoChip;
        p.vfo = (*c.vfos)[static_cast<size_t>(vc)].name;
        p.vfoSelected = false;
        p.vfoChipRect = c.placed.vfoChips[static_cast<size_t>(vc)];
    } else if (nonEmpty(c.placed.vfoChip) && c.placed.vfoChip.contains(x, y)) {
        p.kind = Press::Inert;
    } else if (nonEmpty(layout_.splitterHit) && layout_.splitterHit.contains(x, y)) {
        p.kind = Press::Splitter;
    } else if (layout_.spectrum.contains(x, y) || layout_.waterfall.contains(x, y)) {
        VfoHit hit = VfoHit::None;
        const int vi = hitVfo(x, y, c, hit);
        if (vi >= 0) {
            const VfoInfo& info = (*c.vfos)[static_cast<size_t>(vi)];
            p.vfo = info.name;
            p.vfoSelected = info.selected;
            p.startGeom = displayedVfos(*c.vfos)[static_cast<size_t>(vi)].geom;
            p.hzPerPx = w > 0 ? p.startView.spanHz / w : 0.0;
            if (info.nameTruncated) {
                p.kind = Press::Inert;  // drawn and hit-tested, but no drag and no request
                truncated = true;
                clickable = hit == VfoHit::Body;
            } else if (hit == VfoHit::Body) {
                p.kind = Press::VfoBody;
                clickable = true;
            } else {
                p.kind = Press::VfoEdge;
                p.edge = hit == VfoHit::LowEdge ? Edge::Low : Edge::High;
            }
        } else {
            p.kind = Press::Pan;
            clickable = true;
            inertia_.addSample(t, x);
        }
    } else {
        p.kind = Press::Inert;
    }
    if (clickable) {
        const double half = std::max(c.doubleClickPx, 0.0) / 2.0;
        if (lastClickValid_ && t - lastClickT_ >= 0 && t - lastClickT_ <= c.doubleClickSec &&
            std::abs(x - lastClickX_) <= half && std::abs(y - lastClickY_) <= half) {
            lastClickValid_ = false;
            if (!truncated && p.startView.spanHz > 0 && w > 0)
                tuneClicked(c.centerHz + pxToHz(x - layout_.freqAxis.x, p.startView, w), p.startView.spanHz / w, c, out);
            p.kind = Press::Inert;  // the second press belongs to the double-click
        } else {
            lastClickValid_ = true;
            lastClickX_ = x;
            lastClickY_ = y;
            lastClickT_ = t;
        }
    } else {
        lastClickValid_ = false;
    }
    press_ = p;
}

void Interaction::pointer(const zsr_pointer_event& e, const InputContext& c, std::vector<Request>& out) {
    syncContext(c);
    if (!finiteF(e.x) || !finiteF(e.y) || !finiteF(e.wheel_delta)) return;  // validated by the ABI; belt and braces
    const double t = static_cast<double>(e.time_us) * 1e-6;
    const float x = e.x, y = e.y;
    const bool mine = press_.kind != Press::None && e.pointer_id == press_.pointerId;
    switch (e.kind) {
        case ZSR_PTR_MOVE:
            cursorIn_ = true;
            cursorX_ = x;
            cursorY_ = y;
            updateHover(x, y, c);
            if (mine) {
                if (press_.kind == Press::Pan) inertia_.addSample(t, x);
                const bool draggable = press_.kind == Press::Pan || press_.kind == Press::VfoBody ||
                                       press_.kind == Press::VfoEdge || press_.kind == Press::Splitter;
                if (draggable && !press_.dragging &&
                    std::hypot(x - press_.downX, y - press_.downY) >= kDragDip * dpiScale_) {
                    press_.dragging = true;
                    if (press_.kind == Press::VfoBody || press_.kind == Press::VfoEdge) {
                        releasePreview();  // a new drag takes over the preview: a held VFO springs back to the host
                        vfoSentValid_ = false;
                    }
                    lastClickValid_ = false;  // a drag is not a click
                }
                if (press_.dragging) dragTo(x, y);
            }
            updateCursor(c, out);
            break;
        case ZSR_PTR_DOWN:
            cursorIn_ = true;
            cursorX_ = x;
            cursorY_ = y;
            updateHover(x, y, c);
            if (e.button == 0) {
                // A DOWN of the pointer that still holds a press: the host missed the UP (capture or focus lost without
                // CANCEL). The stale press is cancelled first, so its preview and its final request never happen.
                if (mine) endPress(true, x, y, t, c, out);
                if (press_.kind == Press::None) pressDown(x, y, t, e.pointer_id, c, out);
            }
            updateCursor(c, out);
            break;
        case ZSR_PTR_UP:
            if (mine && e.button == 0) {  // only the left button ends a (left) press
                cursorX_ = x;
                cursorY_ = y;
                updateHover(x, y, c);
                if (press_.dragging) dragTo(x, y);
                if (press_.kind == Press::Pan) inertia_.addSample(t, x);
                endPress(false, x, y, t, c, out);
            }
            updateCursor(c, out);
            break;
        case ZSR_PTR_CANCEL:
            if (mine) endPress(true, x, y, t, c, out);
            updateCursor(c, out);
            break;
        case ZSR_PTR_LEAVE:
            cursorIn_ = false;
            hover_ = Hover{};
            chipPending_ = -1;
            lastCursor_ = -1;  // sent again when the cursor comes back
            break;
        case ZSR_PTR_WHEEL:
        case ZSR_PTR_HWHEEL: {
            if (press_.dragging) break;  // a drag owns the view
            inertia_.stop();
            const double notches = static_cast<double>(e.wheel_delta) / 120.0;
            if (e.kind == ZSR_PTR_HWHEEL) {
                panBySteps(notches);  // tilt right: the content moves left (towards higher frequencies)
            } else if (e.modifiers & ZSR_MOD_SHIFT) {
                panBySteps(-notches);  // Shift + wheel away from the user: towards lower frequencies
            } else if ((wheelMode_ == ZSR_WHEEL_TUNE) != ((e.modifiers & ZSR_MOD_CTRL) != 0)) {
                tuneSteps(notches, c, out);  // ABI v3: the wheel tunes (Ctrl+wheel in the zoom mode)
            } else {
                zoomBy(wheelZoomFactor(e.wheel_delta), x - layout_.freqAxis.x);
            }
            break;
        }
        default: break;
    }
}

void Interaction::endPress(bool cancelled, float x, float y, double t, const InputContext& c,
                           std::vector<Request>& out) {
    const PressState p = press_;
    press_ = PressState{};
    switch (p.kind) {
        case Press::Pan:
            if (!p.dragging) {
                inertia_.stop();
            } else if (cancelled) {
                // No fling and no request: back to the view the host knows (the drag's start if none was sent).
                inertia_.stop();
                anim_.reset(haveHostKnown_ ? hostKnown_ : p.startView);
                localMotion_ = false;
            } else {
                inertia_.release(t);
            }
            break;
        case Press::VfoBody:
        case Press::VfoEdge:
            if (!p.dragging) {
                // ABI v3: a click (no drag) on the passband of a VFO that is not the selected one selects it
                if (!cancelled && p.kind == Press::VfoBody && !p.vfoSelected)
                    out.push_back({ZSR_REQ_SELECT_VFO, p.vfo, 0, 0});
                break;
            }
            if (cancelled) {
                releasePreview();  // the host's value is shown again
                break;
            }
            emitVfoPreview(p.kind, out);  // the final value
            // Held until the host shows the last value sent (or kHoldSec of tick time); the spring continues from the
            // final value, so the release never jumps.
            previewHeld_ = true;
            heldSince_ = now_;
            if (auto it = vfoAnims_.find(p.vfo); it != vfoAnims_.end()) it->second.spring.reset(previewOffset_);
            break;
        case Press::Splitter:
            if (!p.dragging) break;
            if (cancelled) {
                splitOverride_ = false;
                break;
            }
            splitHostAtUp_ = hostSplit_;
            splitSince_ = now_;
            out.push_back({ZSR_REQ_SPLIT, std::string(), static_cast<double>(splitValue_), 0});
            break;
        case Press::Button:
            // The band (or, ABI v3, the chip) captured at DOWN, while the button is still under the cursor.
            if (!cancelled && hover_.overTuneButton && (hover_.region == 1 || hover_.region == 2))
                tune(p.buttonIsChip ? p.chipHz : (p.bandStartHz + p.bandEndHz) / 2, c, out);
            break;
        case Press::VfoChip:
            // ABI v3: released over the chip it was pressed on
            if (!cancelled && p.vfoChipRect.contains(x, y)) out.push_back({ZSR_REQ_SELECT_VFO, p.vfo, 0, 0});
            break;
        case Press::Chip:
            // Released over the chip it was pressed on: the frequency captured at DOWN.
            if (!cancelled && p.chip >= 0 && static_cast<size_t>(p.chip) < c.placed.bookmarkChips.size() &&
                c.placed.bookmarkChips[static_cast<size_t>(p.chip)].contains(x, y))
                tune(p.chipHz, c, out);
            break;
        default: break;
    }
}

void Interaction::manipulation(float scale, float dx, float cx, float cy, const InputContext& c,
                               std::vector<Request>& out) {
    syncContext(c);
    static_cast<void>(out);  // the VIEW requests follow from tick()
    if (!finiteF(scale) || !(scale > 0) || !finiteF(dx) || !finiteF(cx) || !finiteF(cy)) return;
    if (press_.dragging || !(band_ > 0)) return;
    const double w = widthPx();
    if (!(w > 0)) return;
    ensureView();
    inertia_.stop();
    if (dx != 0) {
        // The content follows the fingers: the frequency at cx - dx moves to cx. Limited so that neither the shown
        // view nor the target leaves the band (no dead zone after pushing against an edge).
        const View cur = currentView(), tgt = anim_.target();
        auto limitFor = [&](const View& v) { return std::max(0.0, (band_ - std::max(v.spanHz, minSpan_)) / 2.0); };
        const double lc = limitFor(cur), lt = limitFor(tgt);
        const double lo = std::max(-lc - cur.offsetHz, -lt - tgt.offsetHz);
        const double hi = std::min(lc - cur.offsetHz, lt - tgt.offsetHz);
        const double d = std::clamp(-static_cast<double>(dx) / w * cur.spanHz, std::min(lo, 0.0), std::max(hi, 0.0));
        if (d != 0 && std::isfinite(d)) {
            anim_.shift(d);
            localMotion();
        }
    }
    if (scale != 1.0f) zoomBy(1.0 / static_cast<double>(scale), cx - layout_.freqAxis.x);
}

void Interaction::key(int vk, bool down, uint32_t mods, const InputContext& c, std::vector<Request>& out) {
    syncContext(c);
    static_cast<void>(mods);
    static_cast<void>(out);
    if (!down || press_.dragging) return;
    const double w = widthPx();
    switch (vk) {
        case kVkLeft: panBySteps(-1); break;
        case kVkRight: panBySteps(1); break;
        case kVkAdd:
        case kVkOemPlus: zoomBy(kKeyZoomIn, w / 2); break;
        case kVkSubtract:
        case kVkOemMinus: zoomBy(kKeyZoomOut, w / 2); break;
        default: break;
    }
}

// ---- Tick ------------------------------------------------------------------------------------------------------

View Interaction::tick(double nowSec, const InputContext& c, std::vector<Request>& out) {
    syncContext(c);
    double dt = 0;
    if (haveTick_ && std::isfinite(nowSec)) dt = std::clamp(nowSec - now_, 0.0, kMaxTickDt);
    if (std::isfinite(nowSec)) now_ = nowSec;
    haveTick_ = true;
    while (!sent_.empty() && now_ - sent_.front().t > kEchoWindowSec) sent_.pop_front();
    if (splitOverride_ && press_.kind != Press::Splitter && now_ - splitSince_ >= kHoldSec) splitOverride_ = false;

    const double w = widthPx();
    if (inertia_.active()) {
        const double moved = inertia_.step(dt);
        if (band_ > 0 && w > 0 && moved != 0) {
            const View cur = currentView();
            const View next = panByPx(cur, moved, w, band_, minSpan_);
            if (sameView(next, cur)) {
                inertia_.stop();  // stopped by the band edge
            } else {
                anim_.reset(next);
                localMotion();
            }
        }
    }
    anim_.step(dt);
    for (auto& [name, a] : vfoAnims_) a.spring.step(dt);
    // A host that never answers: the held preview ends after kHoldSec of tick time. Released after the springs stepped,
    // so this tick still shows the preview and the spring starts from it on the next one (no snap).
    if (previewHeld_ && now_ - heldSince_ >= kHoldSec) releasePreview();

    const View v = currentView();
    if (localMotion_ && v.spanHz > 0) {
        if (!haveHostKnown_ || !sameView(v, hostKnown_)) {
            out.push_back({ZSR_REQ_VIEW, std::string(), v.offsetHz, v.spanHz});
            hostKnown_ = v;
            haveHostKnown_ = true;
            sent_.push_back({v, now_});
            if (sent_.size() > kMaxSentViews) sent_.pop_front();
        }
        if (anim_.settled() && !inertia_.active() && !(press_.kind == Press::Pan && press_.dragging))
            localMotion_ = false;
    }
    if (press_.dragging && (press_.kind == Press::VfoBody || press_.kind == Press::VfoEdge))
        emitVfoPreview(press_.kind, out);  // at most one per tick (coalesced)
    // ABI v3: the chip card, once the pointer has rested on the chip for kChipHoverSec (and is still on it)
    if (chipPending_ >= 0 && hover_.region == 0 && std::isnan(chipPendingSince_)) chipPendingSince_ = now_;
    if (chipPending_ >= 0 && hover_.region == 0 && now_ - chipPendingSince_ >= kChipHoverSec) {
        const size_t i = static_cast<size_t>(chipPending_);
        if (cursorIn_ && press_.kind == Press::None && i < c.placed.bookmarkChips.size() && c.bookmarks &&
            i < c.bookmarks->size() && c.placed.bookmarkChips[i].contains(cursorX_, cursorY_)) {
            hover_.region = 2;
            hover_.chipIndex = chipPending_;
            hover_.chipRect = c.placed.bookmarkChips[i];
            hover_.chipHz = (*c.bookmarks)[i].hz;
            hover_.chipName = (*c.bookmarks)[i].name;
            hover_.x = hover_.chipRect.x + hover_.chipRect.w / 2;
            hover_.y = hover_.chipRect.bottom();
        }
        chipPending_ = -1;
    }
    return v;
}

bool Interaction::animating() const {
    if (inertia_.active()) return true;
    if (previewHeld_ || (splitOverride_ && press_.kind != Press::Splitter)) return true;  // their timeouts need ticks
    // Local motion still owes a VIEW request (the next tick sends it); a pan drag held still owes nothing until the
    // pointer moves again, and the move itself wakes the renderer.
    if (localMotion_ && !(press_.kind == Press::Pan && press_.dragging && sameView(currentView(), hostKnown_)))
        return true;
    if (haveView_ && !anim_.settled()) return true;
    for (const auto& [name, a] : vfoAnims_)
        if (!a.spring.settled()) return true;
    if (chipPending_ >= 0 && hover_.region == 0) return true;  // ABI v3: the chip card is due after kChipHoverSec
    return false;
}

}  // namespace zsr
