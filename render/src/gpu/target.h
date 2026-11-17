// SPDX-License-Identifier: GPL-3.0-or-later
// Render targets: an HWND flip swap chain, a WinUI SwapChainPanel composition swap chain, and an offscreen texture
// with CPU readback (tests).
#pragma once
#include <windows.h>

#include <d3d11.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <vector>

#include "gpu/device.h"

namespace zsr::gpu {

// WinUI 3's ISwapChainPanelNative (microsoft.ui.xaml.media.dxinterop.h, WindowsAppSDK 1.8). Declared here so the
// renderer doesn't need the Windows App SDK headers. Not the UWP f92f19d2-... interface (spike pitfall 1).
struct __declspec(uuid("63aad0b8-7c24-40ff-85a8-640d944cc325")) __declspec(novtable) ISwapChainPanelNative
    : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetSwapChain(IDXGISwapChain* swapChain) = 0;
};

// Sizes passed to the factories and to resize() are clamped to [1, kMaxTargetDim].
int clampTargetDim(int v);

class Target {
public:
    virtual ~Target();
    // The caller has released every view of backbuffer() and called ClearState first (spike R4).
    virtual HRESULT resize(int w, int h, float scale) = 0;
    virtual ID3D11Texture2D* backbuffer() = 0;
    // Swap chains: Present(syncInterval, 0); may return DXGI_STATUS_OCCLUDED. Offscreen: S_OK.
    virtual HRESULT present(int syncInterval) = 0;
    virtual HANDLE waitable() = 0;  // the frame-latency waitable object; null offscreen
    // DXGI_FRAME_STATISTICS (PresentCount, SyncRefreshCount) of the swap chain; false offscreen or when GetFrameStatistics
    // fails (the spike saw DXGI_ERROR_FRAME_STATISTICS_DISJOINT and DXGI_ERROR_INVALID_CALL).
    virtual bool frameStatistics(uint32_t& presentCount, uint32_t& syncRefreshCount) {
        presentCount = syncRefreshCount = 0;
        return false;
    }
    int width() const { return w_; }
    int height() const { return h_; }
    float scale() const { return scale_; }

protected:
    int w_ = 0, h_ = 0;
    float scale_ = 1.0f;
};

// CreateSwapChainForHwnd: FLIP_SEQUENTIAL, 2 buffers, B8G8R8A8_UNORM, FRAME_LATENCY_WAITABLE_OBJECT,
// SetMaximumFrameLatency(1).
std::unique_ptr<Target> makeHwndTarget(DeviceBundle&, HWND, int w, int h, HRESULT& hr);
// QIs `panel` for ISwapChainPanelNative (E_NOINTERFACE if it isn't a panel), CreateSwapChainForComposition (same
// settings), SetSwapChain, SetMatrixTransform(1/scale) on create and on every resize (spike R2). The destructor calls
// SetSwapChain(nullptr), so it must run on the panel's UI thread (the creating thread).
std::unique_ptr<Target> makePanelTarget(DeviceBundle&, IUnknown* panel, int w, int h, float scale, HRESULT& hr);

// BGRA render target + staging texture for readback.
class OffscreenTarget final : public Target {
public:
    explicit OffscreenTarget(DeviceBundle& b) : dev_(b.dev) {}
    HRESULT resize(int w, int h, float scale) override;
    ID3D11Texture2D* backbuffer() override { return tex_.Get(); }
    HRESULT present(int) override { return S_OK; }
    HANDLE waitable() override { return nullptr; }
    // Copies the texture into `out` (top-down BGRA8, rows of width()*4 bytes).
    HRESULT readback(ID3D11DeviceContext* ctx, std::vector<uint8_t>& out);

private:
    ComPtr<ID3D11Device> dev_;
    ComPtr<ID3D11Texture2D> tex_, staging_;
};
std::unique_ptr<Target> makeOffscreenTarget(DeviceBundle&, int w, int h, HRESULT& hr);

}  // namespace zsr::gpu
