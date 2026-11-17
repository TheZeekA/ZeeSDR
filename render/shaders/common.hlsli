/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared shader definitions. Brand colours (spec §10), sRGB-encoded, 0..1. */
#ifndef ZSR_COMMON_HLSLI
#define ZSR_COMMON_HLSLI

static const float3 kNight       = float3(11.0 / 255.0, 16.0 / 255.0, 32.0 / 255.0);     /* #0B1020 */
static const float3 kDeep        = float3(20.0 / 255.0, 27.0 / 255.0, 51.0 / 255.0);     /* #141B33 */
static const float3 kSignalCyan  = float3(34.0 / 255.0, 211.0 / 255.0, 238.0 / 255.0);   /* #22D3EE */
static const float3 kViolet      = float3(139.0 / 255.0, 92.0 / 255.0, 246.0 / 255.0);   /* #8B5CF6 */
static const float3 kMagenta     = float3(244.0 / 255.0, 114.0 / 255.0, 182.0 / 255.0);  /* #F472B6 */
static const float3 kWarmWhite   = float3(255.0 / 255.0, 247.0 / 255.0, 237.0 / 255.0);  /* #FFF7ED */

/* Raw dB values are clamped to this range when they enter the history (R16_FLOAT holds them exactly enough). */
static const float kHistoryMinDb = -300.0;
static const float kHistoryMaxDb = 300.0;

/* An exponent test on the bits: fxc may fold isfinite()/isnan() away under IEEE-relaxed optimisation. */
bool zsrFiniteBits(float v) {
    return (asuint(v) & 0x7F800000u) != 0x7F800000u;
}

/* Distance from p to the segment ab (a point when a == b). */
float zsrSegmentDistance(float2 p, float2 a, float2 b) {
    float2 ab = b - a;
    float l2 = dot(ab, ab);
    float t = l2 > 0.0 ? saturate(dot(p - a, ab) / l2) : 0.0;
    return length(p - (a + t * ab));
}

/* Spectrum accumulators: the block size of the block level, and the marker of a bin that has never been finite. */
#define kSpectrumBlock 64
static const float kUnseeded = -1.0e30;
/* One block-level entry (spectrum_accum_cs writes, spectrum_columns_cs reads): v = (max avg, min avg, sum avg, max peak)
   over the block's seeded bins (unseeded: neutral elements), n.x = how many bins are seeded (final review item 13). */
struct SpectrumBlock {
    float4 v;
    float4 n;
};
/* The value a spectrum accumulator is shown as (an unseeded bin is kHistoryMinDb). */
float zsrDisplayDb(float v) {
    return max(v, kHistoryMinDb);
}

/* The spectrum's dB value of a column float4(max, min, mean, peakMax): max for peak reduction (0), mean for average. */
float zsrColumnValue(float4 c, uint reduction) {
    return reduction == 0 ? c.x : c.z;
}

struct FullscreenVsOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0; /* 0,0 = top-left of the target */
};

#endif /* ZSR_COMMON_HLSLI */
