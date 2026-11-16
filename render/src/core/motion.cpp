// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/motion.h"

#include <algorithm>
#include <cmath>

namespace zsr {

namespace {
constexpr double kWindowSec = 0.1;
constexpr double kTauSec = 0.325;
constexpr double kStopPxPerSec = 20.0;
constexpr size_t kMaxInertiaSamples = 256;  // a constant or backwards time_us never trims by age
}  // namespace

// ---- Spring ----------------------------------------------------------------------------------------------------
void Spring::reset(double x, double v) {
    x_ = x;
    v_ = std::isfinite(v) ? v : 0.0;
    target_ = x;
}
void Spring::setTarget(double t) { target_ = t; }

double Spring::tol() const { return absTol_ > 0.0 ? absTol_ : 1e-4 * std::max(1.0, std::abs(target_)); }

bool Spring::settled() const { return std::abs(x_ - target_) <= tol() && std::abs(v_) <= 100.0 * tol(); }

double Spring::step(double dt) {
    if (!(dt > 0.0) || !std::isfinite(dt)) { return x_; }
    const double d = x_ - target_;
    const double c2 = v_ + omega_ * d;
    const double e = std::exp(-omega_ * dt);
    x_ = target_ + (d + c2 * dt) * e;
    v_ = (c2 - omega_ * (d + c2 * dt)) * e;
    if (settled()) {
        x_ = target_;
        v_ = 0.0;
    }
    return x_;
}

// ---- ViewAnimator ----------------------------------------------------------------------------------------------
namespace {
bool validSpan(const View& v) { return std::isfinite(v.spanHz) && v.spanHz > 0.0; }
}  // namespace

void ViewAnimator::reset(View v) {
    if (!validSpan(v)) { return; }
    if (!std::isfinite(v.offsetHz)) { v.offsetHz = current().offsetHz; }
    target_ = v;
    anchor_.reset();
    offset_.reset(v.offsetHz);
    logSpan_.reset(std::log(v.spanHz));
    updateTolerance();
}

void ViewAnimator::setBounds(double band, double minSpan) {
    const bool on = std::isfinite(band) && band > 0.0;
    band_ = on ? band : 0.0;
    minSpan_ = on && std::isfinite(minSpan) ? minSpan : 0.0;
}

View ViewAnimator::bounded(View v) const { return band_ > 0.0 ? clampView(v, band_, minSpan_) : v; }

void ViewAnimator::updateTolerance() {
    // 0.01 % of the span: the far edge of a 1000 px view moves at most 0.1 px when the spring snaps, and a one-notch
    // zoom (log 0.8) settles at 300 ms ((1 + 34 t) e^{-34 t} * 0.223 = 0.93e-4).
    logSpan_.setTolerance(1e-4);
    offset_.setTolerance(1e-4 * std::max(target_.spanHz, 1.0));  // 0.1 px at 1000 px
}

void ViewAnimator::setTarget(View v, std::optional<double> anchorFraction) {
    if (!validSpan(v)) { return; }
    const View cur = current();  // what is shown (clamped)
    if (anchor_) {
        // The offset spring was not driven while anchored: resync it with the shown offset and the analytic velocity
        // of the derived offset fA - (a - 0.5) exp(L), or of the band limit (band - span) / 2 while clamped there.
        double vel = 0.0;
        if (!logSpan_.settled()) {
            const double span = std::exp(logSpan_.value());
            const double dSpan = span * logSpan_.velocity();  // d span / dt
            const double rawOffset = anchorHz_ - (*anchor_ - 0.5) * span;
            vel = -(*anchor_ - 0.5) * dSpan;
            if (band_ > 0.0) {
                const double limit = (band_ - std::max(span, minSpan_)) / 2.0;
                if (limit <= 0.0) {
                    vel = 0.0;
                } else if (rawOffset > limit) {
                    vel = -dSpan / 2.0;
                } else if (rawOffset < -limit) {
                    vel = dSpan / 2.0;
                }
            }
        }
        offset_.reset(cur.offsetHz, vel);
    }
    // Springs keep their value and velocity; only the targets change, so rapid retargets never stutter.
    if (!std::isfinite(v.offsetHz)) { v.offsetHz = cur.offsetHz; }
    logSpan_.setTarget(std::log(v.spanHz));
    anchor_ = anchorFraction && std::isfinite(*anchorFraction)
                  ? std::optional<double>(std::clamp(*anchorFraction, 0.0, 1.0))
                  : std::nullopt;
    if (anchor_) {
        // The anchor frequency is read from the current view, so a zoom compounded from target() mid-flight cannot
        // jump; the target offset follows from it.
        anchorHz_ = cur.offsetHz - cur.spanHz / 2.0 + *anchor_ * cur.spanHz;
        v.offsetHz = anchorHz_ - (*anchor_ - 0.5) * v.spanHz;
    } else {
        offset_.setTarget(v.offsetHz);
    }
    target_ = v;
    updateTolerance();
}

void ViewAnimator::shift(double dHz) {
    if (!std::isfinite(dHz)) { return; }
    anchorHz_ += dHz;
    offset_.shift(dHz);
    target_.offsetHz += dHz;
}

View ViewAnimator::raw() const {
    if (settled()) { return target_; }  // exact, not exp(log(span))
    const double span = std::exp(logSpan_.value());
    if (anchor_) { return {anchorHz_ - (*anchor_ - 0.5) * span, span}; }
    return {offset_.value(), span};
}

View ViewAnimator::current() const { return bounded(raw()); }

View ViewAnimator::step(double dt) {
    logSpan_.step(dt);
    if (!anchor_) { offset_.step(dt); }
    return current();
}

bool ViewAnimator::settled() const { return logSpan_.settled() && (anchor_ || offset_.settled()); }

// ---- Inertia ---------------------------------------------------------------------------------------------------
void Inertia::addSample(double tSec, double xPx) {
    active_ = false;  // a new drag cancels any fling
    v_ = 0.0;
    samples_.push_back({tSec, xPx});
    while (samples_.size() > 2 && tSec - samples_.front().t > 4.0 * kWindowSec) { samples_.pop_front(); }
    while (samples_.size() > kMaxInertiaSamples) { samples_.pop_front(); }
}

void Inertia::release(double tSec) {
    active_ = false;
    v_ = 0.0;
    const double from = tSec - kWindowSec - 1e-6;
    const Sample* first = nullptr;
    const Sample* last = nullptr;
    for (const Sample& s : samples_) {
        if (s.t < from || s.t > tSec + 1e-6) { continue; }
        if (!first) { first = &s; }
        last = &s;
    }
    if (first && last && last->t > first->t) {
        v_ = (last->x - first->x) / (last->t - first->t);
        active_ = std::abs(v_) >= kStopPxPerSec;
        if (!active_) { v_ = 0.0; }
    }
    samples_.clear();
}

double Inertia::step(double dt) {
    if (!active_ || !(dt > 0.0)) { return 0.0; }
    const double decay = std::exp(-dt / kTauSec);
    const double moved = v_ * kTauSec * (1.0 - decay);
    v_ *= decay;
    if (std::abs(v_) < kStopPxPerSec) { stop(); }
    return moved;
}

void Inertia::stop() {
    active_ = false;
    v_ = 0.0;
    samples_.clear();
}

}  // namespace zsr
