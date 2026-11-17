// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/png_wic.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <limits>
#include <utility>

namespace zsr::gpu {

using Microsoft::WRL::ComPtr;

namespace {

// COM for the duration of a call: uninitialised again only if this call initialised it. A thread already in an
// STA (RPC_E_CHANGED_MODE) keeps it; WIC works in either apartment.
class ComScope {
public:
    ComScope() : hr_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(hr_)) CoUninitialize();
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
    bool ok() const { return SUCCEEDED(hr_) || hr_ == RPC_E_CHANGED_MODE; }
    HRESULT hr() const { return hr_; }

private:
    HRESULT hr_;
};

HRESULT wicFactory(ComPtr<IWICImagingFactory>& out) {
    return CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&out));
}

}  // namespace

HRESULT encodePngBgra(const std::wstring& path, const uint8_t* bgra, int w, int h, int stride) {
    if (!bgra || w <= 0 || h <= 0 || stride < w * 4) return E_INVALIDARG;
    if (static_cast<uint64_t>(stride) * static_cast<uint64_t>(h) > std::numeric_limits<UINT>::max())
        return E_INVALIDARG;
    ComScope com;
    if (!com.ok()) return com.hr();
    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = wicFactory(factory);
    if (FAILED(hr)) return hr;
    ComPtr<IWICStream> stream;
    hr = factory->CreateStream(&stream);
    if (FAILED(hr)) return hr;
    hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    if (FAILED(hr)) return hr;
    ComPtr<IWICBitmapEncoder> encoder;
    hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (FAILED(hr)) return hr;
    hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    if (FAILED(hr)) return hr;
    ComPtr<IWICBitmapFrameEncode> frame;
    hr = encoder->CreateNewFrame(&frame, nullptr);
    if (FAILED(hr)) return hr;
    hr = frame->Initialize(nullptr);
    if (FAILED(hr)) return hr;
    hr = frame->SetSize(static_cast<UINT>(w), static_cast<UINT>(h));
    if (FAILED(hr)) return hr;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    hr = frame->SetPixelFormat(&fmt);
    if (FAILED(hr)) return hr;
    // SetPixelFormat may silently pick another format; writing BGRA bytes into it gives a striped image (pitfall 7).
    if (fmt != GUID_WICPixelFormat32bppBGRA) return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    hr = frame->WritePixels(static_cast<UINT>(h), static_cast<UINT>(stride),
                            static_cast<UINT>(static_cast<uint64_t>(stride) * static_cast<uint64_t>(h)),
                            const_cast<BYTE*>(bgra));
    if (FAILED(hr)) return hr;
    hr = frame->Commit();
    if (FAILED(hr)) return hr;
    hr = encoder->Commit();
    if (FAILED(hr)) return hr;
    return stream->Commit(STGC_DEFAULT);
}

HRESULT decodePngBgra(const std::wstring& path, std::vector<uint8_t>& bgra, int& w, int& h) {
    ComScope com;
    if (!com.ok()) return com.hr();
    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = wicFactory(factory);
    if (FAILED(hr)) return hr;
    ComPtr<IWICBitmapDecoder> decoder;
    hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                            &decoder);
    if (FAILED(hr)) return hr;
    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr)) return hr;
    ComPtr<IWICBitmapSource> bgraSource;
    hr = WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &bgraSource);
    if (FAILED(hr)) return hr;
    UINT uw = 0, uh = 0;
    hr = bgraSource->GetSize(&uw, &uh);
    if (FAILED(hr)) return hr;
    if (uw == 0 || uh == 0 || uw > 16384 || uh > 16384) return WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
    const UINT stride = uw * 4;
    std::vector<uint8_t> out(static_cast<size_t>(stride) * uh);
    hr = bgraSource->CopyPixels(nullptr, stride, static_cast<UINT>(out.size()), out.data());
    if (FAILED(hr)) return hr;
    bgra = std::move(out);
    w = static_cast<int>(uw);
    h = static_cast<int>(uh);
    return S_OK;
}

}  // namespace zsr::gpu
