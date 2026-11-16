/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Spectrum columns (Task 9): one float4(max, min, mean, peakMax) per pixel column of the spectrum rect, from the
   full-resolution averaged spectrum and its peak hold (not the 16384-column history, P4).
   Pixel x covers bin coordinates [c0, c0 + binsPerPx) with c0 = binLow + x * binsPerPx. Below one bin per pixel the
   averaged spectrum and the peak are interpolated linearly at the pixel centre (all of max/min/mean are that value).
   Otherwise the bins [floor(c0), ceil(c1)) are combined (at least one bin): whole 64-bin blocks from the block level
   that spectrum_accum_cs writes, raw bins only for the partial blocks at both ends. A thread therefore reads at most
   binsPerPx / 64 + 126 values (fix round 1, I1: bounded at 524288 bins in a narrow rect), and the mean adds block sums
   instead of thousands of single bins. A pixel whose centre lies outside the band gets kHistoryMinDb, which maps far
   below the rect. Accumulator values are shown through zsrDisplayDb (an unseeded bin is kHistoryMinDb). */
#include "common.hlsli"

cbuffer ColumnsCB : register(b0) {
    uint gBins;
    uint gCols;
    float gBinLow;     /* bin coordinate of the rect's left edge */
    float gBinsPerPx;
};

StructuredBuffer<float> gAvg : register(t0);
StructuredBuffer<float> gPeak : register(t1);
StructuredBuffer<float4> gBlocks : register(t2);
RWStructuredBuffer<float4> gOut : register(u0);

/* acc = (max, min, sum, peakMax) */
float4 addBins(float4 acc, uint b0, uint b1) {
    for (uint b = b0; b < b1; ++b) {
        float v = zsrDisplayDb(gAvg[b]);
        acc = float4(max(acc.x, v), min(acc.y, v), acc.z + v, max(acc.w, zsrDisplayDb(gPeak[b])));
    }
    return acc;
}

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
        float v = lerp(zsrDisplayDb(gAvg[a]), zsrDisplayDb(gAvg[b]), f);
        float p = lerp(zsrDisplayDb(gPeak[a]), zsrDisplayDb(gPeak[b]), f);
        gOut[x] = float4(v, v, v, p);
        return;
    }
    uint b0 = (uint)clamp(floor(c0), 0.0, bins - 1.0);
    uint b1 = (uint)clamp(ceil(c1), (float)(b0 + 1), bins);
    float4 acc = float4(kHistoryMinDb, kHistoryMaxDb, 0.0, kHistoryMinDb);
    uint k0 = (b0 + kSpectrumBlock - 1) / kSpectrumBlock; /* first whole block */
    uint k1 = b1 / kSpectrumBlock;                        /* one past the last whole block */
    if (k1 > k0) {
        acc = addBins(acc, b0, k0 * kSpectrumBlock);
        for (uint k = k0; k < k1; ++k) {
            float4 o = gBlocks[k];
            acc = float4(max(acc.x, o.x), min(acc.y, o.y), acc.z + o.z, max(acc.w, o.w));
        }
        acc = addBins(acc, k1 * kSpectrumBlock, b1);
    } else {
        acc = addBins(acc, b0, b1); /* fewer than 2 * 64 bins */
    }
    gOut[x] = float4(acc.x, acc.y, acc.z / (float)(b1 - b0), acc.w);
}
