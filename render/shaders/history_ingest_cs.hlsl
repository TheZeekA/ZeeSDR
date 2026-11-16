/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Writes one FFT frame into history level 0, row gRow. Column x covers bins [x*bins/width, (x+1)*bins/width): one
   bin when bins == width, several (max for peak, mean for average) when bins > width (P4). Non-finite bins (-inf
   from log(0), NaN, +inf) are left out of the max, the sum and the count; a column with no finite bin is
   kHistoryMinDb (-300 dB). Reads the frame through an SRV and only writes the R16_FLOAT UAV (R13). */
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

/* An exponent test on the bits: fxc may fold isfinite()/isnan() away under IEEE-relaxed optimisation. */
bool finiteBits(float v) {
    return (asuint(v) & 0x7F800000u) != 0x7F800000u;
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint x = id.x;
    if (x >= gWidth) return;
    uint b0 = min(binAt(x), gBins - 1);
    uint b1 = clamp(binAt(x + 1), b0 + 1, gBins);
    float peak = kHistoryMinDb;
    float sum = 0.0;
    uint count = 0;
    for (uint b = b0; b < b1; ++b) {
        float v = gFrame[b];
        if (finiteBits(v)) {
            peak = max(peak, v);
            sum += v;
            ++count;
        }
    }
    float v = count == 0 ? kHistoryMinDb : (gReduction == 0 ? peak : sum / (float)count);
    /* Keep huge values out of the history (R16_FLOAT, colour maths). */
    gLevel0[uint2(x, gRow)] = clamp(v, kHistoryMinDb, kHistoryMaxDb);
}
