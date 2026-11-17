/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Fills the target with Night (the renderer's clear colour). */
#include "common.hlsli"

float4 main(FullscreenVsOut i) : SV_Target {
    return float4(kNight, 1.0);
}
