/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Full-screen triangle from SV_VertexID (Draw(3, 0), no vertex buffer, no input layout). */
#include "common.hlsli"

FullscreenVsOut main(uint id : SV_VertexID) {
    FullscreenVsOut o;
    float2 uv = float2((id << 1) & 2, id & 2); /* (0,0) (2,0) (0,2) */
    o.uv = uv;
    o.pos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    return o;
}
