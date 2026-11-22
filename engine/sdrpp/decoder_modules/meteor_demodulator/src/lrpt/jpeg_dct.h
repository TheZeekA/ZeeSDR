// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4b Task 2: the MSU-MR picture data is baseline-JPEG style: 8 x 8 blocks, DC coefficient coded as the
// difference to the previous block of the packet, AC coefficients run/size coded, the standard luminance Huffman
// tables (T.81 Annex K) and a quantisation table that is the T.81 luminance table scaled by the packet's quality
// factor. 14 blocks of one packet make a strip of 8 rows by 112 pixels. The decoding rules follow the public
// community notes and SatDump's meteor_support plugin (GPLv3, see docs/upstream-sync.md), written independently.
#pragma once
#include <cstddef>
#include <cstdint>

namespace lrpt {

constexpr int kMcuPerPacket = 14;
constexpr int kStripWidth = kMcuPerPacket * 8;  // 112
constexpr int kStripPixels = 8 * kStripWidth;

// The quantisation table for quality factor `qf` (raster order). Valid for qf 1-100.
void quantTable(int qf, int out[64]);
// zigzag index k -> raster position
const uint8_t* zigzagToRaster();

// Decodes up to 14 blocks from `data` (n bytes). Writes 8 rows of 112 pixels into `pixels` (row-major, kStripPixels
// bytes; blocks that could not be decoded stay 0). Returns the number of blocks fully decoded (0-14). A bad code or
// the end of the data stops decoding; nothing is read past `n`.
int decodeMcus(const uint8_t* data, size_t n, int qf, uint8_t* pixels);

// Inverse DCT of one block of dequantised coefficients (raster order) to 8 bit pixels (level shift 128, clamped).
void idct8x8(const float coef[64], uint8_t out[64]);

}  // namespace lrpt
