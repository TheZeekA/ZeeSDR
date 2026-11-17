// SPDX-License-Identifier: GPL-3.0-or-later
// PNG snapshot with burned-in axes (Task 13, R5, R38). The renderer draws the current frame (without crosshair, hover
// card or cursor) into the target's backbuffer on the rendering thread; composeSnapshot() then builds the final BGRA
// image from it: an opaque Night canvas of (w + 56 DIP) x (h + 20 DIP + 28 DIP), the frame at (56, 20) DIP, a header in
// the top margin, time labels in the left margin and a frequency axis (ticks and labels) in the bottom margin. The text
// is drawn on that final image through TextLayer::drawAxes (the one implementation of the axes, R38), never into the
// RGBA16F scene (its alpha is the bloom key).
#pragma once
#include <windows.h>

#include <d3d11.h>

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "core/format.h"
#include "gpu/device.h"
#include "gpu/text_layer.h"
#include "zeesdr_render.h"

namespace zsr::gpu {

constexpr float kSnapshotLeftDip = 56.0f, kSnapshotTopDip = 20.0f, kSnapshotBottomDip = 28.0f;

struct SnapshotMargins {
    int left, top, bottom;  // physical pixels
};
SnapshotMargins snapshotMargins(float dpiScale);

struct SnapshotContent {
    float dpiScale = 1.0f;
    std::string header;                                     // UTF-8
    std::vector<Tick> freqTicks;                            // absolute Hz, labelled
    double lowHz = 0, spanHz = 0;                           // the frame's frequency range (freqTicks placement)
    std::vector<std::pair<float, std::string>> timeLabels;  // y of the tick line in FRAME pixels, label
};

// Builds the opaque BGRA image (top-down, rows of outW * 4 bytes). `frame` is the finished frame (B8G8R8A8, any
// size); it is only read. Uses text's D2D context and restores its target. Fails with E_INVALIDARG when the image
// would exceed 16384 pixels in a dimension.
HRESULT composeSnapshot(const DeviceBundle& gpu, TextLayer& text, ID3D11Texture2D* frame,
                        const SnapshotContent& content, std::vector<uint8_t>& bgra, int& outW, int& outH);

// UTF-8 path -> UTF-16. ZSR_ERR_INVALID_ARG (err set) for NULL, empty, invalid UTF-8, an over-long path or a Win32
// device-namespace path (backslash backslash dot backslash).
zsr_status snapshotPathToWide(const char* utf8, std::wstring& out, std::string& err);

// Writes the PNG to "<path>.tmp" and moves it over `path`. ZSR_ERR_IO with the HRESULT in err on any failure; the
// .tmp is removed on every failure.
// `wanted` (may be empty) is checked immediately before the move: false deletes the temp file and returns
// ZSR_ERR_STATE. The temp name is unique per call ("<path>.<pid>-<n>.tmp"), so concurrent snapshots to one path never
// collide and a user's own "<path>.tmp" is never touched.
zsr_status writePngAtomic(const std::wstring& path, const std::vector<uint8_t>& bgra, int w, int h, std::string& err,
                          const std::function<bool()>& wanted = {});

}  // namespace zsr::gpu
