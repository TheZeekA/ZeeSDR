/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The waterfall (Task 7). Drawn with fullscreen_vs into a viewport equal to the waterfall rect.
   Vertical (P8): screen row y shows history coordinate R(y) = head - 1 - y + p, blended linearly between the two
   nearest rows (at p = 1 the newest row is at the top).
   Horizontal (P5, P7): for each contributing row, the pixel's frequency interval is mapped onto the row's columns
   from the row's own centre and span. cpp = columns per pixel picks the pyramid level clamp(floor(log2(cpp)), 0,
   levels - 1). Below one column per pixel level 0 is interpolated linearly; otherwise the level's texels covering
   the pixel interval (at most 3, since 2^L <= cpp < 2^(L+1)) are combined with max (peak) or mean (average).
   Outside a row's band, or on an invalid row, the pixel is Night.
   Colour: t = saturate((dB - min) / (max - min)), t = pow(t, contrast), then the 256-entry LUT (interpolated). */
#include "common.hlsli"

cbuffer WaterfallCB : register(b0) {
    float4 gRect;        /* waterfall rect in target pixels: x, y, w, h */
    float gViewLowHz;    /* frequency at the rect's left edge, relative to the display centre */
    float gHzPerPx;      /* view span / rect width */
    float gCenterDelta;  /* history centre - display centre (Hz); added to every row offset */
    float gP;            /* scroll phase, 0..1 */
    int gHead;           /* newest written row, -1 when empty */
    uint gRows;
    uint gWidth;
    uint gLevels;
    float gMinDb;
    float gInvRangeDb;   /* 1 / (max - min) */
    float gContrast;
    uint gReduction;     /* 0 peak, 1 average */
};

StructuredBuffer<float4> gMeta : register(t0); /* x centre offset (Hz), y span (Hz), z valid */
Texture1D<float4> gLut : register(t1);
Texture2D<float> gL0 : register(t2);
Texture2D<float> gL1 : register(t3);
Texture2D<float> gL2 : register(t4);
Texture2D<float> gL3 : register(t5);
Texture2D<float> gL4 : register(t6);
Texture2D<float> gL5 : register(t7);
Texture2D<float> gL6 : register(t8);
Texture2D<float> gL7 : register(t9);
Texture2D<float> gL8 : register(t10);
Texture2D<float> gL9 : register(t11);
Texture2D<float> gL10 : register(t12);
Texture2D<float> gL11 : register(t13);
Texture2D<float> gL12 : register(t14);
Texture2D<float> gL13 : register(t15);
Texture2D<float> gL14 : register(t16);

/* SM 5.0 can't index a resource array dynamically. */
float loadLevel(uint level, uint x, uint row) {
    int3 p = int3(x, row, 0);
    switch (level) {
        case 0: return gL0.Load(p);
        case 1: return gL1.Load(p);
        case 2: return gL2.Load(p);
        case 3: return gL3.Load(p);
        case 4: return gL4.Load(p);
        case 5: return gL5.Load(p);
        case 6: return gL6.Load(p);
        case 7: return gL7.Load(p);
        case 8: return gL8.Load(p);
        case 9: return gL9.Load(p);
        case 10: return gL10.Load(p);
        case 11: return gL11.Load(p);
        case 12: return gL12.Load(p);
        case 13: return gL13.Load(p);
        default: return gL14.Load(p);
    }
}

/* rgb = the LUT colour, a = t (the palette level after contrast; the post pass keys bloom on it). */
float4 colourOf(float db) {
    float t = saturate((db - gMinDb) * gInvRangeDb);
    t = pow(t, gContrast);
    float u = t * 255.0;
    float i0 = min(floor(u), 254.0);
    float f = u - i0;
    float3 a = gLut.Load(int2((int)i0, 0)).rgb;
    float3 b = gLut.Load(int2((int)i0 + 1, 0)).rgb;
    return float4(lerp(a, b, f), t);
}

/* Colour of the pixel whose left edge is px0 (pixels from the rect's left edge) in the row `age` rows older than
   head. */
float4 rowColour(int age, float px0) {
    if (gHead < 0 || age < 0 || age >= (int)gRows) return float4(kNight, 0.0);
    int r = gHead - age;
    if (r < 0) r += (int)gRows;
    uint row = (uint)r;
    float4 m = gMeta[row];
    if (m.z < 0.5 || !(m.y > 0.0)) return float4(kNight, 0.0);
    float width = (float)gWidth;
    float scale = width / m.y;                  /* columns per Hz */
    float low = m.x + gCenterDelta - 0.5 * m.y; /* row's lower band edge relative to the display centre */
    float cpp = gHzPerPx * scale;
    float c0 = (gViewLowHz - low + px0 * gHzPerPx) * scale;
    float c1 = c0 + cpp;
    float cc = c0 + 0.5 * cpp;
    if (cc < 0.0 || cc >= width) return float4(kNight, 0.0);
    float db;
    if (cpp < 1.0) {
        float u = cc - 0.5;
        float fl = floor(u);
        int i0 = (int)fl;
        uint a = (uint)clamp(i0, 0, (int)gWidth - 1);
        uint b = (uint)clamp(i0 + 1, 0, (int)gWidth - 1);
        db = lerp(loadLevel(0, a, row), loadLevel(0, b, row), u - fl);
    } else {
        /* Up to 3 texels always cover the pixel interval: unclamped, 2^L <= cpp < 2^(L+1) spans at most 3 texels of
           level L. When the clamp to gLevels - 1 bites (cpp >= 2^gLevels), that top level is one texel wide, which
           covers the whole row. WaterfallPass::draw checks this invariant (last level width 1, levels <= 15) on the
           CPU and draws nothing if it doesn't hold. */
        uint level = (uint)clamp((int)floor(log2(cpp)), 0, (int)gLevels - 1);
        float inv = exp2(-(float)level);
        int wl = (int)((gWidth + (1u << level) - 1u) >> level);
        int t0 = clamp((int)floor(max(c0, 0.0) * inv), 0, wl - 1);
        int t1 = clamp((int)ceil(min(c1, width) * inv) - 1, t0, min(t0 + 2, wl - 1));
        float peak = loadLevel(level, (uint)t0, row);
        float sum = peak;
        [unroll] for (int k = 1; k < 3; ++k) {
            if (t0 + k <= t1) {
                float v = loadLevel(level, (uint)(t0 + k), row);
                peak = max(peak, v);
                sum += v;
            }
        }
        db = gReduction == 0 ? peak : sum / (float)(t1 - t0 + 1);
    }
    return colourOf(db);
}

float4 main(FullscreenVsOut i) : SV_Target {
    float px0 = i.pos.x - 0.5 - gRect.x; /* left edge of this pixel, in pixels from the rect's left edge */
    float y = floor(i.pos.y - gRect.y);  /* screen row within the rect, 0 = top */
    float hf = gP - 1.0 - y;             /* R(y) - head */
    float r0 = floor(hf);
    float f = hf - r0;
    int ageOlder = (int)(-r0);
    float4 c = rowColour(ageOlder, px0);
    if (f > 0.0) c = lerp(c, rowColour(ageOlder - 1, px0), f);
    return c; /* alpha = palette level t (0 for empty rows): the scene alpha the bloom bright pass keys on */
}
