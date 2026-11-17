// SPDX-License-Identifier: GPL-3.0-or-later
// GPU-side constants shared by the device, targets and renderer.
#pragma once
#include <cstdint>

namespace zsr::gpu {

// D3D11 caps Texture2D dimensions at 16384 (D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION); targets are clamped to it.
constexpr int kMaxTargetDim = 16384;

// Night #0B1020 (spec §10), the clear colour. Float channels for a UNORM (non-sRGB) target, so a clear writes
// exactly 0x0B, 0x10, 0x20.
constexpr float kNightRgba[4] = {11.0f / 255.0f, 16.0f / 255.0f, 32.0f / 255.0f, 1.0f};

// Manual waterfall levels until Task 8's zsr_display_settings (its defaults: min -110, max -30 dB).
constexpr float kDefaultMinDb = -110.0f;
constexpr float kDefaultMaxDb = -30.0f;

// Render loop (P11, R14).
constexpr uint32_t kWaitableTimeoutMs = 1000;  // after a present
constexpr uint32_t kIdleWakeTimeoutMs = 50;    // otherwise; also the ring poll interval
constexpr uint32_t kResizeWaitMs = 100;        // zsr_resize waits for the first present at the new size (spike R4)
constexpr uint32_t kThreadStopTimeoutMs = 10000;
constexpr uint32_t kSnapshotWaitMs = 5000;  // zsr_snapshot_png waits for the render thread (HWND/panel)

// Most FFT frames ingested per render iteration. RingReader caps a poll at the ring's slot count, so with the
// engine's 32 slots this never limits; scene rings with more slots (R1) are ingested in one iteration.
constexpr size_t kMaxFramesPerPoll = 4096;

// Pointer events queued between frames (zsr_pointer). When full, the oldest are dropped: a flood of MOVEs between two
// frames only needs the newest positions.
constexpr size_t kMaxQueuedPointerEvents = 1024;

}  // namespace zsr::gpu
