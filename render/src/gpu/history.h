// SPDX-License-Identifier: GPL-3.0-or-later
// The waterfall history: an R16_FLOAT ring of raw dB rows (P4), a horizontal reduction pyramid per row (P5), the
// per-row centre/span/timestamp metadata (P7) and the row-interval EMA that drives sub-row scrolling (P8).
//
// Layout on the GPU:
//   level 0      R16_FLOAT Texture2D, width() x rows(); one row per FFT frame (bins <= 16384 stored as-is, more
//                reduced to 16384 columns by history_ingest_cs with the reduction active at ingest).
//   level i >= 1 R16_FLOAT Texture2D, ceil(width / 2^i) x rows(); texel t combines texels 2t and 2t+1 of level i-1
//                (max for peak, mean for average), down to a width of 1.
//   rowMeta      StructuredBuffer<float4> of rows(): x = row centre - history centre (Hz), y = row span (Hz),
//                z = 1 for a valid row, 0 otherwise.
//   latestFrame  dynamic StructuredBuffer<float> holding the last ingested frame at full resolution (R8).
// The compute shaders only write UAVs; they read the frame buffer and the previous level through SRVs (R13).
#pragma once
#include <windows.h>

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <vector>

#include "core/ring_reader.h"

namespace zsr::gpu {

constexpr uint32_t kMaxHistoryWidth = 16384;
constexpr uint32_t kMaxHistoryRows = 4096;
// Internal reduction values (ZSR_REDUCE_PEAK / ZSR_REDUCE_AVERAGE from Task 8 use the same numbers).
constexpr int kReducePeak = 0;
constexpr int kReduceAverage = 1;
// rowTimestampNs() of an invalid (never written or cleared) row, or of an age outside the ring.
constexpr int64_t kNoRowTimestamp = INT64_MIN;
// rowIntervalSec() before two frames have given a delta.
constexpr double kDefaultRowIntervalSec = 0.05;

// P6: max(2048, waterfall height rounded up to a multiple of 256), capped at 4096.
uint32_t historyRowsFor(float waterfallHeightPx);

class History {
public:
    History() = default;
    History(const History&) = delete;
    History& operator=(const History&) = delete;

    // width = min(bins, kMaxHistoryWidth). Reallocates (and clears) when the width or row count changes, or the
    // device changes (after zsr_recover). Always records `bins` (bins()). bins == 0 or rows == 0: E_INVALIDARG.
    HRESULT ensure(ID3D11Device* dev, uint32_t bins, uint32_t rows);
    // Releases every GPU object and forgets all rows (device loss / teardown).
    void release();

    // Uploads the frame into latestFrame() (WRITE_DISCARD; grown when frame.bins exceeds its capacity), advances
    // head(), records the row's centre/span/timestamp, dispatches history_ingest_cs (row write, reduction when
    // bins > width) and history_pyramid_cs for that row on every level >= 1. No-op before ensure().
    void ingest(ID3D11DeviceContext* ctx, const FrameView& frame, int reduction);
    // Rebuilds levels >= 1 of every row from level 0 with `reduction` (P5; R29: level 0 of FFTs above 16384 bins
    // keeps the reduction it was ingested with).
    void rebuildPyramid(ID3D11DeviceContext* ctx, int reduction);
    // Re-uploads every row's offset relative to centerHz, the display centre (P7, P7a).
    void setCenter(double centerHz);
    // Marks every row invalid (drawn as Night); head() becomes -1. Keeps the allocation and the interval EMA.
    void clear();

    uint32_t width() const { return width_; }
    uint32_t rows() const { return rows_; }
    uint32_t bins() const { return bins_; }  // the bin count of the last ensure()
    double center() const { return center_; }
    int reduction() const { return reduction_; }  // of the last ingest / rebuildPyramid
    // Index of the NEWEST WRITTEN row, -1 while empty (R9; P8 relies on it).
    int64_t head() const { return head_; }
    // ageRows 0 = head. kNoRowTimestamp for an invalid row or ageRows >= rows().
    int64_t rowTimestampNs(uint32_t ageRows) const;
    // P8: EMA (alpha 0.1) of frame timestamp deltas; a delta more than 2x the EMA or below half of it rebases it.
    double rowIntervalSec() const { return emaSec_; }

    ID3D11ShaderResourceView* level(int i) const;
    uint32_t levelWidth(int i) const;  // 0 outside [0, levels())
    int levels() const { return static_cast<int>(levels_.size()); }
    ID3D11ShaderResourceView* rowMeta() const { return metaSrv_.Get(); }
    // The full-resolution frame of the last ingest (R8); valid until the next ingest.
    ID3D11ShaderResourceView* latestFrame() const { return frameSrv_.Get(); }
    uint32_t latestBins() const { return latestBins_; }

    // ---- Cursor readout (Task 11) ----
    struct RowInfo {
        uint32_t row;  // ring index
        double centerHz, spanHz;
        int64_t timestampNs;
    };
    // The row `ageRows` older than head (0 = head); false for an invalid row or an age outside the ring.
    bool rowAt(uint32_t ageRows, RowInfo& out) const;
    // The key of a texel readback: the ring row, the pyramid level, the first texel and the count (1..4, a row of
    // texels of that level), and the row's timestamp (a reused ring index has another timestamp).
    static constexpr uint32_t kMaxReadTexels = 4;
    struct TexelKey {
        uint32_t row = 0, level = 0, first = 0, count = 0;
        int64_t timestampNs = kNoRowTimestamp;
        bool operator==(const TexelKey&) const = default;
    };
    // CopySubresourceRegion of `count` texels of one row of `level` into a 4 x 1 staging texture (created on first
    // use). At most one copy is in flight: false while one is, or for a key outside the history.
    bool requestTexels(ID3D11DeviceContext* ctx, const TexelKey& key);
    // Maps the in-flight copy with DO_NOT_WAIT (no stall). True once the copy has completed: its key and the texel
    // values (dB; key.count of them).
    bool pollTexels(ID3D11DeviceContext* ctx, TexelKey& key, float (&db)[kMaxReadTexels]);
    bool texelPending() const { return texelPending_; }

private:
    struct Level {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> uav;
        uint32_t width = 0;
    };

    HRESULT createShaders();
    HRESULT allocate(uint32_t width, uint32_t rows);
    HRESULT ensureFrameCapacity(uint32_t bins);
    void uploadMeta(int64_t firstRow, int64_t count);  // count rows starting at firstRow (no wrap)
    void dispatchPyramid(ID3D11DeviceContext* ctx, uint32_t firstRow, uint32_t rowCount, int reduction);
    // False (nothing written) when Map fails; the caller then skips its dispatch rather than run with stale constants.
    bool writeCb(ID3D11DeviceContext* ctx, const void* data, size_t size);
    void unbindCs(ID3D11DeviceContext* ctx);

    Microsoft::WRL::ComPtr<ID3D11Device> dev_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx_;  // the device's immediate context (setCenter / clear uploads)
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> ingestCs_, pyramidCs_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> cb_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> frameBuf_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> frameSrv_;
    uint32_t frameCap_ = 0;
    std::vector<Level> levels_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> metaBuf_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> metaSrv_;

    uint32_t width_ = 0, rows_ = 0, bins_ = 0, latestBins_ = 0;
    int64_t head_ = -1;
    double center_ = 0;
    int reduction_ = kReducePeak;
    std::vector<double> rowCenter_, rowSpan_;
    std::vector<int64_t> rowTs_;
    std::vector<uint8_t> rowValid_;
    int64_t lastTs_ = 0;
    bool haveLastTs_ = false;
    bool haveEma_ = false;
    double emaSec_ = kDefaultRowIntervalSec;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> texelStaging_;  // 4 x 1 R16_FLOAT, CPU read
    bool texelPending_ = false;
    TexelKey texelKey_{};
};

}  // namespace zsr::gpu
