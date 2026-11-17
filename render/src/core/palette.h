// SPDX-License-Identifier: GPL-3.0-or-later
// Colour palettes: JSON / SDR++ colormap import, 256-entry RGBA8 LUTs. Pure C++.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace zsr {

struct ColorStop {
    float pos;
    uint8_t r, g, b;
};
struct Palette {
    std::string name;
    std::vector<ColorStop> stops;
};

// 0xAABBGGRR, alpha 255; entry i at t = i/255, linear interpolation in sRGB-encoded space.
std::array<uint32_t, 256> buildLut(const Palette&);

// ZeeSDR {"name","stops":[{"pos","color"}]} or {"name","colors":[..]}, or SDR++ {"name","author","map":[..]}.
// Limits: 1 MiB, depth 8, name 1-64 bytes (missing -> "Imported"), 2-1024 stops, #RRGGBB[AA], positions finite,
// strictly increasing, first 0 and last 1. On failure returns false with err set.
bool parsePaletteJson(std::string_view json, Palette& out, std::string& err);

// Parsed once from the embedded palettes/*.json: Aurora, Ember, Ocean, Viridis, Turbo, Grayscale, Cividis.
const std::vector<Palette>& builtinPalettes();

}  // namespace zsr
