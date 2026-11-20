// ZeeSDR: POCSAG decode logic, rewritten for Phase 4a (ruling B1; see pocsag.h). Never logs: decoded content is private.
#include "pocsag.h"
#include <array>
#include <bit>

namespace pocsag {

namespace {

constexpr uint32_t kGenerator = 0x769;  // x^10 + x^9 + x^8 + x^6 + x^5 + x^3 + 1

// Remainder of a 31-bit word modulo the generator.
uint32_t remainder31(uint32_t v) {
    for (int bit = 30; bit >= 10; bit--)
        if (v & (1u << bit)) v ^= kGenerator << (bit - 10);
    return v & 0x3FF;
}

// syndrome -> error mask over the 31-bit word (bits 30..0 = codeword bits 31..1), for 1 and 2 bit errors
const std::array<uint32_t, 1024>& errorTable() {
    static const std::array<uint32_t, 1024> table = [] {
        std::array<uint32_t, 1024> t{};
        for (int i = 0; i < 31; i++) t[remainder31(1u << i)] = 1u << i;
        for (int i = 0; i < 31; i++)
            for (int j = i + 1; j < 31; j++) {
                const uint32_t s = remainder31((1u << i) | (1u << j));
                if (!t[s]) t[s] = (1u << i) | (1u << j);
            }
        return t;
    }();
    return table;
}

const char kNumericCharset[16] = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', '*', 'U', ' ', '-', ']', '['};

uint32_t reverse4(uint32_t v) { return ((v & 1) << 3) | ((v & 2) << 1) | ((v & 4) >> 1) | ((v & 8) >> 3); }

}  // namespace

uint32_t encodeCodeword(uint32_t data21) {
    const uint32_t v = (data21 & 0x1FFFFF) << 10;
    const uint32_t cw31 = v | remainder31(v);
    return (cw31 << 1) | (std::popcount(cw31) & 1u);
}

uint32_t bchSyndrome(uint32_t codeword) { return remainder31(codeword >> 1); }

bool correctCodeword(uint32_t in, uint32_t& out, int* bitsCorrected) {
    uint32_t word = in >> 1;
    int fixed = 0;
    if (const uint32_t s = remainder31(word)) {
        const uint32_t mask = errorTable()[s];
        if (!mask) return false;
        word ^= mask;
        fixed = std::popcount(mask);
    }
    const bool parityOk = ((std::popcount(word) + (in & 1u)) & 1u) == 0;
    if (!parityOk) {
        if (fixed >= 2) return false;  // three or more errors
        fixed++;                       // the parity bit itself
    }
    out = (word << 1) | (std::popcount(word) & 1u);
    if (bitsCorrected) *bitsCorrected = fixed;
    return true;
}

std::string decodeAlphanumeric(const std::vector<uint32_t>& payloads) {
    std::string text;
    uint32_t ch = 0;
    int n = 0;
    for (uint32_t p : payloads) {
        for (int i = 19; i >= 0; i--) {
            ch |= ((p >> i) & 1u) << n++;
            if (n == 7) {
                if (ch == 0x03 || ch == 0x04) return text;  // ETX / EOT end the message
                if (ch != 0) text += static_cast<char>(ch);  // NUL padding
                ch = 0;
                n = 0;
            }
        }
    }
    return text;
}

std::string decodeNumeric(const std::vector<uint32_t>& payloads) {
    std::string text;
    for (uint32_t p : payloads)
        for (int shift = 16; shift >= 0; shift -= 4) text += kNumericCharset[reverse4((p >> shift) & 0xF)];
    while (!text.empty() && text.back() == ' ') text.pop_back();  // 0xC padding
    return text;
}

bool payloadIsBcd(const std::vector<uint32_t>& payloads) {
    // Every 4-bit character is a numeric character (all 16 values are: 0-9, *, U, space, -, brackets), so the test is
    // that at least one is a digit and that the same bits read as 7-bit text hold a control character (review M-a)
    bool digit = false;
    for (uint32_t p : payloads)
        for (int shift = 16; shift >= 0; shift -= 4)
            if (reverse4((p >> shift) & 0xF) <= 9) digit = true;
    if (!digit) return false;
    uint32_t ch = 0;
    int n = 0;
    for (uint32_t p : payloads)
        for (int i = 19; i >= 0; i--) {
            ch |= ((p >> i) & 1u) << n++;
            if (n == 7) {
                if (ch == 0x03 || ch == 0x04) return false;  // the text ended cleanly: it is text
                if (ch != 0 && (ch < 0x20 || ch == 0x7F)) return true;
                ch = 0;
                n = 0;
            }
        }
    return false;
}

void Decoder::emit(const Message& m) {
    if (confirmed) {
        if (onMessage) onMessage(m);
    }
    else if (held.size() < 64) {
        held.push_back(m);  // until the next batch's sync confirms the lock (review I1)
    }
}

void Decoder::lockConfirmed() {
    confirmed = true;
    tainted = false;
    std::vector<Message> out;
    out.swap(held);
    if (onMessage)
        for (const Message& m : out) onMessage(m);
}

void Decoder::lockLost() {
    std::vector<Message> out;
    out.swap(held);
    // An unconfirmed lock that met an uncorrectable codeword was probably noise that looked like a sync
    if (!tainted && onMessage)
        for (const Message& m : out) onMessage(m);
    confirmed = false;
    tainted = false;
}

void Decoder::endMessage(bool toneOnlyAllowed) {
    if (!pending) return;
    pending = false;
    if (payloads.empty()) {
        if (!toneOnlyAllowed) return;
        msg.kind = Kind::ToneOnly;
        msg.text.clear();
    }
    else {
        const bool numeric = msg.function == 0 || (msg.function != 3 && payloadIsBcd(payloads));
        msg.kind = numeric ? Kind::Numeric : Kind::Alphanumeric;
        msg.text = numeric ? decodeNumeric(payloads) : decodeAlphanumeric(payloads);
    }
    payloads.clear();
    emit(msg);
}

void Decoder::codeword(uint32_t raw, int index) {
    uint32_t cw;
    int fixed = 0;
    if (!correctCodeword(raw, cw, &fixed)) {
        codewordsFailed++;
        if (!confirmed) tainted = true;
        if (++corruptRun >= 2) {
            // Two corrupt codewords in a row end the message; the raw codeword kept for alignment is not shown, since
            // nothing after it confirmed it
            if (rawPushed && !payloads.empty()) payloads.pop_back();
            rawPushed = false;
            endMessage(false);
        }
        else if (pending && payloads.size() < static_cast<size_t>(kMaxPayloadCodewords) && (raw >> 31) == 1) {
            // One bad codeword inside a message: keep its raw bits, so the characters after it stay aligned (review I2)
            payloads.push_back((raw >> 11) & 0xFFFFF);
            rawPushed = true;
        }
        return;
    }
    rawPushed = false;
    corruptRun = 0;
    if (fixed) codewordsCorrected++;
    if (cw == kIdleCodeword) {
        endMessage(true);
        return;
    }
    if ((cw >> 31) == 0) {  // address codeword
        endMessage(true);
        pending = true;
        msg = Message{};
        msg.address = (((cw >> 13) & 0x3FFFF) << 3) | static_cast<uint32_t>(index >> 1);
        msg.function = static_cast<int>((cw >> 11) & 3);
        return;
    }
    // message codeword
    if (pending && payloads.size() < static_cast<size_t>(kMaxPayloadCodewords)) payloads.push_back((cw >> 11) & 0xFFFFF);
}

void Decoder::process(const uint8_t* bits, int count) {
    for (int i = 0; i < count; i++) {
        const uint32_t b = bits[i] & 1u;
        switch (mode) {
            case Mode::Search: {
                history = (history << 1) | b;
                const uint32_t sync = static_cast<uint32_t>(history);
                const uint32_t before = static_cast<uint32_t>(history >> 32);
                // Review I1: an exact sync, or a nearly exact one right after a preamble
                const bool exact = sync == kSyncCodeword;
                const bool afterPreamble = std::popcount(sync ^ kSyncCodeword) <= kSearchSyncDistance &&
                                           std::popcount(before ^ kPreambleWord) <= kPreambleDistance;
                if (exact || afterPreamble) {
                    mode = Mode::Batch;
                    bitCount = 0;
                    cwBits = 0;
                    cwIndex = 0;
                    confirmed = false;
                    tainted = false;
                }
                break;
            }
            case Mode::Batch:
                cwBits = (cwBits << 1) | b;
                if (++bitCount == 32) {
                    codeword(cwBits, cwIndex);
                    bitCount = 0;
                    cwBits = 0;
                    if (++cwIndex == kBatchCodewords) mode = Mode::ExpectSync;
                }
                break;
            case Mode::ExpectSync:
                cwBits = (cwBits << 1) | b;
                if (++bitCount == 32) {
                    if (std::popcount(cwBits ^ kSyncCodeword) <= kContinueSyncDistance) {
                        mode = Mode::Batch;
                        cwIndex = 0;
                        if (!confirmed) lockConfirmed();
                    }
                    else {
                        endMessage(false);  // sync lost: flush what was received
                        lockLost();
                        corruptRun = 0;
                        mode = Mode::Search;
                        history = cwBits;
                    }
                    bitCount = 0;
                    cwBits = 0;
                }
                break;
        }
    }
}

}  // namespace pocsag
