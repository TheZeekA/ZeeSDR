// SPDX-License-Identifier: GPL-3.0-or-later
// Motion primitives: critically damped spring, animated view, drag inertia. Pure C++, no D3D.
#pragma once
#include <cstddef>
#include <deque>
#include <optional>

#include "core/view.h"

namespace zsr {

// Critically damped spring, stepped analytically (x(t) = target + (c1 + c2 t) e^{-omega t}), so exact for any dt.
class Spring {
public:
    explicit Spring(double omega = 34.0) : omega_(omega) {}
    void reset(double x, double v = 0.0);  // value x, velocity v (units/s; non-finite = 0), target x
    void setTarget(double t);
    double step(double dtSec);
    double value() const { return x_; }
    double velocity() const { return v_; }
    double target() const { return target_; }
    void shift(double d) {  // moves the value and the target by d, keeping the velocity
        x_ += d;
        target_ += d;
    }
    // |x - target| <= tol and |v| small. tol defaults to 1e-4 * max(1, |target|); setTolerance(abs) overrides it
    // (abs <= 0 restores the default). step() snaps to the target once settled.
    bool settled() const;
    void setTolerance(double absTol) { absTol_ = absTol; }

private:
    double tol() const;
    double omega_;
    double x_ = 0.0, v_ = 0.0, target_ = 0.0, absTol_ = 0.0;
};

class ViewAnimator {
public:
    // reset/setTarget ignore a view whose span is non-finite or <= 0 (the animator keeps its state); a non-finite
    // offset in either keeps the current offset.
    void reset(View v);
    // The band the view must stay inside: with band > 0 every view current(), step() and target() return is
    // clampView(v, band, minSpan), so an animation near a band edge never shows an offset outside the band and never
    // snaps at its end. band <= 0 or non-finite removes the bounds.
    void setBounds(double bandSpanHz, double minSpan);
    // Without an anchor: independent springs on offsetHz and log(spanHz). With anchorFraction a in [0,1] (R33): only
    // log(span) springs and the frequency fA at screen fraction a of the CURRENT view stays put:
    // offset(t) = fA - (a - 0.5) * span(t). The target offset is derived the same way (v.offsetHz is ignored), so the
    // animation ends exactly where the anchored path leads. Either way the springs continue from the current view, so
    // a retarget never jumps; going from anchored to unanchored seeds the offset spring with the derived offset's
    // analytic velocity.
    void setTarget(View v, std::optional<double> anchorFraction = std::nullopt);
    // Moves the current view and the target by dHz, keeping every velocity (a two-finger pan during a pinch).
    void shift(double dHz);
    View step(double dtSec);
    View current() const;
    View target() const { return bounded(target_); }
    bool settled() const;

private:
    void updateTolerance();
    View bounded(View v) const;
    View raw() const;  // the unclamped view of the springs
    Spring offset_, logSpan_;
    View target_{0.0, 1.0};
    std::optional<double> anchor_;
    double anchorHz_ = 0.0;
    double band_ = 0.0, minSpan_ = 0.0;
};

// Drag inertia (P14): velocity over the last 100 ms, exponential decay tau 0.325 s, stops below 20 px/s.
class Inertia {
public:
    void addSample(double tSec, double xPx);
    void release(double tSec);
    double step(double dtSec);  // px moved during dtSec (0 when inactive)
    bool active() const { return active_; }
    size_t sampleCount() const { return samples_.size(); }  // at most 256
    void stop();

private:
    struct Sample {
        double t, x;
    };
    std::deque<Sample> samples_;
    double v_ = 0.0;
    bool active_ = false;
};

}  // namespace zsr
