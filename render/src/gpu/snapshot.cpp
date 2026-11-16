// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/snapshot.h"

#include <d2d1_1.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "gpu/constants.h"
#include "gpu/png_wic.h"

namespace zsr::gpu {

using Microsoft::WRL::ComPtr;

namespace {

constexpr uint32_t kNight = 0x0B1020FFu;  // 0xRRGGBBAA
constexpr uint32_t kTickColour = 0xE5E7EB99u;
constexpr size_t kMaxPathChars = 32000;

std::string hrMessage(const char* what, HRESULT hr) {
    char buf[200];
    std::snprintf(buf, sizeof buf, "zsr_snapshot_png: %s failed (HRESULT 0x%08lX)", what,
                  static_cast<unsigned long>(hr));
    return buf;
}

}  // namespace

SnapshotMargins snapshotMargins(float dpiScale) {
    const float s = dpiScale > 0 && std::isfinite(dpiScale) ? dpiScale : 1.0f;
    return {static_cast<int>(std::lround(kSnapshotLeftDip * s)), static_cast<int>(std::lround(kSnapshotTopDip * s)),
            static_cast<int>(std::lround(kSnapshotBottomDip * s))};
}

HRESULT composeSnapshot(const DeviceBundle& gpu, TextLayer& text, ID3D11Texture2D* frame,
                        const SnapshotContent& c, std::vector<uint8_t>& bgra, int& outW, int& outH) {
    ID2D1DeviceContext* dc = text.context();
    if (!gpu.dev || !gpu.ctx || !dc || !frame) return E_UNEXPECTED;
    D3D11_TEXTURE2D_DESC fd{};
    frame->GetDesc(&fd);
    if (fd.Format != DXGI_FORMAT_B8G8R8A8_UNORM) return E_INVALIDARG;
    const float s = c.dpiScale > 0 && std::isfinite(c.dpiScale) ? c.dpiScale : 1.0f;
    const SnapshotMargins m = snapshotMargins(s);
    const int fw = static_cast<int>(fd.Width), fh = static_cast<int>(fd.Height);
    const int W = fw + m.left, H = fh + m.top + m.bottom;
    if (W > kMaxTargetDim || H > kMaxTargetDim) return E_INVALIDARG;

    // A private copy of the frame the D2D bitmap can sample (the backbuffer may lack SHADER_RESOURCE).
    D3D11_TEXTURE2D_DESC td{};
    td.Width = fd.Width;
    td.Height = fd.Height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> frameCopy;
    HRESULT hr = gpu.dev->CreateTexture2D(&td, nullptr, &frameCopy);
    if (FAILED(hr)) return hr;
    gpu.ctx->CopyResource(frameCopy.Get(), frame);

    // The output canvas: a render target D2D draws on, and a staging texture to read it back.
    D3D11_TEXTURE2D_DESC od = td;
    od.Width = static_cast<UINT>(W);
    od.Height = static_cast<UINT>(H);
    od.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> canvas;
    hr = gpu.dev->CreateTexture2D(&od, nullptr, &canvas);
    if (FAILED(hr)) return hr;
    ComPtr<IDXGISurface> canvasSurface, frameSurface;
    hr = canvas.As(&canvasSurface);
    if (FAILED(hr)) return hr;
    hr = frameCopy.As(&frameSurface);
    if (FAILED(hr)) return hr;
    const D2D1_PIXEL_FORMAT pf = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
    ComPtr<ID2D1Bitmap1> canvasBitmap, frameBitmap;
    hr = dc->CreateBitmapFromDxgiSurface(
        canvasSurface.Get(),
        D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, pf, 96.0f, 96.0f),
        &canvasBitmap);
    if (FAILED(hr)) return hr;
    hr = dc->CreateBitmapFromDxgiSurface(
        frameSurface.Get(), D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, pf, 96.0f, 96.0f), &frameBitmap);
    if (FAILED(hr)) return hr;
    ComPtr<ID2D1SolidColorBrush> brush;
    hr = dc->CreateSolidColorBrush(d2dColor(kTickColour), &brush);
    if (FAILED(hr)) return hr;

    ComPtr<ID2D1Image> prevTarget;
    dc->GetTarget(&prevTarget);
    dc->SetTarget(canvasBitmap.Get());
    dc->BeginDraw();
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    dc->Clear(d2dColor(kNight));
    // The frame at (left, top), pixel for pixel.
    const D2D1_RECT_F dest = D2D1::RectF(static_cast<float>(m.left), static_cast<float>(m.top),
                                         static_cast<float>(m.left + fw), static_cast<float>(m.top + fh));
    dc->DrawBitmap(frameBitmap.Get(), dest, 1.0f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    // Frequency axis along the bottom margin: tick marks, then the labels (TextLayer::drawAxes, R38).
    const Rect freqAxis{static_cast<float>(m.left), static_cast<float>(m.top + fh), static_cast<float>(fw),
                        static_cast<float>(m.bottom)};
    if (c.spanHz > 0 && std::isfinite(c.lowHz)) {
        for (const Tick& t : c.freqTicks) {
            const double x = freqAxis.x + (t.value - c.lowHz) / c.spanHz * freqAxis.w;
            if (!(x >= freqAxis.x) || !(x <= freqAxis.right())) continue;
            const float fx = static_cast<float>(std::floor(x)) + 0.5f;
            dc->DrawLine(D2D1::Point2F(fx, freqAxis.y), D2D1::Point2F(fx, freqAxis.y + 4.0f * s), brush.Get(), 1.0f);
        }
    }
    // Time labels in the left margin (their y is in frame pixels).
    std::vector<std::pair<float, std::string>> timeLabels;
    timeLabels.reserve(c.timeLabels.size());
    for (const auto& [y, label] : c.timeLabels) timeLabels.emplace_back(y + static_cast<float>(m.top), label);
    const Rect timeColumn{0.0f, static_cast<float>(m.top), static_cast<float>(m.left), static_cast<float>(fh)};
    text.drawAxes(dc, freqAxis, c.freqTicks, c.lowHz, c.spanHz, timeColumn, timeLabels, 0, s);
    // The header in the top margin at (56, 2) DIP.
    text.drawLabel(dc, c.header, static_cast<float>(m.left), 2.0f * s,
                   std::max(0.0f, static_cast<float>(W - m.left)), s);
    hr = dc->EndDraw();
    dc->SetTarget(prevTarget.Get());
    if (FAILED(hr)) return hr;

    D3D11_TEXTURE2D_DESC sd = od;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    hr = gpu.dev->CreateTexture2D(&sd, nullptr, &staging);
    if (FAILED(hr)) return hr;
    // D2D shares the immediate context: its work is queued before this copy.
    gpu.ctx->CopyResource(staging.Get(), canvas.Get());
    D3D11_MAPPED_SUBRESOURCE map{};
    hr = gpu.ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map);
    if (FAILED(hr)) return hr;
    bgra.assign(static_cast<size_t>(W) * static_cast<size_t>(H) * 4, 0);
    for (int y = 0; y < H; ++y)
        std::memcpy(&bgra[static_cast<size_t>(y) * static_cast<size_t>(W) * 4],
                    static_cast<const uint8_t*>(map.pData) + static_cast<size_t>(y) * map.RowPitch,
                    static_cast<size_t>(W) * 4);
    gpu.ctx->Unmap(staging.Get(), 0);
    outW = W;
    outH = H;
    return S_OK;
}

zsr_status snapshotPathToWide(const char* utf8, std::wstring& out, std::string& err) {
    out.clear();
    if (!utf8 || !*utf8) {
        err = "zsr_snapshot_png: path is NULL or empty";
        return ZSR_ERR_INVALID_ARG;
    }
    const size_t len = std::strlen(utf8);
    if (len > kMaxPathChars) {
        err = "zsr_snapshot_png: path is too long";
        return ZSR_ERR_INVALID_ARG;
    }
    // MB_ERR_INVALID_CHARS rejects overlong forms, surrogates and truncated sequences.
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, static_cast<int>(len), nullptr, 0);
    if (n <= 0) {
        err = "zsr_snapshot_png: path is not valid UTF-8";
        return ZSR_ERR_INVALID_ARG;
    }
    std::wstring w(static_cast<size_t>(n), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, static_cast<int>(len), w.data(), n) != n) {
        err = "zsr_snapshot_png: path is not valid UTF-8";
        return ZSR_ERR_INVALID_ARG;
    }
    // The device namespace (\\.\pipe\..., \\.\GLOBALROOT\...) names devices and pipes, never a place for a snapshot.
    if (w.size() >= 4 && (w[0] == L'\\' || w[0] == L'/') && (w[1] == L'\\' || w[1] == L'/') && w[2] == L'.' &&
        (w[3] == L'\\' || w[3] == L'/')) {
        err = "zsr_snapshot_png: device-namespace paths are not allowed";
        return ZSR_ERR_INVALID_ARG;
    }
    out = std::move(w);
    return ZSR_OK;
}

zsr_status writePngAtomic(const std::wstring& path, const std::vector<uint8_t>& bgra, int w, int h,
                          std::string& err, const std::function<bool()>& wanted) {
    static std::atomic<uint32_t> counter{0};
    const std::wstring tmp = path + L"." + std::to_wstring(GetCurrentProcessId()) + L"-" +
                             std::to_wstring(counter.fetch_add(1) + 1) + L".tmp";
    HRESULT hr = encodePngBgra(tmp, bgra.data(), w, h, w * 4);
    if (FAILED(hr)) {
        DeleteFileW(tmp.c_str());
        err = hrMessage("PNG encode", hr);
        return ZSR_ERR_IO;
    }
    if (wanted && !wanted()) {
        DeleteFileW(tmp.c_str());
        err = "zsr_snapshot_png: cancelled";
        return ZSR_ERR_STATE;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        hr = HRESULT_FROM_WIN32(GetLastError());
        DeleteFileW(tmp.c_str());
        err = hrMessage("replacing the target file", hr);
        return ZSR_ERR_IO;
    }
    return ZSR_OK;
}

}  // namespace zsr::gpu
