// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/device.h"

#include <dxgi1_2.h>

#include <utility>

namespace zsr::gpu {

namespace {
constexpr int kAdapterWarp = -2;     // ZSR_ADAPTER_WARP
// WARP reports the "Microsoft Basic Render Driver" ids.
constexpr UINT kWarpVendor = 0x1414;
constexpr UINT kWarpDevice = 0x8c;
}  // namespace

bool isDeviceLoss(HRESULT hr) {
    return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG ||
           hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}

HRESULT createDevice(int adapter, bool debugLayer, DeviceBundle& out) {
    out = DeviceBundle{};
    if (adapter < kAdapterWarp) return E_INVALIDARG;

    ComPtr<IDXGIAdapter1> dxgiAdapter;
    D3D_DRIVER_TYPE driver = D3D_DRIVER_TYPE_HARDWARE;  // ZSR_ADAPTER_DEFAULT
    if (adapter == kAdapterWarp) {
        driver = D3D_DRIVER_TYPE_WARP;
    } else if (adapter >= 0) {
        ComPtr<IDXGIFactory1> factory;
        HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
        if (FAILED(hr)) return hr;
        hr = factory->EnumAdapters1(static_cast<UINT>(adapter), &dxgiAdapter);
        if (FAILED(hr)) return hr;  // DXGI_ERROR_NOT_FOUND for an index past the last adapter
        driver = D3D_DRIVER_TYPE_UNKNOWN;
    }

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    if (debugLayer) flags |= D3D11_CREATE_DEVICE_DEBUG;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    DeviceBundle b;
    D3D_FEATURE_LEVEL got{};
    HRESULT hr = D3D11CreateDevice(dxgiAdapter.Get(), driver, nullptr, flags, levels, ARRAYSIZE(levels),
                                   D3D11_SDK_VERSION, &b.dev, &got, &b.ctx);
    if (FAILED(hr)) return hr;
    if (got < D3D_FEATURE_LEVEL_11_0) return DXGI_ERROR_UNSUPPORTED;

    // Which adapter did we get? (ZSR_ADAPTER_DEFAULT may well be WARP on a machine without a GPU driver.)
    ComPtr<IDXGIDevice> dxgiDevice;
    hr = b.dev.As(&dxgiDevice);
    if (FAILED(hr)) return hr;
    ComPtr<IDXGIAdapter> used;
    hr = dxgiDevice->GetAdapter(&used);
    if (FAILED(hr)) return hr;
    DXGI_ADAPTER_DESC desc{};
    hr = used->GetDesc(&desc);
    if (FAILED(hr)) return hr;
    b.warp = desc.VendorId == kWarpVendor && desc.DeviceId == kWarpDevice;

    D2D1_FACTORY_OPTIONS fo{};
    // Multi-threaded: the device is used by the render thread, and by the creating thread during zsr_recover.
    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, __uuidof(ID2D1Factory1), &fo,
                           reinterpret_cast<void**>(b.d2dFactory.GetAddressOf()));
    if (FAILED(hr)) return hr;
    hr = b.d2dFactory->CreateDevice(dxgiDevice.Get(), &b.d2d);
    if (FAILED(hr)) return hr;
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                             reinterpret_cast<IUnknown**>(b.dwrite.GetAddressOf()));
    if (FAILED(hr)) return hr;

    out = std::move(b);
    return S_OK;
}

}  // namespace zsr::gpu
