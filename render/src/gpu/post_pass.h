// SPDX-License-Identifier: GPL-3.0-or-later
// The post pass (Task 10): the waterfall and spectrum render into an R16G16B16A16_FLOAT scene target; a blur chain
// feeds bloom and the frosted VFO fill; composite_ps writes the scene plus every overlay into the backbuffer.
//
// GPU objects (all recreated by ensure() after a device change or a resize):
//   scene   R16G16B16A16_FLOAT, the target's size, RTV + SRV; rgb = colour, a = the waterfall's palette level t
//           (0 elsewhere), which keys the bloom bright pass
//   bloom   5 R11G11B10_FLOAT levels at 1/2 .. 1/32 size: downBright into level 0, down into 1..4, then a weighted
//           tent upsample from 4 back to 0, so level 0 holds the weighted sum of the five levels
//   frost   3 R11G11B10_FLOAT levels at 1/2 .. 1/8 size (down only); level 2 is the frosted-glass blur
//   columns dynamic StructuredBuffer<uint> of 2 * width + height: band colour per column, bookmark colour per column,
//           tick flag per row (rasterised on the CPU from CompositeInputs)
// Colours cross into the GPU as 0xRRGGBBAA uints (unpacked in composite_ps) or float RGB (constants).
#pragma once
#include <windows.h>

#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <vector>

#include "core/layout.h"

namespace zsr::gpu {

constexpr size_t kMaxVfoBands = 16;
// Bloom (fix round 1 ruling): the bright pass keys on the waterfall's palette level t (scene alpha) with a
// smoothstep(0.60, 0.85) knee; the composite screen-blends c += gain x bloom x (1 - c). Levels 0..4 (1/2 .. 1/32 size)
// are summed with weights 1, 1.2, 1.4, 1.6, 1.8 (wider levels weigh more) and normalised by their sum.
constexpr float kBloomKneeLo = 0.60f;
constexpr float kBloomKneeHi = 0.85f;
// Gain: the ruling's ~0.4 measured only 7.1 and 8.8 / 255 (RGB sum) 4 px beside the -45 dB carrier at default levels;
// 1.0 gives 17.9 and 22.3, above the required 15 (Overlay.GoldenBloom).
constexpr float kBloomGain = 1.0f;
constexpr int kBloomLevels = 5;
constexpr float kBloomWeights[kBloomLevels] = {1.0f, 1.2f, 1.4f, 1.6f, 1.8f};
constexpr int kFrostLevels = 3;  // the frosted fill samples the last one ("blur level 2")

// R26: one VFO in target pixels. x0 == x1 for a zero-width VFO (bandwidthHz == 0, R11): only its reference line.
struct VfoBand {
    float x0, x1, refX;
    uint32_t accent;  // 0xRRGGBBAA
    bool selected, locked;
};
struct Band {
    float x0, x1;
    uint32_t rgba;  // 0xRRGGBBAA
};
struct CompositeInputs {
    Layout layout{};
    uint32_t features = 0;
    float dpiScale = 1.0f;
    std::vector<VfoBand> vfoBands;  // <= kMaxVfoBands are drawn
    std::vector<Band> bandSegments;
    std::vector<float> bookmarkX;
    std::vector<uint32_t> bookmarkRgba;
    std::vector<float> tickRowsY;  // target rows (waterfall only)
    bool drawHandles = true;       // test seam (RenderOptions::drawHandles)
};

// The tick spacing of the waterfall's time ticks: the smallest of 0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30 s, 1, 2, 5, 10,
// 15, 30 min, 1 h that is at least 80 DIP of rows (one physical row per FFT frame, rowIntervalSec apart). Non-finite or
// non-positive input gives 1 h.
double timeTickIntervalSec(double rowIntervalSec, float dpiScale);

class PostPass {
public:
    HRESULT init(ID3D11Device* dev);
    // Sizes the scene target and both chains to w x h (clamped to [1, 16384]). Reallocates on a size change; fails
    // before init() or on another device than init()'s. On failure everything is released (the caller then draws
    // straight into the backbuffer, without overlays).
    HRESULT ensure(ID3D11Device* dev, int w, int h);
    ID3D11RenderTargetView* sceneRtv() { return scene_.rtv.Get(); }
    // Runs the bloom chain (13-tap downsample with the bright pass, tent upsample) and/or the frost chain from the
    // scene. Leaves no render target or shader resource bound.
    void blurChain(ID3D11DeviceContext* ctx, bool bloom, bool frost);
    // Writes the composited frame into `backbuffer` (the whole target). Uses the chains from this frame's blurChain.
    void composite(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* backbuffer, const CompositeInputs& in);
    // An opaque blend state that writes RGB only (the fallback path keeps the backbuffer's alpha at 1).
    ID3D11BlendState* rgbOnlyBlend() const { return rgbOnly_.Get(); }
    int width() const { return w_; }
    int height() const { return h_; }

private:
    struct Level {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        int w = 0, h = 0;
    };
    HRESULT makeLevel(DXGI_FORMAT fmt, int w, int h, Level& out);
    void releaseTargets();
    // One full-screen draw of `ps` into dst reading src through t0. destWeight >= 0 blends dest = dest x destWeight +
    // result (the weighted upsample); < 0 overwrites. scale multiplies the up shader's result. False if the constants
    // could not be written (nothing drawn).
    bool pass(ID3D11DeviceContext* ctx, ID3D11PixelShader* ps, const Level& dst, const Level& src, float destWeight = -1,
              float scale = 1);
    bool writeCb(ID3D11DeviceContext* ctx, ID3D11Buffer* cb, const void* data, size_t size);
    HRESULT ensureColumns(uint32_t count);

    Microsoft::WRL::ComPtr<ID3D11Device> dev_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> downPs_, downBrightPs_, upPs_, compositePs_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> blurCb_, compCb_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> linear_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> additive_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> rgbOnly_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> colBuf_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> colSrv_;
    uint32_t colCap_ = 0;
    std::vector<uint32_t> cols_;  // CPU staging of the columns buffer, reused every frame
    std::vector<int> bandNext_;   // composite(): the next column no band has written yet (one-pass band columns)

    Level scene_;
    std::array<Level, kBloomLevels> bloom_;
    std::array<Level, kFrostLevels> frost_;
    int w_ = 0, h_ = 0;
    bool bloomValid_ = false, frostValid_ = false;  // filled by this frame's blurChain
    int failedW_ = 0, failedH_ = 0;  // M1: the size whose allocation failed last; not retried until the size changes
};

}  // namespace zsr::gpu
