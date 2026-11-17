// SPDX-License-Identifier: GPL-3.0-or-later
// PNG encode/decode through WIC (32bpp BGRA). Initialises COM on the calling thread if it isn't already.
#pragma once
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace zsr::gpu {

// Writes a 32bpp BGRA PNG. Fails (WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT) instead of writing a converted image if the
// encoder won't take 32bppBGRA as-is (spike pitfall 7).
HRESULT encodePngBgra(const std::wstring& path, const uint8_t* bgra, int w, int h, int stride);
// Reads any WIC-decodable image, converted to top-down 32bpp BGRA (rows of w*4 bytes).
HRESULT decodePngBgra(const std::wstring& path, std::vector<uint8_t>& bgra, int& w, int& h);

}  // namespace zsr::gpu
