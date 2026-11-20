// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/host_data.h"

#include <algorithm>
#include <cmath>

#include <nlohmann/json.hpp>

#include "core/json_guard.h"

namespace zsr {

namespace {
using nlohmann::json;
constexpr size_t kMaxBytes = 1u << 20;
constexpr int kMaxDepth = 16;
constexpr size_t kMaxVfos = 16, kMaxBookmarks = 4096, kMaxBands = 2048;
constexpr size_t kMaxName = 127;
constexpr size_t kMaxHint = 512;  // band hints are hover-card text (Task 11)
constexpr uint32_t kSignalCyan = 0x22D3EEFFu;

bool load(std::string_view text, json& out, std::string& err) {
    if (!checkJsonInput(text, kMaxBytes, kMaxDepth, err)) return false;
    out = json::parse(text.begin(), text.end(), nullptr, false);
    if (out.is_discarded()) {
        err = "invalid JSON";
        return false;
    }
    return true;
}

bool finiteNum(const json& j, const char* key, double& out, std::string& err, bool required, double dflt = 0.0) {
    auto it = j.find(key);
    if (it == j.end()) {
        if (required) {
            err = std::string("missing \"") + key + "\"";
            return false;
        }
        out = dflt;
        return true;
    }
    if (!it->is_number()) {
        err = std::string("\"") + key + "\" must be a number";
        return false;
    }
    out = it->get<double>();
    if (!std::isfinite(out)) {
        err = std::string("\"") + key + "\" is not finite";
        return false;
    }
    return true;
}

bool stringField(const json& j, const char* key, std::string& out, std::string& err, bool required) {
    auto it = j.find(key);
    if (it == j.end()) {
        if (required) {
            err = std::string("missing \"") + key + "\"";
            return false;
        }
        out.clear();
        return true;
    }
    if (!it->is_string()) {
        err = std::string("\"") + key + "\" must be a string";
        return false;
    }
    out = it->get<std::string>();
    return true;
}

// Truncates to `max` bytes at a UTF-8 boundary (input is valid UTF-8, checked by checkJsonInput). Returns true if cut.
bool truncateName(std::string& s, size_t max = kMaxName) {
    if (s.size() <= max) return false;
    size_t n = max;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    s.resize(n);
    return true;
}

bool boolField(const json& j, const char* key, bool& out, std::string& err) {
    out = false;
    auto it = j.find(key);
    if (it == j.end()) return true;
    if (!it->is_boolean()) {
        err = std::string("\"") + key + "\" must be a boolean";
        return false;
    }
    out = it->get<bool>();
    return true;
}

bool parseVfoObject(const json& j, VfoInfo& v, std::string& err) {
    if (!j.is_object()) {
        err = "VFO must be an object";
        return false;
    }
    if (!stringField(j, "name", v.name, err, true)) return false;
    if (v.name.empty()) {
        err = "VFO name is empty";
        return false;
    }
    v.nameTruncated = truncateName(v.name);
    double ref = 1;
    if (!finiteNum(j, "offsetHz", v.geom.offsetHz, err, true) ||
        !finiteNum(j, "bandwidthHz", v.geom.bandwidthHz, err, true) ||
        !finiteNum(j, "minBw", v.geom.minBw, err, false) || !finiteNum(j, "maxBw", v.geom.maxBw, err, false) ||
        !finiteNum(j, "reference", ref, err, false, 1.0) || !finiteNum(j, "snapInterval", v.snapInterval, err, false))
        return false;
    if (v.snapInterval < 0) v.snapInterval = 0;
    if (ref != 0 && ref != 1 && ref != 2) {
        err = "\"reference\" must be 0, 1 or 2";
        return false;
    }
    v.geom.reference = static_cast<int>(ref);
    if (v.geom.bandwidthHz < 0 || v.geom.minBw < 0 || v.geom.maxBw < 0) {
        err = "bandwidthHz, minBw and maxBw must not be negative";
        return false;
    }
    if (!boolField(j, "bandwidthLocked", v.geom.bandwidthLocked, err) || !boolField(j, "selected", v.selected, err))
        return false;
    v.label.clear();
    return true;
}

bool parseColor(const std::string& t, uint32_t& out) {
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    if ((t.size() != 7 && t.size() != 9) || t[0] != '#') return false;
    uint32_t v = 0;
    for (size_t i = 1; i < t.size(); ++i) {
        int h = hex(t[i]);
        if (h < 0) return false;
        v = (v << 4) | static_cast<uint32_t>(h);
    }
    out = t.size() == 7 ? ((v << 8) | 0xFFu) : v;
    return true;
}
}  // namespace

bool parseVfoList(std::string_view text, std::vector<VfoInfo>& out, std::string& err) {
    json j;
    if (!load(text, j, err)) return false;
    if (!j.is_array()) {
        err = "VFO list must be an array";
        return false;
    }
    if (j.size() > kMaxVfos) {
        err = "too many VFOs";
        return false;
    }
    std::vector<VfoInfo> tmp;
    for (const auto& e : j) {
        VfoInfo v{};
        if (!parseVfoObject(e, v, err)) return false;
        for (const auto& old : out)
            if (old.name == v.name) v.label = old.label;
        tmp.push_back(std::move(v));
    }
    out = std::move(tmp);
    return true;
}

bool applyVfoEvent(std::string_view text, std::vector<VfoInfo>& vfos, std::string& err) {
    json j;
    if (!load(text, j, err)) return false;
    if (!j.is_object()) {
        err = "VFO event must be an object";
        return false;
    }
    auto rm = j.find("removed");
    if (rm != j.end() && rm->is_boolean() && rm->get<bool>()) {
        std::string name;
        if (!stringField(j, "name", name, err, true)) return false;
        truncateName(name);
        vfos.erase(std::remove_if(vfos.begin(), vfos.end(), [&](const VfoInfo& v) { return v.name == name; }),
                   vfos.end());
        return true;
    }
    VfoInfo v{};
    if (!parseVfoObject(j, v, err)) return false;
    for (auto& old : vfos) {
        if (old.name == v.name) {
            v.label = old.label;
            old = std::move(v);
            return true;
        }
    }
    if (vfos.size() >= kMaxVfos) {
        err = "too many VFOs";
        return false;
    }
    vfos.push_back(std::move(v));
    return true;
}

bool parseBookmarks(std::string_view text, std::vector<Bookmark>& out, std::string& err) {
    json j;
    if (!load(text, j, err)) return false;
    if (!j.is_array()) {
        err = "bookmarks must be an array";
        return false;
    }
    if (j.size() > kMaxBookmarks) {
        err = "too many bookmarks";
        return false;
    }
    std::vector<Bookmark> tmp;
    for (const auto& e : j) {
        if (!e.is_object()) {
            err = "bookmark must be an object";
            return false;
        }
        Bookmark b{};
        if (!stringField(e, "name", b.name, err, true) || !finiteNum(e, "frequency", b.hz, err, true)) return false;
        truncateName(b.name);
        b.rgba = kSignalCyan;
        if (auto it = e.find("color"); it != e.end()) {
            if (!it->is_string() || !parseColor(it->get<std::string>(), b.rgba)) {
                err = "bookmark colour must be #RRGGBB or #RRGGBBAA";
                return false;
            }
        }
        // ABI v2: label priority. An out-of-range number is clamped and a fraction rounded (Phase 3a ruling B3); only a
        // value that is not a number is an error.
        if (auto it = e.find("priority"); it != e.end()) {
            if (!it->is_number()) {
                err = "bookmark \"priority\" must be a number (0 to 9)";
                return false;
            }
            const double p = it->get<double>();  // finite: the parser refuses anything else
            b.priority = static_cast<int>(std::lround(std::clamp(p, 0.0, 9.0)));
        }
        // ABI v3: the hint shown in the chip's hover card (a non-string is an error)
        if (!stringField(e, "hint", b.hint, err, false)) return false;
        truncateName(b.hint, kMaxHint);
        tmp.push_back(std::move(b));
    }
    out = std::move(tmp);
    return true;
}

bool parseBandPlan(std::string_view text, std::vector<BandSegment>& out, std::string& err) {
    json j;
    if (!load(text, j, err)) return false;
    if (!j.is_object() || !j.contains("bands") || !j["bands"].is_array()) {
        err = "band plan needs a \"bands\" array";
        return false;
    }
    const auto& arr = j["bands"];
    if (arr.size() > kMaxBands) {
        err = "too many bands";
        return false;
    }
    std::vector<BandSegment> tmp;
    for (const auto& e : arr) {
        if (!e.is_object()) {
            err = "band must be an object";
            return false;
        }
        BandSegment s{};
        if (!stringField(e, "name", s.name, err, true) || !stringField(e, "type", s.type, err, false) ||
            !stringField(e, "hint", s.hint, err, false) || !finiteNum(e, "start", s.startHz, err, true) ||
            !finiteNum(e, "end", s.endHz, err, true))
            return false;
        truncateName(s.name);
        truncateName(s.type);
        truncateName(s.hint, kMaxHint);
        if (s.type.empty()) s.type = "other";
        if (!(s.startHz < s.endHz)) {
            err = "band start must be below end";
            return false;
        }
        tmp.push_back(std::move(s));
    }
    out = std::move(tmp);
    return true;
}

bool truncateHostName(std::string& s) { return truncateName(s); }

uint32_t vfoAccent(size_t index) {
    static constexpr uint32_t k[] = {0x22D3EEFFu, 0xF472B6FFu, 0x8B5CF6FFu, 0xFBBF24FFu, 0x34D399FFu, 0xFB7185FFu};
    return k[index % 6];
}

uint32_t bandTypeColor(std::string_view type) {
    if (type == "amateur") return 0x8B5CF6FFu;
    if (type == "broadcast") return 0x22D3EEFFu;
    if (type == "aviation") return 0xF472B6FFu;
    if (type == "marine") return 0x2DD4BFFFu;
    if (type == "military") return 0xF59E0BFFu;
    if (type == "reserved" || type == "unused") return 0x64748BFFu;
    return 0x94A3B8FFu;
}

}  // namespace zsr
