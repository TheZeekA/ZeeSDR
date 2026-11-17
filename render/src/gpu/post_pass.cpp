// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/post_pass.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "g_blur_down_bright_ps.h"
#include "g_blur_down_ps.h"
#include "g_blur_up_ps.h"
#include "g_composite_ps.h"
#include "g_fullscreen_vs.h"
#include "gpu/constants.h"

namespace zsr::gpu {

namespace {

// cbuffer BlurCB (blur_ps.hlsl).
struct BlurCb {
    float srcTexel[2], srcSize[2];
    float knee[2], scale, pad;
};
// cbuffer CompositeCB (composite_ps.hlsl).
struct CompositeCb {
    float spectrum[4], freqAxis[4], bandStrip[4], waterfall[4];
    float targetSize[2], lineW, bloomGain;
    uint32_t features, vfoCount, flags, colW;
    float handleHalfW, handleHalfH, handleCy, pad;
    float texels[4];
    float vfo[2 * kMaxVfoBands][4];
};
static_assert(sizeof(BlurCb) == 32, "cbuffer BlurCB layout");
static_assert(sizeof(CompositeCb) == 640, "cbuffer CompositeCB layout");

constexpr uint32_t kFlagBloom = 1, kFlagFrost = 2, kFlagHandles = 4;
constexpr DXGI_FORMAT kSceneFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr DXGI_FORMAT kChainFormat = DXGI_FORMAT_R11G11B10_FLOAT;

// Handle metrics in DIP (2 x 24 pills).
constexpr float kHandleWidthDip = 2.0f;
constexpr float kHandleHeightDip = 24.0f;

void rect4(const Rect& r, float out[4]) {
    out[0] = r.x;
    out[1] = r.y;
    out[2] = r.w;
    out[3] = r.h;
}

// 0xRRGGBBAA -> float RGB (sRGB-encoded, as stored in the UNORM target).
void rgb3(uint32_t rrggbbaa, float out[4]) {
    out[0] = static_cast<float>((rrggbbaa >> 24) & 0xFFu) / 255.0f;
    out[1] = static_cast<float>((rrggbbaa >> 16) & 0xFFu) / 255.0f;
    out[2] = static_cast<float>((rrggbbaa >> 8) & 0xFFu) / 255.0f;
    out[3] = 0.0f;
}

int chainDim(int full, int level) {
    const int d = 1 << (level + 1);
    return std::max(1, (full + d - 1) / d);
}

// The whole-pixel width of a 1 DIP line.
float lineWidthPx(float dpiScale) {
    const float s = std::isfinite(dpiScale) && dpiScale > 0 ? dpiScale : 1.0f;
    return std::max(1.0f, std::round(s));
}

// Pixel columns whose centre lies in [lo, hi), clipped to [0, n).
bool columnRange(double lo, double hi, int n, int& first, int& last) {
    if (!(hi > lo) || n <= 0) return false;
    lo = std::clamp(lo, -2.0, static_cast<double>(n) + 2.0);
    hi = std::clamp(hi, -2.0, static_cast<double>(n) + 2.0);
    first = std::max(0, static_cast<int>(std::ceil(lo - 0.5)));
    last = std::min(n - 1, static_cast<int>(std::ceil(hi - 0.5)) - 1);
    return first <= last;
}

}  // namespace

double timeTickIntervalSec(double rowIntervalSec, float dpiScale) {
    static constexpr double kSteps[] = {0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600};
    if (!std::isfinite(rowIntervalSec) || !(rowIntervalSec > 0) || !std::isfinite(dpiScale) || !(dpiScale > 0))
        return 3600.0;
    const double minSec = 80.0 * static_cast<double>(dpiScale) * rowIntervalSec;
    for (double s : kSteps)
        if (s >= minSec * (1.0 - 1e-9)) return s;
    return 3600.0;
}

HRESULT PostPass::init(ID3D11Device* dev) {
    *this = PostPass{};
    if (!dev) return E_INVALIDARG;
    HRESULT hr = dev->CreateVertexShader(g_fullscreen_vs, sizeof g_fullscreen_vs, nullptr, &vs_);
    if (SUCCEEDED(hr)) hr = dev->CreatePixelShader(g_blur_down_ps, sizeof g_blur_down_ps, nullptr, &downPs_);
    if (SUCCEEDED(hr))
        hr = dev->CreatePixelShader(g_blur_down_bright_ps, sizeof g_blur_down_bright_ps, nullptr, &downBrightPs_);
    if (SUCCEEDED(hr)) hr = dev->CreatePixelShader(g_blur_up_ps, sizeof g_blur_up_ps, nullptr, &upPs_);
    if (SUCCEEDED(hr)) hr = dev->CreatePixelShader(g_composite_ps, sizeof g_composite_ps, nullptr, &compositePs_);
    auto makeCb = [&](UINT size, Microsoft::WRL::ComPtr<ID3D11Buffer>& out) {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = size;
        d.Usage = D3D11_USAGE_DYNAMIC;
        d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        return dev->CreateBuffer(&d, nullptr, &out);
    };
    if (SUCCEEDED(hr)) hr = makeCb(sizeof(BlurCb), blurCb_);
    if (SUCCEEDED(hr)) hr = makeCb(sizeof(CompositeCb), compCb_);
    if (SUCCEEDED(hr)) {
        D3D11_SAMPLER_DESC s{};
        s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        s.MaxLOD = D3D11_FLOAT32_MAX;
        hr = dev->CreateSamplerState(&s, &linear_);
    }
    if (SUCCEEDED(hr)) {
        D3D11_BLEND_DESC b{};
        b.RenderTarget[0].BlendEnable = TRUE;
        b.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        b.RenderTarget[0].DestBlend = D3D11_BLEND_BLEND_FACTOR;  // dest x the level weight (the blend factor)
        b.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        b.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        b.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
        b.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        b.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        hr = dev->CreateBlendState(&b, &additive_);
    }
    if (SUCCEEDED(hr)) {
        D3D11_BLEND_DESC b{};
        b.RenderTarget[0].BlendEnable = FALSE;
        b.RenderTarget[0].RenderTargetWriteMask =
            D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
        hr = dev->CreateBlendState(&b, &rgbOnly_);
    }
    if (FAILED(hr)) {
        *this = PostPass{};
        return hr;
    }
    dev_ = dev;
    return S_OK;
}

HRESULT PostPass::makeLevel(DXGI_FORMAT fmt, int w, int h, Level& out) {
    out = Level{};
    D3D11_TEXTURE2D_DESC d{};
    d.Width = static_cast<UINT>(w);
    d.Height = static_cast<UINT>(h);
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = fmt;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    HRESULT hr = dev_->CreateTexture2D(&d, nullptr, &out.tex);
    if (SUCCEEDED(hr)) hr = dev_->CreateRenderTargetView(out.tex.Get(), nullptr, &out.rtv);
    if (SUCCEEDED(hr)) hr = dev_->CreateShaderResourceView(out.tex.Get(), nullptr, &out.srv);
    if (FAILED(hr)) {
        out = Level{};
        return hr;
    }
    out.w = w;
    out.h = h;
    return S_OK;
}

void PostPass::releaseTargets() {
    scene_ = Level{};
    for (Level& l : bloom_) l = Level{};
    for (Level& l : frost_) l = Level{};
    w_ = h_ = 0;
    bloomValid_ = frostValid_ = false;
}

HRESULT PostPass::ensure(ID3D11Device* dev, int w, int h) {
    if (!dev || dev != dev_.Get() || !compositePs_) return E_FAIL;
    w = std::clamp(w, 1, kMaxTargetDim);
    h = std::clamp(h, 1, kMaxTargetDim);
    if (scene_.tex && w == w_ && h == h_) return S_OK;
    if (w == failedW_ && h == failedH_) return E_OUTOFMEMORY;  // M1: failed at this size; wait for another size
    releaseTargets();
    HRESULT hr = makeLevel(kSceneFormat, w, h, scene_);
    for (int i = 0; SUCCEEDED(hr) && i < kBloomLevels; ++i)
        hr = makeLevel(kChainFormat, chainDim(w, i), chainDim(h, i), bloom_[static_cast<size_t>(i)]);
    for (int i = 0; SUCCEEDED(hr) && i < kFrostLevels; ++i)
        hr = makeLevel(kChainFormat, chainDim(w, i), chainDim(h, i), frost_[static_cast<size_t>(i)]);
    if (SUCCEEDED(hr)) hr = ensureColumns(static_cast<uint32_t>(2 * w + h));
    if (FAILED(hr)) {
        releaseTargets();
        failedW_ = w;
        failedH_ = h;
        return hr;
    }
    w_ = w;
    h_ = h;
    failedW_ = failedH_ = 0;
    return S_OK;
}

HRESULT PostPass::ensureColumns(uint32_t count) {
    if (colBuf_ && colCap_ >= count) return S_OK;
    colBuf_.Reset();
    colSrv_.Reset();
    colCap_ = 0;
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = count * sizeof(uint32_t);
    d.Usage = D3D11_USAGE_DYNAMIC;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    d.StructureByteStride = sizeof(uint32_t);
    HRESULT hr = dev_->CreateBuffer(&d, nullptr, &colBuf_);
    if (SUCCEEDED(hr)) hr = dev_->CreateShaderResourceView(colBuf_.Get(), nullptr, &colSrv_);
    if (FAILED(hr)) {
        colBuf_.Reset();
        colSrv_.Reset();
        return hr;
    }
    colCap_ = count;
    return S_OK;
}

bool PostPass::writeCb(ID3D11DeviceContext* ctx, ID3D11Buffer* cb, const void* data, size_t size) {
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
    std::memcpy(m.pData, data, size);
    ctx->Unmap(cb, 0);
    return true;
}

bool PostPass::pass(ID3D11DeviceContext* ctx, ID3D11PixelShader* ps, const Level& dst, const Level& src,
                    float destWeight, float scale) {
    BlurCb c{};
    c.srcTexel[0] = 1.0f / static_cast<float>(src.w);
    c.srcTexel[1] = 1.0f / static_cast<float>(src.h);
    c.srcSize[0] = static_cast<float>(src.w);
    c.srcSize[1] = static_cast<float>(src.h);
    c.knee[0] = kBloomKneeLo;
    c.knee[1] = kBloomKneeHi;
    c.scale = scale;
    if (!writeCb(ctx, blurCb_.Get(), &c, sizeof c)) return false;
    ID3D11RenderTargetView* rtv = dst.rtv.Get();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    const float factor[4] = {destWeight, destWeight, destWeight, destWeight};
    ctx->OMSetBlendState(destWeight >= 0 ? additive_.Get() : nullptr, factor, 0xFFFFFFFFu);
    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(dst.w);
    vp.Height = static_cast<float>(dst.h);
    vp.MaxDepth = 1.0f;
    ctx->RSSetViewports(1, &vp);
    ctx->PSSetShader(ps, nullptr, 0);
    ID3D11Buffer* cb = blurCb_.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ID3D11ShaderResourceView* srv = src.srv.Get();
    ctx->PSSetShaderResources(0, 1, &srv);
    ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none = nullptr;
    ctx->PSSetShaderResources(0, 1, &none);
    return true;
}

void PostPass::blurChain(ID3D11DeviceContext* ctx, bool bloom, bool frost) {
    bloomValid_ = frostValid_ = false;
    if (!ctx || !scene_.tex || (!bloom && !frost)) return;
    ctx->OMSetRenderTargets(0, nullptr, nullptr);  // the scene becomes a source
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs_.Get(), nullptr, 0);
    ID3D11SamplerState* s = linear_.Get();
    ctx->PSSetSamplers(0, 1, &s);
    // M3: a chain is valid only when every one of its passes was drawn.
    if (bloom) {
        bool ok = pass(ctx, downBrightPs_.Get(), bloom_[0], scene_);
        for (size_t i = 1; i < bloom_.size(); ++i) ok = ok && pass(ctx, downPs_.Get(), bloom_[i], bloom_[i - 1]);
        // Weighted upsample: level i-1 = d(i-1) x w(i-1) + tent(level i); the first pass scales level 4 by w(4), so
        // level 0 ends as sum(w(i) d(i)).
        for (size_t i = bloom_.size() - 1; ok && i > 0; --i)
            ok = pass(ctx, upPs_.Get(), bloom_[i - 1], bloom_[i], kBloomWeights[i - 1],
                      i == bloom_.size() - 1 ? kBloomWeights[i] : 1.0f);
        bloomValid_ = ok;
    }
    if (frost) {
        bool ok = pass(ctx, downPs_.Get(), frost_[0], scene_);
        for (size_t i = 1; i < frost_.size(); ++i) ok = ok && pass(ctx, downPs_.Get(), frost_[i], frost_[i - 1]);
        frostValid_ = ok;
    }
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
}

void PostPass::composite(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* backbuffer, const CompositeInputs& in) {
    if (!ctx || !backbuffer || !scene_.tex || !colBuf_) return;
    const int W = w_, H = h_;
    const float lw = lineWidthPx(in.dpiScale);

    // Columns: band colour, bookmark colour, tick flag per row (0 = none).
    cols_.assign(static_cast<size_t>(2 * W + H), 0u);
    int a = 0, b = 0;
    // Band columns: the last segment wins per column. One pass (final review item 11): the segments are visited newest
    // first and every column is written at most once; bandNext_[x] leads to the next column not yet written (path
    // halving), so 2048 overlapping full-width segments cost O(segments + width), not O(segments x width).
    bandNext_.resize(static_cast<size_t>(W) + 1);
    for (int x = 0; x <= W; ++x) bandNext_[static_cast<size_t>(x)] = x;
    auto nextFree = [this](int x) {
        while (bandNext_[static_cast<size_t>(x)] != x) {
            const int up = bandNext_[static_cast<size_t>(bandNext_[static_cast<size_t>(x)])];
            bandNext_[static_cast<size_t>(x)] = up;
            x = up;
        }
        return x;
    };
    for (size_t i = in.bandSegments.size(); i-- > 0;) {
        const Band& band = in.bandSegments[i];
        if ((band.rgba & 0xFFu) == 0 || !columnRange(band.x0, band.x1, W, a, b)) continue;
        // The segment's first DIP is a divider (it shows what lies below: the strip background or an older segment), so
        // adjacent segments of one type stay distinguishable; a segment starting off-screen has no visible divider.
        if (band.x0 >= -0.5f) a += static_cast<int>(lw);
        if (a > b) continue;
        for (int x = nextFree(a); x <= b; x = nextFree(x + 1)) {
            cols_[static_cast<size_t>(x)] = band.rgba;
            bandNext_[static_cast<size_t>(x)] = x + 1;
        }
    }
    const size_t nb = std::min(in.bookmarkX.size(), in.bookmarkRgba.size());
    for (size_t i = 0; i < nb; ++i) {
        const double c = in.bookmarkX[i];
        if (!columnRange(c - lw / 2, c + lw / 2, W, a, b)) continue;
        for (int x = a; x <= b; ++x) cols_[static_cast<size_t>(W + x)] = in.bookmarkRgba[i];
    }
    for (float y : in.tickRowsY) {
        if (!std::isfinite(y)) continue;
        const int row = static_cast<int>(std::floor(y));
        if (row >= 0 && row < H) cols_[static_cast<size_t>(2 * W + row)] = 1u;
    }
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(colBuf_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    std::memcpy(m.pData, cols_.data(), cols_.size() * sizeof(uint32_t));
    ctx->Unmap(colBuf_.Get(), 0);

    CompositeCb c{};
    rect4(in.layout.spectrum, c.spectrum);
    rect4(in.layout.freqAxis, c.freqAxis);
    rect4(in.layout.bandStrip, c.bandStrip);
    rect4(in.layout.waterfall, c.waterfall);
    c.targetSize[0] = static_cast<float>(W);
    c.targetSize[1] = static_cast<float>(H);
    c.lineW = lw;
    float wsum = 0;
    for (float wt : kBloomWeights) wsum += wt;
    c.bloomGain = kBloomGain / wsum;
    c.features = in.features;
    c.flags = (bloomValid_ ? kFlagBloom : 0u) | (frostValid_ ? kFlagFrost : 0u) | (in.drawHandles ? kFlagHandles : 0u);
    c.colW = static_cast<uint32_t>(W);
    const float s = std::isfinite(in.dpiScale) && in.dpiScale > 0 ? in.dpiScale : 1.0f;
    c.handleHalfW = kHandleWidthDip * s / 2;
    c.handleHalfH = kHandleHeightDip * s / 2;
    c.handleCy = in.layout.spectrum.y + in.layout.spectrum.h / 2;
    c.texels[0] = 1.0f / static_cast<float>(bloom_[0].w);
    c.texels[1] = 1.0f / static_cast<float>(bloom_[0].h);
    c.texels[2] = 1.0f / static_cast<float>(frost_.back().w);
    c.texels[3] = 1.0f / static_cast<float>(frost_.back().h);
    const size_t nv = std::min(in.vfoBands.size(), kMaxVfoBands);
    c.vfoCount = static_cast<uint32_t>(nv);
    for (size_t i = 0; i < nv; ++i) {
        const VfoBand& v = in.vfoBands[i];
        c.vfo[2 * i][0] = v.x0;
        c.vfo[2 * i][1] = v.x1;
        c.vfo[2 * i][2] = v.refX;
        c.vfo[2 * i][3] = static_cast<float>((v.selected ? 1u : 0u) | (v.locked ? 2u : 0u));
        rgb3(v.accent, c.vfo[2 * i + 1]);
    }
    if (!writeCb(ctx, compCb_.Get(), &c, sizeof c)) return;

    ctx->OMSetRenderTargets(1, &backbuffer, nullptr);
    ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(W);
    vp.Height = static_cast<float>(H);
    vp.MaxDepth = 1.0f;
    ctx->RSSetViewports(1, &vp);
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs_.Get(), nullptr, 0);
    ctx->PSSetShader(compositePs_.Get(), nullptr, 0);
    ID3D11Buffer* cb = compCb_.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ID3D11SamplerState* smp = linear_.Get();
    ctx->PSSetSamplers(0, 1, &smp);
    ID3D11ShaderResourceView* srvs[4] = {scene_.srv.Get(), bloom_[0].srv.Get(), frost_.back().srv.Get(),
                                         colSrv_.Get()};
    ctx->PSSetShaderResources(0, 4, srvs);
    ctx->Draw(3, 0);
    ID3D11ShaderResourceView* nulls[4] = {};
    ctx->PSSetShaderResources(0, 4, nulls);
    bloomValid_ = frostValid_ = false;
}

}  // namespace zsr::gpu
