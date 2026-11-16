/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Writes one FFT frame into history level 0, row gRow. Column x covers bins [x*bins/width, (x+1)*bins/width): one
   bin when bins == width, several (max for peak, mean for average) when bins > width (P4). Reads the frame through
   an SRV and only writes the R16_FLOAT UAV (R13). */
#include "common.hlsli"

cbuffer IngestCB : register(b0) {
    uint gBins;      /* bins in the frame */
    uint gWidth;     /* history width */
    uint gRow;       /* level-0 row to write */
    uint gReduction; /* 0 peak (max), 1 average (mean) */
};

StructuredBuffer<float> gFrame : register(t0);
RWTexture2D<float> gLevel0 : register(u0);

/* floor(x * bins / width) without 32-bit overflow (x < 16384, bins <= 524288). */
uint binAt(uint x) {
    return x * (gBins / gWidth) + (x * (gBins % gWidth)) / gWidth;
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint x = id.x;
    if (x >= gWidth) return;
    uint b0 = min(binAt(x), gBins - 1);
    uint b1 = clamp(binAt(x + 1), b0 + 1, gBins);
    float peak = gFrame[b0];
    float sum = 0.0;
    for (uint b = b0; b < b1; ++b) {
        float v = gFrame[b];
        peak = max(peak, v);
        sum += v;
    }
    float v = gReduction == 0 ? peak : sum / (float)(b1 - b0);
    /* Keep -inf/NaN/huge values out of the history (R16_FLOAT, colour maths). */
    gLevel0[uint2(x, gRow)] = clamp(v, kHistoryMinDb, kHistoryMaxDb);
}
