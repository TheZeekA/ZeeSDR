// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/format.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace zsr {

namespace {
std::string fmt(const char* f, double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, f, v);
    return buf;
}

double clampHz(double hz) {  // keeps llround and the 10^k scaling well inside long long
    if (!std::isfinite(hz)) return 0;
    return std::clamp(hz, -1e15, 1e15);
}

// MHz string for hz rounded to a multiple of 10^k Hz (k in 0..6): integer part, then 6-k decimals in groups of 3.
std::string mhzGrouped(double hz, int k) {
    k = std::clamp(k, 0, 6);
    long long unit = 1;
    for (int i = 0; i < k; ++i) unit *= 10;
    hz = clampHz(hz);
    const bool neg = hz < 0;
    const long long n = std::llround(std::fabs(hz) / static_cast<double>(unit)) * unit;
    const long long whole = n / 1000000, frac = n % 1000000;
    char digits[16];
    std::snprintf(digits, sizeof digits, "%06lld", frac);
    const int decimals = 6 - k;
    std::string out = neg ? "-" : "";
    out += std::to_string(whole);
    if (decimals > 0) {
        out += '.';
        for (int i = 0; i < decimals; ++i) {
            if (i > 0 && i % 3 == 0) out += ' ';
            out += digits[i];
        }
    }
    return out + " MHz";
}

std::string trimmed(double v) {  // one decimal, trailing ".0" dropped
    std::string s = fmt("%.1f", v);
    if (s.size() > 2 && s.compare(s.size() - 2, 2, ".0") == 0) s.resize(s.size() - 2);
    return s;
}
}  // namespace

std::vector<Tick> frequencyTicks(double lowAbsHz, double highAbsHz, double widthPx, double minSpacingPx) {
    std::vector<Tick> out;
    frequencyTicks(lowAbsHz, highAbsHz, widthPx, minSpacingPx, out);
    return out;
}

void frequencyTicks(double lowAbsHz, double highAbsHz, double widthPx, double minSpacingPx, std::vector<Tick>& out) {
    out.clear();
    const double span = highAbsHz - lowAbsHz;
    if (!(span > 0) || !(widthPx > 0) || !std::isfinite(span)) return;
    const double minPx = minSpacingPx > 1 ? minSpacingPx : 1;
    const double target = span / widthPx * minPx;  // smallest acceptable step in Hz
    double step = 0;
    for (int k = static_cast<int>(std::floor(std::log10(target))) - 1; k < 400 && step == 0; ++k) {
        for (double m : {1.0, 2.0, 5.0}) {
            const double c = m * std::pow(10.0, k);
            if (c / span * widthPx >= minPx) {
                step = c;
                break;
            }
        }
    }
    if (step == 0) return;
    const int decimals = std::max(0, static_cast<int>(std::ceil(-std::log10(step / 1e6))));
    const double first = std::ceil(lowAbsHz / step), last = std::floor(highAbsHz / step + 1e-9);
    for (double i = first; i <= last; i += 1) {
        const double value = i * step;
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.*f", decimals, value / 1e6);
        out.push_back({value, buf});
    }
}

std::vector<Tick> dbTicks(double minDb, double maxDb, double heightPx, double minSpacingPx) {
    std::vector<Tick> out;
    dbTicks(minDb, maxDb, heightPx, minSpacingPx, out);
    return out;
}

void dbTicks(double minDb, double maxDb, double heightPx, double minSpacingPx, std::vector<Tick>& out) {
    out.clear();
    const double range = maxDb - minDb;
    if (!(range > 0) || !(heightPx > 0) || !std::isfinite(range)) return;
    double step = 20;
    for (double c : {1.0, 2.0, 5.0, 10.0, 20.0}) {
        if (c / range * heightPx >= minSpacingPx) {
            step = c;
            break;
        }
    }
    const double first = std::ceil(minDb / step), last = std::floor(maxDb / step + 1e-9);
    for (double i = first; i <= last; i += 1) {
        const double value = i * step + 0.0;  // no "-0"
        out.push_back({value, fmt("%.0f", value)});
    }
}

double timeTickIntervalSec(double secondsPerPx, double minSpacingPx) {
    static const double kSteps[] = {1, 2, 5, 10, 15, 30, 60, 120, 300, 600};
    for (double s : kSteps)
        if (s >= secondsPerPx * minSpacingPx) return s;
    return 600;
}

std::string formatChipFrequency(double hz) {
    const bool kHzMultiple = std::llround(clampHz(hz)) % 1000 == 0;
    return mhzGrouped(hz, kHzMultiple ? 3 : 0);
}

std::string formatBandwidth(double hz) {
    if (!std::isfinite(hz) || hz < 0) hz = 0;
    hz = std::min(hz, 1e15);
    if (std::round(hz) < 1000) return fmt("%.0f", hz) + " Hz";  // round first: 999.6 is "1 kHz", never "1000 Hz"
    const double khz = std::round(hz / 100.0) / 10.0;  // 0.1 kHz resolution
    if (khz < 1000) return trimmed(khz) + " kHz";
    return trimmed(std::round(hz / 1e5) / 10.0) + " MHz";
}

std::string formatReadoutFrequency(double hz, double hzPerPx) {
    int k = 0;
    if (std::isfinite(hzPerPx) && hzPerPx > 1) k = static_cast<int>(std::ceil(std::log10(hzPerPx)));
    return mhzGrouped(hz, k);
}

std::string formatSecondsAgo(double s) {
    if (!(s > 0) || !std::isfinite(s)) s = 0;
    s = std::min(s, 1e9);
    if (std::round(s * 10) < 100) return fmt("%.1f", s) + " s ago";  // 9.96 rounds up to the integer band
    const int total = static_cast<int>(std::llround(s));
    if (total < 60) return std::to_string(total) + " s ago";
    char buf[48];
    std::snprintf(buf, sizeof buf, "%d min %02d s ago", total / 60, total % 60);
    return buf;
}

std::string formatChip(std::string_view label, double absHz, double bwHz) {
    static const char* kSep = " \xC2\xB7 ";
    std::string out;
    if (!label.empty()) {
        out += label;
        out += kSep;
    }
    out += formatChipFrequency(absHz);
    out += kSep;
    out += formatBandwidth(bwHz);
    return out;
}

}  // namespace zsr
