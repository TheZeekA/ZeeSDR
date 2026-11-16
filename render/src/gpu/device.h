// SPDX-License-Identifier: GPL-3.0-or-later
// The D3D11 device with Direct2D 1.1 / DirectWrite interop on it (P3).
#pragma once
#include <windows.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <wrl/client.h>

namespace zsr::gpu {

using Microsoft::WRL::ComPtr;

struct DeviceBundle {
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID2D1Factory1> d2dFactory;
    ComPtr<ID2D1Device> d2d;
    ComPtr<IDWriteFactory> dwrite;
    bool warp = false;
};

// adapter: ZSR_ADAPTER_DEFAULT (-1), ZSR_ADAPTER_WARP (-2) or a DXGI adapter index. Feature level 11_0 minimum,
// BGRA_SUPPORT (D2D interop). debugLayer adds D3D11_CREATE_DEVICE_DEBUG and fails (DXGI_ERROR_SDK_COMPONENT_MISSING)
// when the SDK layers aren't installed. On failure `out` is left empty.
HRESULT createDevice(int adapter, bool debugLayer, DeviceBundle& out);

// The losses P13 handles: DXGI_ERROR_DEVICE_REMOVED / RESET / HUNG / DRIVER_INTERNAL_ERROR.
bool isDeviceLoss(HRESULT hr);

}  // namespace zsr::gpu
