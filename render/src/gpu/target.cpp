// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/target.h"

#include <algorithm>
#include <cstring>

#include "gpu/constants.h"

namespace zsr::gpu {

int clampTargetDim(int v) { return std::clamp(v, 1, kMaxTargetDim); }

Target::~Target() = default;

namespace {

constexpr UINT kSwapFlags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

DXGI_SWAP_CHAIN_DESC1 swapDesc(int w, int h) {
    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Width = static_cast<UINT>(clampTargetDim(w));
    d.Height = static_cast<UINT>(clampTargetDim(h));
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 2;
    d.Scaling = DXGI_SCALING_STRETCH;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    d.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    d.Flags = kSwapFlags;
    return d;
}

HRESULT factoryOf(ID3D11Device* dev, ComPtr<IDXGIFactory2>& out) {
    ComPtr<IDXGIDevice> dxgiDevice;
    HRESULT hr = dev->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
    if (FAILED(hr)) return hr;
    ComPtr<IDXGIAdapter> adapter;
    hr = dxgiDevice->GetAdapter(&adapter);
    if (FAILED(hr)) return hr;
    return adapter->GetParent(IID_PPV_ARGS(&out));
}

class SwapChainTarget final : public Target {
public:
    ~SwapChainTarget() override {
        backbuffer_.Reset();
        // Detach from the panel first (UI thread: Target lifetime is managed on the creating thread).
        if (panel_) panel_->SetSwapChain(nullptr);
        panel_.Reset();
        if (waitable_) CloseHandle(waitable_);
        swap_.Reset();
    }

    // Takes a created swap chain; finishes the common setup.
    HRESULT init(ComPtr<IDXGISwapChain1> sc, int w, int h, float scale, ComPtr<ISwapChainPanelNative> panel) {
        HRESULT hr = sc.As(&swap_);
        if (FAILED(hr)) return hr;
        hr = swap_->SetMaximumFrameLatency(1);
        if (FAILED(hr)) return hr;
        waitable_ = swap_->GetFrameLatencyWaitableObject();
        if (!waitable_) return E_FAIL;
        w_ = clampTargetDim(w);
        h_ = clampTargetDim(h);
        scale_ = scale;
        if (panel) {
            hr = applyMatrix();
            if (FAILED(hr)) return hr;
            hr = panel->SetSwapChain(swap_.Get());
            if (FAILED(hr)) return hr;
            panel_ = std::move(panel);
        }
        return swap_->GetBuffer(0, IID_PPV_ARGS(&backbuffer_));
    }

    HRESULT resize(int w, int h, float scale) override {
        w = clampTargetDim(w);
        h = clampTargetDim(h);
        if (w != w_ || h != h_) {
            backbuffer_.Reset();
            HRESULT hr = swap_->ResizeBuffers(0, static_cast<UINT>(w), static_cast<UINT>(h), DXGI_FORMAT_UNKNOWN,
                                              kSwapFlags);
            if (FAILED(hr)) return hr;
            w_ = w;
            h_ = h;
            hr = swap_->GetBuffer(0, IID_PPV_ARGS(&backbuffer_));
            if (FAILED(hr)) return hr;
        }
        scale_ = scale;
        return panel_ ? applyMatrix() : S_OK;
    }

    ID3D11Texture2D* backbuffer() override { return backbuffer_.Get(); }
    HRESULT present(int syncInterval) override { return swap_->Present(static_cast<UINT>(syncInterval), 0); }
    HANDLE waitable() override { return waitable_; }
    bool frameStatistics(uint32_t& presentCount, uint32_t& syncRefreshCount) override {
        DXGI_FRAME_STATISTICS fs{};
        if (FAILED(swap_->GetFrameStatistics(&fs))) return false;
        presentCount = fs.PresentCount;
        syncRefreshCount = fs.SyncRefreshCount;
        return true;
    }

private:
    // Backbuffer pixels map 1:1 to physical pixels on a panel laid out in DIPs (spike R2).
    HRESULT applyMatrix() {
        DXGI_MATRIX_3X2_F m{};
        m._11 = 1.0f / scale_;
        m._22 = 1.0f / scale_;
        return swap_->SetMatrixTransform(&m);
    }

    ComPtr<IDXGISwapChain2> swap_;
    ComPtr<ID3D11Texture2D> backbuffer_;
    ComPtr<ISwapChainPanelNative> panel_;
    HANDLE waitable_ = nullptr;
};

}  // namespace

std::unique_ptr<Target> makeHwndTarget(DeviceBundle& b, HWND hwnd, int w, int h, HRESULT& hr) {
    ComPtr<IDXGIFactory2> factory;
    hr = factoryOf(b.dev.Get(), factory);
    if (FAILED(hr)) return nullptr;
    const DXGI_SWAP_CHAIN_DESC1 desc = swapDesc(w, h);
    ComPtr<IDXGISwapChain1> sc;
    hr = factory->CreateSwapChainForHwnd(b.dev.Get(), hwnd, &desc, nullptr, nullptr, &sc);
    if (FAILED(hr)) return nullptr;
    factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    auto t = std::make_unique<SwapChainTarget>();
    hr = t->init(std::move(sc), w, h, 1.0f, nullptr);
    if (FAILED(hr)) return nullptr;
    return t;
}

std::unique_ptr<Target> makePanelTarget(DeviceBundle& b, IUnknown* panel, int w, int h, float scale, HRESULT& hr) {
    if (!panel) {
        hr = E_POINTER;
        return nullptr;
    }
    ComPtr<ISwapChainPanelNative> native;
    hr = panel->QueryInterface(__uuidof(ISwapChainPanelNative), reinterpret_cast<void**>(native.GetAddressOf()));
    if (FAILED(hr)) return nullptr;
    ComPtr<IDXGIFactory2> factory;
    hr = factoryOf(b.dev.Get(), factory);
    if (FAILED(hr)) return nullptr;
    const DXGI_SWAP_CHAIN_DESC1 desc = swapDesc(w, h);
    ComPtr<IDXGISwapChain1> sc;
    hr = factory->CreateSwapChainForComposition(b.dev.Get(), &desc, nullptr, &sc);
    if (FAILED(hr)) return nullptr;
    auto t = std::make_unique<SwapChainTarget>();
    hr = t->init(std::move(sc), w, h, scale, std::move(native));
    if (FAILED(hr)) return nullptr;
    return t;
}

HRESULT OffscreenTarget::resize(int w, int h, float scale) {
    w = clampTargetDim(w);
    h = clampTargetDim(h);
    scale_ = scale;
    if (tex_ && w == w_ && h == h_) return S_OK;
    tex_.Reset();
    staging_.Reset();
    D3D11_TEXTURE2D_DESC d{};
    d.Width = static_cast<UINT>(w);
    d.Height = static_cast<UINT>(h);
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    HRESULT hr = dev_->CreateTexture2D(&d, nullptr, &tex_);
    if (FAILED(hr)) return hr;
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = dev_->CreateTexture2D(&d, nullptr, &staging_);
    if (FAILED(hr)) {
        tex_.Reset();
        return hr;
    }
    w_ = w;
    h_ = h;
    return S_OK;
}

HRESULT OffscreenTarget::readback(ID3D11DeviceContext* ctx, std::vector<uint8_t>& out) {
    if (!tex_) return E_UNEXPECTED;
    ctx->CopyResource(staging_.Get(), tex_.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    HRESULT hr = ctx->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &m);
    if (FAILED(hr)) return hr;
    const size_t row = static_cast<size_t>(w_) * 4;
    out.resize(row * static_cast<size_t>(h_));
    const auto* src = static_cast<const uint8_t*>(m.pData);
    for (int y = 0; y < h_; ++y) std::memcpy(out.data() + row * y, src + static_cast<size_t>(m.RowPitch) * y, row);
    ctx->Unmap(staging_.Get(), 0);
    return S_OK;
}

std::unique_ptr<Target> makeOffscreenTarget(DeviceBundle& b, int w, int h, HRESULT& hr) {
    auto t = std::make_unique<OffscreenTarget>(b);
    hr = t->resize(w, h, 1.0f);
    if (FAILED(hr)) return nullptr;
    return t;
}

}  // namespace zsr::gpu
