// SPDX-License-Identifier: GPL-3.0-or-later
#include "tle.h"
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace zeesdr::orbit {

namespace {

constexpr size_t kLineLen = 69;

bool printable(char c) { return c >= 0x20 && c <= 0x7E; }
bool isDigit(char c) { return c >= '0' && c <= '9'; }

std::string trim(std::string_view s) {
    size_t b = 0, e = s.size();
    while (b < e && s[b] == ' ') b++;
    while (e > b && s[e - 1] == ' ') e--;
    return std::string(s.substr(b, e - b));
}

// A plain decimal ("  .00000023", "-.00000084", " 34.2682") from a fixed column range. Only digits, one '.', an optional
// leading sign and spaces are accepted, so no NaN, infinity, hex or exponent form can get through.
bool parseDecimal(std::string_view f, double& out) {
    char buf[24];
    if (f.size() >= sizeof buf) return false;
    size_t n = 0;
    bool seenDigit = false, seenDot = false, seenSign = false;
    size_t i = 0;
    while (i < f.size() && f[i] == ' ') i++;
    for (; i < f.size(); i++) {
        const char c = f[i];
        if (c == ' ') {  // trailing spaces only
            for (size_t j = i; j < f.size(); j++)
                if (f[j] != ' ') return false;
            break;
        }
        if (c == '+' || c == '-') {
            if (seenSign || seenDigit || seenDot) return false;
            seenSign = true;
        }
        else if (c == '.') {
            if (seenDot) return false;
            seenDot = true;
        }
        else if (isDigit(c)) seenDigit = true;
        else return false;
        buf[n++] = c;
    }
    if (!seenDigit) return false;
    buf[n] = 0;
    out = std::strtod(buf, nullptr);
    return std::isfinite(out);
}

bool parseInt(std::string_view f, int& out, bool allowBlank) {
    int v = 0;
    bool any = false;
    size_t i = 0;
    while (i < f.size() && f[i] == ' ') i++;
    for (; i < f.size(); i++) {
        if (!isDigit(f[i])) return false;
        v = v * 10 + (f[i] - '0');
        any = true;
    }
    if (!any) {
        out = 0;
        return allowBlank;
    }
    out = v;
    return true;
}

// "[+- ]NNNNN[+-]N" (implied leading decimal point, one-digit exponent): " 28098-4" = 0.28098e-4, "-13525-3", " 00000+0"
bool parseImplied(std::string_view f, double& out) {
    if (f.size() != 8) return false;
    const char s = f[0];
    if (s != ' ' && s != '+' && s != '-') return false;
    double mant = 0;
    for (int i = 1; i <= 5; i++) {
        if (!isDigit(f[i])) return false;
        mant = mant * 10 + (f[i] - '0');
    }
    const char es = f[6];
    if ((es != '+' && es != '-') || !isDigit(f[7])) return false;
    const int ex = (es == '-' ? -1 : 1) * (f[7] - '0');
    out = (s == '-' ? -1.0 : 1.0) * mant * 1e-5 * std::pow(10.0, ex);
    return true;
}

// Every character printable ASCII, and the line starts as asked.
TleError checkLine(std::string_view l, char number, bool verify) {
    if (l.size() != kLineLen) return TleError::LineLength;
    for (char c : l)
        if (!printable(c)) return TleError::BadCharacter;
    if (l[0] != number || l[1] != ' ') return TleError::LineNumber;
    if (!isDigit(l[68])) return TleError::BadCharacter;
    if (verify && tleChecksum(l) != l[68] - '0') return TleError::Checksum;
    return TleError::Ok;
}

}  // namespace

const char* tleErrorText(TleError e) {
    switch (e) {
        case TleError::Ok: return "ok";
        case TleError::LineLength: return "a line is not 69 characters long";
        case TleError::LineNumber: return "a line does not start with its line number";
        case TleError::BadCharacter: return "a line has a character that does not belong";
        case TleError::Checksum: return "a line's checksum is wrong";
        case TleError::CatalogMismatch: return "the two lines name different satellites";
        case TleError::BadField: return "a number is malformed";
        case TleError::OutOfRange: return "a number is outside the possible range";
        case TleError::BadName: return "the name line is not usable";
    }
    return "unknown";
}

int tleFullYear(int yy) { return yy >= 57 ? 1900 + yy : 2000 + yy; }

int tleChecksum(std::string_view line) {
    int sum = 0;
    const size_t n = line.size() < 68 ? line.size() : 68;
    for (size_t i = 0; i < n; i++) {
        if (isDigit(line[i])) sum += line[i] - '0';
        else if (line[i] == '-') sum += 1;
    }
    return sum % 10;
}

TleError parseTle(std::string_view l1, std::string_view l2, std::string_view name, Tle& out, const TleParseOptions& opt) {
    // trailing blanks and tabs after column 69 are not part of the line (many sources pad them); the rest stays strict
    auto rtrim = [](std::string_view s) {
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
        return s;
    };
    l1 = rtrim(l1);
    l2 = rtrim(l2);
    if (TleError e = checkLine(l1, '1', opt.verifyChecksum); e != TleError::Ok) return e;
    if (TleError e = checkLine(l2, '2', opt.verifyChecksum); e != TleError::Ok) return e;
    if (name.size() > 24) return TleError::BadName;
    for (char c : name)
        if (!printable(c)) return TleError::BadName;

    Tle t;
    t.name = trim(name);
    // line 1 (0-based columns): 2-6 catalogue, 7 class, 9-16 designator, 18-19 year, 20-31 day, 33-42 ndot, 44-51 nddot,
    // 53-60 bstar, 62 ephemeris type, 64-67 element set
    int cat1 = 0, cat2 = 0;
    for (int i = 2; i < 7; i++)
        if (!isDigit(l1[i]) || !isDigit(l2[i])) return TleError::BadField;
    parseInt(l1.substr(2, 5), cat1, false);
    parseInt(l2.substr(2, 5), cat2, false);
    if (cat1 != cat2) return TleError::CatalogMismatch;
    t.catalogNumber = cat1;
    t.classification = l1[7];
    if (!(t.classification >= 'A' && t.classification <= 'Z')) return TleError::BadField;
    t.intlDesignator = trim(l1.substr(9, 8));
    int yy = 0;
    if (!isDigit(l1[18]) || !isDigit(l1[19])) return TleError::BadField;
    parseInt(l1.substr(18, 2), yy, false);
    t.epochYear = tleFullYear(yy);
    if (!parseDecimal(l1.substr(20, 12), t.epochDay)) return TleError::BadField;
    if (!parseDecimal(l1.substr(33, 10), t.ndot)) return TleError::BadField;
    if (!parseImplied(l1.substr(44, 8), t.nddot)) return TleError::BadField;
    if (!parseImplied(l1.substr(53, 8), t.bstar)) return TleError::BadField;
    // ephemeris type and element set number are informational: blank or digits are accepted
    if (!parseInt(l1.substr(62, 1), t.ephemerisType, true)) return TleError::BadField;
    if (!parseInt(l1.substr(64, 4), t.elementSet, true)) return TleError::BadField;

    // line 2: 8-15 inclination, 17-24 RAAN, 26-32 eccentricity (implied point), 34-41 arg perigee, 43-50 mean anomaly,
    // 52-62 mean motion, 63-67 revolution number
    if (!parseDecimal(l2.substr(8, 8), t.inclinationDeg)) return TleError::BadField;
    if (!parseDecimal(l2.substr(17, 8), t.raanDeg)) return TleError::BadField;
    for (int i = 26; i < 33; i++)
        if (!isDigit(l2[i])) return TleError::BadField;
    {
        char buf[12] = "0.";
        std::memcpy(buf + 2, l2.data() + 26, 7);
        buf[9] = 0;
        t.eccentricity = std::strtod(buf, nullptr);
    }
    if (!parseDecimal(l2.substr(34, 8), t.argPerigeeDeg)) return TleError::BadField;
    if (!parseDecimal(l2.substr(43, 8), t.meanAnomalyDeg)) return TleError::BadField;
    if (!parseDecimal(l2.substr(52, 11), t.meanMotionRevPerDay)) return TleError::BadField;
    if (!parseInt(l2.substr(63, 5), t.revNumber, true)) return TleError::BadField;

    if (!(t.epochDay >= 1.0 && t.epochDay < 367.0)) return TleError::OutOfRange;
    if (t.inclinationDeg < 0 || t.inclinationDeg > 180) return TleError::OutOfRange;
    if (t.raanDeg < 0 || t.raanDeg >= 360.0001) return TleError::OutOfRange;
    if (t.argPerigeeDeg < 0 || t.argPerigeeDeg >= 360.0001) return TleError::OutOfRange;
    if (t.meanAnomalyDeg < 0 || t.meanAnomalyDeg >= 360.0001) return TleError::OutOfRange;
    if (!(t.meanMotionRevPerDay > 0) || t.meanMotionRevPerDay > 30.0) return TleError::OutOfRange;  // 30 rev/day is far below the surface
    if (std::fabs(t.bstar) > 10.0 || std::fabs(t.ndot) >= 1.0 || std::fabs(t.nddot) > 10.0) return TleError::OutOfRange;
    out = std::move(t);
    return TleError::Ok;
}

TleTextResult parseTleText(std::string_view text, size_t maxRecords) {
    TleTextResult res;
    if (text.size() > kMaxTleText) {
        res.rejected = 1;
        return res;
    }
    auto add = [&](Tle&& t) {
        for (Tle& have : res.records) {
            if (have.catalogNumber != t.catalogNumber) continue;
            // the same satellite twice: keep the newer epoch, count the other one as rejected
            const double a = have.epochYear * 1000.0 + have.epochDay, b = t.epochYear * 1000.0 + t.epochDay;
            if (b > a) have = std::move(t);
            res.rejected++;
            return;
        }
        if (res.records.size() >= maxRecords) {
            res.rejected++;
            return;
        }
        res.records.push_back(std::move(t));
    };
    std::string_view pendingName;
    bool havePendingName = false;
    std::string_view pending1;
    bool havePending1 = false;
    int stray = 0;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find_first_of("\r\n", pos);
        if (eol == std::string_view::npos) eol = text.size();
        const std::string_view line = text.substr(pos, eol - pos);
        pos = eol + 1;
        size_t b = 0;
        while (b < line.size() && line[b] == ' ') b++;
        if (b == line.size() || line[b] == '#') continue;  // blank or comment
        if (line.size() > 200) {                            // far too long to be anything: a stray line
            stray++;
            havePendingName = false;
            havePending1 = false;
            continue;
        }
        if (line.size() >= 2 && line[0] == '1' && line[1] == ' ') {
            if (havePending1) stray++;  // a line 1 with no line 2
            pending1 = line;
            havePending1 = true;
            continue;
        }
        if (line.size() >= 2 && line[0] == '2' && line[1] == ' ') {
            if (!havePending1) {
                stray++;
                havePendingName = false;
                continue;
            }
            Tle t;
            if (parseTle(pending1, line, havePendingName ? pendingName : std::string_view(), t) == TleError::Ok) add(std::move(t));
            else res.rejected++;
            havePending1 = false;
            havePendingName = false;
            continue;
        }
        // anything else is a name line for the record that follows
        if (havePending1) {
            stray++;
            havePending1 = false;
        }
        if (havePendingName) stray++;  // two names in a row: the first had no element lines
        pendingName = line;
        havePendingName = true;
    }
    if (havePending1) stray++;
    res.rejected += stray;
    res.accepted = static_cast<int>(res.records.size());
    return res;
}

}  // namespace zeesdr::orbit
