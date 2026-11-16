// SPDX-License-Identifier: GPL-3.0-or-later
// The waterfall pass: draws the history into the waterfall rect with waterfall_ps (full-screen triangle clipped
// by the viewport). Per pixel and per contributing history row it maps the pixel's frequency interval onto the
// row's columns (from the row's own centre and span, P7), picks the pyramid level from columns-per-pixel (P5),
// and colours raw dB through the palette LUT. Rows are placed by P8: R(y) = head - 1 - y + p, blended linearly.
#pragma once
#include <windows.h>

#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>

#include "core/layout.h"
#include "core/view.h"
#include "gpu/history.h"

namespace zsr::gpu {

// P8: p = clamp((now - newest row timestamp) / rowIntervalEma, 0, 1). 1 while the history is empty.
float scrollPhase(const History& h, int64_t nowNs);

// A 256 x 1 R8G8B8A8_UNORM Texture1D from a palette LUT (core/palette.h buildLut: entries 0xAABBGGRR).
HRESULT createLutTexture(ID3D11Device* dev, const std::array<uint32_t, 256>& lut,
                         Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& out);

class WaterfallPass {
public:
    HRESULT init(ID3D11Device* dev);
    // Leaves the viewport set to `waterfall`; unbinds its pixel-shader resources afterwards. No-op while the
    // history is empty, the rect is empty or init() hasn't succeeded.
    void draw(ID3D11DeviceContext* ctx, const History& h, const View& view, double bandCenterHz,
              const Rect& waterfall, float minDb, float maxDb, float contrast, ID3D11ShaderResourceView* lut,
              int64_t nowNs);

private:
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> cb_;
};

}  // namespace zsr::gpu
