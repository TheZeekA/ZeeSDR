/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The composite of the post pass (Task 10): reads the R16G16B16A16_FLOAT scene and writes every backbuffer pixel
   opaque (fullscreen_vs, viewport = the whole target), in this order:
     1 scene, plus bloom (ZSR_FEAT_BLOOM), screen-blended: c += gain x bloom x (1 - c), gain 1.0, where bloom is the
       normalised weighted sum of the five upsampled bright-pass levels (tent of level 0); the bright pass keys on the
       waterfall's palette level (scene alpha) with a smoothstep(0.60, 0.85) knee; the result is masked by the pixel's own
       level, x (1 - smoothstep(0.55, 0.80, t_self)), so strong signals keep their hue (fully at t >= 0.80)
     2 every VFO with a width, over spectrum + freq axis + band strip + waterfall: frosted fill
       lerp(base, blur level 2, 0.85) * 0.82 + accent * 0.18 inside [x0, x1), and 1 DIP edge lines at x0 and x1 in the
       accent at alpha 0.9; the lines skip the freq axis (its numbers stay readable), the fill does not
     3 the reference line (1 DIP) of a selected VFO, Warm white at alpha 0.8; a zero-width VFO (x0 == x1) draws only
       this line, in its accent at alpha 0.9 when it isn't selected; neither crosses the freq axis
     4 bandwidth handles: 2 x 24 DIP Warm white pills on both edges, centred vertically in the spectrum (not for a
       locked or zero-width VFO)
     5 band strip (ZSR_FEAT_BAND_STRIP): the column's segment colour at alpha 0.7 x its own alpha
     6 bookmarks (ZSR_FEAT_BOOKMARKS), spectrum only: the column's bookmark colour at alpha 0.5 x its own alpha
     7 time ticks (ZSR_FEAT_TIME_TICKS), waterfall only: white at alpha 0.07 on flagged rows
     8 vignette (ZSR_FEAT_VIGNETTE): over the lowest 20 % of the waterfall, x lerp(1, 0.75, smoothstep)
     9 splitter: 1 DIP Deep #141B33 at the top of the freq axis (when the spectrum is shown)
   A 1 DIP line centred at c covers the pixels whose centre lies in [c - w/2, c + w/2), w = max(1, round(dpi)).
   Packed colours in gCols are 0xRRGGBBAA (the renderer's internal format); 0 alpha means none. */
#include "common.hlsli"

cbuffer CompositeCB : register(b0) {
    float4 gSpectrum;  /* rects in target pixels: x, y, w, h */
    float4 gFreqAxis;
    float4 gBandStrip;
    float4 gWaterfall;
    float2 gTargetSize;
    float gLineW;      /* 1 DIP in whole pixels */
    float gBloomGain;  /* the screen-blend gain divided by the sum of the level weights */
    uint gFeatures;
    uint gVfoCount;
    uint gFlags;       /* 1 bloom valid, 2 frost valid, 4 draw handles */
    uint gColW;        /* gCols: [0, gColW) band colour, [gColW, 2 gColW) bookmark colour, then one tick flag per row */
    float gHandleHalfW;
    float gHandleHalfH;
    float gHandleCy;
    float gPad;
    float4 gTexels;    /* xy: 1 / bloom level 0 size, zw: 1 / frost level 2 size */
    float4 gVfo[32];   /* [2i] = x0, x1, refX, flags (1 selected, 2 locked); [2i + 1] = accent rgb */
};

static const uint kFeatBloom = 0x010;
static const uint kFeatTimeTicks = 0x020;
static const uint kFeatVignette = 0x040;
static const uint kFeatBandStrip = 0x080;
static const uint kFeatBookmarks = 0x100;

Texture2D<float4> gScene : register(t0);
Texture2D<float4> gBloom : register(t1);
Texture2D<float4> gFrost : register(t2);
StructuredBuffer<uint> gCols : register(t3);
SamplerState gLinear : register(s0);

float3 tent(Texture2D<float4> tex, float2 uv, float2 t) {
    float3 s = tex.SampleLevel(gLinear, uv + t * float2(-1, -1), 0).rgb + 2.0 * tex.SampleLevel(gLinear, uv + t * float2(0, -1), 0).rgb +
               tex.SampleLevel(gLinear, uv + t * float2(1, -1), 0).rgb + 2.0 * tex.SampleLevel(gLinear, uv + t * float2(-1, 0), 0).rgb +
               4.0 * tex.SampleLevel(gLinear, uv, 0).rgb + 2.0 * tex.SampleLevel(gLinear, uv + t * float2(1, 0), 0).rgb +
               tex.SampleLevel(gLinear, uv + t * float2(-1, 1), 0).rgb + 2.0 * tex.SampleLevel(gLinear, uv + t * float2(0, 1), 0).rgb +
               tex.SampleLevel(gLinear, uv + t * float2(1, 1), 0).rgb;
    return s / 16.0;
}

bool inRect(float2 p, float4 r) {
    return p.x >= r.x && p.x < r.x + r.z && p.y >= r.y && p.y < r.y + r.w;
}

bool onLine(float px, float c) {
    return px >= c - 0.5 * gLineW && px < c + 0.5 * gLineW;
}

float4 unpackRgba(uint v) {
    return float4((v >> 24) & 0xFF, (v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF) / 255.0;
}

/* Signed distance to a vertical pill of half size (gHandleHalfW, gHandleHalfH) centred at (cx, gHandleCy). */
float pill(float2 p, float cx) {
    float hl = max(gHandleHalfH - gHandleHalfW, 0.0);
    return zsrSegmentDistance(p, float2(cx, gHandleCy - hl), float2(cx, gHandleCy + hl)) - gHandleHalfW;
}

float4 main(FullscreenVsOut i) : SV_Target {
    float2 p = i.pos.xy;
    int2 ip = (int2)floor(p);
    float2 uv = p / gTargetSize;
    float4 scene = gScene.Load(int3(ip, 0));
    float3 c = scene.rgb;
    float tSelf = scene.a; /* the waterfall's palette level here (0 elsewhere) */

    if ((gFeatures & kFeatBloom) != 0 && (gFlags & 1) != 0) {
        float3 b = gBloomGain * tent(gBloom, uv, gTexels.xy);
        /* Self-masked: a pixel that is itself strong keeps its hue (a wide high-t area isn't washed toward white). */
        c += b * saturate(1.0 - c) * (1.0 - smoothstep(0.55, 0.80, tSelf));
    }

    if (p.y >= gSpectrum.y && p.y < gWaterfall.y + gWaterfall.w) {
        /* The edge and reference lines stay out of the freq-axis strip so they never cross its numbers; the frosted
           fill still spans it (Phase 1d, R16). */
        bool inAxis = inRect(p, gFreqAxis);
        /* 2: frosted fill and edges. */
        bool haveFrost = false;
        float3 frost = c;
        for (uint v = 0; v < gVfoCount; ++v) {
            float4 g = gVfo[2 * v];
            float3 acc = gVfo[2 * v + 1].rgb;
            if (g.x == g.y) continue;
            if (p.x >= g.x && p.x < g.y) {
                if (!haveFrost) {
                    frost = (gFlags & 2) != 0 ? tent(gFrost, uv, gTexels.zw) : c;
                    haveFrost = true;
                }
                c = lerp(c, frost, 0.85) * 0.82 + acc * 0.18;
            }
            if (!inAxis && (onLine(p.x, g.x) || onLine(p.x, g.y))) c = lerp(c, acc, 0.9);
        }
        /* 3: reference lines. */
        for (uint v3 = 0; v3 < gVfoCount; ++v3) {
            float4 g = gVfo[2 * v3];
            bool selected = ((uint)g.w & 1) != 0;
            if (!inAxis && (selected || g.x == g.y) && onLine(p.x, g.z))
                c = selected ? lerp(c, kWarmWhite, 0.8) : lerp(c, gVfo[2 * v3 + 1].rgb, 0.9);
        }
        /* 4: bandwidth handles. */
        if ((gFlags & 4) != 0 && gSpectrum.w > 0.0) {
            for (uint v4 = 0; v4 < gVfoCount; ++v4) {
                float4 g = gVfo[2 * v4];
                if (g.x == g.y || ((uint)g.w & 2) != 0) continue;
                float d = min(pill(p, g.x), pill(p, g.y));
                c = lerp(c, kWarmWhite, saturate(0.5 - d));
            }
        }
    }
    /* 5: band strip. */
    if ((gFeatures & kFeatBandStrip) != 0 && inRect(p, gBandStrip) && ip.x < (int)gColW) {
        float4 b = unpackRgba(gCols[(uint)ip.x]);
        c = lerp(c, b.rgb, 0.7 * b.a);
    }
    /* 6: bookmarks. */
    if ((gFeatures & kFeatBookmarks) != 0 && inRect(p, gSpectrum) && ip.x < (int)gColW) {
        float4 b = unpackRgba(gCols[gColW + (uint)ip.x]);
        c = lerp(c, b.rgb, 0.5 * b.a);
    }
    if (inRect(p, gWaterfall)) {
        /* 7: time ticks. */
        if ((gFeatures & kFeatTimeTicks) != 0 && ip.y < (int)gTargetSize.y && gCols[2 * gColW + (uint)ip.y] != 0)
            c = lerp(c, float3(1.0, 1.0, 1.0), 0.07);
        /* 8: vignette. */
        if ((gFeatures & kFeatVignette) != 0) {
            float bottom = gWaterfall.y + gWaterfall.w;
            c *= lerp(1.0, 0.75, smoothstep(bottom - 0.2 * gWaterfall.w, bottom, p.y));
        }
    }
    /* 9: splitter. */
    float sb = gSpectrum.y + gSpectrum.w;
    if (gSpectrum.w > 0.0 && p.y >= sb && p.y < sb + gLineW) c = kDeep;
    return float4(saturate(c), 1.0);
}
