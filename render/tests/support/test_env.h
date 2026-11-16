// SPDX-License-Identifier: GPL-3.0-or-later
// Test support shared by zsr_abi_tests (DLL only) and zsr_gpu_tests: the test adapter (ZSR_TEST_ADAPTER, default
// WARP), a hidden Win32 window for HWND targets, the DWM skip rule (R16) and bounded polling.
#pragma once
#include <windows.h>

#include <dwmapi.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <thread>

#include "zeesdr_render.h"

namespace zsr_test {

// ZSR_TEST_ADAPTER: unset or "warp" -> WARP, "default" -> the hardware default, an integer -> that DXGI adapter.
inline int32_t testAdapter() {
    char buf[32] = {};
    size_t len = 0;
    if (getenv_s(&len, buf, sizeof buf, "ZSR_TEST_ADAPTER") != 0 || len == 0) return ZSR_ADAPTER_WARP;
    std::string v(buf);
    if (v.empty() || v == "warp") return ZSR_ADAPTER_WARP;
    if (v == "default") return ZSR_ADAPTER_DEFAULT;
    char* end = nullptr;
    long n = std::strtol(v.c_str(), &end, 10);
    if (end && *end == '\0' && n >= 0 && n < 64) return static_cast<int32_t>(n);
    return ZSR_ADAPTER_WARP;
}

inline bool dwmCompositionEnabled() {
    BOOL enabled = FALSE;
    return SUCCEEDED(DwmIsCompositionEnabled(&enabled)) && enabled;
}

// A never-shown top-level window (HWND targets in tests).
class HiddenWindow {
public:
    HiddenWindow(int w = 320, int h = 200) {
        static const wchar_t* kClass = L"ZsrTestHiddenWindow";
        static const bool registered = [] {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof wc;
            wc.lpfnWndProc = DefWindowProcW;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = kClass;
            return RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
        }();
        if (registered)
            hwnd_ = CreateWindowExW(0, kClass, L"zsr test", WS_OVERLAPPEDWINDOW, 0, 0, w, h, nullptr, nullptr,
                                    GetModuleHandleW(nullptr), nullptr);
    }
    ~HiddenWindow() {
        if (hwnd_) DestroyWindow(hwnd_);
    }
    HiddenWindow(const HiddenWindow&) = delete;
    HiddenWindow& operator=(const HiddenWindow&) = delete;
    HWND hwnd() const { return hwnd_; }

private:
    HWND hwnd_ = nullptr;
};

inline zsr_create_desc makeDesc(int32_t kind, void* target, int32_t w, int32_t h, float scale = 1.0f) {
    zsr_create_desc d{};
    d.struct_size = sizeof d;
    d.target_kind = kind;
    d.target = target;
    d.width_px = w;
    d.height_px = h;
    d.dpi_scale = scale;
    d.adapter = testAdapter();
    return d;
}

inline zsr_stats getStats(zsr_renderer* r) {
    zsr_stats s{};
    s.struct_size = sizeof s;
    zsr_get_stats(r, &s);
    return s;
}

// Polls pred every millisecond until it holds or the timeout passes. Returns pred's last value.
inline bool waitFor(const std::function<bool()>& pred, std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!pred()) {
        if (std::chrono::steady_clock::now() >= deadline) return pred();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

}  // namespace zsr_test
