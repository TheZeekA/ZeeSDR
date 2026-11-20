// SPDX-License-Identifier: GPL-3.0-or-later
// zsr_* exports: argument checks, last-error bookkeeping and forwarding to gpu::Renderer. Compiled twice: into
// zeesdr_render.dll (ZEESDR_BUILDING_RENDER) and into zsr_abi_static (ZSR_STATIC) for the GPU tests.
#include "zeesdr_render.h"

#include <windows.h>

#include <cmath>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <utility>

// Only the C layout of the engine's FFT ring (zsr_engine_headers: $<COMPILE_ONLY:zeesdr::abi>, ZSE_FFT_RING_NO_CXX).
// Nothing from zeesdr_core.dll is referenced.
#include "zeesdr/fft/fft_ring.h"

#include "gpu/renderer.h"

struct zsr_renderer {
    std::unique_ptr<zsr::gpu::Renderer> impl;
};

namespace zsr {
gpu::Renderer* internalRenderer(zsr_renderer* r) { return r ? r->impl.get() : nullptr; }
}  // namespace zsr

namespace {

thread_local std::string lastError;

zsr_status setResult(zsr_status s, std::string msg = {}) {
    if (s == ZSR_OK)
        lastError.clear();
    else
        lastError = msg.empty() ? std::string("zeesdr_render: error ") + std::to_string(static_cast<int>(s))
                                : std::move(msg);
    return s;
}

// Runs fn(impl, err) for a non-NULL renderer; maps exceptions to ZSR_ERR_INTERNAL (nothing throws across the ABI).
template <class Fn>
zsr_status call(const char* name, zsr_renderer* r, Fn&& fn) {
    if (!r || !r->impl) return setResult(ZSR_ERR_INVALID_ARG, std::string(name) + ": renderer is NULL");
    try {
        std::string err;
        zsr_status s = fn(*r->impl, err);
        return setResult(s, std::move(err));
    } catch (const std::bad_alloc&) {
        return setResult(ZSR_ERR_INTERNAL, std::string(name) + ": out of memory");
    } catch (...) {
        return setResult(ZSR_ERR_INTERNAL, std::string(name) + ": internal error");
    }
}

}  // namespace

extern "C" {

uint32_t zsr_abi_version(void) { return ZSR_ABI_VERSION; }

const char* zsr_last_error(void) { return lastError.c_str(); }

zsr_status zsr_create(const zsr_create_desc* desc, zsr_renderer** out) {
    if (out) *out = nullptr;
    if (!desc) return setResult(ZSR_ERR_INVALID_ARG, "zsr_create: desc is NULL");
    if (!out) return setResult(ZSR_ERR_INVALID_ARG, "zsr_create: out is NULL");
    if (desc->struct_size < sizeof(zsr_create_desc))
        return setResult(ZSR_ERR_INVALID_ARG, "zsr_create: desc->struct_size is smaller than zsr_create_desc v1");
    const zsr_create_desc d = *desc;  // the v1 fields; a larger struct_size carries future fields we ignore
    if (d.target_kind != ZSR_TARGET_HWND && d.target_kind != ZSR_TARGET_SWAPCHAIN_PANEL &&
        d.target_kind != ZSR_TARGET_OFFSCREEN)
        return setResult(ZSR_ERR_INVALID_ARG, "zsr_create: unknown target_kind " + std::to_string(d.target_kind));
    if (!std::isfinite(d.dpi_scale) || d.dpi_scale <= 0.0f)
        return setResult(ZSR_ERR_INVALID_ARG, "zsr_create: dpi_scale must be finite and > 0");
    if (d.target_kind == ZSR_TARGET_OFFSCREEN) {
        if (d.width_px < 1 || d.height_px < 1)
            return setResult(ZSR_ERR_INVALID_ARG, "zsr_create: an offscreen target needs width_px, height_px >= 1");
    } else if (d.width_px < 0 || d.height_px < 0) {
        return setResult(ZSR_ERR_INVALID_ARG, "zsr_create: negative size");
    }
    if (d.target_kind == ZSR_TARGET_HWND && !d.target)
        return setResult(ZSR_ERR_INVALID_ARG, "zsr_create: HWND target: target (the HWND) is NULL");
    if (d.adapter < ZSR_ADAPTER_WARP)
        return setResult(ZSR_ERR_INVALID_ARG, "zsr_create: adapter must be ZSR_ADAPTER_DEFAULT, _WARP or >= 0");
    if (d.flags & ~ZSR_CREATE_DEBUG_LAYER) return setResult(ZSR_ERR_INVALID_ARG, "zsr_create: unknown flags");
    try {
        auto wrapper = std::make_unique<zsr_renderer>();
        std::string err;
        zsr_status s = zsr::gpu::Renderer::create(d, wrapper->impl, err);
        if (s != ZSR_OK) return setResult(s, std::move(err));
        *out = wrapper.release();
        return setResult(ZSR_OK);
    } catch (const std::bad_alloc&) {
        return setResult(ZSR_ERR_INTERNAL, "zsr_create: out of memory");
    } catch (...) {
        return setResult(ZSR_ERR_INTERNAL, "zsr_create: internal error");
    }
}

void zsr_destroy(zsr_renderer* r) {
    if (!r) {
        setResult(ZSR_OK);
        return;
    }
    if (r->impl && r->impl->inCallback()) {
        OutputDebugStringA("zeesdr_render: zsr_destroy called from the renderer callback; ignored\n");
        setResult(ZSR_ERR_STATE, "zsr_destroy: not allowed from the renderer callback; ignored");
        return;
    }
    if (r->impl && !r->impl->onCreatorThread()) {
        // Releasing a panel's COM pointer or joining the render thread off the creating (UI) thread is unsafe: the
        // renderer is left alive (usable, and destroyable from its own thread) rather than freed here.
        OutputDebugStringA("zeesdr_render: zsr_destroy called from another thread than zsr_create; ignored\n");
        setResult(ZSR_ERR_STATE, "zsr_destroy: must be called on the thread that created the renderer; ignored");
        return;
    }
    if (r->impl && !r->impl->shutdown()) {
        // The render thread is stuck (a callback that never returns): leak it rather than free memory it uses.
        static_cast<void>(r->impl.release());
        delete r;
        setResult(ZSR_ERR_INTERNAL, "zsr_destroy: the render thread did not stop; renderer leaked");
        return;
    }
    delete r;
    setResult(ZSR_OK);
}

zsr_status zsr_resize(zsr_renderer* r, int32_t width_px, int32_t height_px, float dpi_scale) {
    return call("zsr_resize", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        return x.resize(width_px, height_px, dpi_scale, e);
    });
}

zsr_status zsr_set_visible(zsr_renderer* r, int32_t visible) {
    return call("zsr_set_visible", r,
                [&](zsr::gpu::Renderer& x, std::string&) { return x.setVisible(visible != 0); });
}

zsr_status zsr_recover(zsr_renderer* r) {
    return call("zsr_recover", r, [&](zsr::gpu::Renderer& x, std::string& e) { return x.recover(e); });
}

zsr_status zsr_render_frame(zsr_renderer* r, int64_t now_ns) {
    return call("zsr_render_frame", r,
                [&](zsr::gpu::Renderer& x, std::string& e) { return x.renderFrame(now_ns, e); });
}

zsr_status zsr_read_pixels(zsr_renderer* r, uint8_t* bgra, size_t cap, size_t* needed, int32_t* width,
                           int32_t* height) {
    return call("zsr_read_pixels", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        return x.readPixels(bgra, cap, needed, width, height, e);
    });
}

zsr_status zsr_attach_ring(zsr_renderer* r, const struct zse_fft_ring* ring) {
    return call("zsr_attach_ring", r,
                [&](zsr::gpu::Renderer& x, std::string& e) { return x.attachRing(ring, e); });
}

zsr_status zsr_set_center_frequency(zsr_renderer* r, double hz, int32_t locked) {
    return call("zsr_set_center_frequency", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        return x.setCenterFrequency(hz, locked != 0, e);
    });
}

zsr_status zsr_set_sample_rate(zsr_renderer* r, double effective_hz) {
    return call("zsr_set_sample_rate", r,
                [&](zsr::gpu::Renderer& x, std::string& e) { return x.setSampleRate(effective_hz, e); });
}

zsr_status zsr_set_view(zsr_renderer* r, double offset_hz, double span_hz, int32_t animate) {
    return call("zsr_set_view", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        return x.setView(offset_hz, span_hz, animate != 0, e);
    });
}

// ---- Host data (Task 10): untrusted JSON, parsed by core/host_data.h; ZSR_ERR_PARSE leaves the state unchanged ----

zsr_status zsr_set_vfos_json(zsr_renderer* r, const char* json) {
    return call("zsr_set_vfos_json", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        if (!json) {
            e = "zsr_set_vfos_json: json is NULL";
            return ZSR_ERR_INVALID_ARG;
        }
        return x.setVfosJson(json, e);
    });
}

zsr_status zsr_apply_vfo_event_json(zsr_renderer* r, const char* json) {
    return call("zsr_apply_vfo_event_json", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        if (!json) {
            e = "zsr_apply_vfo_event_json: json is NULL";
            return ZSR_ERR_INVALID_ARG;
        }
        return x.applyVfoEventJson(json, e);
    });
}

zsr_status zsr_set_vfo_label(zsr_renderer* r, const char* vfo, const char* label) {
    return call("zsr_set_vfo_label", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        if (!vfo || !label) {
            e = "zsr_set_vfo_label: vfo and label must not be NULL";
            return ZSR_ERR_INVALID_ARG;
        }
        return x.setVfoLabel(vfo, label, e);
    });
}

zsr_status zsr_set_wheel_mode(zsr_renderer* r, int32_t mode) {
    return call("zsr_set_wheel_mode", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        if (mode != ZSR_WHEEL_TUNE && mode != ZSR_WHEEL_ZOOM) {
            e = "zsr_set_wheel_mode: mode must be ZSR_WHEEL_TUNE (0) or ZSR_WHEEL_ZOOM (1)";
            return ZSR_ERR_INVALID_ARG;
        }
        x.setWheelMode(mode);
        return ZSR_OK;
    });
}

zsr_status zsr_set_wheel_step(zsr_renderer* r, double stepHz) {
    return call("zsr_set_wheel_step", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        if (!std::isfinite(stepHz) || stepHz < 0 || stepHz > 1e9) {
            e = "zsr_set_wheel_step: stepHz must be finite, 0 (off) or up to 1e9";
            return ZSR_ERR_INVALID_ARG;
        }
        x.setWheelStep(stepHz);
        return ZSR_OK;
    });
}

zsr_status zsr_set_bookmarks_json(zsr_renderer* r, const char* json) {
    return call("zsr_set_bookmarks_json", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        if (!json) {
            e = "zsr_set_bookmarks_json: json is NULL";
            return ZSR_ERR_INVALID_ARG;
        }
        return x.setBookmarksJson(json, e);
    });
}

zsr_status zsr_set_band_plan_json(zsr_renderer* r, const char* json) {
    return call("zsr_set_band_plan_json", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        if (!json) {
            e = "zsr_set_band_plan_json: json is NULL";
            return ZSR_ERR_INVALID_ARG;
        }
        return x.setBandPlanJson(json, e);
    });
}


zsr_status zsr_display_defaults(zsr_display_settings* out) {
    if (!out || out->struct_size < sizeof(zsr_display_settings))
        return setResult(ZSR_ERR_INVALID_ARG,
                         "zsr_display_defaults: out is NULL or out->struct_size is smaller than zsr_display_settings v1");
    const uint32_t size = out->struct_size;
    *out = zsr::gpu::defaultDisplaySettings();
    out->struct_size = size;  // a larger caller struct keeps its size (only the v1 fields are written)
    return setResult(ZSR_OK);
}

zsr_status zsr_set_display(zsr_renderer* r, const zsr_display_settings* s) {
    return call("zsr_set_display", r, [&](zsr::gpu::Renderer& x, std::string& e) { return x.setDisplay(s, e); });
}

zsr_status zsr_palette_count(zsr_renderer* r, int32_t* count) {
    return call("zsr_palette_count", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        if (!count) {
            e = "zsr_palette_count: count is NULL";
            return ZSR_ERR_INVALID_ARG;
        }
        *count = x.paletteCount();
        return ZSR_OK;
    });
}

zsr_status zsr_palette_name(zsr_renderer* r, int32_t index, char* buf, size_t cap, size_t* needed) {
    return call("zsr_palette_name", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        std::string name;
        if (!x.paletteName(index, name)) {
            e = "zsr_palette_name: index " + std::to_string(index) + " is out of range";
            return ZSR_ERR_INVALID_ARG;
        }
        if (needed) *needed = name.size() + 1;
        if (!buf || cap < name.size() + 1) {
            e = "zsr_palette_name: buffer too small (see *needed)";
            return ZSR_ERR_BUFFER_TOO_SMALL;
        }
        std::memcpy(buf, name.c_str(), name.size() + 1);
        return ZSR_OK;
    });
}

zsr_status zsr_import_palette_json(zsr_renderer* r, const char* json, int32_t* out_index) {
    return call("zsr_import_palette_json", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        if (!json) {
            e = "zsr_import_palette_json: json is NULL";
            return ZSR_ERR_INVALID_ARG;
        }
        int32_t index = -1;
        const zsr_status st = x.importPalette(json, index, e);
        if (st == ZSR_OK && out_index) *out_index = index;
        return st;
    });
}

zsr_status zsr_pointer(zsr_renderer* r, const zsr_pointer_event* e) {
    return call("zsr_pointer", r, [&](zsr::gpu::Renderer& x, std::string& err) {
        if (!e || e->struct_size < sizeof(zsr_pointer_event)) {
            err = "zsr_pointer: e is NULL or e->struct_size is smaller than zsr_pointer_event v1";
            return ZSR_ERR_INVALID_ARG;
        }
        zsr_pointer_event ev = *e;  // the v1 fields
        ev.struct_size = sizeof ev;
        if (ev.kind < ZSR_PTR_DOWN || ev.kind > ZSR_PTR_CANCEL) {
            err = "zsr_pointer: unknown kind " + std::to_string(ev.kind);
            return ZSR_ERR_INVALID_ARG;
        }
        if (ev.device < ZSR_DEV_MOUSE || ev.device > ZSR_DEV_TOUCHPAD) {
            err = "zsr_pointer: unknown device " + std::to_string(ev.device);
            return ZSR_ERR_INVALID_ARG;
        }
        if (ev.button < 0 || ev.button > 2) {
            err = "zsr_pointer: button must be 0 (left), 1 (right) or 2 (middle)";
            return ZSR_ERR_INVALID_ARG;
        }
        if (ev.modifiers & ~(ZSR_MOD_SHIFT | ZSR_MOD_CTRL | ZSR_MOD_ALT)) {
            err = "zsr_pointer: unknown modifier bits";
            return ZSR_ERR_INVALID_ARG;
        }
        if (!std::isfinite(ev.x) || !std::isfinite(ev.y) || !std::isfinite(ev.wheel_delta)) {
            err = "zsr_pointer: x, y and wheel_delta must be finite";
            return ZSR_ERR_INVALID_ARG;
        }
        x.pointer(ev);
        return ZSR_OK;
    });
}

zsr_status zsr_manipulation(zsr_renderer* r, float scale, float translate_x_px, float center_x_px,
                            float center_y_px) {
    return call("zsr_manipulation", r, [&](zsr::gpu::Renderer& x, std::string& err) {
        if (!std::isfinite(scale) || !std::isfinite(translate_x_px) || !std::isfinite(center_x_px) ||
            !std::isfinite(center_y_px)) {
            err = "zsr_manipulation: scale, translate_x_px, center_x_px and center_y_px must be finite";
            return ZSR_ERR_INVALID_ARG;
        }
        if (!(scale > 0.0f)) {
            err = "zsr_manipulation: scale must be > 0";
            return ZSR_ERR_INVALID_ARG;
        }
        x.manipulation(scale, translate_x_px, center_x_px, center_y_px);
        return ZSR_OK;
    });
}

zsr_status zsr_key(zsr_renderer* r, int32_t virtual_key, int32_t down, uint32_t modifiers) {
    return call("zsr_key", r, [&](zsr::gpu::Renderer& x, std::string& err) {
        if (virtual_key < 1 || virtual_key > 254) {
            err = "zsr_key: virtual_key must be a Windows virtual-key code in [1, 254]";
            return ZSR_ERR_INVALID_ARG;
        }
        if (modifiers & ~(ZSR_MOD_SHIFT | ZSR_MOD_CTRL | ZSR_MOD_ALT)) {
            err = "zsr_key: unknown modifier bits";
            return ZSR_ERR_INVALID_ARG;
        }
        x.key(virtual_key, down != 0, modifiers);
        return ZSR_OK;
    });
}

zsr_status zsr_get_cursor_readout(zsr_renderer* r, zsr_cursor_readout* out) {
    return call("zsr_get_cursor_readout", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        if (!out || out->struct_size < sizeof(zsr_cursor_readout)) {
            e = "zsr_get_cursor_readout: out is NULL or out->struct_size is smaller than zsr_cursor_readout v1";
            return ZSR_ERR_INVALID_ARG;
        }
        x.cursorReadout(*out);
        return ZSR_OK;
    });
}

zsr_status zsr_snapshot_png(zsr_renderer* r, const char* path_utf8) {
    return call("zsr_snapshot_png", r,
                [&](zsr::gpu::Renderer& x, std::string& e) { return x.snapshotPng(path_utf8, e); });
}

zsr_status zsr_get_stats(zsr_renderer* r, zsr_stats* out) {
    return call("zsr_get_stats", r, [&](zsr::gpu::Renderer& x, std::string& e) {
        if (!out || out->struct_size < sizeof(zsr_stats)) {
            e = "zsr_get_stats: out is NULL or out->struct_size is smaller than zsr_stats v1";
            return ZSR_ERR_INVALID_ARG;
        }
        x.getStats(*out);
        return ZSR_OK;
    });
}

}  // extern "C"
