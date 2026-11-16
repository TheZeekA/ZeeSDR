/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The blur chain of the post pass (Task 10), drawn with fullscreen_vs into a viewport equal to the destination level.
   Entry points (one fxc compile each):
     down        13-tap downsample (Jimenez 2014) through the linear sampler: the 4 inner taps at +-1 source texel
                 weigh 0.5, the 9 outer taps at 0 / +-2 form four 2 x 2 boxes of 0.125 each.
     downBright  the same 13 taps for the first bloom level, but every source texel passes the bright pass
                 (colour x smoothstep(gKnee.x, gKnee.y, t), where t is the waterfall's palette level stored in the scene
                 alpha; the spectrum and empty areas carry t = 0) BEFORE filtering, so a thin
                 bright line is not averaged below the threshold by the bilinear taps. The taps sit on source texel
                 corners, so each is the mean of the 4 bright-passed texels around its corner (6 x 6 loads).
     up          3 x 3 tent upsample (1 2 1 / 2 4 2 / 1 2 1, /16) of the smaller level, added onto the destination by
                 the blend state: dest = dest x w(dest level) + gScale x tent, so with gScale = w(4) on the first up
                 pass level 0 ends as the weighted sum of the five levels (weights 1, 1.2, 1.4, 1.6, 1.8). */
#include "common.hlsli"

cbuffer BlurCB : register(b0) {
    float2 gSrcTexel; /* 1 / source size */
    float2 gSrcSize;  /* source size in texels */
    float2 gKnee;     /* downBright: the smoothstep knee on the palette level t (0.60, 0.85) */
    float gScale;     /* up: multiplies the upsampled colour (the coarsest level's weight on the first up pass) */
    float gPad;
};

Texture2D<float4> gSrc : register(t0);
SamplerState gLinear : register(s0);

float3 S(float2 uv) {
    return gSrc.SampleLevel(gLinear, uv, 0).rgb;
}

float3 thirteenTap(float3 a, float3 b, float3 c, float3 d, float3 e, float3 f, float3 g, float3 h, float3 k,
                   float3 j, float3 l, float3 m, float3 n) {
    /* a b c / d e f / g h k on the +-2 grid; j l / m n on the +-1 grid. */
    return e * 0.125 + (a + c + g + k) * 0.03125 + (b + d + f + h) * 0.0625 + (j + l + m + n) * 0.125;
}

float4 down(FullscreenVsOut i) : SV_Target {
    float2 uv = i.uv;
    float2 t = gSrcTexel;
    float3 r = thirteenTap(S(uv + t * float2(-2, -2)), S(uv + t * float2(0, -2)), S(uv + t * float2(2, -2)),
                           S(uv + t * float2(-2, 0)), S(uv), S(uv + t * float2(2, 0)),
                           S(uv + t * float2(-2, 2)), S(uv + t * float2(0, 2)), S(uv + t * float2(2, 2)),
                           S(uv + t * float2(-1, -1)), S(uv + t * float2(1, -1)), S(uv + t * float2(-1, 1)),
                           S(uv + t * float2(1, 1)));
    return float4(r, 1.0);
}

float3 bright(int2 p) {
    p = clamp(p, int2(0, 0), int2(gSrcSize) - 1);
    float4 v = gSrc.Load(int3(p, 0));
    return v.rgb * smoothstep(gKnee.x, gKnee.y, v.a);
}

float4 downBright(FullscreenVsOut i) : SV_Target {
    /* The destination texel centre in source coordinates is a texel corner c; texel index c + o covers [c+o, c+o+1). */
    int2 c = (int2)round(i.uv * gSrcSize);
    float3 B[6][6];
    [unroll] for (int y = 0; y < 6; ++y) {
        [unroll] for (int x = 0; x < 6; ++x) B[y][x] = bright(c + int2(x - 3, y - 3));
    }
    /* The bilinear tap at corner c + (ox, oy) averages texels c + o - 1 and c + o: indices o + 2 and o + 3. */
#define TAP(ox, oy) (0.25 * (B[(oy) + 2][(ox) + 2] + B[(oy) + 2][(ox) + 3] + B[(oy) + 3][(ox) + 2] + B[(oy) + 3][(ox) + 3]))
    float3 r = thirteenTap(TAP(-2, -2), TAP(0, -2), TAP(2, -2), TAP(-2, 0), TAP(0, 0), TAP(2, 0), TAP(-2, 2),
                           TAP(0, 2), TAP(2, 2), TAP(-1, -1), TAP(1, -1), TAP(-1, 1), TAP(1, 1));
#undef TAP
    return float4(r, 1.0);
}

float4 up(FullscreenVsOut i) : SV_Target {
    float2 uv = i.uv;
    float2 t = gSrcTexel;
    float3 s = S(uv + t * float2(-1, -1)) + 2.0 * S(uv + t * float2(0, -1)) + S(uv + t * float2(1, -1)) +
               2.0 * S(uv + t * float2(-1, 0)) + 4.0 * S(uv) + 2.0 * S(uv + t * float2(1, 0)) +
               S(uv + t * float2(-1, 1)) + 2.0 * S(uv + t * float2(0, 1)) + S(uv + t * float2(1, 1));
    return float4(s * (gScale / 16.0), 1.0);
}
