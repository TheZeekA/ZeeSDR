// SPDX-License-Identifier: GPL-3.0-or-later
// The spectrum pass (Task 9): averaging and peak hold on the full-resolution FFT frame, per-pixel columns, phosphor
// persistence and the composited spectrum (line, glow, gradient fill, peak hold, grid, theme background).
//
// GPU objects (R13):
//   avg, peak    RWStructuredBuffer<float> of `bins` (spectrum_accum_cs, once per FFT frame)
//   columns      RWStructuredBuffer<float4> of the rect's pixel width: (max, min, mean, peakMax) (spectrum_columns_cs)
//   persistence  R32_FLOAT Texture2D, the rect's size, with a UAV (persistence_cs read-modify-write) and an SRV
//   grid         dynamic StructuredBuffer<float> of width + height flags (the CPU-computed grid lines)
// spectrum_ps draws everything opaque into the spectrum rect (fullscreen_vs, viewport = rect).
#pragma once
#include <windows.h>

#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "core/layout.h"
#include "core/view.h"

namespace zsr::gpu {

// P22: the spectrum's vertical range for active levels [minDb, maxDb]: [min - 0.1 (max - min), max + 0.25 (max - min)].
struct DbRange {
    float lo, hi;
};
DbRange spectrumRange(float minDb, float maxDb);

// Colours are 0xRRGGBBAA internally (converted to float RGBA for the shader constants).
constexpr uint32_t kSpectrumBgDark = 0x0B1020FFu;   // Night
constexpr uint32_t kSpectrumBgLight = 0xF8FAFCFFu;  // P21
constexpr uint32_t kSpectrumLineDark = 0x22D3EEFFu; // Signal cyan
constexpr uint32_t kSpectrumLineLight = 0x0E7490FFu;
constexpr uint32_t kSpectrumPeakHold = 0xFFF7EDFFu; // Warm white (drawn at alpha 0.5), dark theme
constexpr uint32_t kSpectrumPeakHoldLight = 0x475569FFu;  // light theme, alpha 0.6 (ruling, fix round 1)

class SpectrumPass {
public:
    HRESULT init(ID3D11Device* dev);
    // Sizes avg/peak to `bins` (a change restarts averaging: the next frame is the first), and the columns, grid and
    // persistence resources to the rect's pixel size (a change resets persistence). bins == 0 sizes only the rect
    // resources; an empty rect releases them. Fails before init() or on another device than init()'s.
    HRESULT ensure(ID3D11Device* dev, uint32_t bins, const Rect& spectrum);
    // Per FFT frame, right after History::ingest, with History::latestFrame() (R8). First frame: avg = new; then
    // avg = a avg + (1 - a) new and peak = max(peak - decay dt, avg).
    void accumulate(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* frame, uint32_t bins, float averaging,
                    float decayDbS, double dtSec);
    // Per display frame (and before updatePersistence): one column per pixel of `spectrum` for the view (relative to
    // the display centre) over a band of bandSpanHz split into `bins`. A change of view, band, bins or rect resets
    // persistence.
    void columns(ID3D11DeviceContext* ctx, const View& view, double bandSpanHz, uint32_t bins, const Rect& spectrum);
    // The trace geometry persistence_cs uses: the active levels (P22 is derived from them), the reduction and the DPI
    // scale. Set before updatePersistence (draw() sets it too).
    void setTraceStyle(float minDb, float maxDb, int reduction, float dpiScale);
    // Per FFT frame while ZSR_FEAT_PERSISTENCE is on, after columns(): density = density * 0.92 + 0.125 along the trace.
    void updatePersistence(ID3D11DeviceContext* ctx);
    // lowDb/highDb are the active levels (the LUT range; the vertical range is spectrumRange of them). gridX/gridY are
    // target-pixel positions of the vertical / horizontal grid lines (frequency ticks at >= 90 DIP, dB ticks at
    // >= 30 DIP, R26). Leaves the viewport set to the rect and unbinds its pixel-shader resources.
    void draw(ID3D11DeviceContext* ctx, const Rect& spectrum, float lowDb, float highDb, uint32_t features,
              int reduction, int theme, ID3D11ShaderResourceView* lut, float dpiScale, std::span<const float> gridX,
              std::span<const float> gridY);
    // Clears the persistence density before its next use.
    void resetPersistence() { persistResetPending_ = true; }
    // The next accumulate() is a first frame again (history cleared, ring re-attached).
    void resetAccumulation() {
        first_ = true;
        hasData_ = false;
        columnsDirty_ = true;
    }

    bool hasData() const { return hasData_; }

    // ---- Cursor readout (Task 11) ----
    // Copies column `col` (float4 max, min, mean, peakMax) of the last columns() into a 16-byte staging buffer, the
    // value the line is drawn from. At most one copy is in flight: false while one is, without valid columns, or for
    // col >= cols(). columnsSerial() identifies the columns' contents (it changes with every columns() dispatch).
    bool requestColumn(ID3D11DeviceContext* ctx, uint32_t col);
    // Maps the in-flight copy with DO_NOT_WAIT (no stall). True once it has completed: its column, serial and value.
    bool pollColumn(ID3D11DeviceContext* ctx, uint32_t& col, uint64_t& serial, std::array<float, 4>& out);
    bool columnPending() const { return colPending_; }
    bool columnsReady() const { return hasData_ && columnsValid_; }
    uint64_t columnsSerial() const { return columnsDispatches_; }
    uint32_t bins() const { return bins_; }

    // ---- Test seams (read back through a staging copy on the device's immediate context; rendering thread) ----
    std::vector<float> debugReadAvg() const;
    std::vector<float> debugReadPeak() const;
    std::vector<std::array<float, 4>> debugReadColumns() const;  // cols() entries of the last columns()
    double debugPersistenceSum() const;                            // sum of the density texture (0 without one)
    uint32_t cols() const { return cols_; }
    uint64_t debugColumnsDispatches() const { return columnsDispatches_; }

private:
    void applyPersistenceReset(ID3D11DeviceContext* ctx);
    // Pixels per dB of the P22 range over the rect height of the last ensure(): one float for persistence_cs and
    // spectrum_ps (M4).
    float pxPerDb(const DbRange& r) const;
    bool writeCb(ID3D11DeviceContext* ctx, ID3D11Buffer* cb, const void* data, size_t size);

    Microsoft::WRL::ComPtr<ID3D11Device> dev_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> accumCs_, columnsCs_, persistCs_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> accumCb_, columnsCb_, persistCb_, drawCb_;

    Microsoft::WRL::ComPtr<ID3D11Buffer> avgBuf_, peakBuf_;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> avgUav_, peakUav_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> avgSrv_, peakSrv_;
    // Block level: SpectrumBlock (common.hlsli: float4(max, min, sum avg, max peak) of the seeded bins and their count)
    // per 64 bins, written by spectrum_accum_cs (I1, final review item 13).
    Microsoft::WRL::ComPtr<ID3D11Buffer> blockBuf_;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> blockUav_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> blockSrv_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> colBuf_;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> colUav_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> colSrv_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> gridBuf_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> gridSrv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> persistTex_;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> persistUav_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> persistSrv_;

    uint32_t bins_ = 0;              // avg/peak size
    uint32_t cols_ = 0, rows_ = 0;   // rect size in pixels (columns, grid, persistence)
    bool first_ = true;
    bool hasData_ = false;
    bool columnsValid_ = false;      // columns() has filled colBuf_ since the last (re)allocation
    bool columnsDirty_ = true;       // a new frame, reallocation or reset since the last columns() dispatch
    float rectH_ = 0.0f;             // spectrum rect height of the last ensure() (px, float)
    bool persistResetPending_ = true;
    // The geometry of the last columns() (persistence resets when it changes).
    View lastView_{0, 0};
    double lastBand_ = 0;
    uint32_t lastBins_ = 0;
    // setTraceStyle.
    float styleMinDb_ = -110.0f, styleMaxDb_ = -30.0f, styleScale_ = 1.0f;
    int styleReduction_ = 0;
    uint64_t columnsDispatches_ = 0;
    Microsoft::WRL::ComPtr<ID3D11Buffer> colStaging_;  // 16 bytes, CPU read (cursor readout)
    bool colPending_ = false;
    uint32_t colPendingIdx_ = 0;
    uint64_t colPendingSerial_ = 0;
};

}  // namespace zsr::gpu
