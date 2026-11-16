/* SPDX-License-Identifier: GPL-3.0-or-later */
/* One reduction-pyramid step (P5) for rows [gRowFirst, gRowFirst + gRowCount): destination texel x combines source
   texels 2x and 2x+1 (max for peak, mean for average; the last texel of an odd-width source stands alone). The
   source level is read through an SRV; only the destination R16_FLOAT UAV is written (R13). */
#include "common.hlsli"

cbuffer PyramidCB : register(b0) {
    uint gSrcWidth;
    uint gDstWidth;
    uint gRowFirst;
    uint gRowCount;
    uint gReduction; /* 0 peak (max), 1 average (mean) */
    uint3 gPad;
};

Texture2D<float> gSrc : register(t0);
RWTexture2D<float> gDst : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint x = id.x;
    if (x >= gDstWidth || id.y >= gRowCount) return;
    uint row = gRowFirst + id.y;
    uint a = 2 * x;
    uint b = min(a + 1, gSrcWidth - 1);
    float va = gSrc.Load(int3(a, row, 0));
    float vb = gSrc.Load(int3(b, row, 0));
    float v = gReduction == 0 ? max(va, vb) : (b == a ? va : 0.5 * (va + vb));
    gDst[uint2(x, row)] = v;
}
