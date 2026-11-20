// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>
#include <json.hpp>
#include <zeesdr/abi/zeesdr_engine.h>
#include <zeesdr/api.h>

// Decoder protocol 1 (Phase 4a): the one engine <-> shell surface for decoder output. A decoder module owns one
// DecoderOutput named after its instance (the settings owner). It declares its views (table, log, image, meter),
// registers the methods describe / rows / image / clear on that owner, and writes rows and picture lines from its DSP
// or worker threads. The shell learns that something changed from the telemetry doorbell "outSeq" and fetches with
// the methods. See docs/module-porting.md, "Decoders (Phase 4): protocol 1"; the JSON shapes are frozen like an ABI.
namespace zeesdr::decoders {

enum class ViewKind { Table, Log, Image, Meter };
enum class CellKind { Time, Text, Number, Frequency };
enum class PixelFormat { Gray8, Rgb8 };
enum class State { Off, Waiting, Receiving, OutOfBand };

struct Column {
    std::string id, title;
    CellKind kind = CellKind::Text;
};

struct ViewSpec {
    std::string id, title;
    ViewKind kind = ViewKind::Table;
    bool sensitive = false;
    std::vector<Column> columns;  // Table
    int maxRows = 500;            // Table, Log: 1-2000
    int width = 0;                // Image: 1-4096
    PixelFormat format = PixelFormat::Gray8;
    int maxHeight = 8192;         // Image: 1-16384
    std::string meterStyle;       // Meter: "compass" or "level"
    nlohmann::json meterKeys;     // Meter: telemetry keys of the owner, e.g. {"value": "bearingDeg", "quality": "qualityPct"}
};

// Limits of protocol 1 (the constructor enforces them)
constexpr size_t kMaxViews = 16;
constexpr size_t kMaxColumns = 12;
constexpr size_t kMaxTitleBytes = 64;
constexpr size_t kMaxTextCellBytes = 1024;
constexpr size_t kMaxLogBytes = 300;
constexpr size_t kMaxStatusBytes = 200;
constexpr size_t kMaxImageBytesPerCall = 393216;  // 384 KiB of pixels per image call

// Threading: one internal mutex guards the rings and pictures; it is held only to copy, and JSON is built outside it.
// Nothing here takes Engine::apiMutex(), so DSP and worker threads may call the data functions at any time. The
// doorbell goes through the throttled telemetry().publish (Phase 4a ruling B3: the final value is never lost).
class ZEESDR_API DecoderOutput {
public:
    // Throws std::invalid_argument for a spec outside the limits: more than 16 views, an id not matching
    // ^[a-z][a-zA-Z0-9]{0,31}$ or used twice, an empty or over-long title, a table without columns or with more than
    // 12, a maxRows outside 1-2000, an image width outside 1-4096 or maxHeight outside 1-16384, a meter style other
    // than "compass"/"level" or keys that are not an object of strings.
    DecoderOutput(std::string owner, std::string title, std::vector<ViewSpec> views);
    DecoderOutput(const DecoderOutput&) = delete;
    DecoderOutput& operator=(const DecoderOutput&) = delete;

    // describe, rows, image and clear on the owner; false if the owner already has one of them. There is no
    // unregister: the module's methods().unregisterOwner(name) removes them (the hard rule's order).
    bool registerMethods();

    // ---- any thread (DSP, worker); never takes Engine::apiMutex() ----
    // A row for a table (one cell per column) or a log view (one text cell). Cells are checked per column kind: a
    // number, time or frequency that is not a finite number becomes null; text goes through cleanText (1024 bytes,
    // 300 in a log) and a non-string becomes null. A row with the wrong number of cells, or for a view that is not
    // a table or log, is dropped and counted (malformedRows).
    void addRow(std::string_view view, std::vector<nlohmann::json> cells);
    // A line in the first log view, stamped with the current time.
    void log(std::string_view text);
    // Appends `rows` picture lines (rows x width x bytes per pixel bytes). False, and nothing appended, when the
    // picture would grow past maxHeight or the view is not an image.
    bool appendImageRows(std::string_view view, const uint8_t* pixels, int rows);
    // Starts a new picture: generation + 1, height 0.
    void newPicture(std::string_view view);

    // ---- control threads (enable/disable, settings handlers) ----
    void clear();  // every view, sensitive rows included: generation + 1 each, doorbell
    void setState(State s, std::string_view status);  // telemetry "state" and "status" (published at once)

    int64_t outSeq() const { return outSeq_.load(); }
    int64_t malformedRows() const { return malformed_.load(); }
    const std::string& owner() const { return owner_; }

    // The protocol 1 JSON (also what the methods return); public for unit tests.
    nlohmann::json describe() const;
    zse_status rowsJson(const nlohmann::json& params, nlohmann::json& out) const;
    zse_status imageJson(const nlohmann::json& params, nlohmann::json& out) const;
    zse_status clearJson(const nlohmann::json& params);

private:
    struct Row {
        int64_t seq;
        int64_t whenMs;
        nlohmann::json cells;  // array
    };
    struct ViewState {
        ViewSpec spec;
        // Table / log
        std::deque<Row> rows;
        int64_t nextSeq = 1;          // never restarts, also across clear (ruling M3)
        int64_t droppedThrough = 0;   // highest seq dropped by the ring in this generation (gap rule)
        // Image
        std::vector<uint8_t> pixels;  // grows lazily
        int height = 0;
        int64_t generation = 1;
    };
    ViewState* find(std::string_view id);
    const ViewState* find(std::string_view id) const;
    void ring();  // outSeq + 1 and the doorbell; call without mtx_

    std::string owner_, title_;
    std::vector<ViewState> views_;
    mutable std::mutex mtx_;
    std::atomic<int64_t> outSeq_{ 0 };
    std::atomic<int64_t> malformed_{ 0 };
};

// Makes decoded text safe to show and store (rules in docs/module-porting.md and the Phase 4a plan):
//  - invalid UTF-8 becomes U+FFFD;
//  - TAB, CR, LF, U+2028 and U+2029 become a space;
//  - other C0 controls, DEL and C1 controls are removed; ESC is removed together with an ANSI CSI sequence after it;
//  - bidi controls U+200E/F, U+202A-U+202E and U+2066-U+2069 are removed, and so are the invisible U+200B-U+200D,
//    U+2060, U+FEFF and U+061C;
//  - runs of spaces collapse to one, the result is trimmed and cut at maxBytes on a UTF-8 boundary.
ZEESDR_API std::string cleanText(std::string_view in, size_t maxBytes);

// Standard base64 with padding (image chunks).
ZEESDR_API std::string base64(const uint8_t* data, size_t n);

}  // namespace zeesdr::decoders
