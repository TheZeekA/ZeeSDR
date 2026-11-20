// SPDX-License-Identifier: GPL-3.0-or-later
// Parsing of host-supplied JSON: the engine's VFO list/events, bookmarks and band plans. Pure C++.
// Every parser validates first and only then replaces its output, so an error leaves the output unchanged.
// Limits: 1 MiB, nesting depth 16, VFOs <= 16, bookmarks <= 4096, bands <= 2048. Unknown object keys are ignored.
// Colours are 0xRRGGBBAA.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/passband.h"

namespace zsr {

struct VfoInfo {
    std::string name;  // at most 127 bytes, cut at a UTF-8 boundary
    VfoGeom geom;
    bool selected;
    std::string label;
    bool nameTruncated;  // the engine name was longer; the renderer never sends requests for such a VFO
    double snapInterval = 0;  // Hz; the engine rounds zse_tune_vfo targets to it (0 = none). For the double-click (beta.6)
};
// Replaces `out`; labels of VFOs that keep their name are carried over.
bool parseVfoList(std::string_view json, std::vector<VfoInfo>& out, std::string& err);
// VFO object (upsert by name, label kept) or {"name": "..", "removed": true} (no-op if unknown).
bool applyVfoEvent(std::string_view json, std::vector<VfoInfo>& vfos, std::string& err);

struct Bookmark {
    std::string name;
    double hz;
    uint32_t rgba;
    int priority = 0;  // ABI v2: label priority 0..9 (an out-of-range number is clamped, a fraction rounded)
    std::string hint;  // ABI v3: the chip card's text, at most 512 bytes (cut at a UTF-8 boundary)
};
bool parseBookmarks(std::string_view json, std::vector<Bookmark>& out, std::string& err);

struct BandSegment {
    std::string name, type;  // at most 127 bytes each
    std::string hint;        // at most 512 bytes (the hover card), cut at a UTF-8 boundary
    double startHz, endHz;
};
bool parseBandPlan(std::string_view json, std::vector<BandSegment>& out, std::string& err);

// Cuts s to 127 bytes at a UTF-8 boundary, as every host-data name is (R27). Returns true if it was cut.
bool truncateHostName(std::string& s);

uint32_t vfoAccent(size_t index);
uint32_t bandTypeColor(std::string_view type);

}  // namespace zsr
