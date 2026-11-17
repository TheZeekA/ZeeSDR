// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/clock.h"
#include "gpu/history.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "g_history_ingest_cs.h"
#include "g_history_pyramid_cs.h"

namespace zsr::gpu {

namespace {

struct IngestCb {
    uint32_t bins, width, row, reduction;
};
struct PyramidCb {
    uint32_t srcWidth, dstWidth, rowFirst, rowCount, reduction, pad[3];
};
static_assert(sizeof(IngestCb) == 16 && sizeof(PyramidCb) == 32, "cbuffer layouts (history_*_cs.hlsl)");

struct MetaRow {
    float offsetHz, spanHz, valid, pad;
};
static_assert(sizeof(MetaRow) == 16, "StructuredBuffer<float4> rowMeta");

constexpr UINT kGroup = 64;  // [numthreads(64, 1, 1)] in both compute shaders
constexpr double kNsPerSec = 1e9;

UINT groupsFor(uint32_t n) { return (n + kGroup - 1) / kGroup; }

}  // namespace

uint32_t historyRowsFor(float waterfallHeightPx) {
    const double h = std::isfinite(waterfallHeightPx) ? std::max(0.0, static_cast<double>(waterfallHeightPx)) : 0.0;
    const double rounded = std::ceil(std::min(h, 1e6) / 256.0) * 256.0;
    return static_cast<uint32_t>(std::clamp(rounded, 2048.0, static_cast<double>(kMaxHistoryRows)));
}

// ---- Allocation -------------------------------------------------------------------------------------------------

HRESULT History::createShaders() {
    HRESULT hr = dev_->CreateComputeShader(g_history_ingest_cs, sizeof g_history_ingest_cs, nullptr, &ingestCs_);
    if (SUCCEEDED(hr))
        hr = dev_->CreateComputeShader(g_history_pyramid_cs, sizeof g_history_pyramid_cs, nullptr, &pyramidCs_);
    if (SUCCEEDED(hr)) {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = sizeof(PyramidCb);
        d.Usage = D3D11_USAGE_DYNAMIC;
        d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        hr = dev_->CreateBuffer(&d, nullptr, &cb_);
    }
    return hr;
}

HRESULT History::ensure(ID3D11Device* dev, uint32_t bins, uint32_t rows) {
    if (!dev || bins == 0 || rows == 0) return E_INVALIDARG;
    rows = std::min(rows, kMaxHistoryRows);
    if (dev_.Get() != dev) {
        release();
        dev_ = dev;
        dev->GetImmediateContext(&ctx_);
        const HRESULT hr = createShaders();
        if (FAILED(hr)) {
            release();
            return hr;
        }
    }
    const uint32_t width = std::min(bins, kMaxHistoryWidth);
    if (width != width_ || rows != rows_ || levels_.empty()) {
        const HRESULT hr = allocate(width, rows);
        if (FAILED(hr)) return hr;
    }
    const HRESULT hr = ensureFrameCapacity(bins);
    if (FAILED(hr)) return hr;
    bins_ = bins;
    return S_OK;
}

HRESULT History::allocate(uint32_t width, uint32_t rows) {
    levels_.clear();
    texelPending_ = false;  // the copy in flight reads a texture that is going away
    metaBuf_.Reset();
    metaSrv_.Reset();
    width_ = rows_ = 0;
    head_ = -1;

    std::vector<Level> levels;
    for (uint32_t w = width;; w = (w + 1) / 2) {
        Level l;
        l.width = w;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = w;
        td.Height = rows;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        HRESULT hr = dev_->CreateTexture2D(&td, nullptr, &l.tex);
        if (SUCCEEDED(hr)) hr = dev_->CreateShaderResourceView(l.tex.Get(), nullptr, &l.srv);
        if (SUCCEEDED(hr)) hr = dev_->CreateUnorderedAccessView(l.tex.Get(), nullptr, &l.uav);
        if (FAILED(hr)) return hr;
        levels.push_back(std::move(l));
        if (w == 1) break;
    }

    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = rows * static_cast<UINT>(sizeof(MetaRow));
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = sizeof(MetaRow);
    std::vector<MetaRow> zeros(rows, MetaRow{0, 0, 0, 0});
    D3D11_SUBRESOURCE_DATA init{zeros.data(), 0, 0};
    HRESULT hr = dev_->CreateBuffer(&bd, &init, &metaBuf_);
    if (SUCCEEDED(hr)) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_UNKNOWN;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        sd.Buffer.FirstElement = 0;
        sd.Buffer.NumElements = rows;
        hr = dev_->CreateShaderResourceView(metaBuf_.Get(), &sd, &metaSrv_);
    }
    if (FAILED(hr)) {
        metaBuf_.Reset();
        metaSrv_.Reset();
        return hr;
    }

    levels_ = std::move(levels);
    width_ = width;
    rows_ = rows;
    rowCenter_.assign(rows, 0.0);
    rowSpan_.assign(rows, 0.0);
    rowTs_.assign(rows, 0);
    rowValid_.assign(rows, 0);
    return S_OK;
}

HRESULT History::ensureFrameCapacity(uint32_t bins) {
    if (frameBuf_ && bins <= frameCap_) return S_OK;
    frameBuf_.Reset();
    frameSrv_.Reset();
    frameCap_ = 0;
    latestBins_ = 0;
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = bins * static_cast<UINT>(sizeof(float));
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = sizeof(float);
    HRESULT hr = dev_->CreateBuffer(&bd, nullptr, &frameBuf_);
    if (SUCCEEDED(hr)) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_UNKNOWN;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        sd.Buffer.NumElements = bins;
        hr = dev_->CreateShaderResourceView(frameBuf_.Get(), &sd, &frameSrv_);
    }
    if (FAILED(hr)) {
        frameBuf_.Reset();
        frameSrv_.Reset();
        return hr;
    }
    frameCap_ = bins;
    return S_OK;
}

void History::release() {
    levels_.clear();
    texelStaging_.Reset();
    texelPending_ = false;
    metaBuf_.Reset();
    metaSrv_.Reset();
    frameBuf_.Reset();
    frameSrv_.Reset();
    cb_.Reset();
    ingestCs_.Reset();
    pyramidCs_.Reset();
    ctx_.Reset();
    dev_.Reset();
    frameCap_ = width_ = rows_ = bins_ = latestBins_ = 0;
    head_ = -1;
    rowCenter_.clear();
    rowSpan_.clear();
    rowTs_.clear();
    rowValid_.clear();
    haveLastTs_ = false;
}

// ---- Rows ---------------------------------------------------------------------------------------------------------

bool History::writeCb(ID3D11DeviceContext* ctx, const void* data, size_t size) {
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
    std::memcpy(m.pData, data, size);
    ctx->Unmap(cb_.Get(), 0);
    return true;
}

void History::unbindCs(ID3D11DeviceContext* ctx) {
    ID3D11ShaderResourceView* nullSrv = nullptr;
    ID3D11UnorderedAccessView* nullUav = nullptr;
    ctx->CSSetShaderResources(0, 1, &nullSrv);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
    ctx->CSSetShader(nullptr, nullptr, 0);
}

void History::uploadMeta(int64_t firstRow, int64_t count) {
    if (!metaBuf_ || !ctx_ || count <= 0) return;
    std::vector<MetaRow> rows(static_cast<size_t>(count));
    for (int64_t i = 0; i < count; ++i) {
        const size_t r = static_cast<size_t>(firstRow + i);
        rows[static_cast<size_t>(i)] = MetaRow{static_cast<float>(rowCenter_[r] - center_),
                                               static_cast<float>(rowSpan_[r]), rowValid_[r] ? 1.0f : 0.0f, 0.0f};
    }
    const D3D11_BOX box{static_cast<UINT>(firstRow * static_cast<int64_t>(sizeof(MetaRow))), 0, 0,
                        static_cast<UINT>((firstRow + count) * static_cast<int64_t>(sizeof(MetaRow))), 1, 1};
    ctx_->UpdateSubresource(metaBuf_.Get(), 0, &box, rows.data(), 0, 0);
}

void History::dispatchPyramid(ID3D11DeviceContext* ctx, uint32_t firstRow, uint32_t rowCount, int reduction) {
    ctx->CSSetShader(pyramidCs_.Get(), nullptr, 0);
    ID3D11Buffer* cb = cb_.Get();
    ctx->CSSetConstantBuffers(0, 1, &cb);
    ID3D11ShaderResourceView* nullSrv = nullptr;
    for (size_t i = 1; i < levels_.size(); ++i) {
        const PyramidCb c{levels_[i - 1].width, levels_[i].width, firstRow, rowCount,
                          static_cast<uint32_t>(reduction), {0, 0, 0}};
        // Each level reads the one below it: a failed Map leaves the rest of this pass undone.
        if (!writeCb(ctx, &c, sizeof c)) break;
        // The UAV first: it replaces level i-1's UAV in slot 0, so level i-1 can then be bound as an SRV.
        ID3D11UnorderedAccessView* uav = levels_[i].uav.Get();
        ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
        ID3D11ShaderResourceView* srv = levels_[i - 1].srv.Get();
        ctx->CSSetShaderResources(0, 1, &srv);
        ctx->Dispatch(groupsFor(levels_[i].width), rowCount, 1);
        ctx->CSSetShaderResources(0, 1, &nullSrv);
    }
}

void History::ingest(ID3D11DeviceContext* ctx, const FrameView& f, int reduction) {
    if (!ctx || levels_.empty() || !f.data || f.bins == 0) return;
    if (FAILED(ensureFrameCapacity(f.bins))) return;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(frameBuf_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    std::memcpy(m.pData, f.data, static_cast<size_t>(f.bins) * sizeof(float));
    ctx->Unmap(frameBuf_.Get(), 0);
    latestBins_ = f.bins;

    // The row-interval EMA (P8, spike pitfall 10): a delta more than 2x the EMA or below half of it rebases it.
    if (haveLastTs_ && f.timestampNs > lastTs_) {
        const double d = static_cast<double>(satSubNs(f.timestampNs, lastTs_)) / kNsPerSec;
        if (!haveEma_ || d > 2.0 * emaSec_ || d < 0.5 * emaSec_)
            emaSec_ = d;
        else
            emaSec_ = 0.9 * emaSec_ + 0.1 * d;
        haveEma_ = true;
    }
    lastTs_ = f.timestampNs;
    haveLastTs_ = true;

    head_ = (head_ + 1) % static_cast<int64_t>(rows_);
    const size_t h = static_cast<size_t>(head_);
    rowCenter_[h] = f.centerHz;
    rowSpan_[h] = f.spanHz;
    rowTs_[h] = f.timestampNs;
    rowValid_[h] = std::isfinite(f.centerHz) && std::isfinite(f.spanHz) && f.spanHz > 0 ? 1 : 0;
    uploadMeta(head_, 1);

    reduction_ = reduction;
    const IngestCb c{f.bins, width_, static_cast<uint32_t>(head_), static_cast<uint32_t>(reduction)};
    if (!writeCb(ctx, &c, sizeof c)) {
        // The row's texels weren't written: show it as Night rather than as stale data.
        rowValid_[h] = 0;
        uploadMeta(head_, 1);
        return;
    }
    ctx->CSSetShader(ingestCs_.Get(), nullptr, 0);
    ID3D11Buffer* cb = cb_.Get();
    ctx->CSSetConstantBuffers(0, 1, &cb);
    ID3D11UnorderedAccessView* uav = levels_[0].uav.Get();
    ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    ID3D11ShaderResourceView* srv = frameSrv_.Get();
    ctx->CSSetShaderResources(0, 1, &srv);
    ctx->Dispatch(groupsFor(width_), 1, 1);
    ID3D11ShaderResourceView* nullSrv = nullptr;
    ctx->CSSetShaderResources(0, 1, &nullSrv);

    dispatchPyramid(ctx, static_cast<uint32_t>(head_), 1, reduction);
    unbindCs(ctx);
}

void History::rebuildPyramid(ID3D11DeviceContext* ctx, int reduction) {
    reduction_ = reduction;
    if (!ctx || levels_.size() < 2) return;
    dispatchPyramid(ctx, 0, rows_, reduction);
    unbindCs(ctx);
}

void History::setCenter(double centerHz) {
    if (!std::isfinite(centerHz)) return;
    center_ = centerHz;
    uploadMeta(0, rows_);
}

void History::clear() {
    texelPending_ = false;
    std::fill(rowValid_.begin(), rowValid_.end(), uint8_t{0});
    head_ = -1;
    uploadMeta(0, rows_);
}

int64_t History::rowTimestampNs(uint32_t ageRows) const {
    if (head_ < 0 || ageRows >= rows_) return kNoRowTimestamp;
    int64_t r = head_ - static_cast<int64_t>(ageRows);
    if (r < 0) r += rows_;
    return rowValid_[static_cast<size_t>(r)] ? rowTs_[static_cast<size_t>(r)] : kNoRowTimestamp;
}

ID3D11ShaderResourceView* History::level(int i) const {
    return i >= 0 && i < levels() ? levels_[static_cast<size_t>(i)].srv.Get() : nullptr;
}

uint32_t History::levelWidth(int i) const {
    return i >= 0 && i < levels() ? levels_[static_cast<size_t>(i)].width : 0;
}

// ---- Cursor readout (Task 11) ---------------------------------------------------------------------------------------

namespace {

// IEEE 754 binary16 -> float (R16_FLOAT texel).
float halfToFloat(uint16_t h) {
    const uint32_t sign = static_cast<uint32_t>(h & 0x8000u) << 16;
    const uint32_t exp = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x3FFu;
    uint32_t bits;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {  // subnormal: normalise
            int e = -1;
            do {
                ++e;
                mant <<= 1;
            } while ((mant & 0x400u) == 0);
            bits = sign | (static_cast<uint32_t>(127 - 15 - e) << 23) | ((mant & 0x3FFu) << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);  // inf / NaN
    } else {
        bits = sign | ((exp + 127 - 15) << 23) | (mant << 13);
    }
    float f;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}

}  // namespace

bool History::rowAt(uint32_t ageRows, RowInfo& out) const {
    if (head_ < 0 || ageRows >= rows_) return false;
    int64_t r = head_ - static_cast<int64_t>(ageRows);
    if (r < 0) r += rows_;
    const size_t i = static_cast<size_t>(r);
    if (!rowValid_[i]) return false;
    out = RowInfo{static_cast<uint32_t>(r), rowCenter_[i], rowSpan_[i], rowTs_[i]};
    return true;
}

bool History::requestTexels(ID3D11DeviceContext* ctx, const TexelKey& key) {
    if (!ctx || texelPending_ || key.level >= levels_.size() || key.row >= rows_ || key.count == 0 ||
        key.count > kMaxReadTexels || key.first >= levelWidth(static_cast<int>(key.level)) ||
        key.count > levelWidth(static_cast<int>(key.level)) - key.first)
        return false;
    if (!texelStaging_) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = kMaxReadTexels;
        d.Height = 1;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R16_FLOAT;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev_->CreateTexture2D(&d, nullptr, &texelStaging_))) return false;
    }
    const D3D11_BOX box{key.first, key.row, 0, key.first + key.count, key.row + 1, 1};
    ctx->CopySubresourceRegion(texelStaging_.Get(), 0, 0, 0, 0, levels_[key.level].tex.Get(), 0, &box);
    texelKey_ = key;
    texelPending_ = true;
    return true;
}

bool History::pollTexels(ID3D11DeviceContext* ctx, TexelKey& key, float (&db)[kMaxReadTexels]) {
    if (!ctx || !texelPending_ || !texelStaging_) return false;
    D3D11_MAPPED_SUBRESOURCE m{};
    // DXGI_ERROR_WAS_STILL_DRAWING: not done yet, try again next frame (never stall the render thread).
    if (FAILED(ctx->Map(texelStaging_.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) return false;
    uint16_t h[kMaxReadTexels] = {};
    std::memcpy(h, m.pData, sizeof h);
    ctx->Unmap(texelStaging_.Get(), 0);
    texelPending_ = false;
    key = texelKey_;
    for (uint32_t i = 0; i < kMaxReadTexels; ++i) db[i] = halfToFloat(h[i]);
    return true;
}

}  // namespace zsr::gpu
