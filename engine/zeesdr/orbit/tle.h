// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4c: strict two-line element (TLE) parser. A TLE is a short text description of an orbit (two 69-character lines,
// optionally preceded by a name line). Everything here treats the text as untrusted: lengths, character sets, checksums
// and numeric ranges are checked, and a bad record is reported as a value (TleError), never thrown.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace zeesdr::orbit {

enum class TleError {
    Ok = 0,
    LineLength,       // a line is not exactly 69 characters
    LineNumber,       // line 1 does not start with "1 " or line 2 with "2 "
    BadCharacter,     // a character outside printable ASCII, or a letter/symbol where a number must be
    Checksum,         // the modulo-10 checksum of a line is wrong
    CatalogMismatch,  // the catalogue numbers of the two lines differ
    BadField,         // a numeric field is malformed
    OutOfRange,       // a number is outside what an Earth orbit can be
    BadName,          // the name line is too long or has control characters
};

// What a TLE says, in the units the text uses (degrees, revolutions per day), before SGP4 turns it into radians.
struct Tle {
    std::string name;            // up to 24 printable characters, trailing spaces removed ("" when no name line)
    int32_t catalogNumber = 0;   // NORAD catalogue number (5 digits)
    char classification = 'U';
    std::string intlDesignator;  // cols 10-17, trimmed
    int epochYear = 0;           // four digits (57..99 = 19xx, 00..56 = 20xx)
    double epochDay = 0;         // day of the year with fraction, 1.0 = 1 January 00:00 UTC
    double ndot = 0;             // first derivative of mean motion / 2 (rev/day^2), not used by SGP4
    double nddot = 0;            // second derivative / 6 (rev/day^3), not used by SGP4
    double bstar = 0;            // drag term (1/Earth radii)
    int ephemerisType = 0;
    int elementSet = 0;
    double inclinationDeg = 0;
    double raanDeg = 0;
    double eccentricity = 0;
    double argPerigeeDeg = 0;
    double meanAnomalyDeg = 0;
    double meanMotionRevPerDay = 0;
    int revNumber = 0;
};

struct TleParseOptions {
    bool verifyChecksum = true;  // false only for published test vectors that are known to carry a wrong checksum
};

const char* tleErrorText(TleError e);

// One record: the two element lines (exactly 69 characters each, no line ending) and an optional name.
TleError parseTle(std::string_view line1, std::string_view line2, std::string_view name, Tle& out, const TleParseOptions& opt = {});
// The year rule of the TLE format: 57..99 -> 19xx, 00..56 -> 20xx.
int tleFullYear(int twoDigitYear);
// Modulo-10 checksum of the first 68 characters of a line (digits count their value, '-' counts 1, all else 0).
int tleChecksum(std::string_view line);

struct TleTextResult {
    std::vector<Tle> records;  // accepted, one per catalogue number (the newest epoch wins), at most maxRecords
    int accepted = 0;          // == records.size()
    int rejected = 0;          // records dropped for any reason, plus stray lines
};
// A text of any number of records (2-line or 3-line, blank lines and '#' comment lines ignored, CR or LF line ends).
// Text longer than kMaxTleText is refused (accepted = 0, rejected = 1). Never throws.
constexpr size_t kMaxTleText = 256 * 1024;
TleTextResult parseTleText(std::string_view text, size_t maxRecords);

}  // namespace zeesdr::orbit
