/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Spectrum averaging and peak hold (Task 9), once per FFT frame on the full-resolution frame (R8).
   Per bin: the first finite value seeds it (avg = peak = new). Afterwards avg = alpha * avg + (1 - alpha) * new and
   peak = max(peak - decay * dt, avg). A non-finite bin (-inf from log(0), NaN, +inf) leaves avg unchanged (the peak
   still decays toward it); a bin that has never been finite holds kUnseeded and is shown as kHistoryMinDb. Values are
   clamped to the history range. avg and peak are RWStructuredBuffer<float> (read-modify-write on structured buffers is
   legal on FL 11_0, R13).
   Each thread group covers one 64-bin block and also writes the block level gBlocks[block] (SpectrumBlock: max avg, min
   avg, sum avg and max peak over the block's seeded bins, and their count; unseeded bins are left out, final review
   item 13). spectrum_columns_cs combines whole blocks and reads raw bins only at a column's two partial ends (fix round
   1, I1). */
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
RWStructuredBuffer<SpectrumBlock> gBlocks : register(u2);

groupshared float4 sBlock[kSpectrumBlock];
groupshared float sCount[kSpectrumBlock];

[numthreads(kSpectrumBlock, 1, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 gid : SV_GroupID, uint gi : SV_GroupIndex) {
    uint b = id.x;
    float4 mine = float4(kHistoryMinDb, kHistoryMaxDb, 0.0, kHistoryMinDb); /* neutral: past the end or unseeded */
    float count = 0.0;
    if (b < gBins) {
        float v = gFrame[b];
        bool finite = zsrFiniteBits(v);
        v = clamp(v, kHistoryMinDb, kHistoryMaxDb);
        float a = gFirst != 0 ? kUnseeded : gAvg[b];
        float p = gFirst != 0 ? kUnseeded : gPeak[b];
        if (finite) {
            if (a <= kUnseeded) {
                a = v;
                p = v;
            } else {
                a = gAlpha * a + (1.0 - gAlpha) * v;
            }
        }
        if (a > kUnseeded) p = max(p - gDecayDb, a);
        gAvg[b] = a;
        gPeak[b] = p;
        if (a > kUnseeded) {
            float ad = zsrDisplayDb(a);
            mine = float4(ad, ad, ad, zsrDisplayDb(p));
            count = 1.0;
        }
    }
    sBlock[gi] = mine;
    sCount[gi] = count;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint s = kSpectrumBlock / 2; s > 0; s >>= 1) {
        if (gi < s) {
            float4 o = sBlock[gi + s];
            float4 m = sBlock[gi];
            sBlock[gi] = float4(max(m.x, o.x), min(m.y, o.y), m.z + o.z, max(m.w, o.w));
            sCount[gi] += sCount[gi + s];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (gi == 0) {
        SpectrumBlock blk;
        blk.v = sBlock[0];
        blk.n = float4(sCount[0], 0.0, 0.0, 0.0);
        gBlocks[gid.x] = blk;
    }
}
