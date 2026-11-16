/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Spectrum columns (Task 9): one float4(max, min, mean, peakMax) per pixel column of the spectrum rect, from the
   full-resolution averaged spectrum and its peak hold (not the 16384-column history, P4).
   Pixel x covers bin coordinates [c0, c0 + binsPerPx) with c0 = binLow + x * binsPerPx. Below one bin per pixel the
   averaged spectrum and the peak are interpolated linearly at the pixel centre (all of max/min/mean are that value).
   Otherwise the bins [floor(c0), ceil(c1)) are combined (at least one bin). A pixel whose centre lies outside the band
   gets kHistoryMinDb, which maps far below the rect. */
#include "common.hlsli"

cbuffer ColumnsCB : register(b0) {
    uint gBins;
    uint gCols;
    float gBinLow;     /* bin coordinate of the rect's left edge */
    float gBinsPerPx;
};

StructuredBuffer<float> gAvg : register(t0);
StructuredBuffer<float> gPeak : register(t1);
RWStructuredBuffer<float4> gOut : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint x = id.x;
    if (x >= gCols) return;
    float c0 = gBinLow + (float)x * gBinsPerPx;
    float c1 = c0 + gBinsPerPx;
    float cc = c0 + 0.5 * gBinsPerPx;
    float bins = (float)gBins;
    if (gBins == 0 || cc < 0.0 || cc >= bins) {
        gOut[x] = float4(kHistoryMinDb, kHistoryMinDb, kHistoryMinDb, kHistoryMinDb);
        return;
    }
    if (gBinsPerPx < 1.0) {
        float u = cc - 0.5;
        float fl = floor(u);
        int i0 = (int)fl;
        uint a = (uint)clamp(i0, 0, (int)gBins - 1);
        uint b = (uint)clamp(i0 + 1, 0, (int)gBins - 1);
        float f = u - fl;
        float v = lerp(gAvg[a], gAvg[b], f);
        float p = lerp(gPeak[a], gPeak[b], f);
        gOut[x] = float4(v, v, v, p);
        return;
    }
    uint b0 = (uint)clamp(floor(c0), 0.0, bins - 1.0);
    uint b1 = (uint)clamp(ceil(c1), (float)(b0 + 1), bins);
    float mx = kHistoryMinDb, mn = kHistoryMaxDb, sum = 0.0, pk = kHistoryMinDb;
    for (uint b = b0; b < b1; ++b) {
        float v = gAvg[b];
        mx = max(mx, v);
        mn = min(mn, v);
        sum += v;
        pk = max(pk, gPeak[b]);
    }
    gOut[x] = float4(mx, mn, sum / (float)(b1 - b0), pk);
}
