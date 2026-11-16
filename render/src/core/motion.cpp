// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/motion.h"

#include <algorithm>
#include <cmath>

namespace zsr {

namespace {
constexpr double kWindowSec = 0.1;
constexpr double kTauSec = 0.325;
constexpr double kStopPxPerSec = 20.0;
}  // namespace

// ---- Spring ----------------------------------------------------------------------------------------------------
void Spring::reset(double x) {
    x_ = x;
    v_ = 0.0;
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
    target_ = v;
    anchor_.reset();
    offset_.reset(v.offsetHz);
    logSpan_.reset(std::log(v.spanHz));
    updateTolerance();
}

void ViewAnimator::updateTolerance() {
    logSpan_.setTolerance(1e-5);                                 // 0.001 % of the span
    offset_.setTolerance(1e-4 * std::max(target_.spanHz, 1.0));  // 0.1 px at 1000 px
}

void ViewAnimator::setTarget(View v, std::optional<double> anchorFraction) {
    if (!validSpan(v)) { return; }
    const View cur = current();
    if (anchor_) {
        // The offset spring was not driven while anchored: resync it with the derived offset (velocity unknown, 0).
        offset_.reset(cur.offsetHz);
    }
    // Springs keep their value and velocity; only the targets change, so rapid retargets never stutter.
    if (!std::isfinite(v.offsetHz)) { v.offsetHz = cur.offsetHz; }
    logSpan_.setTarget(std::log(v.spanHz));
    anchor_ = anchorFraction ? std::optional<double>(std::clamp(*anchorFraction, 0.0, 1.0)) : std::nullopt;
    if (anchor_) {
        // The anchor frequency is read from the current view, so a zoom compounded from target() mid-flight cannot jump.
        anchorHz_ = cur.offsetHz - cur.spanHz / 2.0 + *anchor_ * cur.spanHz;
    } else {
        offset_.setTarget(v.offsetHz);
    }
    target_ = v;
    updateTolerance();
}

View ViewAnimator::current() const {
    if (settled()) { return target_; }  // exact, not exp(log(span))
    const double span = std::exp(logSpan_.value());
    if (anchor_) { return {anchorHz_ - (*anchor_ - 0.5) * span, span}; }
    return {offset_.value(), span};
}

View ViewAnimator::step(double dt) {
    logSpan_.step(dt);
    if (anchor_) {
        if (logSpan_.settled()) { return target_; }
        return current();
    }
    offset_.step(dt);
    return current();
}

bool ViewAnimator::settled() const { return logSpan_.settled() && (anchor_ || offset_.settled()); }

// ---- Inertia ---------------------------------------------------------------------------------------------------
void Inertia::addSample(double tSec, double xPx) {
    active_ = false;  // a new drag cancels any fling
    v_ = 0.0;
    samples_.push_back({tSec, xPx});
    while (samples_.size() > 2 && tSec - samples_.front().t > 4.0 * kWindowSec) { samples_.pop_front(); }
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
