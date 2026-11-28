// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/layout.h"

#include <algorithm>
#include <cmath>

namespace zsr {

Layout computeLayout(int widthPx, int heightPx, float dpiScale, float split, bool bandStrip) {
    const float s = dpiScale > 0.f ? dpiScale : 1.f;
    const float w = static_cast<float>(std::max(widthPx, 0));
    const float h = static_cast<float>(std::max(heightPx, 0));
    const float axis = 20.f * s;
    const float strip = bandStrip ? 16.f * s : 0.f;
    const float room = std::max(0.f, h - axis - strip);

    float spectrumH = 0.f;
    if (split > 0.f) spectrumH = std::min(std::max(split * h, 48.f * s), room);

    Layout l{};
    l.spectrum = {0.f, 0.f, w, spectrumH};
    l.freqAxis = {0.f, spectrumH, w, axis};
    l.bandStrip = {0.f, spectrumH + axis, w, strip};
    const float wfY = spectrumH + axis + strip;
    l.waterfall = {0.f, wfY, w, std::max(0.f, h - wfY)};
    if (split > 0.f) l.splitterHit = {0.f, spectrumH - 4.f * s, w, 8.f * s};
    return l;
}

}  // namespace zsr

namespace zsr {

void placeChips(const std::vector<ChipBox>& chips, float left, float right, float gap, int rows, ChipPlacerScratch& scratch,
                std::vector<ChipSlot>& out) {
    out.assign(chips.size(), ChipSlot{-1, 0.0f});
    // Chips that cannot be placed (non-finite centre or width, no width) are left out before sorting, so the order is a
    // strict weak ordering (review M7).
    std::vector<size_t>& order = scratch.order;
    order.clear();
    for (size_t i = 0; i < chips.size(); ++i)
        if (std::isfinite(chips[i].centerX) && std::isfinite(chips[i].width) && chips[i].width > 0.0f) order.push_back(i);
    // The index is the last tie-break, which gives the order a stable sort would, in place (std::stable_sort allocates a
    // temporary buffer).
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        if (chips[a].priority != chips[b].priority) return chips[a].priority > chips[b].priority;
        if (chips[a].centerX != chips[b].centerX) return chips[a].centerX < chips[b].centerX;
        return a < b;
    });
    std::vector<ChipPlacerScratch::Span>& placed = scratch.spans;  // every row's spans, tagged with the row
    placed.clear();
    const int nRows = std::max(rows, 0);
    for (size_t i : order) {
        const ChipBox& c = chips[i];
        if (!(c.width > 0.0f) || c.width > right - left || !std::isfinite(c.centerX)) continue;
        const float x = std::clamp(c.centerX - c.width / 2, left, right - c.width);
        for (int k = 0; k < nRows; ++k) {
            const bool free = std::none_of(placed.begin(), placed.end(), [&](const ChipPlacerScratch::Span& sp) {
                return sp.row == k && x < sp.x1 + gap && x + c.width + gap > sp.x0;
            });
            if (!free) continue;
            placed.push_back({x, x + c.width, k});
            out[i] = {k, x};
            break;
        }
    }
}

std::vector<ChipSlot> placeChips(const std::vector<ChipBox>& chips, float left, float right, float gap, int rows) {
    ChipPlacerScratch scratch;
    std::vector<ChipSlot> out;
    placeChips(chips, left, right, gap, rows, scratch, out);
    return out;
}
}  // namespace zsr
