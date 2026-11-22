// SPDX-License-Identifier: GPL-3.0-or-later
// cleanText and base64 of decoder protocol 1 (decoder_output.h).
#include <zeesdr/decoders/decoder_output.h>

namespace zeesdr::decoders {

namespace {

constexpr uint32_t kReplacement = 0xFFFD;

// Decodes one code point at s[i]; advances i. Invalid input (bad lead, bad continuation, overlong, surrogate, past
// U+10FFFF, truncated) gives U+FFFD and consumes one byte.
uint32_t nextCodePoint(std::string_view s, size_t& i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
        i++;
        return c;
    }
    int len;
    uint32_t cp, min;
    if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1F; min = 0x80; }
    else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0F; min = 0x800; }
    else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07; min = 0x10000; }
    else {
        i++;
        return kReplacement;
    }
    if (i + len > s.size()) {
        i++;
        return kReplacement;
    }
    for (int k = 1; k < len; k++) {
        const unsigned char cc = static_cast<unsigned char>(s[i + k]);
        if ((cc & 0xC0) != 0x80) {
            i++;
            return kReplacement;
        }
        cp = (cp << 6) | (cc & 0x3F);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        i++;
        return kReplacement;
    }
    i += len;
    return cp;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) out += static_cast<char>(cp);
    else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

bool isBidiControl(uint32_t cp) {
    // ... and invisible characters: zero-width space/joiners, word joiner, BOM, Arabic letter mark (review M-d)
    // Also the rest of the invisible format characters (general category Cf): soft hyphen, Mongolian vowel separator,
    // invisible operators U+2061-2064, interlinear annotation marks; the tag characters (invisible text smuggling) and the
    // variation selectors.
    return cp == 0x200E || cp == 0x200F || (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069) ||
           (cp >= 0x200B && cp <= 0x200D) || cp == 0x2060 || cp == 0xFEFF || cp == 0x061C || cp == 0x00AD || cp == 0x180E ||
           (cp >= 0x2061 && cp <= 0x2064) || (cp >= 0xFFF9 && cp <= 0xFFFB) || (cp >= 0xE0000 && cp <= 0xE007F) ||
           (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0xE0100 && cp <= 0xE01EF);
}

}  // namespace

std::string cleanText(std::string_view in, size_t maxBytes) {
    std::string out;
    out.reserve(in.size() < maxBytes + 8 ? in.size() : maxBytes + 8);
    bool pendingSpace = false;  // collapse runs of spaces; never a leading one
    size_t i = 0;
    while (i < in.size()) {
        uint32_t cp = nextCodePoint(in, i);
        if (cp == 0x1B) {  // ESC, and an ANSI CSI sequence after it: ESC [ params... final byte 0x40-0x7E
            if (i < in.size() && in[i] == '[') {
                i++;
                while (i < in.size()) {
                    const unsigned char c = static_cast<unsigned char>(in[i++]);
                    if (c >= 0x40 && c <= 0x7E) break;
                }
            }
            continue;
        }
        if (cp == '\t' || cp == '\r' || cp == '\n' || cp == 0x2028 || cp == 0x2029) cp = ' ';
        if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F) || isBidiControl(cp)) continue;
        if (cp == ' ') {
            if (!out.empty()) pendingSpace = true;
            continue;
        }
        std::string ch;
        appendUtf8(ch, cp);
        const size_t need = (pendingSpace ? 1 : 0) + ch.size();
        if (out.size() + need > maxBytes) break;  // cut on a character boundary
        if (pendingSpace) out += ' ';
        pendingSpace = false;
        out += ch;
    }
    return out;  // a trailing space is never written (pendingSpace is dropped)
}

std::string base64(const uint8_t* data, size_t n) {
    static const char* const kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((n + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 3 <= n; i += 3) {
        const uint32_t v = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8) | data[i + 2];
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];
        out += kAlphabet[v & 63];
    }
    if (i + 1 == n) {
        const uint32_t v = uint32_t(data[i]) << 16;
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += "==";
    }
    else if (i + 2 == n) {
        const uint32_t v = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8);
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];
        out += '=';
    }
    return out;
}

}  // namespace zeesdr::decoders
