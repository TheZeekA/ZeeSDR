/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Spectrum columns (Task 9): one float4(max, min, mean, peakMax) per pixel column of the spectrum rect, from the
   full-resolution averaged spectrum and its peak hold (not the 16384-column history, P4).
   Pixel x covers bin coordinates [c0, c0 + binsPerPx) with c0 = binLow + x * binsPerPx. Below one bin per pixel the
   averaged spectrum and the peak are interpolated linearly at the pixel centre (all of max/min/mean are that value).
   Otherwise the bins [floor(c0), ceil(c1)) are combined (at least one bin): whole 64-bin blocks from the block level
   that spectrum_accum_cs writes, raw bins only for the partial blocks at both ends. A thread therefore reads at most
   binsPerPx / 64 + 126 values (fix round 1, I1: bounded at 524288 bins in a narrow rect), and the mean adds block sums
   instead of thousands of single bins. A pixel whose centre lies outside the band gets kHistoryMinDb, which maps far
   below the rect. Bins that have never been finite (kUnseeded) are left out of max, min, sum and count (final review
   item 13); a column without any seeded bin is kHistoryMinDb. The peak is shown through zsrDisplayDb. */
#include "common.hlsli"

cbuffer ColumnsCB : register(b0) {
    uint gBins;
    uint gCols;
    float gBinLow;     /* bin coordinate of the rect's left edge */
    float gBinsPerPx;
};

StructuredBuffer<float> gAvg : register(t0);
StructuredBuffer<float> gPeak : register(t1);
StructuredBuffer<SpectrumBlock> gBlocks : register(t2);
RWStructuredBuffer<float4> gOut : register(u0);

/* acc = (max, min, sum, peakMax) over the seeded bins; n counts them */
float4 addBins(float4 acc, inout float n, uint b0, uint b1) {
    for (uint b = b0; b < b1; ++b) {
        float a = gAvg[b];
        acc.w = max(acc.w, zsrDisplayDb(gPeak[b]));
        if (a > kUnseeded) {
            float v = zsrDisplayDb(a);
            acc.xyz = float3(max(acc.x, v), min(acc.y, v), acc.z + v);
            n += 1.0;
        }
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
        float va = gAvg[a], vb = gAvg[b];
        /* An unseeded neighbour takes the other one's value; both unseeded give kHistoryMinDb (item 13). */
        if (va <= kUnseeded) va = vb;
        if (vb <= kUnseeded) vb = va;
        float v = lerp(zsrDisplayDb(va), zsrDisplayDb(vb), f);
        float p = lerp(zsrDisplayDb(gPeak[a]), zsrDisplayDb(gPeak[b]), f);
        gOut[x] = float4(v, v, v, p);
        return;
    }
    uint b0 = (uint)clamp(floor(c0), 0.0, bins - 1.0);
    uint b1 = (uint)clamp(ceil(c1), (float)(b0 + 1), bins);
    float4 acc = float4(kHistoryMinDb, kHistoryMaxDb, 0.0, kHistoryMinDb);
    float n = 0.0;
    uint k0 = (b0 + kSpectrumBlock - 1) / kSpectrumBlock; /* first whole block */
    uint k1 = b1 / kSpectrumBlock;                        /* one past the last whole block */
    if (k1 > k0) {
        acc = addBins(acc, n, b0, k0 * kSpectrumBlock);
        for (uint k = k0; k < k1; ++k) {
            float4 o = gBlocks[k].v;
            acc = float4(max(acc.x, o.x), min(acc.y, o.y), acc.z + o.z, max(acc.w, o.w));
            n += gBlocks[k].n.x;
        }
        acc = addBins(acc, n, k1 * kSpectrumBlock, b1);
    } else {
        acc = addBins(acc, n, b0, b1); /* fewer than 2 * 64 bins */
    }
    if (n < 0.5) {
        gOut[x] = float4(kHistoryMinDb, kHistoryMinDb, kHistoryMinDb, acc.w);
        return;
    }
    gOut[x] = float4(acc.x, acc.y, acc.z / n, acc.w);
}
