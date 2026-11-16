// SPDX-License-Identifier: GPL-3.0-or-later
// An offscreen renderer with the pixel-test defaults (R2): drawText = false, display features = 0.
// Header-only; needs zsr_gpu + zsr_abi_static (the internalRenderer seam).
#pragma once
#include <gtest/gtest.h>

#include <cstdint>

#include "gpu/renderer.h"
#include "support/golden.h"
#include "support/test_env.h"
#include "zeesdr_render.h"

namespace zsr_test {

struct Offscreen {
    zsr_renderer* r = nullptr;

    explicit Offscreen(int w = 640, int h = 400, float scale = 1.0f, uint32_t flags = 0) {
        zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, w, h, scale);
        d.flags = flags;
        if (zsr_create(&d, &r) != ZSR_OK) {
            ADD_FAILURE() << "zsr_create (offscreen) failed: " << zsr_last_error();
            r = nullptr;
            return;
        }
        zsr::gpu::RenderOptions o;
        o.drawText = false;
        o.defaultFeatures = 0;
        zsr::internalRenderer(r)->setOptions(o);
    }
    ~Offscreen() { zsr_destroy(r); }
    Offscreen(const Offscreen&) = delete;
    Offscreen& operator=(const Offscreen&) = delete;

    zsr::gpu::Renderer* impl() const { return zsr::internalRenderer(r); }

    // zsr_render_frame(nowNs) until fft_frames_ingested stops rising (at most 64 calls) (R1).
    void drain(int64_t nowNs) {
        uint64_t prev = getStats(r).fft_frames_ingested;
        for (int i = 0; i < 64; ++i) {
            ASSERT_EQ(zsr_render_frame(r, nowNs), ZSR_OK) << zsr_last_error();
            const uint64_t cur = getStats(r).fft_frames_ingested;
            if (cur == prev) return;
            prev = cur;
        }
        ADD_FAILURE() << "Offscreen::drain: fft_frames_ingested still rising after 64 frames";
    }

    // One zsr_render_frame + zsr_read_pixels.
    Image frame(int64_t nowNs) {
        Image img;
        if (zsr_render_frame(r, nowNs) != ZSR_OK) {
            ADD_FAILURE() << "zsr_render_frame: " << zsr_last_error();
            return img;
        }
        size_t needed = 0;
        int32_t w = 0, h = 0;
        zsr_read_pixels(r, nullptr, 0, &needed, &w, &h);
        img.bgra.resize(needed);
        if (zsr_read_pixels(r, img.bgra.data(), img.bgra.size(), &needed, &w, &h) != ZSR_OK) {
            ADD_FAILURE() << "zsr_read_pixels: " << zsr_last_error();
            img.bgra.clear();
            return img;
        }
        img.w = w;
        img.h = h;
        return img;
    }

    zsr::Layout layout() const { return impl()->currentLayout(); }
};

}  // namespace zsr_test
