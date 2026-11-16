/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Spectrum averaging and peak hold (Task 9), once per FFT frame on the full-resolution frame (R8).
   First frame: avg = new, peak = new. Afterwards avg = alpha * avg + (1 - alpha) * new and
   peak = max(peak - decay * dt, avg). A non-finite bin (-inf from log(0), NaN, +inf) leaves avg unchanged (the peak
   still decays toward it); on the first frame it starts at kHistoryMinDb. Values are clamped to the history range.
   avg and peak are RWStructuredBuffer<float> (read-modify-write on structured buffers is legal on FL 11_0, R13). */
#include "common.hlsli"

cbuffer AccumCB : register(b0) {
    uint gBins;
    float gAlpha;      /* spectrum_averaging, 0..0.95 */
    float gDecayDb;    /* peak_hold_decay_db_s * dt */
    uint gFirst;       /* 1 on the first frame after (re)allocation or a reset */
};

StructuredBuffer<float> gFrame : register(t0);
RWStructuredBuffer<float> gAvg : register(u0);
RWStructuredBuffer<float> gPeak : register(u1);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint b = id.x;
    if (b >= gBins) return;
    float v = gFrame[b];
    bool finite = zsrFiniteBits(v);
    v = clamp(v, kHistoryMinDb, kHistoryMaxDb);
    if (gFirst != 0) {
        float a0 = finite ? v : kHistoryMinDb;
        gAvg[b] = a0;
        gPeak[b] = a0;
        return;
    }
    float a = gAvg[b];
    if (finite) a = gAlpha * a + (1.0 - gAlpha) * v;
    gAvg[b] = a;
    gPeak[b] = max(gPeak[b] - gDecayDb, a);
}
