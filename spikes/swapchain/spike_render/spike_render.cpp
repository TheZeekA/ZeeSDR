// SPDX-License-Identifier: GPL-3.0-or-later
// THROWAWAY spike (Task 14): D3D11 waterfall rendered into a WinUI 3 SwapChainPanel.
//
// Model (spec §7.1): raw dB history in an R16_FLOAT ring texture (2048 bins x 2048 rows),
// palette = 256-entry 1D LUT sampled in the pixel shader, scroll = texture-offset uniform
// with sub-row interpolation so the image scrolls at display refresh independent of the
// (synthetic) FFT rate. Own render thread, FLIP_SEQUENTIAL composition swap chain, paced
// by the frame-latency waitable object.
//
// Required exports: sr_attach / sr_resize / sr_detach. Everything else is spike-only
// instrumentation (stats, readback, screen/window grabs, PNG writer, sr_hwnd_test = same loop on a
// plain HWND swap chain for comparison) and experiment knobs read from SPIKE_* env vars at attach
// (see FINDINGS.md). sr_set_self_cap enables app-side pacing (the mitigation for driver frame caps).

#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_3.h>
#include <d3dcompiler.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <DirectXPackedVector.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <intrin.h>
#include <vector>

using Microsoft::WRL::ComPtr;

// From microsoft.ui.xaml.media.dxinterop.h (Microsoft.WindowsAppSDK.WinUI 1.8). Declared locally so
// the CMake build does not depend on the NuGet cache path. NOTE: WinUI 3's IID differs from the UWP
// (Windows.UI.Xaml) ISwapChainPanelNative IID f92f19d2-...
MIDL_INTERFACE("63aad0b8-7c24-40ff-85a8-640d944cc325")
ISwapChainPanelNative : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetSwapChain(IDXGISwapChain* swapChain) = 0;
};

namespace {

constexpr UINT kBins = 2048;
constexpr UINT kRows = 2048;  // history rows (ring)
constexpr UINT kLut = 256;
constexpr DXGI_FORMAT kFmt = DXGI_FORMAT_B8G8R8A8_UNORM;
constexpr UINT kScFlags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

// Fullscreen triangle; newest row at the top; s is in row units (integer s = exact row centre).
const char* kShader = R"(
cbuffer C : register(b0) {
    float headRow; float frac; float rowsPerPixel; float vpWidth;
    float dbMin; float dbMax; float histRows; float pad;
};
Texture2D<float> hist : register(t0);
Texture1D<float4> lut : register(t1);
SamplerState sWrapV : register(s0);
SamplerState sClamp : register(s1);
float4 vs(uint id : SV_VertexID) : SV_Position {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}
float4 ps(float4 pos : SV_Position) : SV_Target {
    float y = pos.y - 0.5;
    float s = headRow - 1.0 + frac - y * rowsPerPixel;
    float v = (s + 0.5) / histRows;
    float u = pos.x / vpWidth;
    float db = hist.SampleLevel(sWrapV, float2(u, v), 0);
    float n = saturate((db - dbMin) / (dbMax - dbMin));
    float3 c = lut.SampleLevel(sClamp, n * (255.0 / 256.0) + 0.5 / 256.0, 0).rgb;
    return float4(c, 1);
}
)";

struct CB {
    float headRow, frac, rowsPerPixel, vpWidth;
    float dbMin, dbMax, histRows, pad;
};

struct SrStats {
    double wallSec;
    int32_t frames;
    double p50Ms, p95Ms, p99Ms, maxMs, meanMs;
    double refreshMs;
    int32_t lateFrames;  // interval > 1.5 x refresh
    double cpuPct;       // GetThreadTimes(kernel+user) / wall, % of one core
    double busyPct;      // QPC wake->present-return / wall
    int32_t bbW, bbH;
    float scale;
    int32_t resizes;
    int32_t deviceRemoved;
    int32_t presentErrors;
    int32_t frameStatsOk;
    uint32_t presentCountDelta, presentRefreshCountDelta, syncRefreshCountDelta;
    int64_t fftRows;
    int64_t frameIndex;
    int32_t paletteId;
    int32_t waitTimeouts;
    double waitPct;     // time blocked in WaitForSingleObjectEx(waitable) / wall
    double presentPct;  // time inside Present() / wall
    int32_t bufferCount, maxLatency;
    int32_t presentSync;
    wchar_t adapter[128];
    double cpuCyclesPct;
    int32_t selfCapHz;
};

struct SrReadbackInfo {
    int64_t frameIndex;          // frame whose backbuffer was copied
    int64_t paletteAppliedFrame; // frame on which the current palette was first used
    int32_t paletteId;
    int32_t w, h;
    float scale;
    int64_t requestFrame;        // value of the frame counter when the request was registered (frame in flight)
};

// ---------------------------------------------------------------- palettes
struct Stop { float t, r, g, b; };
void buildLut(int id, uint8_t* out /*kLut*4 RGBA*/) {
    static const Stop aurora[] = {{0.00f, 0.03f, 0.04f, 0.12f}, {0.25f, 0.04f, 0.32f, 0.40f},
                                  {0.45f, 0.10f, 0.72f, 0.80f}, {0.65f, 0.48f, 0.32f, 0.90f},
                                  {0.82f, 0.90f, 0.25f, 0.70f}, {1.00f, 1.00f, 0.95f, 0.88f}};
    static const Stop ember[] = {{0.00f, 0.05f, 0.02f, 0.02f}, {0.35f, 0.45f, 0.06f, 0.02f},
                                 {0.65f, 0.90f, 0.40f, 0.05f}, {1.00f, 1.00f, 0.95f, 0.70f}};
    for (UINT i = 0; i < kLut; ++i) {
        float t = i / float(kLut - 1), r, g, b;
        if (id == 1) {
            r = g = b = t;  // Grayscale
        } else {
            const Stop* s = id == 2 ? ember : aurora;
            size_t n = id == 2 ? std::size(ember) : std::size(aurora);
            size_t k = 0;
            while (k + 2 < n && t > s[k + 1].t) ++k;
            float a = std::clamp((t - s[k].t) / (s[k + 1].t - s[k].t), 0.f, 1.f);
            r = s[k].r + (s[k + 1].r - s[k].r) * a;
            g = s[k].g + (s[k + 1].g - s[k].g) * a;
            b = s[k].b + (s[k + 1].b - s[k].b) * a;
        }
        out[i * 4 + 0] = uint8_t(std::lround(r * 255));
        out[i * 4 + 1] = uint8_t(std::lround(g * 255));
        out[i * 4 + 2] = uint8_t(std::lround(b * 255));
        out[i * 4 + 3] = 255;
    }
}

// ---------------------------------------------------------------- synthetic FFT rows
struct Synth {
    uint64_t rng = 0x9E3779B97F4A7C15ull;
    std::vector<float> db = std::vector<float>(kBins);
    std::vector<uint16_t> half = std::vector<uint16_t>(kBins);
    float u01() {
        rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
        return ((rng >> 40) + 0.5f) * (1.0f / 16777216.0f);
    }
    // Row for time t (seconds): exponential-distributed noise power around -100 dB plus 3 drifting carriers.
    void row(double t) {
        const float floorPow = 1e-10f;
        struct C { float base, amp, hz, dB, w; } cs[3] = {
            {500.f, 120.f, 0.05f, -45.f, 3.f}, {1100.f, 300.f, 0.021f, -60.f, 6.f}, {1600.f, 40.f, 0.3f, -72.f, 1.5f}};
        for (UINT b = 0; b < kBins; ++b) db[b] = floorPow * -std::log(u01());
        for (auto& c : cs) {
            float centre = c.base + c.amp * float(std::sin(6.283185307 * c.hz * t));
            float pk = std::pow(10.f, c.dB / 10.f);
            int lo = std::max(0, int(centre - 5 * c.w)), hi = std::min(int(kBins) - 1, int(centre + 5 * c.w));
            for (int b = lo; b <= hi; ++b) {
                float d = (b - centre) / c.w;
                db[b] += pk * std::exp(-d * d);
            }
        }
        for (UINT b = 0; b < kBins; ++b) db[b] = 10.f * std::log10(db[b]);
        DirectX::PackedVector::XMConvertFloatToHalfStream(half.data(), 2, db.data(), 4, kBins);
    }
};

// ---------------------------------------------------------------- renderer state
struct Renderer {
    ComPtr<ISwapChainPanelNative> panel;
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGISwapChain2> sc;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11Texture2D> hist;
    ComPtr<ID3D11ShaderResourceView> histSrv;
    ComPtr<ID3D11Texture1D> lut;
    ComPtr<ID3D11ShaderResourceView> lutSrv;
    ComPtr<ID3D11SamplerState> sWrap, sClamp;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> cb;
    ComPtr<ID3D11Texture2D> staging;
    HANDLE waitable = nullptr;
    std::thread thread;
    std::atomic<bool> running{false};

    // Size state. pending* written by UI thread, applied by render thread.
    std::mutex m;
    std::condition_variable cv;
    int pendW = 0, pendH = 0;
    float pendScale = 1.f;
    uint64_t resizeReq = 0, resizeDone = 0;
    int curW = 0, curH = 0;
    float curScale = 1.f;
    bool syncResize = true;

    std::atomic<int> pendingPalette{-1};
    int paletteId = 0;
    int64_t paletteAppliedFrame = 0;
    std::atomic<float> fftRate{20.f};
    std::atomic<float> pixelsPerRow{1.f};

    // Readback request (one at a time).
    uint8_t* rbDst = nullptr;
    int rbCap = 0;
    bool rbWant = false, rbDone = false;
    int64_t rbRequestFrame = 0;
    int rbResult = 0;
    SrReadbackInfo rbInfo{};

    // Stats (guarded by m).
    std::vector<double> intervals;  // ms
    int64_t lastWakeQpc = 0;
    int64_t statsStartQpc = 0;
    uint64_t statsStartCpu100ns = 0;
    uint64_t statsStartCycles = 0, statsStartTsc = 0;
    double busyMs = 0, waitMs = 0, presentMs = 0;
    int bufferCount = 2, maxLatency = 1, presentSync = 1;
    bool composition = true;
    bool presentDnw = false;
    std::atomic<int> selfCapHz{0};
    int64_t nextDeadline = 0;
    wchar_t adapter[128] = {};
    int lateFrames = 0;
    int resizes = 0, deviceRemoved = 0, presentErrors = 0, waitTimeouts = 0;
    DXGI_FRAME_STATISTICS fsStart{};
    bool fsStartOk = false;
    int64_t frameIndex = 0;
    int64_t fftRows = 0;
    double refreshMs = 0;

    Synth synth;
    int64_t totalRows = 0;
    int64_t t0Qpc = 0;
    double rateBase = 0, rowsBase = 0, tBase = 0;  // row clock (render thread only)
};

Renderer* g = nullptr;
int64_t qpcFreq() { static int64_t f = [] { LARGE_INTEGER l; QueryPerformanceFrequency(&l); return l.QuadPart; }(); return f; }
int64_t qpc() { LARGE_INTEGER l; QueryPerformanceCounter(&l); return l.QuadPart; }
uint64_t threadCpu100ns(HANDLE th) {
    FILETIME c, e, k, u;
    if (!GetThreadTimes(th, &c, &e, &k, &u)) return 0;
    auto f = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return f(k) + f(u);
}

double queryRefreshMs() {
    DWM_TIMING_INFO ti{};
    ti.cbSize = sizeof(ti);
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &ti)) && ti.qpcRefreshPeriod)
        return 1000.0 * double(ti.qpcRefreshPeriod) / double(qpcFreq());
    if (ti.rateRefresh.uiNumerator) return 1000.0 * ti.rateRefresh.uiDenominator / ti.rateRefresh.uiNumerator;
    return 1000.0 / 60.0;
}

HRESULT createTargets(Renderer& r) {
    ComPtr<ID3D11Texture2D> bb;
    HRESULT hr = r.sc->GetBuffer(0, IID_PPV_ARGS(&bb));
    if (FAILED(hr)) return hr;
    hr = r.dev->CreateRenderTargetView(bb.Get(), nullptr, &r.rtv);
    if (FAILED(hr)) return hr;
    D3D11_TEXTURE2D_DESC d{};
    bb->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d.MiscFlags = 0;
    r.staging.Reset();
    return r.dev->CreateTexture2D(&d, nullptr, &r.staging);
}

void applyScale(Renderer& r, float scale) {
    if (!r.composition) return;
    DXGI_MATRIX_3X2_F m{};
    m._11 = 1.f / scale;
    m._22 = 1.f / scale;
    r.sc->SetMatrixTransform(&m);
}

void pushRow(Renderer& r, double t) {
    r.synth.row(t);
    UINT y = UINT(r.totalRows % kRows);
    D3D11_BOX box{0, y, 0, kBins, y + 1, 1};
    r.ctx->UpdateSubresource(r.hist.Get(), 0, &box, r.synth.half.data(), kBins * 2, 0);
    ++r.totalRows;
}

void renderLoop(Renderer* rp) {
    Renderer& r = *rp;
    SetThreadDescription(GetCurrentThread(), L"spike_render");
    std::vector<uint8_t> lutData(kLut * 4);
    while (r.running.load()) {
        if (int capHz = r.selfCapHz.load(); capHz > 0) {  // app-side pacing below a driver frame cap (high-res waitable timer)
            static HANDLE tmr = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
            int64_t period = qpcFreq() / capHz, now = qpc();
            r.nextDeadline = r.nextDeadline ? std::max(r.nextDeadline + period, now) : now;
            if (r.nextDeadline > now) {
                LARGE_INTEGER due;
                due.QuadPart = -int64_t(double(r.nextDeadline - now) * 1e7 / double(qpcFreq()));
                SetWaitableTimer(tmr, &due, 0, nullptr, nullptr, FALSE);
                WaitForSingleObject(tmr, 100);
            }
        }
        int64_t w0 = qpc();
        DWORD wr = WaitForSingleObjectEx(r.waitable, 1000, TRUE);
        int64_t wake = qpc();
        bool resizedThisFrame = false;
        std::unique_lock lk(r.m);
        if (wr == WAIT_TIMEOUT) ++r.waitTimeouts;
        r.waitMs += 1000.0 * double(wake - w0) / double(qpcFreq());
        if (r.lastWakeQpc) {
            double ms = 1000.0 * double(wake - r.lastWakeQpc) / double(qpcFreq());
            r.intervals.push_back(ms);
            if (ms > 1.5 * r.refreshMs) ++r.lateFrames;
        }
        r.lastWakeQpc = wake;

        // ---- resize
        uint64_t req = r.resizeReq;
        if (req != r.resizeDone) {
            int w = std::max(1, r.pendW), h = std::max(1, r.pendH);
            float sc = r.pendScale;
            if (w != r.curW || h != r.curH) {
                r.rtv.Reset();
                r.staging.Reset();
                r.ctx->ClearState();
                r.ctx->Flush();
                HRESULT hr = r.sc->ResizeBuffers(0, UINT(w), UINT(h), DXGI_FORMAT_UNKNOWN, kScFlags);
                if (FAILED(hr)) ++r.presentErrors;
                createTargets(r);
                r.curW = w;
                r.curH = h;
                ++r.resizes;
                resizedThisFrame = true;
            }
            if (sc != r.curScale || resizedThisFrame) {
                applyScale(r, sc);
                r.curScale = sc;
            }
        }
        // ---- palette
        int pp = r.pendingPalette.exchange(-1);
        if (pp >= 0) {
            buildLut(pp, lutData.data());
            r.ctx->UpdateSubresource(r.lut.Get(), 0, nullptr, lutData.data(), 0, 0);
            r.paletteId = pp;
            r.paletteAppliedFrame = r.frameIndex;
        }
        lk.unlock();

        // ---- synthetic FFT rows due by now
        double t = double(wake - r.t0Qpc) / double(qpcFreq());
        // Row clock: rowsF advances at the current FFT rate; on a rate change it is rebased so it stays
        // continuous (rows keep their wall-clock timestamps, so the synthetic carriers stay continuous too).
        double rate = r.fftRate.load();
        if (rate != r.rateBase) {
            r.rowsBase = r.rateBase > 0 ? r.rowsBase + (t - r.tBase) * r.rateBase : 0.0;
            r.tBase = t;
            r.rateBase = rate;
        }
        double rowsF = r.rowsBase + (t - r.tBase) * rate;
        int64_t due = int64_t(rowsF);
        int guard = 0;
        while (r.fftRows < due && guard++ < 64) {
            pushRow(r, r.tBase + (double(r.fftRows) - r.rowsBase) / rate);
            ++r.fftRows;
        }
        if (r.fftRows < due) r.fftRows = due;  // fell far behind (>64 rows in one frame): skip
        float frac = float(std::clamp(rowsF - double(r.fftRows), 0.0, 0.999));

        // ---- draw
        CB c{};
        c.headRow = float((r.totalRows - 1) % kRows);
        c.frac = frac;
        c.rowsPerPixel = 1.f / r.pixelsPerRow.load();
        c.vpWidth = float(r.curW);
        c.dbMin = -110.f;
        c.dbMax = -35.f;
        c.histRows = float(kRows);
        r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &c, 0, 0);
        D3D11_VIEWPORT vp{0, 0, float(r.curW), float(r.curH), 0, 1};
        ID3D11RenderTargetView* rtv = r.rtv.Get();
        r.ctx->OMSetRenderTargets(1, &rtv, nullptr);
        r.ctx->RSSetViewports(1, &vp);
        r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        r.ctx->VSSetShader(r.vs.Get(), nullptr, 0);
        r.ctx->PSSetShader(r.ps.Get(), nullptr, 0);
        ID3D11Buffer* cbs = r.cb.Get();
        r.ctx->PSSetConstantBuffers(0, 1, &cbs);
        ID3D11ShaderResourceView* srvs[2] = {r.histSrv.Get(), r.lutSrv.Get()};
        r.ctx->PSSetShaderResources(0, 2, srvs);
        ID3D11SamplerState* ss[2] = {r.sWrap.Get(), r.sClamp.Get()};
        r.ctx->PSSetSamplers(0, 2, ss);
        r.ctx->Draw(3, 0);

        // ---- readback (spike instrumentation)
        lk.lock();
        if (r.rbWant && r.staging) {
            ComPtr<ID3D11Texture2D> bb;
            r.sc->GetBuffer(0, IID_PPV_ARGS(&bb));
            r.ctx->CopyResource(r.staging.Get(), bb.Get());
            D3D11_MAPPED_SUBRESOURCE ms{};
            int need = r.curW * r.curH * 4;
            if (need <= r.rbCap && SUCCEEDED(r.ctx->Map(r.staging.Get(), 0, D3D11_MAP_READ, 0, &ms))) {
                for (int y = 0; y < r.curH; ++y)
                    std::memcpy(r.rbDst + size_t(y) * r.curW * 4, (uint8_t*)ms.pData + size_t(y) * ms.RowPitch, size_t(r.curW) * 4);
                r.ctx->Unmap(r.staging.Get(), 0);
                r.rbResult = 1;
            } else {
                r.rbResult = need > r.rbCap ? -2 : -1;
            }
            r.rbInfo = {r.frameIndex, r.paletteAppliedFrame, r.paletteId, r.curW, r.curH, r.curScale, r.rbRequestFrame};
            r.rbWant = false;
            r.rbDone = true;
        }
        lk.unlock();

        int64_t p0 = qpc();
        HRESULT hr;
        if (r.presentDnw) {  // experiment: never block in Present; yield and retry instead
            while ((hr = r.sc->Present(UINT(r.presentSync), DXGI_PRESENT_DO_NOT_WAIT)) == DXGI_ERROR_WAS_STILL_DRAWING) Sleep(1);
        } else {
            hr = r.sc->Present(UINT(r.presentSync), 0);
        }
        int64_t done = qpc();
        lk.lock();
        r.busyMs += 1000.0 * double(done - wake) / double(qpcFreq());
        r.presentMs += 1000.0 * double(done - p0) / double(qpcFreq());
        ++r.frameIndex;
        if (FAILED(hr)) {
            ++r.presentErrors;
            if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
                ++r.deviceRemoved;
                r.running = false;  // spike: no device-lost recovery, just report
            }
        }
        if (req != r.resizeDone) r.resizeDone = req;
        lk.unlock();
        r.cv.notify_all();
    }
}

HRESULT compile(const char* src, const char* entry, const char* target, ComPtr<ID3DBlob>& out) {
    ComPtr<ID3DBlob> err;
    HRESULT hr = D3DCompile(src, strlen(src), "spike", nullptr, nullptr, entry, target,
                            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &out, &err);
    if (FAILED(hr) && err) OutputDebugStringA((const char*)err->GetBufferPointer());
    return hr;
}

#define CHECK(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) return hr_; } while (0)

HRESULT init(Renderer& r, int w, int h, float scale, HWND hwnd = nullptr) {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL fl[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    // Experiment knob (spike): SPIKE_ADAPTER=<index> picks a DXGI adapter instead of the default one.
    ComPtr<IDXGIAdapter1> pick;
    if (const char* e = std::getenv("SPIKE_ADAPTER")) {
        ComPtr<IDXGIFactory1> f1;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&f1)))) f1->EnumAdapters1(UINT(std::atoi(e)), &pick);
    }
    CHECK(D3D11CreateDevice(pick.Get(), pick ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, fl, 2,
                            D3D11_SDK_VERSION, &r.dev, nullptr, &r.ctx));
    ComPtr<IDXGIDevice> dxgiDev;
    CHECK(r.dev.As(&dxgiDev));
    ComPtr<IDXGIAdapter> ad;
    CHECK(dxgiDev->GetAdapter(&ad));
    ComPtr<IDXGIFactory2> fac;
    CHECK(ad->GetParent(IID_PPV_ARGS(&fac)));
    DXGI_ADAPTER_DESC ade{};
    ad->GetDesc(&ade);
    wcsncpy_s(r.adapter, ade.Description, _TRUNCATE);
    if (const char* e = std::getenv("SPIKE_PRESENT_SYNC")) r.presentSync = std::clamp(std::atoi(e), 0, 4);
    if (const char* e = std::getenv("SPIKE_PRESENT_DNW")) r.presentDnw = std::atoi(e) != 0;
    if (const char* e = std::getenv("SPIKE_SELF_CAP_HZ")) r.selfCapHz = std::clamp(std::atoi(e), 0, 1000);

    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Width = UINT(std::max(1, w));
    d.Height = UINT(std::max(1, h));
    d.Format = kFmt;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    // Experiment knobs (spike): SPIKE_BUFFERS, SPIKE_LATENCY.
    if (const char* e = std::getenv("SPIKE_BUFFERS")) r.bufferCount = std::clamp(std::atoi(e), 2, 4);
    if (const char* e = std::getenv("SPIKE_LATENCY")) r.maxLatency = std::clamp(std::atoi(e), 1, 3);
    d.BufferCount = UINT(r.bufferCount);
    d.Scaling = DXGI_SCALING_STRETCH;  // required for composition swap chains
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    d.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    d.Flags = kScFlags;
    ComPtr<IDXGISwapChain1> sc1;
    if (hwnd)  // spike comparison path: plain HWND flip swap chain (no XAML)
        CHECK(fac->CreateSwapChainForHwnd(r.dev.Get(), hwnd, &d, nullptr, nullptr, &sc1));
    else
        CHECK(fac->CreateSwapChainForComposition(r.dev.Get(), &d, nullptr, &sc1));
    r.composition = hwnd == nullptr;
    CHECK(sc1.As(&r.sc));
    CHECK(r.sc->SetMaximumFrameLatency(UINT(r.maxLatency)));
    r.waitable = r.sc->GetFrameLatencyWaitableObject();
    r.curW = int(d.Width);
    r.curH = int(d.Height);
    r.curScale = scale;
    applyScale(r, scale);
    CHECK(createTargets(r));

    // History ring.
    D3D11_TEXTURE2D_DESC td{};
    td.Width = kBins;
    td.Height = kRows;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R16_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    CHECK(r.dev->CreateTexture2D(&td, nullptr, &r.hist));
    CHECK(r.dev->CreateShaderResourceView(r.hist.Get(), nullptr, &r.histSrv));

    D3D11_TEXTURE1D_DESC ld{};
    ld.Width = kLut;
    ld.MipLevels = 1;
    ld.ArraySize = 1;
    ld.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    ld.Usage = D3D11_USAGE_DEFAULT;
    ld.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::vector<uint8_t> lutData(kLut * 4);
    buildLut(0, lutData.data());
    D3D11_SUBRESOURCE_DATA ldInit{lutData.data(), 0, 0};
    CHECK(r.dev->CreateTexture1D(&ld, &ldInit, &r.lut));
    CHECK(r.dev->CreateShaderResourceView(r.lut.Get(), nullptr, &r.lutSrv));

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    CHECK(r.dev->CreateSamplerState(&sd, &r.sWrap));
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    CHECK(r.dev->CreateSamplerState(&sd, &r.sClamp));

    ComPtr<ID3DBlob> vsb, psb;
    CHECK(compile(kShader, "vs", "vs_5_0", vsb));
    CHECK(compile(kShader, "ps", "ps_5_0", psb));
    CHECK(r.dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &r.vs));
    CHECK(r.dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &r.ps));
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(CB);
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    CHECK(r.dev->CreateBuffer(&bd, nullptr, &r.cb));

    // Pre-fill the whole history (pretend we've been running) so the panel is populated at once.
    r.t0Qpc = qpc();
    double rate = r.fftRate.load();
    for (UINT i = 0; i < kRows; ++i) pushRow(r, (double(i) - kRows) / rate);
    r.refreshMs = queryRefreshMs();
    return S_OK;
}

}  // namespace

extern "C" {

__declspec(dllexport) int sr_attach(void* swapChainPanelNative, int w, int h, float dpiScale) {
    if (g || !swapChainPanelNative) return -1;
    auto* r = new Renderer();
    // Defensive QI: works whether the caller hands us ISwapChainPanelNative* or the panel's IInspectable*.
    HRESULT hr = static_cast<IUnknown*>(swapChainPanelNative)->QueryInterface(IID_PPV_ARGS(&r->panel));
    if (SUCCEEDED(hr)) hr = init(*r, w, h, dpiScale);
    // Must be on the UI thread (XAML object).
    if (SUCCEEDED(hr)) hr = r->panel->SetSwapChain(r->sc.Get());
    if (FAILED(hr)) { delete r; return int(hr); }
    g = r;
    r->running = true;
    r->statsStartQpc = qpc();
    r->thread = std::thread(renderLoop, r);
    r->statsStartCpu100ns = threadCpu100ns(r->thread.native_handle());
    return 0;
}

// w,h = physical pixels of the panel (ActualSize * CompositionScale); dpiScale = CompositionScaleX.
__declspec(dllexport) void sr_resize(int w, int h, float dpiScale) {
    if (!g) return;
    std::unique_lock lk(g->m);
    g->pendW = w;
    g->pendH = h;
    g->pendScale = dpiScale;
    uint64_t req = ++g->resizeReq;
    if (g->syncResize && g->running) {
        // Block the UI thread (bounded) until the render thread has presented at the new size, so
        // the XAML layout commit and the swap-chain content land together.
        g->cv.wait_for(lk, std::chrono::milliseconds(100), [&] { return g->resizeDone >= req || !g->running; });
    }
}

__declspec(dllexport) void sr_detach(void) {
    if (!g) return;
    g->running = false;
    if (g->thread.joinable()) g->thread.join();
    if (g->panel) g->panel->SetSwapChain(nullptr);
    if (g->waitable) CloseHandle(g->waitable);
    delete g;
    g = nullptr;
}

// ---------------------------------------------------------------- spike-only instrumentation
__declspec(dllexport) void sr_set_palette(int id) { if (g) g->pendingPalette = id; }
__declspec(dllexport) void sr_get_lut(int id, uint8_t* rgba256) { buildLut(id, rgba256); }
__declspec(dllexport) void sr_set_self_cap(int hz) { if (g) g->selfCapHz = hz; }
__declspec(dllexport) void sr_set_fft_rate(float hz) { if (g && hz > 0) g->fftRate = hz; }
__declspec(dllexport) void sr_set_sync_resize(int on) { if (g) { std::lock_guard lk(g->m); g->syncResize = on != 0; } }

static void resetStatsImpl(Renderer* R) {
    if (!R) return;
    std::lock_guard lk(R->m);
    R->intervals.clear();
    R->lastWakeQpc = 0;
    R->busyMs = 0;
    R->waitMs = 0;
    R->presentMs = 0;
    R->lateFrames = 0;
    R->waitTimeouts = 0;
    R->statsStartQpc = qpc();
    R->statsStartCpu100ns = threadCpu100ns(R->thread.native_handle());
    QueryThreadCycleTime(R->thread.native_handle(), &R->statsStartCycles);
    R->statsStartTsc = __rdtsc();
    R->fsStartOk = SUCCEEDED(R->sc->GetFrameStatistics(&R->fsStart));
    R->refreshMs = queryRefreshMs();
}

static int getStatsImpl(Renderer* R, SrStats* s) {
    if (!R || !s) return -1;
    std::lock_guard lk(R->m);
    *s = {};
    int64_t now = qpc();
    s->wallSec = double(now - R->statsStartQpc) / double(qpcFreq());
    std::vector<double> v = R->intervals;
    s->frames = int32_t(v.size());
    if (!v.empty()) {
        std::sort(v.begin(), v.end());
        auto pct = [&](double p) { return v[std::min(v.size() - 1, size_t(p * double(v.size() - 1) + 0.5))]; };
        s->p50Ms = pct(0.50);
        s->p95Ms = pct(0.95);
        s->p99Ms = pct(0.99);
        s->maxMs = v.back();
        double sum = 0;
        for (double x : v) sum += x;
        s->meanMs = sum / double(v.size());
    }
    s->refreshMs = R->refreshMs;
    s->lateFrames = R->lateFrames;
    uint64_t cpu = threadCpu100ns(R->thread.native_handle()) - R->statsStartCpu100ns;
    {  // Cycle-accurate variant: thread TSC cycles / elapsed TSC (GetThreadTimes is tick-sampled, ~15.6 ms).
        ULONG64 cyc = 0;
        QueryThreadCycleTime(R->thread.native_handle(), &cyc);
        uint64_t dt = __rdtsc() - R->statsStartTsc;
        s->cpuCyclesPct = dt ? 100.0 * double(cyc - R->statsStartCycles) / double(dt) : 0;
    }
    s->selfCapHz = R->selfCapHz.load();
    s->cpuPct = s->wallSec > 0 ? 100.0 * (double(cpu) / 1e7) / s->wallSec : 0;
    s->busyPct = s->wallSec > 0 ? 100.0 * (R->busyMs / 1000.0) / s->wallSec : 0;
    s->bbW = R->curW;
    s->bbH = R->curH;
    s->scale = R->curScale;
    s->resizes = R->resizes;
    s->deviceRemoved = R->deviceRemoved;
    s->presentErrors = R->presentErrors;
    DXGI_FRAME_STATISTICS fs{};
    if (R->fsStartOk && SUCCEEDED(R->sc->GetFrameStatistics(&fs))) {
        s->frameStatsOk = 1;
        s->presentCountDelta = fs.PresentCount - R->fsStart.PresentCount;
        s->presentRefreshCountDelta = fs.PresentRefreshCount - R->fsStart.PresentRefreshCount;
        s->syncRefreshCountDelta = fs.SyncRefreshCount - R->fsStart.SyncRefreshCount;
    }
    s->fftRows = R->fftRows;
    s->frameIndex = R->frameIndex;
    s->paletteId = R->paletteId;
    s->waitTimeouts = R->waitTimeouts;
    s->waitPct = s->wallSec > 0 ? 100.0 * (R->waitMs / 1000.0) / s->wallSec : 0;
    s->presentPct = s->wallSec > 0 ? 100.0 * (R->presentMs / 1000.0) / s->wallSec : 0;
    s->bufferCount = R->bufferCount;
    s->maxLatency = R->maxLatency;
    s->presentSync = R->presentSync;
    wcsncpy_s(s->adapter, R->adapter, _TRUNCATE);
    return 0;
}

__declspec(dllexport) void sr_reset_stats(void) { resetStatsImpl(g); }
__declspec(dllexport) int sr_get_stats(SrStats* s) { return getStatsImpl(g, s); }

// Comparison run (spike): same renderer + loop, but a plain Win32 window with CreateSwapChainForHwnd
// instead of the SwapChainPanel. Pumps messages on the calling thread; 1 s warm-up, then `seconds`.
__declspec(dllexport) int sr_hwnd_test(int w, int h, int seconds, SrStats* out) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"spike_hwnd_test";
    RegisterClassW(&wc);
    RECT rc{0, 0, w, h};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"spike HWND swap chain test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100,
                              rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) return -1;
    auto* r = new Renderer();
    HRESULT hr = init(*r, w, h, 1.f, hwnd);
    if (FAILED(hr)) { delete r; DestroyWindow(hwnd); return int(hr); }
    r->running = true;
    r->thread = std::thread(renderLoop, r);
    auto pump = [&](int ms) {
        auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < end) {
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
        }
    };
    pump(1000);
    resetStatsImpl(r);
    pump(seconds * 1000);
    getStatsImpl(r, out);
    r->running = false;
    r->thread.join();
    if (r->waitable) CloseHandle(r->waitable);
    delete r;
    DestroyWindow(hwnd);
    return 0;
}

// Copies the backbuffer of the next rendered frame (BGRA, tightly packed). Blocks up to 1 s.
static int readbackImpl(int paletteId, uint8_t* dst, int cap, SrReadbackInfo* info) {
    if (!g || !g->running) return -1;
    std::unique_lock lk(g->m);
    if (paletteId >= 0) g->pendingPalette = paletteId;  // same lock as the readback request: same frame
    g->rbRequestFrame = g->frameIndex;
    g->rbDst = dst;
    g->rbCap = cap;
    g->rbWant = true;
    g->rbDone = false;
    if (!g->cv.wait_for(lk, std::chrono::seconds(1), [] { return g->rbDone; })) { g->rbWant = false; return -3; }
    if (info) *info = g->rbInfo;
    return g->rbResult;
}
__declspec(dllexport) int sr_readback(uint8_t* dst, int cap, SrReadbackInfo* info) { return readbackImpl(-1, dst, cap, info); }
// Palette switch + readback of the frame that picks it up, requested atomically (instrumentation for check (e)).
__declspec(dllexport) int sr_set_palette_readback(int id, uint8_t* dst, int cap, SrReadbackInfo* info) {
    return readbackImpl(id, dst, cap, info);
}

// Grabs what is actually on screen (DWM-composed) via GDI, physical pixels. BGRA top-down.
__declspec(dllexport) int sr_screen_grab(int x, int y, int w, int h, uint8_t* dst) {
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    int ok = 0;
    if (bmp) {
        HGDIOBJ old = SelectObject(mem, bmp);
        ok = BitBlt(mem, 0, 0, w, h, screen, x, y, SRCCOPY | CAPTUREBLT) ? 1 : 0;
        GdiFlush();
        if (ok) std::memcpy(dst, bits, size_t(w) * h * 4);
        SelectObject(mem, old);
        DeleteObject(bmp);
    }
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return ok ? 0 : -1;
}

// Grabs one window's DWM-composed content via PrintWindow(PW_RENDERFULLCONTENT) (works while the
// session is locked, unlike a screen grab). Physical pixels, BGRA top-down, size = window rect.
__declspec(dllexport) int sr_window_grab(HWND hwnd, uint8_t* dst, int cap, int* outW, int* outH) {
    RECT wr{};
    if (!GetWindowRect(hwnd, &wr)) return -1;
    int w = wr.right - wr.left, h = wr.bottom - wr.top;
    *outW = w;
    *outH = h;
    if (w * h * 4 > cap) return -2;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    int ok = 0;
    if (bmp) {
        HGDIOBJ old = SelectObject(mem, bmp);
        ok = PrintWindow(hwnd, mem, 2 /*PW_RENDERFULLCONTENT*/) ? 1 : 0;
        GdiFlush();
        if (ok) std::memcpy(dst, bits, size_t(w) * h * 4);
        SelectObject(mem, old);
        DeleteObject(bmp);
    }
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return ok ? 0 : -1;
}

// Writes a BGRA buffer (sub-rect allowed via stride) as a PNG using WIC.
__declspec(dllexport) int sr_write_png(const wchar_t* path, const uint8_t* bgra, int w, int h, int strideBytes) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool uninit = SUCCEEDED(hr);
    ComPtr<IWICImagingFactory> f;
    hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    ComPtr<IWICStream> st;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> fr;
    if (SUCCEEDED(hr)) hr = f->CreateStream(&st);
    if (SUCCEEDED(hr)) hr = st->InitializeFromFilename(path, GENERIC_WRITE);
    if (SUCCEEDED(hr)) hr = f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc);
    if (SUCCEEDED(hr)) hr = enc->Initialize(st.Get(), WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = enc->CreateNewFrame(&fr, nullptr);
    if (SUCCEEDED(hr)) hr = fr->Initialize(nullptr);
    if (SUCCEEDED(hr)) hr = fr->SetSize(UINT(w), UINT(h));
    // Opaque BGRA copy (GDI grabs carry alpha=0). The PNG encoder may renegotiate the format; it must
    // stay 32bppBGRA or the bytes would be misinterpreted (that bug produced striped PNGs earlier).
    std::vector<uint8_t> tmp(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const uint8_t* s = bgra + size_t(y) * strideBytes + size_t(x) * 4;
            uint8_t* d = tmp.data() + (size_t(y) * w + x) * 4;
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255;
        }
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(hr)) hr = fr->SetPixelFormat(&pf);
    if (SUCCEEDED(hr) && pf != GUID_WICPixelFormat32bppBGRA) hr = E_FAIL;
    if (SUCCEEDED(hr)) hr = fr->WritePixels(UINT(h), UINT(w) * 4, UINT(tmp.size()), tmp.data());
    if (SUCCEEDED(hr)) hr = fr->Commit();
    if (SUCCEEDED(hr)) hr = enc->Commit();
    fr.Reset(); enc.Reset(); st.Reset(); f.Reset();
    if (uninit) CoUninitialize();
    return int(hr);
}

}  // extern "C"
