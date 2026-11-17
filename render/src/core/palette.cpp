// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/palette.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <nlohmann/json.hpp>

#include "core/json_guard.h"

namespace zsr {

namespace {
constexpr size_t kMaxBytes = 1u << 20;
constexpr int kMaxDepth = 8;
constexpr size_t kMaxStops = 1024;

bool hexByte(char hi, char lo, uint8_t& out) {
    auto v = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    int a = v(hi), b = v(lo);
    if (a < 0 || b < 0) return false;
    out = static_cast<uint8_t>(a * 16 + b);
    return true;
}

bool parseColor(const nlohmann::json& j, ColorStop& s, std::string& err) {
    if (!j.is_string()) {
        err = "colour must be a string";
        return false;
    }
    const std::string& t = j.get_ref<const std::string&>();
    uint8_t a = 0;
    if ((t.size() != 7 && t.size() != 9) || t[0] != '#' || !hexByte(t[1], t[2], s.r) || !hexByte(t[3], t[4], s.g) ||
        !hexByte(t[5], t[6], s.b) || (t.size() == 9 && !hexByte(t[7], t[8], a))) {
        err = "colour must be #RRGGBB or #RRGGBBAA";
        return false;
    }
    return true;
}

bool parseEven(const nlohmann::json& arr, std::vector<ColorStop>& stops, std::string& err) {
    if (!arr.is_array()) {
        err = "colour list must be an array";
        return false;
    }
    if (arr.size() < 2 || arr.size() > kMaxStops) {
        err = "palette needs 2 to 1024 colours";
        return false;
    }
    const size_t n = arr.size();
    for (size_t i = 0; i < n; ++i) {
        ColorStop s{};
        if (!parseColor(arr[i], s, err)) return false;
        s.pos = (i + 1 == n) ? 1.0f : static_cast<float>(static_cast<double>(i) / static_cast<double>(n - 1));
        stops.push_back(s);
    }
    return true;
}

bool parseStops(const nlohmann::json& arr, std::vector<ColorStop>& stops, std::string& err) {
    if (!arr.is_array()) {
        err = "stops must be an array";
        return false;
    }
    if (arr.size() < 2 || arr.size() > kMaxStops) {
        err = "palette needs 2 to 1024 stops";
        return false;
    }
    double prev = -1.0;
    for (const auto& e : arr) {
        if (!e.is_object() || !e.contains("pos") || !e.contains("color")) {
            err = "each stop needs pos and color";
            return false;
        }
        const auto& p = e["pos"];
        if (!p.is_number()) {
            err = "stop pos must be a number";
            return false;
        }
        double pos = p.get<double>();
        if (!std::isfinite(pos) || pos < 0.0 || pos > 1.0 || pos <= prev) {
            err = "stop positions must be finite, strictly increasing and within 0..1";
            return false;
        }
        ColorStop s{};
        if (!parseColor(e["color"], s, err)) return false;
        s.pos = static_cast<float>(pos);
        prev = pos;
        stops.push_back(s);
    }
    if (stops.front().pos != 0.0f || stops.back().pos != 1.0f) {
        err = "first stop must be at 0 and last at 1";
        return false;
    }
    return true;
}
}  // namespace

std::array<uint32_t, 256> buildLut(const Palette& p) {
    std::array<uint32_t, 256> lut{};
    const auto& st = p.stops;
    if (st.empty()) {
        lut.fill(0xFF000000u);
        return lut;
    }
    size_t seg = 0;
    for (size_t i = 0; i < 256; ++i) {
        const float t = static_cast<float>(i) / 255.0f;
        while (seg + 2 < st.size() && t > st[seg + 1].pos) ++seg;
        const ColorStop& a = st[seg];
        const ColorStop& b = st[std::min(seg + 1, st.size() - 1)];
        float u = (b.pos > a.pos) ? (t - a.pos) / (b.pos - a.pos) : 0.0f;
        u = std::clamp(u, 0.0f, 1.0f);
        auto mix = [&](uint8_t x, uint8_t y) {
            return static_cast<uint32_t>(std::lround(static_cast<float>(x) + (static_cast<float>(y) - static_cast<float>(x)) * u));
        };
        lut[i] = 0xFF000000u | (mix(a.b, b.b) << 16) | (mix(a.g, b.g) << 8) | mix(a.r, b.r);
    }
    return lut;
}

bool parsePaletteJson(std::string_view json, Palette& out, std::string& err) {
    err.clear();
    if (!checkJsonInput(json, kMaxBytes, kMaxDepth, err)) return false;
    nlohmann::json j = nlohmann::json::parse(json.begin(), json.end(), nullptr, false);
    if (j.is_discarded()) {
        err = "malformed JSON";
        return false;
    }
    if (!j.is_object()) {
        err = "palette must be a JSON object";
        return false;
    }
    Palette p;
    if (j.contains("name")) {
        if (!j["name"].is_string()) {
            err = "name must be a string";
            return false;
        }
        p.name = j["name"].get<std::string>();
        if (p.name.empty() || p.name.size() > 64) {
            err = "name must be 1 to 64 bytes";
            return false;
        }
    } else {
        p.name = "Imported";
    }
    bool ok;
    if (j.contains("stops")) ok = parseStops(j["stops"], p.stops, err);
    else if (j.contains("colors")) ok = parseEven(j["colors"], p.stops, err);
    else if (j.contains("map")) ok = parseEven(j["map"], p.stops, err);
    else {
        err = "palette needs stops, colors or map";
        return false;
    }
    if (!ok) return false;
    out = std::move(p);
    return true;
}

const std::vector<Palette>& builtinPalettes() {
    static const std::vector<Palette> palettes = [] {
        static const char* const kJson[] = {
#include "builtin_palettes.inc"
        };
        std::vector<Palette> v;
        for (const char* s : kJson) {
            Palette p;
            std::string err;
            if (!parsePaletteJson(s, p, err)) std::abort();  // embedded data is checked by test Palette.BuiltinsParse
            v.push_back(std::move(p));
        }
        return v;
    }();
    return palettes;
}

}  // namespace zsr
