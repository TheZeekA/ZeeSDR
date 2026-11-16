/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Phosphor persistence (Task 9), once per FFT frame while ZSR_FEAT_PERSISTENCE is on: every texel of the R32_FLOAT
   density texture (the size of the spectrum rect) is multiplied by 0.92, and 0.125 * coverage is added along the
   current trace. Coverage is that of the spectrum line: saturate(halfWidth + 0.5 - d), d the distance from the texel
   centre to the polyline through the neighbouring columns (x - 1, x, x + 1). Read-modify-write is legal because the
   UAV is R32_FLOAT (typed UAV loads on FL 11_0, R13). */
#include "common.hlsli"

cbuffer PersistenceCB : register(b0) {
    uint gW;
    uint gH;
    uint gCols;
    uint gReduction;
    float gHiDb;       /* top of the P22 range */
    float gPxPerDb;    /* rect height / (hi - lo) */
    float gHalfWidth;  /* half the line width, px */
    float gPad;
};

StructuredBuffer<float4> gColumns : register(t0);
RWTexture2D<float> gDensity : register(u0);

float2 colPoint(int i) {
    float v = zsrColumnValue(gColumns[(uint)i], gReduction);
    return float2((float)i + 0.5, (gHiDb - v) * gPxPerDb);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= gW || id.y >= gH) return;
    float cov = 0.0;
    if (gCols > 0) {
        int last = (int)gCols - 1;
        int x = min((int)id.x, last);
        float2 p = float2((float)id.x + 0.5, (float)id.y + 0.5);
        float2 a = colPoint(max(x - 1, 0)), b = colPoint(x), c = colPoint(min(x + 1, last));
        float d = min(zsrSegmentDistance(p, a, b), zsrSegmentDistance(p, b, c));
        cov = saturate(gHalfWidth + 0.5 - d);
    }
    gDensity[id.xy] = gDensity[id.xy] * 0.92 + 0.125 * cov;
}
