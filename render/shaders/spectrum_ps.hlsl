/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The spectrum (Task 9). Drawn with fullscreen_vs into a viewport equal to the spectrum rect; every pixel is written
   opaque, composited in this order:
     background  Night (dark) or #F8FAFC (light, P21)
     grid        1 px lines at the CPU-computed dB-tick rows and frequency-tick columns (gGrid mask), white at alpha
                 0.06 (dark) or black at 0.08 (light)
     persistence (ZSR_FEAT_PERSISTENCE) density through the LUT with alpha saturate(density); replaces the fill
     fill        (ZSR_FEAT_FILL) below the line: the LUT colour of the pixel's own dB level, alpha 0.55 at the line
                 fading to 0.15 at the bottom
     glow        (ZSR_FEAT_GLOW) line colour at alpha 0.35 * exp(-(d / 6 DIP)^2)
     peak hold   (ZSR_FEAT_PEAK_HOLD) 1 DIP, Warm white at alpha 0.5 (dark) or #475569 at 0.6 (light), from peakMax
     line        1.5 DIP, Signal cyan #22D3EE (dark) or #0E7490 (light), from max (peak) or mean (average)
   d is the distance from the pixel centre to the polyline through the neighbouring columns (x - 1, x, x + 1), whose
   points sit at the column centres. Coverage of a line of half width w is saturate(w + 0.5 - d).
   y of a dB value: (hi - dB) * pxPerDb, where [lo, hi] is the P22 range. */
#include "common.hlsli"

cbuffer SpectrumCB : register(b0) {
    float4 gRect;       /* spectrum rect in target pixels: x, y, w, h */
    float4 gBg;         /* rgb */
    float4 gLineCol;    /* rgb */
    float4 gGridCol;    /* rgb, a = alpha */
    float4 gPeakCol;    /* rgb, a = alpha */
    float gHiDb;        /* top of the P22 range */
    float gPxPerDb;     /* rect height / (hi - lo) */
    float gMinDb;       /* active levels, for the LUT */
    float gInvLevelDb;  /* 1 / (max - min) */
    float gHalfLine;    /* 0.75 DIP in px */
    float gGlowSigma;   /* 6 DIP in px */
    float gHalfPeak;    /* 0.5 DIP in px */
    float gPad0;
    uint gFeatures;
    uint gReduction;
    uint gCols;         /* valid columns (0 = no trace) */
    uint gPad1;
    uint gGridW;        /* gGrid[0, gGridW) = column flags, gGrid[gGridW, gGridW + gGridH) = row flags */
    uint gGridH;
    uint gPersistW;
    uint gPersistH;
};

static const uint kFeatGlow = 0x001;
static const uint kFeatFill = 0x002;
static const uint kFeatPeakHold = 0x004;
static const uint kFeatPersistence = 0x008;

StructuredBuffer<float4> gColumns : register(t0);
Texture1D<float4> gLut : register(t1);
StructuredBuffer<float> gGrid : register(t2);
Texture2D<float> gDensity : register(t3);

float3 lutColour(float t) {
    float u = saturate(t) * 255.0;
    float i0 = min(floor(u), 254.0);
    float f = u - i0;
    return lerp(gLut.Load(int2((int)i0, 0)).rgb, gLut.Load(int2((int)i0 + 1, 0)).rgb, f);
}

float yOf(float db) { return (gHiDb - db) * gPxPerDb; }

float4 main(FullscreenVsOut i) : SV_Target {
    float2 p = i.pos.xy - gRect.xy; /* pixel centre, rect-local */
    int xi = (int)floor(p.x);
    int yi = (int)floor(p.y);
    float3 c = gBg.rgb;

    bool gridX = xi >= 0 && xi < (int)gGridW && gGrid[(uint)xi] > 0.5;
    bool gridY = yi >= 0 && yi < (int)gGridH && gGrid[gGridW + (uint)yi] > 0.5;
    if (gridX || gridY) c = lerp(c, gGridCol.rgb, gGridCol.a);

    if (gCols > 0) {
        int last = (int)gCols - 1;
        int i1 = clamp(xi, 0, last);
        int i0 = max(i1 - 1, 0);
        int i2 = min(i1 + 1, last);
        float4 ca = gColumns[(uint)i0], cb = gColumns[(uint)i1], cc = gColumns[(uint)i2];
        float2 A = float2(i0 + 0.5, yOf(zsrColumnValue(ca, gReduction)));
        float2 B = float2(i1 + 0.5, yOf(zsrColumnValue(cb, gReduction)));
        float2 C = float2(i2 + 0.5, yOf(zsrColumnValue(cc, gReduction)));
        float d = min(zsrSegmentDistance(p, A, B), zsrSegmentDistance(p, B, C));

        if ((gFeatures & kFeatPersistence) != 0) {
            float dens = 0.0;
            if (xi >= 0 && yi >= 0 && xi < (int)gPersistW && yi < (int)gPersistH) dens = gDensity.Load(int3(xi, yi, 0));
            c = lerp(c, lutColour(saturate(dens)), saturate(dens));
        } else if ((gFeatures & kFeatFill) != 0) {
            /* The line's y at this pixel's centre (linear between the column centres). */
            float yl = p.x < B.x ? lerp(A.y, B.y, saturate((p.x - A.x) / max(B.x - A.x, 1e-3)))
                                 : lerp(B.y, C.y, saturate((p.x - B.x) / max(C.x - B.x, 1e-3)));
            if (p.y > yl) {
                float db = gHiDb - p.y / gPxPerDb;
                float rectH = gRect.w; /* float4 rect: .w is the height */
                float a = lerp(0.55, 0.15, saturate((p.y - yl) / max(rectH - yl, 1.0)));
                c = lerp(c, lutColour((db - gMinDb) * gInvLevelDb), a);
            }
        }
        if ((gFeatures & kFeatGlow) != 0) {
            float r = d / gGlowSigma;
            c = lerp(c, gLineCol.rgb, 0.35 * exp(-r * r));
        }
        if ((gFeatures & kFeatPeakHold) != 0) {
            float2 PA = float2(A.x, yOf(ca.w)), PB = float2(B.x, yOf(cb.w)), PC = float2(C.x, yOf(cc.w));
            float dp = min(zsrSegmentDistance(p, PA, PB), zsrSegmentDistance(p, PB, PC));
            c = lerp(c, gPeakCol.rgb, gPeakCol.a * saturate(gHalfPeak + 0.5 - dp));
        }
        c = lerp(c, gLineCol.rgb, saturate(gHalfLine + 0.5 - d));
    }
    return float4(c, 0.0); /* alpha 0: the scene alpha is the waterfall's palette level, which keys bloom (the
                              spectrum has its own glow); composite writes the backbuffer opaque */
}
