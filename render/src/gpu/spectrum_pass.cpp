// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/spectrum_pass.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "g_fullscreen_vs.h"
#include "g_persistence_cs.h"
#include "g_spectrum_accum_cs.h"
#include "g_spectrum_columns_cs.h"
#include "g_spectrum_ps.h"
#include "gpu/constants.h"
#include "zeesdr_render.h"

namespace zsr::gpu {

namespace {

// cbuffer AccumCB (spectrum_accum_cs.hlsl).
struct AccumCb {
    uint32_t bins;
    float alpha, decayDb;
    uint32_t first;
};
// cbuffer ColumnsCB (spectrum_columns_cs.hlsl).
struct ColumnsCb {
    uint32_t bins, cols;
    float binLow, binsPerPx;
};
// cbuffer PersistenceCB (persistence_cs.hlsl).
struct PersistCb {
    uint32_t w, h, cols, reduction;
    float hiDb, pxPerDb, halfWidth, pad;
};
// cbuffer SpectrumCB (spectrum_ps.hlsl).
struct DrawCb {
    float rect[4];
    float bg[4], line[4], grid[4], peak[4];
    float hiDb, pxPerDb, minDb, invLevelDb;
    float halfLine, glowSigma, halfPeak, pad0;
    uint32_t features, reduction, cols, pad1;
    uint32_t gridW, gridH, persistW, persistH;
};
static_assert(sizeof(AccumCb) == 16 && sizeof(ColumnsCb) == 16 && sizeof(PersistCb) == 32, "cbuffer layouts");
static_assert(sizeof(DrawCb) == 144, "cbuffer SpectrumCB layout");

constexpr UINT kGroup = 64;   // [numthreads(64, 1, 1)] in the accumulate and columns shaders
constexpr uint32_t kBlock = 64;  // kSpectrumBlock (common.hlsli): bins per block-level entry, one accumulate group
constexpr UINT kTile = 8;     // [numthreads(8, 8, 1)] in persistence_cs
constexpr uint32_t kMaxCols = 16384;

// Display metrics in DIP (Task 9).
constexpr float kLineWidthDip = 1.5f;
constexpr float kGlowSigmaDip = 6.0f;
constexpr float kPeakWidthDip = 1.0f;
constexpr float kPeakAlphaDark = 0.5f;   // Warm white
constexpr float kPeakAlphaLight = 0.6f;  // #475569 (ruling, fix round 1: Warm white is invisible on #F8FAFC)
constexpr float kGridAlphaDark = 0.06f;   // white
constexpr float kGridAlphaLight = 0.08f;  // black

UINT groupsFor(uint32_t n, UINT g) { return (n + g - 1) / g; }

// 0xRRGGBBAA -> float RGBA (sRGB-encoded, as stored in the UNORM target). alpha < 0 keeps the colour's own alpha.
void toFloat4(uint32_t rrggbbaa, float alpha, float out[4]) {
    out[0] = static_cast<float>((rrggbbaa >> 24) & 0xFFu) / 255.0f;
    out[1] = static_cast<float>((rrggbbaa >> 16) & 0xFFu) / 255.0f;
    out[2] = static_cast<float>((rrggbbaa >> 8) & 0xFFu) / 255.0f;
    out[3] = alpha >= 0.0f ? alpha : static_cast<float>(rrggbbaa & 0xFFu) / 255.0f;
}

uint32_t pixels(float v) {
    if (!std::isfinite(v) || v < 0.5f) return 0;
    return static_cast<uint32_t>(std::min(std::lround(v), static_cast<long>(kMaxTargetDim)));
}

HRESULT makeStructured(ID3D11Device* dev, uint32_t count, uint32_t stride, bool uav,
                       Microsoft::WRL::ComPtr<ID3D11Buffer>& buf, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& srv,
                       Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView>* uavOut) {
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = count * stride;
    d.StructureByteStride = stride;
    d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    if (uav) {
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    } else {
        d.Usage = D3D11_USAGE_DYNAMIC;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    }
    HRESULT hr = dev->CreateBuffer(&d, nullptr, &buf);
    if (SUCCEEDED(hr)) {
        D3D11_SHADER_RESOURCE_VIEW_DESC s{};
        s.Format = DXGI_FORMAT_UNKNOWN;
        s.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        s.Buffer.NumElements = count;
        hr = dev->CreateShaderResourceView(buf.Get(), &s, &srv);
    }
    if (SUCCEEDED(hr) && uav && uavOut) {
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};
        u.Format = DXGI_FORMAT_UNKNOWN;
        u.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        u.Buffer.NumElements = count;
        hr = dev->CreateUnorderedAccessView(buf.Get(), &u, uavOut->ReleaseAndGetAddressOf());
    }
    return hr;
}

HRESULT makeCb(ID3D11Device* dev, UINT size, Microsoft::WRL::ComPtr<ID3D11Buffer>& out) {
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = size;
    d.Usage = D3D11_USAGE_DYNAMIC;
    d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return dev->CreateBuffer(&d, nullptr, &out);
}

void unbindCs(ID3D11DeviceContext* ctx) {
    ID3D11UnorderedAccessView* nullUav[3] = {};
    ID3D11ShaderResourceView* nullSrv[3] = {};
    ctx->CSSetUnorderedAccessViews(0, 3, nullUav, nullptr);
    ctx->CSSetShaderResources(0, 3, nullSrv);
    ctx->CSSetShader(nullptr, nullptr, 0);
}

}  // namespace

DbRange spectrumRange(float minDb, float maxDb) {
    const float r = maxDb - minDb;
    return {minDb - 0.1f * r, maxDb + 0.25f * r};
}

HRESULT SpectrumPass::init(ID3D11Device* dev) {
    *this = SpectrumPass{};
    if (!dev) return E_INVALIDARG;
    HRESULT hr = dev->CreateComputeShader(g_spectrum_accum_cs, sizeof g_spectrum_accum_cs, nullptr, &accumCs_);
    if (SUCCEEDED(hr))
        hr = dev->CreateComputeShader(g_spectrum_columns_cs, sizeof g_spectrum_columns_cs, nullptr, &columnsCs_);
    if (SUCCEEDED(hr)) hr = dev->CreateComputeShader(g_persistence_cs, sizeof g_persistence_cs, nullptr, &persistCs_);
    if (SUCCEEDED(hr)) hr = dev->CreateVertexShader(g_fullscreen_vs, sizeof g_fullscreen_vs, nullptr, &vs_);
    if (SUCCEEDED(hr)) hr = dev->CreatePixelShader(g_spectrum_ps, sizeof g_spectrum_ps, nullptr, &ps_);
    if (SUCCEEDED(hr)) hr = makeCb(dev, sizeof(AccumCb), accumCb_);
    if (SUCCEEDED(hr)) hr = makeCb(dev, sizeof(ColumnsCb), columnsCb_);
    if (SUCCEEDED(hr)) hr = makeCb(dev, sizeof(PersistCb), persistCb_);
    if (SUCCEEDED(hr)) hr = makeCb(dev, sizeof(DrawCb), drawCb_);
    if (FAILED(hr)) {
        *this = SpectrumPass{};
        return hr;
    }
    dev_ = dev;
    return S_OK;
}

HRESULT SpectrumPass::ensure(ID3D11Device* dev, uint32_t bins, const Rect& spectrum) {
    if (!dev_ || dev != dev_.Get()) return E_UNEXPECTED;
    if (bins != 0 && bins != bins_) {
        auto releaseAccum = [this] {
            avgBuf_.Reset();
            peakBuf_.Reset();
            blockBuf_.Reset();
            avgUav_.Reset();
            peakUav_.Reset();
            blockUav_.Reset();
            avgSrv_.Reset();
            peakSrv_.Reset();
            blockSrv_.Reset();
        };
        releaseAccum();
        bins_ = 0;
        first_ = true;
        hasData_ = false;
        columnsDirty_ = true;
        const uint32_t blocks = (bins + kBlock - 1) / kBlock;
        HRESULT hr = makeStructured(dev, bins, sizeof(float), true, avgBuf_, avgSrv_, &avgUav_);
        if (SUCCEEDED(hr)) hr = makeStructured(dev, bins, sizeof(float), true, peakBuf_, peakSrv_, &peakUav_);
        if (SUCCEEDED(hr)) hr = makeStructured(dev, blocks, sizeof(float) * 4, true, blockBuf_, blockSrv_, &blockUav_);
        if (FAILED(hr)) {
            releaseAccum();
            return hr;
        }
        bins_ = bins;
    }
    const uint32_t cols = std::min(pixels(spectrum.w), kMaxCols), rows = pixels(spectrum.h);
    if (cols == 0 || rows == 0) {
        colBuf_.Reset();
        colUav_.Reset();
        colSrv_.Reset();
        gridBuf_.Reset();
        gridSrv_.Reset();
        persistTex_.Reset();
        persistUav_.Reset();
        persistSrv_.Reset();
        cols_ = rows_ = 0;
        columnsValid_ = false;
        return S_OK;
    }
    if (spectrum.h != rectH_) {
        rectH_ = spectrum.h;  // the y scale of the line, the fill and persistence (M4)
        columnsDirty_ = true;
        persistResetPending_ = true;
    }
    if (cols == cols_ && rows == rows_ && colBuf_ && persistTex_) return S_OK;
    colPending_ = false;  // a copy in flight reads the old columns
    cols_ = rows_ = 0;
    columnsValid_ = false;
    columnsDirty_ = true;
    persistResetPending_ = true;
    HRESULT hr = makeStructured(dev, cols, sizeof(float) * 4, true, colBuf_, colSrv_, &colUav_);
    if (SUCCEEDED(hr)) hr = makeStructured(dev, cols + rows, sizeof(float), false, gridBuf_, gridSrv_, nullptr);
    if (SUCCEEDED(hr)) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = cols;
        d.Height = rows;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R32_FLOAT;  // typed UAV loads are guaranteed on FL 11_0 only for R32 (R13)
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        hr = dev->CreateTexture2D(&d, nullptr, persistTex_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = dev->CreateShaderResourceView(persistTex_.Get(), nullptr, &persistSrv_);
        if (SUCCEEDED(hr)) hr = dev->CreateUnorderedAccessView(persistTex_.Get(), nullptr, &persistUav_);
    }
    if (FAILED(hr)) {
        colBuf_.Reset();
        colUav_.Reset();
        colSrv_.Reset();
        gridBuf_.Reset();
        gridSrv_.Reset();
        persistTex_.Reset();
        persistUav_.Reset();
        persistSrv_.Reset();
        return hr;
    }
    cols_ = cols;
    rows_ = rows;
    return S_OK;
}

bool SpectrumPass::writeCb(ID3D11DeviceContext* ctx, ID3D11Buffer* cb, const void* data, size_t size) {
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
    std::memcpy(m.pData, data, size);
    ctx->Unmap(cb, 0);
    return true;
}

void SpectrumPass::accumulate(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* frame, uint32_t bins,
                              float averaging, float decayDbS, double dtSec) {
    if (!ctx || !frame || !accumCs_ || bins == 0 || bins != bins_ || !avgUav_) return;
    AccumCb c{};
    c.bins = bins;
    c.alpha = std::isfinite(averaging) ? std::clamp(averaging, 0.0f, 0.95f) : 0.0f;
    const double dt = std::isfinite(dtSec) ? std::clamp(dtSec, 0.0, 5.0) : 0.0;
    const double decay = std::isfinite(decayDbS) ? std::max(0.0, static_cast<double>(decayDbS)) : 0.0;
    c.decayDb = static_cast<float>(decay * dt);
    c.first = first_ ? 1u : 0u;
    if (!writeCb(ctx, accumCb_.Get(), &c, sizeof c)) return;
    ID3D11ShaderResourceView* srv = frame;
    ID3D11UnorderedAccessView* uavs[3] = {avgUav_.Get(), peakUav_.Get(), blockUav_.Get()};
    ID3D11Buffer* cb = accumCb_.Get();
    ctx->CSSetShader(accumCs_.Get(), nullptr, 0);
    ctx->CSSetConstantBuffers(0, 1, &cb);
    ctx->CSSetShaderResources(0, 1, &srv);
    ctx->CSSetUnorderedAccessViews(0, 3, uavs, nullptr);
    ctx->Dispatch(groupsFor(bins, kBlock), 1, 1);  // one group per 64-bin block (it writes that block's entry)
    unbindCs(ctx);
    first_ = false;
    hasData_ = true;
    columnsDirty_ = true;
}

void SpectrumPass::columns(ID3D11DeviceContext* ctx, const View& view, double bandSpanHz, uint32_t bins,
                           const Rect& spectrum) {
    if (!ctx || !columnsCs_ || !colUav_ || !avgSrv_ || cols_ == 0 || bins == 0 || bins != bins_) return;
    if (!(bandSpanHz > 0) || !(view.spanHz > 0) || !std::isfinite(view.offsetHz)) return;
    if (std::min(pixels(spectrum.w), kMaxCols) != cols_ || pixels(spectrum.h) != rows_) return;
    if (view.offsetHz != lastView_.offsetHz || view.spanHz != lastView_.spanHz || bandSpanHz != lastBand_ ||
        bins != lastBins_) {
        persistResetPending_ = true;  // a view change resets persistence
        lastView_ = view;
        lastBand_ = bandSpanHz;
        lastBins_ = bins;
        columnsDirty_ = true;
    }
    // No new frame and the same geometry: the columns from last time are still right (I1).
    if (!columnsDirty_ && columnsValid_) return;
    // Bin coordinate b covers [-band/2 + b * band/bins, ...) relative to the centre (Global Constraints).
    const double binsPerHz = bins / bandSpanHz;
    ColumnsCb c{};
    c.bins = bins;
    c.cols = cols_;
    c.binLow = static_cast<float>((view.offsetHz - view.spanHz / 2 + bandSpanHz / 2) * binsPerHz);
    c.binsPerPx = static_cast<float>(view.spanHz * binsPerHz / spectrum.w);
    if (!writeCb(ctx, columnsCb_.Get(), &c, sizeof c)) return;
    ID3D11ShaderResourceView* srvs[3] = {avgSrv_.Get(), peakSrv_.Get(), blockSrv_.Get()};
    ID3D11UnorderedAccessView* uav = colUav_.Get();
    ID3D11Buffer* cb = columnsCb_.Get();
    ctx->CSSetShader(columnsCs_.Get(), nullptr, 0);
    ctx->CSSetConstantBuffers(0, 1, &cb);
    ctx->CSSetShaderResources(0, 3, srvs);
    ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    ctx->Dispatch(groupsFor(cols_, kGroup), 1, 1);
    ++columnsDispatches_;
    unbindCs(ctx);
    columnsValid_ = true;
    columnsDirty_ = false;
}

float SpectrumPass::pxPerDb(const DbRange& r) const { return rectH_ / (r.hi - r.lo); }

void SpectrumPass::setTraceStyle(float minDb, float maxDb, int reduction, float dpiScale) {
    if (std::isfinite(minDb) && std::isfinite(maxDb) && maxDb > minDb) {
        styleMinDb_ = minDb;
        styleMaxDb_ = maxDb;
    }
    styleReduction_ = reduction == ZSR_REDUCE_PEAK ? 0 : 1;
    if (std::isfinite(dpiScale) && dpiScale > 0) styleScale_ = dpiScale;
}

void SpectrumPass::applyPersistenceReset(ID3D11DeviceContext* ctx) {
    if (!persistResetPending_ || !persistUav_) return;
    const float zero[4] = {0, 0, 0, 0};
    ctx->ClearUnorderedAccessViewFloat(persistUav_.Get(), zero);
    persistResetPending_ = false;
}

void SpectrumPass::updatePersistence(ID3D11DeviceContext* ctx) {
    if (!ctx || !persistCs_ || !persistUav_ || !columnsValid_ || cols_ == 0 || rows_ == 0) return;
    applyPersistenceReset(ctx);
    const DbRange r = spectrumRange(styleMinDb_, styleMaxDb_);
    PersistCb c{};
    c.w = cols_;
    c.h = rows_;
    c.cols = cols_;
    c.reduction = static_cast<uint32_t>(styleReduction_);
    c.hiDb = r.hi;
    c.pxPerDb = pxPerDb(r);  // the same float as spectrum_ps (M4)
    c.halfWidth = 0.5f * kLineWidthDip * styleScale_;
    if (!writeCb(ctx, persistCb_.Get(), &c, sizeof c)) return;
    ID3D11ShaderResourceView* srv = colSrv_.Get();
    ID3D11UnorderedAccessView* uav = persistUav_.Get();
    ID3D11Buffer* cb = persistCb_.Get();
    ctx->CSSetShader(persistCs_.Get(), nullptr, 0);
    ctx->CSSetConstantBuffers(0, 1, &cb);
    ctx->CSSetShaderResources(0, 1, &srv);
    ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    ctx->Dispatch(groupsFor(cols_, kTile), groupsFor(rows_, kTile), 1);
    unbindCs(ctx);
}

void SpectrumPass::draw(ID3D11DeviceContext* ctx, const Rect& sp, float lowDb, float highDb, uint32_t features,
                        int reduction, int theme, ID3D11ShaderResourceView* lut, float dpiScale,
                        std::span<const float> gridX, std::span<const float> gridY) {
    if (!ctx || !ps_ || !lut || cols_ == 0 || rows_ == 0 || !gridBuf_) return;
    if (std::min(pixels(sp.w), kMaxCols) != cols_ || pixels(sp.h) != rows_) return;
    if (!(highDb > lowDb) || !std::isfinite(lowDb) || !std::isfinite(highDb)) return;
    const float scale = std::isfinite(dpiScale) && dpiScale > 0 ? dpiScale : 1.0f;
    setTraceStyle(lowDb, highDb, reduction, scale);
    applyPersistenceReset(ctx);  // a reset since the last update shows as an empty density

    // Grid flags: column (x - rect.x) and row (y - rect.y) of every line; lines within 1 px of the rect's border are
    // left out (they would only thicken its edge).
    {
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(ctx->Map(gridBuf_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
        auto* flags = static_cast<float*>(m.pData);
        std::fill(flags, flags + cols_ + rows_, 0.0f);
        for (float gx : gridX) {
            const float lx = gx - sp.x;
            if (!std::isfinite(lx) || lx < 1.0f || lx > static_cast<float>(cols_) - 1.0f) continue;
            flags[static_cast<uint32_t>(lx)] = 1.0f;
        }
        for (float gy : gridY) {
            const float ly = gy - sp.y;
            if (!std::isfinite(ly) || ly < 1.0f || ly > static_cast<float>(rows_) - 1.0f) continue;
            flags[cols_ + static_cast<uint32_t>(ly)] = 1.0f;
        }
        ctx->Unmap(gridBuf_.Get(), 0);
    }

    const bool light = theme == ZSR_THEME_LIGHT;
    const DbRange r = spectrumRange(lowDb, highDb);
    DrawCb c{};
    c.rect[0] = sp.x;
    c.rect[1] = sp.y;
    c.rect[2] = sp.w;
    c.rect[3] = sp.h;
    toFloat4(light ? kSpectrumBgLight : kSpectrumBgDark, -1.0f, c.bg);
    toFloat4(light ? kSpectrumLineLight : kSpectrumLineDark, -1.0f, c.line);
    toFloat4(light ? 0x000000FFu : 0xFFFFFFFFu, light ? kGridAlphaLight : kGridAlphaDark, c.grid);
    toFloat4(light ? kSpectrumPeakHoldLight : kSpectrumPeakHold, light ? kPeakAlphaLight : kPeakAlphaDark, c.peak);
    c.hiDb = r.hi;
    c.pxPerDb = pxPerDb(r);
    c.minDb = lowDb;
    c.invLevelDb = 1.0f / (highDb - lowDb);
    c.halfLine = 0.5f * kLineWidthDip * scale;
    c.glowSigma = kGlowSigmaDip * scale;
    c.halfPeak = 0.5f * kPeakWidthDip * scale;
    c.features = features;
    c.reduction = reduction == ZSR_REDUCE_PEAK ? 0u : 1u;
    c.cols = hasData_ && columnsValid_ ? cols_ : 0u;
    c.gridW = cols_;
    c.gridH = rows_;
    c.persistW = cols_;
    c.persistH = rows_;
    if (!writeCb(ctx, drawCb_.Get(), &c, sizeof c)) return;

    ID3D11ShaderResourceView* srvs[4] = {colSrv_.Get(), lut, gridSrv_.Get(), persistSrv_.Get()};
    D3D11_VIEWPORT vp{};
    vp.TopLeftX = sp.x;
    vp.TopLeftY = sp.y;
    vp.Width = sp.w;
    vp.Height = sp.h;
    vp.MaxDepth = 1.0f;
    ctx->RSSetViewports(1, &vp);
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs_.Get(), nullptr, 0);
    ctx->PSSetShader(ps_.Get(), nullptr, 0);
    ID3D11Buffer* cb = drawCb_.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ctx->PSSetShaderResources(0, 4, srvs);
    ctx->Draw(3, 0);
    // The columns and the density are UAVs in the next compute pass.
    ID3D11ShaderResourceView* nulls[4] = {};
    ctx->PSSetShaderResources(0, 4, nulls);
}

// ---- Test seams ----------------------------------------------------------------------------------------------------

namespace {

// The bytes of `res` (a buffer, or subresource 0 of a 2D texture) through a staging copy. Empty on failure.
std::vector<uint8_t> readBack(ID3D11Device* dev, ID3D11Resource* res, size_t* rowPitch = nullptr, UINT* rows = nullptr) {
    std::vector<uint8_t> out;
    if (!dev || !res) return out;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
    dev->GetImmediateContext(&ctx);
    Microsoft::WRL::ComPtr<ID3D11Buffer> buf;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
    Microsoft::WRL::ComPtr<ID3D11Resource> staging;
    size_t bytes = 0;
    UINT h = 1;
    if (SUCCEEDED(res->QueryInterface(IID_PPV_ARGS(&buf)))) {
        D3D11_BUFFER_DESC d{};
        buf->GetDesc(&d);
        bytes = d.ByteWidth;
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = 0;
        d.MiscFlags = 0;
        d.StructureByteStride = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Microsoft::WRL::ComPtr<ID3D11Buffer> s;
        if (FAILED(dev->CreateBuffer(&d, nullptr, &s))) return out;
        staging = s;
    } else if (SUCCEEDED(res->QueryInterface(IID_PPV_ARGS(&tex)))) {
        D3D11_TEXTURE2D_DESC d{};
        tex->GetDesc(&d);
        h = d.Height;
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> s;
        if (FAILED(dev->CreateTexture2D(&d, nullptr, &s))) return out;
        staging = s;
    } else {
        return out;
    }
    ctx->CopyResource(staging.Get(), res);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return out;
    if (tex) bytes = static_cast<size_t>(m.RowPitch) * h;
    const auto* p = static_cast<const uint8_t*>(m.pData);
    out.assign(p, p + bytes);
    ctx->Unmap(staging.Get(), 0);
    if (rowPitch) *rowPitch = m.RowPitch;
    if (rows) *rows = h;
    return out;
}

std::vector<float> asFloats(const std::vector<uint8_t>& b, size_t count) {
    std::vector<float> v(std::min(count, b.size() / sizeof(float)));
    if (!v.empty()) std::memcpy(v.data(), b.data(), v.size() * sizeof(float));
    return v;
}

}  // namespace

std::vector<float> SpectrumPass::debugReadAvg() const { return asFloats(readBack(dev_.Get(), avgBuf_.Get()), bins_); }

std::vector<float> SpectrumPass::debugReadPeak() const {
    return asFloats(readBack(dev_.Get(), peakBuf_.Get()), bins_);
}

std::vector<std::array<float, 4>> SpectrumPass::debugReadColumns() const {
    const std::vector<float> f = asFloats(readBack(dev_.Get(), colBuf_.Get()), static_cast<size_t>(cols_) * 4);
    std::vector<std::array<float, 4>> out(f.size() / 4);
    for (size_t i = 0; i < out.size(); ++i) out[i] = {f[i * 4], f[i * 4 + 1], f[i * 4 + 2], f[i * 4 + 3]};
    return out;
}

double SpectrumPass::debugPersistenceSum() const {
    size_t pitch = 0;
    UINT rows = 0;
    const std::vector<uint8_t> b = readBack(dev_.Get(), persistTex_.Get(), &pitch, &rows);
    double sum = 0;
    for (UINT y = 0; y < rows; ++y)
        for (uint32_t x = 0; x < cols_; ++x) {
            float v = 0;
            std::memcpy(&v, b.data() + y * pitch + x * sizeof(float), sizeof v);
            sum += v;
        }
    return sum;
}

}  // namespace zsr::gpu

namespace zsr::gpu {

bool SpectrumPass::requestColumn(ID3D11DeviceContext* ctx, uint32_t col) {
    if (!ctx || colPending_ || !columnsReady() || !colBuf_ || col >= cols_) return false;
    if (!colStaging_) {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = sizeof(float) * 4;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev_->CreateBuffer(&d, nullptr, &colStaging_))) return false;
    }
    const UINT off = col * static_cast<UINT>(sizeof(float) * 4);
    const D3D11_BOX box{off, 0, 0, off + static_cast<UINT>(sizeof(float) * 4), 1, 1};
    ctx->CopySubresourceRegion(colStaging_.Get(), 0, 0, 0, 0, colBuf_.Get(), 0, &box);
    colPending_ = true;
    colPendingIdx_ = col;
    colPendingSerial_ = columnsDispatches_;
    return true;
}

bool SpectrumPass::pollColumn(ID3D11DeviceContext* ctx, uint32_t& col, uint64_t& serial, std::array<float, 4>& out) {
    if (!ctx || !colPending_ || !colStaging_) return false;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(colStaging_.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) return false;
    std::memcpy(out.data(), m.pData, sizeof(float) * 4);
    ctx->Unmap(colStaging_.Get(), 0);
    colPending_ = false;
    col = colPendingIdx_;
    serial = colPendingSerial_;
    return true;
}

}  // namespace zsr::gpu
