// SPDX-License-Identifier: GPL-3.0-or-later
// Decoder protocol 1 (decoder_output.h).
#include <zeesdr/decoders/decoder_output.h>
#include <zeesdr/methods/method_registry.h>
#include <zeesdr/telemetry/telemetry.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace zeesdr::decoders {

namespace {

using nlohmann::json;

bool validId(const std::string& id) {
    if (id.empty() || id.size() > 32 || id[0] < 'a' || id[0] > 'z') return false;
    return std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    });
}

bool validTitle(const std::string& t) { return !t.empty() && t.size() <= kMaxTitleBytes; }

const char* kindName(ViewKind k) {
    switch (k) {
        case ViewKind::Table: return "table";
        case ViewKind::Log: return "log";
        case ViewKind::Image: return "image";
        default: return "meter";
    }
}

const char* cellKindName(CellKind k) {
    switch (k) {
        case CellKind::Time: return "time";
        case CellKind::Number: return "number";
        case CellKind::Frequency: return "frequency";
        default: return "text";
    }
}

const char* stateName(State s) {
    switch (s) {
        case State::Waiting: return "waiting";
        case State::Receiving: return "receiving";
        case State::OutOfBand: return "outOfBand";
        default: return "off";
    }
}

int bytesPerPixel(PixelFormat f) { return f == PixelFormat::Rgb8 ? 3 : 1; }

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

void check(bool ok, const std::string& what) {
    if (!ok) throw std::invalid_argument("decoder view spec: " + what);
}

// The view a request names: a string "view" (TYPE_MISMATCH otherwise). Out of range when unknown.
zse_status viewParam(const json& params, std::string& id) {
    if (!params.is_object() || !params.contains("view") || !params["view"].is_string()) return ZSE_ERR_TYPE_MISMATCH;
    id = params["view"].get<std::string>();
    return ZSE_OK;
}

// An optional integer parameter: missing -> def; not a number -> TYPE_MISMATCH; not finite -> OUT_OF_RANGE.
zse_status numParam(const json& params, const char* key, double def, double& out) {
    out = def;
    if (!params.contains(key)) return ZSE_OK;
    const json& v = params[key];
    if (!v.is_number()) return ZSE_ERR_TYPE_MISMATCH;
    out = v.get<double>();
    return std::isfinite(out) ? ZSE_OK : ZSE_ERR_OUT_OF_RANGE;
}

}  // namespace

DecoderOutput::DecoderOutput(std::string owner, std::string title, std::vector<ViewSpec> views)
    : owner_(std::move(owner)), title_(std::move(title)) {
    check(validTitle(title_), "the decoder title must be 1-64 bytes");
    check(views.size() <= kMaxViews, "at most 16 views");
    for (size_t i = 0; i < views.size(); i++) {
        const ViewSpec& v = views[i];
        check(validId(v.id), "bad view id \"" + v.id + "\"");
        for (size_t k = 0; k < i; k++) check(views[k].id != v.id, "view id \"" + v.id + "\" used twice");
        check(validTitle(v.title), "the title of view \"" + v.id + "\" must be 1-64 bytes");
        switch (v.kind) {
            case ViewKind::Table:
                check(!v.columns.empty() && v.columns.size() <= kMaxColumns, "a table has 1-12 columns");
                for (size_t c = 0; c < v.columns.size(); c++) {
                    check(validId(v.columns[c].id), "bad column id \"" + v.columns[c].id + "\"");
                    check(validTitle(v.columns[c].title), "bad column title");
                    for (size_t k = 0; k < c; k++) check(v.columns[k].id != v.columns[c].id, "column id used twice");
                }
                [[fallthrough]];
            case ViewKind::Log:
                check(v.maxRows >= 1 && v.maxRows <= 2000, "maxRows must be 1-2000");
                break;
            case ViewKind::Image:
                check(v.width >= 1 && v.width <= 4096, "width must be 1-4096");
                check(v.maxHeight >= 1 && v.maxHeight <= 16384, "maxHeight must be 1-16384");
                break;
            case ViewKind::Meter:
                check(v.meterStyle == "compass" || v.meterStyle == "level", "meter style must be compass or level");
                check(v.meterKeys.is_object() && !v.meterKeys.empty(), "meter keys must be an object");
                for (const auto& [k, key] : v.meterKeys.items()) check(key.is_string() && !key.get<std::string>().empty(), "meter key " + k);
                break;
        }
        ViewState st;
        st.spec = v;
        views_.push_back(std::move(st));
    }
}

DecoderOutput::ViewState* DecoderOutput::find(std::string_view id) {
    for (auto& v : views_)
        if (v.spec.id == id) return &v;
    return nullptr;
}
const DecoderOutput::ViewState* DecoderOutput::find(std::string_view id) const {
    for (const auto& v : views_)
        if (v.spec.id == id) return &v;
    return nullptr;
}

bool DecoderOutput::registerMethods() {
    auto& m = methods();
    bool ok = m.registerMethod(owner_, "describe", [this](const json&, json& r) {
        r = describe();
        return ZSE_OK;
    });
    ok = m.registerMethod(owner_, "rows", [this](const json& p, json& r) { return rowsJson(p, r); }) && ok;
    ok = m.registerMethod(owner_, "image", [this](const json& p, json& r) { return imageJson(p, r); }) && ok;
    ok = m.registerMethod(owner_, "clear", [this](const json& p, json&) { return clearJson(p); }) && ok;
    return ok;
}

void DecoderOutput::ring() {
    const int64_t v = ++outSeq_;
    telemetry().publish(owner_, "outSeq", v);  // throttled; the last value is always delivered (ruling B3)
}

void DecoderOutput::addRow(std::string_view view, std::vector<json> cells) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        ViewState* v = find(view);
        const bool isLog = v && v->spec.kind == ViewKind::Log;
        const size_t want = !v ? 0 : isLog ? 1 : v->spec.columns.size();
        if (!v || (v->spec.kind != ViewKind::Table && !isLog) || cells.size() != want) {
            malformed_++;
            return;
        }
        json row = json::array();
        for (size_t i = 0; i < cells.size(); i++) {
            const CellKind kind = isLog ? CellKind::Text : v->spec.columns[i].kind;
            json& c = cells[i];
            if (kind == CellKind::Text) {
                row.push_back(c.is_string() ? json(cleanText(c.get_ref<const std::string&>(), isLog ? kMaxLogBytes : kMaxTextCellBytes))
                                            : json());
            }
            else {
                row.push_back(c.is_number() && std::isfinite(c.get<double>()) ? c : json());
            }
        }
        v->rows.push_back(Row{ v->nextSeq++, nowMs(), std::move(row) });
        while (v->rows.size() > static_cast<size_t>(v->spec.maxRows)) {
            v->droppedThrough = v->rows.front().seq;
            v->rows.pop_front();
        }
    }
    ring();
}

void DecoderOutput::log(std::string_view text) {
    std::string id;
    for (const auto& v : views_)
        if (v.spec.kind == ViewKind::Log) {
            id = v.spec.id;
            break;
        }
    if (id.empty()) return;
    addRow(id, { json(std::string(text)) });
}

bool DecoderOutput::appendImageRows(std::string_view view, const uint8_t* pixels, int rows) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        ViewState* v = find(view);
        if (!v || v->spec.kind != ViewKind::Image || rows <= 0 || !pixels) return false;
        if (v->height + rows > v->spec.maxHeight) return false;
        const size_t rowBytes = static_cast<size_t>(v->spec.width) * bytesPerPixel(v->spec.format);
        v->pixels.insert(v->pixels.end(), pixels, pixels + rowBytes * static_cast<size_t>(rows));
        v->height += rows;
    }
    ring();
    return true;
}

void DecoderOutput::newPicture(std::string_view view) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        ViewState* v = find(view);
        if (!v || v->spec.kind != ViewKind::Image) return;
        v->pixels.clear();
        v->pixels.shrink_to_fit();
        v->height = 0;
        v->generation++;
    }
    ring();
}

void DecoderOutput::clear() { clearJson(json()); }

zse_status DecoderOutput::clearJson(const json& params) {
    std::string only;
    if (params.is_object() && params.contains("view")) {
        if (!params["view"].is_string()) return ZSE_ERR_TYPE_MISMATCH;
        only = params["view"].get<std::string>();
    }
    else if (!params.is_null() && !params.is_object()) {
        return ZSE_ERR_TYPE_MISMATCH;
    }
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!only.empty() && !find(only)) return ZSE_ERR_OUT_OF_RANGE;
        for (auto& v : views_) {
            if (!only.empty() && v.spec.id != only) continue;
            // Sensitive rows are dropped here; the memory is freed, not zeroised (ruling M6)
            std::deque<Row>().swap(v.rows);
            v.droppedThrough = 0;
            std::vector<uint8_t>().swap(v.pixels);
            v.height = 0;
            v.generation++;
        }
    }
    ring();
    return ZSE_OK;
}

void DecoderOutput::setState(State s, std::string_view status) {
    telemetry().publishNow(owner_, "state", stateName(s));
    telemetry().publishNow(owner_, "status", cleanText(status, kMaxStatusBytes));
}

json DecoderOutput::describe() const {
    json views = json::array();
    for (const auto& st : views_) {
        const ViewSpec& v = st.spec;
        json j = { { "id", v.id }, { "kind", kindName(v.kind) }, { "title", v.title }, { "sensitive", v.sensitive } };
        if (v.kind == ViewKind::Table || v.kind == ViewKind::Log) j["maxRows"] = v.maxRows;
        if (v.kind == ViewKind::Table) {
            json cols = json::array();
            for (const auto& c : v.columns) cols.push_back({ { "id", c.id }, { "title", c.title }, { "kind", cellKindName(c.kind) } });
            j["columns"] = std::move(cols);
        }
        if (v.kind == ViewKind::Image) {
            j["width"] = v.width;
            j["format"] = v.format == PixelFormat::Rgb8 ? "rgb8" : "gray8";
            j["maxHeight"] = v.maxHeight;
        }
        if (v.kind == ViewKind::Meter) {
            j["style"] = v.meterStyle;
            j["keys"] = v.meterKeys;
        }
        views.push_back(std::move(j));
    }
    return { { "protocol", 1 }, { "title", title_ }, { "views", std::move(views) } };
}

zse_status DecoderOutput::rowsJson(const json& params, json& out) const {
    std::string id;
    if (zse_status s = viewParam(params, id); s != ZSE_OK) return s;
    double since, max;
    if (zse_status s = numParam(params, "sinceSeq", 0, since); s != ZSE_OK) return s;
    if (zse_status s = numParam(params, "max", 200, max); s != ZSE_OK) return s;
    const int64_t sinceSeq = static_cast<int64_t>(std::clamp(since, 0.0, 9e15));
    const size_t limit = static_cast<size_t>(std::clamp(max, 1.0, 500.0));
    std::vector<Row> rows;
    int64_t generation, firstSeq, lastSeq;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        const ViewState* v = find(id);
        if (!v || (v->spec.kind != ViewKind::Table && v->spec.kind != ViewKind::Log)) return ZSE_ERR_OUT_OF_RANGE;
        for (const Row& r : v->rows) {
            if (r.seq <= sinceSeq) continue;
            rows.push_back(r);
            if (rows.size() >= limit) break;
        }
        generation = v->generation;
        // The gap rule: firstSeq > sinceSeq + 1 means rows of this generation were dropped before the reader saw them
        firstSeq = v->droppedThrough + 1;
        lastSeq = v->nextSeq - 1;
    }
    json arr = json::array();
    for (Row& r : rows) arr.push_back({ { "seq", r.seq }, { "whenMs", r.whenMs }, { "cells", std::move(r.cells) } });
    out = { { "generation", generation }, { "firstSeq", firstSeq }, { "lastSeq", lastSeq }, { "rows", std::move(arr) } };
    return ZSE_OK;
}

zse_status DecoderOutput::imageJson(const json& params, json& out) const {
    std::string id;
    if (zse_status s = viewParam(params, id); s != ZSE_OK) return s;
    double from, maxRows;
    if (zse_status s = numParam(params, "fromRow", 0, from); s != ZSE_OK) return s;
    if (zse_status s = numParam(params, "maxRows", 256, maxRows); s != ZSE_OK) return s;
    if (from < 0) return ZSE_ERR_OUT_OF_RANGE;
    std::vector<uint8_t> chunk;
    int64_t generation;
    int width, height, fromRow, rowCount = 0;
    PixelFormat format;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        const ViewState* v = find(id);
        if (!v || v->spec.kind != ViewKind::Image) return ZSE_ERR_OUT_OF_RANGE;
        width = v->spec.width;
        format = v->spec.format;
        height = v->height;
        generation = v->generation;
        fromRow = static_cast<int>(std::min<double>(from, 1e9));
        const size_t rowBytes = static_cast<size_t>(width) * bytesPerPixel(format);
        const int perCall = static_cast<int>(kMaxImageBytesPerCall / rowBytes);
        const int k = static_cast<int>(std::clamp(maxRows, 1.0, 16384.0));
        if (fromRow < height) rowCount = std::min({ k, height - fromRow, perCall });
        if (rowCount > 0) {
            const auto begin = v->pixels.begin() + static_cast<ptrdiff_t>(rowBytes * static_cast<size_t>(fromRow));
            chunk.assign(begin, begin + static_cast<ptrdiff_t>(rowBytes * static_cast<size_t>(rowCount)));
        }
    }
    out = { { "generation", generation },
            { "width", width },
            { "height", height },
            { "format", format == PixelFormat::Rgb8 ? "rgb8" : "gray8" },
            { "fromRow", fromRow },
            { "rowCount", rowCount },
            { "data", base64(chunk.data(), chunk.size()) } };
    return ZSE_OK;
}

}  // namespace zeesdr::decoders
