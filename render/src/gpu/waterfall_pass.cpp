// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/clock.h"
#include "gpu/waterfall_pass.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "g_fullscreen_vs.h"
#include "g_waterfall_ps.h"

namespace zsr::gpu {

namespace {

// cbuffer WaterfallCB (waterfall_ps.hlsl).
struct WaterfallCb {
    float rect[4];
    float viewLowHz, hzPerPx, centerDelta, p;
    int32_t head;
    uint32_t rows, width, levels;
    float minDb, invRangeDb, contrast;
    uint32_t reduction;
};
static_assert(sizeof(WaterfallCb) == 64, "cbuffer WaterfallCB layout");

constexpr int kMaxShaderLevels = 15;  // gL0 .. gL14 in waterfall_ps.hlsl (16384 .. 1)
constexpr UINT kLevelSlot = 2;        // t2 .. t16
constexpr UINT kSlots = kLevelSlot + kMaxShaderLevels;

}  // namespace

float scrollPhase(const History& h, int64_t nowNs) {
    const int64_t last = h.rowTimestampNs(0);
    if (last == kNoRowTimestamp) return 1.0f;
    const double interval = h.rowIntervalSec();
    if (!(interval > 0)) return 1.0f;
    const double p = static_cast<double>(satSubNs(nowNs, last)) / (interval * 1e9);
    return static_cast<float>(std::clamp(p, 0.0, 1.0));
}

HRESULT createLutTexture(ID3D11Device* dev, const std::array<uint32_t, 256>& lut,
                         Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& out) {
    out.Reset();
    if (!dev) return E_INVALIDARG;
    // buildLut entries are 0xAABBGGRR (R in the low byte); R8G8B8A8_UNORM wants the bytes R, G, B, A in memory.
    // Written byte by byte so the conversion doesn't depend on host byte order.
    uint8_t bytes[256 * 4];
    for (size_t i = 0; i < 256; ++i) {
        const uint32_t v = lut[i];
        bytes[i * 4 + 0] = static_cast<uint8_t>(v & 0xFFu);          // R
        bytes[i * 4 + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);   // G
        bytes[i * 4 + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);  // B
        bytes[i * 4 + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);  // A
    }
    D3D11_TEXTURE1D_DESC d{};
    d.Width = 256;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{bytes, sizeof bytes, 0};
    Microsoft::WRL::ComPtr<ID3D11Texture1D> tex;
    HRESULT hr = dev->CreateTexture1D(&d, &init, &tex);
    if (SUCCEEDED(hr)) hr = dev->CreateShaderResourceView(tex.Get(), nullptr, &out);
    return hr;
}

HRESULT WaterfallPass::init(ID3D11Device* dev) {
    vs_.Reset();
    ps_.Reset();
    cb_.Reset();
    if (!dev) return E_INVALIDARG;
    HRESULT hr = dev->CreateVertexShader(g_fullscreen_vs, sizeof g_fullscreen_vs, nullptr, &vs_);
    if (SUCCEEDED(hr)) hr = dev->CreatePixelShader(g_waterfall_ps, sizeof g_waterfall_ps, nullptr, &ps_);
    if (SUCCEEDED(hr)) {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = sizeof(WaterfallCb);
        d.Usage = D3D11_USAGE_DYNAMIC;
        d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        hr = dev->CreateBuffer(&d, nullptr, &cb_);
    }
    if (FAILED(hr)) {
        vs_.Reset();
        ps_.Reset();
        cb_.Reset();
    }
    return hr;
}

void WaterfallPass::draw(ID3D11DeviceContext* ctx, const History& h, const View& view, double bandCenterHz,
                         const Rect& wf, float minDb, float maxDb, float contrast, ID3D11ShaderResourceView* lut,
                         int64_t nowNs) {
    if (!ctx || !ps_ || !lut || h.head() < 0 || h.levels() == 0 || !h.rowMeta()) return;
    if (!(wf.w >= 1.0f) || !(wf.h >= 1.0f) || !(view.spanHz > 0)) return;
    // waterfall_ps combines at most 3 texels of a level, which covers any pixel only if the pyramid reaches a
    // one-texel level within the shader's 15 level slots (see the comment in waterfall_ps.hlsl).
    if (h.levels() > kMaxShaderLevels || h.levelWidth(h.levels() - 1) != 1) {
        OutputDebugStringA("zeesdr_render: history pyramid does not end in a 1-texel level; waterfall not drawn\n");
        return;
    }

    WaterfallCb c{};
    c.rect[0] = wf.x;
    c.rect[1] = wf.y;
    c.rect[2] = wf.w;
    c.rect[3] = wf.h;
    c.viewLowHz = static_cast<float>(view.offsetHz - view.spanHz / 2);
    c.hzPerPx = static_cast<float>(view.spanHz / wf.w);
    c.centerDelta = static_cast<float>(h.center() - bandCenterHz);
    c.p = scrollPhase(h, nowNs);
    c.head = static_cast<int32_t>(h.head());
    c.rows = h.rows();
    c.width = h.width();
    c.levels = static_cast<uint32_t>(std::min(h.levels(), kMaxShaderLevels));
    c.minDb = minDb;
    c.invRangeDb = maxDb > minDb ? 1.0f / (maxDb - minDb) : 1.0f;
    c.contrast = contrast > 0 ? contrast : 1.0f;
    c.reduction = static_cast<uint32_t>(h.reduction());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    std::memcpy(m.pData, &c, sizeof c);
    ctx->Unmap(cb_.Get(), 0);

    ID3D11ShaderResourceView* srvs[kSlots] = {};
    srvs[0] = h.rowMeta();
    srvs[1] = lut;
    for (int i = 0; i < static_cast<int>(c.levels); ++i) srvs[kLevelSlot + i] = h.level(i);

    D3D11_VIEWPORT vp{};
    vp.TopLeftX = wf.x;
    vp.TopLeftY = wf.y;
    vp.Width = wf.w;
    vp.Height = wf.h;
    vp.MaxDepth = 1.0f;
    ctx->RSSetViewports(1, &vp);
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs_.Get(), nullptr, 0);
    ctx->PSSetShader(ps_.Get(), nullptr, 0);
    ID3D11Buffer* cb = cb_.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ctx->PSSetShaderResources(0, kSlots, srvs);
    ctx->Draw(3, 0);

    // The history levels are UAVs in the next ingest: don't leave them bound as SRVs.
    ID3D11ShaderResourceView* nulls[kSlots] = {};
    ctx->PSSetShaderResources(0, kSlots, nulls);
}

}  // namespace zsr::gpu
