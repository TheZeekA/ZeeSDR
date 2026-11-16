// SPDX-License-Identifier: GPL-3.0-or-later
#include "support/golden.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>

#include "gpu/png_wic.h"

#ifndef ZSR_GOLDEN_DIR
#error "ZSR_GOLDEN_DIR must be defined (render/tests/CMakeLists.txt)"
#endif
#ifndef ZSR_GOLDEN_OUT_DIR
#error "ZSR_GOLDEN_OUT_DIR must be defined (render/tests/CMakeLists.txt)"
#endif

namespace zsr_test {

namespace {

constexpr int kTolerance = 6;              // P18
constexpr double kMaxFractionOver = 0.005;  // 0.5 %
constexpr int kMaxDelta = 48;

bool updateMode() {
    char buf[8] = {};
    size_t len = 0;
    return getenv_s(&len, buf, sizeof buf, "ZSR_UPDATE_GOLDENS") == 0 && len > 0 && std::string(buf) == "1";
}

std::filesystem::path u8path(const char* s) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s)));
}

bool writePng(const std::filesystem::path& p, const Image& img) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    return SUCCEEDED(zsr::gpu::encodePngBgra(p.wstring(), img.bgra.data(), img.w, img.h, img.w * 4));
}

// Per-pixel max channel difference, amplified x4, in red; matching pixels as a dim grey copy of the expected image.
Image diffImage(const Image& a, const Image& e) {
    Image d;
    d.w = a.w;
    d.h = a.h;
    d.bgra.assign(a.bgra.size(), 0);
    for (size_t i = 0; i + 3 < a.bgra.size() && i + 3 < e.bgra.size(); i += 4) {
        int m = 0;
        for (int c = 0; c < 4; ++c) m = std::max(m, std::abs(int(a.bgra[i + c]) - int(e.bgra[i + c])));
        if (m > kTolerance) {
            d.bgra[i + 2] = static_cast<uint8_t>(std::min(255, 64 + m * 4));
        } else {
            const uint8_t g = static_cast<uint8_t>((e.bgra[i] + e.bgra[i + 1] + e.bgra[i + 2]) / 12);
            d.bgra[i] = d.bgra[i + 1] = d.bgra[i + 2] = g;
        }
        d.bgra[i + 3] = 255;
    }
    return d;
}

}  // namespace

CompareResult compareImages(const Image& actual, const Image& expected, int channelTolerance) {
    if (actual.w != expected.w || actual.h != expected.h || actual.bgra.size() != expected.bgra.size() ||
        actual.bgra.size() != static_cast<size_t>(actual.w) * actual.h * 4)
        return {1.0, 255};
    const size_t pixels = actual.bgra.size() / 4;
    if (pixels == 0) return {0.0, 0};
    size_t over = 0;
    int maxDelta = 0;
    for (size_t i = 0; i < actual.bgra.size(); i += 4) {
        int m = 0;
        for (int c = 0; c < 4; ++c) m = std::max(m, std::abs(int(actual.bgra[i + c]) - int(expected.bgra[i + c])));
        maxDelta = std::max(maxDelta, m);
        if (m > channelTolerance) ++over;
    }
    return {static_cast<double>(over) / static_cast<double>(pixels), maxDelta};
}

void expectMatchesGolden(const Image& actual, const std::string& name) {
    const std::filesystem::path ref = u8path(ZSR_GOLDEN_DIR) / u8path((name + ".png").c_str());
    if (actual.w <= 0 || actual.h <= 0 || actual.bgra.size() != static_cast<size_t>(actual.w) * actual.h * 4) {
        ADD_FAILURE() << "golden " << name << ": the actual image is empty or malformed";
        return;
    }
    if (updateMode()) {
        EXPECT_TRUE(writePng(ref, actual)) << "golden " << name << ": could not write " << ref.string();
        return;
    }
    std::error_code ec;
    if (!std::filesystem::exists(ref, ec)) {
        ADD_FAILURE() << "golden " << name << ": missing reference: run scripts/update-render-goldens.ps1 ("
                      << ref.string() << ")";
        return;
    }
    Image expected;
    if (FAILED(zsr::gpu::decodePngBgra(ref.wstring(), expected.bgra, expected.w, expected.h))) {
        ADD_FAILURE() << "golden " << name << ": could not decode " << ref.string();
        return;
    }
    const CompareResult c = compareImages(actual, expected, kTolerance);
    if (c.fractionOver <= kMaxFractionOver && c.maxDelta <= kMaxDelta) return;
    const std::filesystem::path out = u8path(ZSR_GOLDEN_OUT_DIR);
    writePng(out / u8path((name + ".actual.png").c_str()), actual);
    if (actual.w == expected.w && actual.h == expected.h)
        writePng(out / u8path((name + ".diff.png").c_str()), diffImage(actual, expected));
    ADD_FAILURE() << "golden " << name << " mismatch: " << c.fractionOver * 100.0 << " % of pixels differ by more than "
                  << kTolerance << " (limit 0.5 %), max channel delta " << c.maxDelta << " (limit " << kMaxDelta
                  << "); actual " << actual.w << "x" << actual.h << ", expected " << expected.w << "x" << expected.h
                  << ". Wrote " << out.string() << "/" << name << ".actual.png and .diff.png";
}

Image crop(const Image& img, const zsr::Rect& r) {
    const int x0 = std::clamp(static_cast<int>(std::lround(r.x)), 0, img.w);
    const int y0 = std::clamp(static_cast<int>(std::lround(r.y)), 0, img.h);
    const int x1 = std::clamp(static_cast<int>(std::lround(r.x + r.w)), x0, img.w);
    const int y1 = std::clamp(static_cast<int>(std::lround(r.y + r.h)), y0, img.h);
    Image out;
    out.w = x1 - x0;
    out.h = y1 - y0;
    out.bgra.resize(static_cast<size_t>(out.w) * out.h * 4);
    for (int y = 0; y < out.h; ++y)
        std::copy_n(img.bgra.begin() + (static_cast<size_t>(y0 + y) * img.w + x0) * 4, static_cast<size_t>(out.w) * 4,
                    out.bgra.begin() + static_cast<size_t>(y) * out.w * 4);
    return out;
}

double luma(const Image& img, int x, int y) {
    if (x < 0 || y < 0 || x >= img.w || y >= img.h) return 0.0;
    const uint8_t* p = &img.bgra[(static_cast<size_t>(y) * img.w + x) * 4];
    return (0.299 * p[2] + 0.587 * p[1] + 0.114 * p[0]) / 255.0;
}

bool isNight(const Image& img, int x, int y) {
    if (x < 0 || y < 0 || x >= img.w || y >= img.h) return false;
    const uint8_t* p = &img.bgra[(static_cast<size_t>(y) * img.w + x) * 4];
    return std::abs(p[0] - 0x20) <= 1 && std::abs(p[1] - 0x10) <= 1 && std::abs(p[2] - 0x0B) <= 1;
}

}  // namespace zsr_test
