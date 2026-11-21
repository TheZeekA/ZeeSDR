// ZeeSDR: POCSAG decode logic, rewritten for Phase 4a (ruling B1; see pocsag.h). Never logs: decoded content is private.
#include "pocsag.h"
#include <algorithm>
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

namespace {
bool isRaw(const std::vector<bool>& raw, size_t i) { return i < raw.size() && raw[i]; }

// The 7-bit reading: calls fn(ch, fromRaw) per character (LSB first, across codeword boundaries); fn returns false to
// stop. fromRaw: any bit of the character came from a raw (uncorrected) payload.
template <class Fn>
void forEachChar7(const std::vector<uint32_t>& payloads, const std::vector<bool>& raw, Fn fn) {
    uint32_t ch = 0;
    int n = 0;
    bool fromRaw = false;
    for (size_t k = 0; k < payloads.size(); k++)
        for (int i = 19; i >= 0; i--) {
            ch |= ((payloads[k] >> i) & 1u) << n++;
            fromRaw = fromRaw || isRaw(raw, k);
            if (n == 7) {
                if (!fn(ch, fromRaw)) return;
                ch = 0;
                n = 0;
                fromRaw = false;
            }
        }
}
}  // namespace

std::string decodeAlphanumeric(const std::vector<uint32_t>& payloads, const std::vector<bool>& raw) {
    std::string text;
    forEachChar7(payloads, raw, [&](uint32_t ch, bool fromRaw) {
        if (fromRaw) {  // review I-3: an uncorrected codeword's characters are unknown; ETX/EOT in them is ignored
            text += '?';
            return true;
        }
        if (ch == 0x03 || ch == 0x04) return false;  // ETX / EOT end the message
        if (ch != 0) text += static_cast<char>(ch);  // NUL padding
        return true;
    });
    return text;
}

std::string decodeNumeric(const std::vector<uint32_t>& payloads, const std::vector<bool>& raw) {
    std::string text;
    for (size_t k = 0; k < payloads.size(); k++)
        for (int shift = 16; shift >= 0; shift -= 4)
            text += isRaw(raw, k) ? '?' : kNumericCharset[reverse4((payloads[k] >> shift) & 0xF)];
    while (!text.empty() && text.back() == ' ') text.pop_back();  // 0xC padding
    return text;
}

bool payloadIsBcd(const std::vector<uint32_t>& payloads, const std::vector<bool>& raw) {
    // Review I-2: numbers when every 4-bit character (outside raw payloads) is a digit, a space or '-', at least one is
    // a digit, and the 7-bit reading is not clean text (an ETX/EOT reached with only printable characters, TAB, CR,
    // LF or NUL before it)
    bool digit = false;
    for (size_t k = 0; k < payloads.size(); k++) {
        if (isRaw(raw, k)) continue;
        for (int shift = 16; shift >= 0; shift -= 4) {
            const uint32_t d = reverse4((payloads[k] >> shift) & 0xF);
            if (d <= 9) digit = true;
            else if (d != 0xC && d != 0xD) return false;
        }
    }
    if (!digit) return false;
    bool clean = true, ended = false;
    forEachChar7(payloads, raw, [&](uint32_t ch, bool fromRaw) {
        if (fromRaw) return true;
        if (ch == 0x03 || ch == 0x04) {
            ended = true;
            return false;
        }
        if (!(ch == 0 || ch == '\t' || ch == '\r' || ch == '\n' || (ch >= 0x20 && ch < 0x7F))) {
            clean = false;
            return false;
        }
        return true;
    });
    return !(clean && ended);
}

// Messages are collected per batch (Phase 3c review): at the batch's end they go out, unless the lock is not yet
// confirmed or the batch had 2 or more uncorrectable codewords (a fade, or noise after the real page): then they are
// held until the next sync (released) or the loss of the lock (dropped). A real page with 0-1 bad codewords in a
// confirmed lock goes out at the end of its batch.
void Decoder::emit(const Message& m) {
    if (batchMsgs.size() < 64) batchMsgs.push_back(m);
}

void Decoder::deliver(std::vector<Message>& msgs) {
    std::vector<Message> out;
    out.swap(msgs);
    if (onMessage)
        for (const Message& m : out) onMessage(m);
}

void Decoder::finishBatch() {
    lastBatchBad = batchFailures >= 2;
    batchFailures = 0;
    if (!confirmed || lastBatchBad) {
        for (Message& m : batchMsgs)
            if (held.size() < 64) held.push_back(std::move(m));
        batchMsgs.clear();
    }
    else {
        deliver(batchMsgs);
    }
}

void Decoder::nextSync() {
    if (!confirmed) confirmedSyncs++;
    confirmed = true;
    tainted = false;
    lastBatchBad = false;
    deliver(held);  // the next batch's sync confirms what was held
}

void Decoder::lockLost() {
    // batchMsgs: what the lost sync flushed (built in the last batch). An unconfirmed lock that met an uncorrectable
    // codeword was probably noise that looked like a sync; a batch with 2+ bad codewords was a fade or noise
    const bool drop = (!confirmed && tainted) || lastBatchBad;
    if (drop) {
        held.clear();
        batchMsgs.clear();
    }
    else {
        deliver(held);
        deliver(batchMsgs);
    }
    confirmed = false;
    tainted = false;
    lastBatchBad = false;
    batchFailures = 0;
}

void Decoder::endMessage(bool toneOnlyAllowed, bool cut) {
    if (!pending) return;
    pending = false;
    const bool allRaw = !rawMask.empty() && std::all_of(rawMask.begin(), rawMask.end(), [](bool r) { return r; });
    if (payloads.empty() || allRaw) {
        // Nothing reliable was received (Phase 3c review: an all-raw payload is dropped, never shown as text)
        payloads.clear();
        rawMask.clear();
        if (!toneOnlyAllowed || allRaw) return;
        msg.kind = Kind::ToneOnly;
        msg.text.clear();
    }
    else {
        const bool numeric = msg.function == 0 || (msg.function != 3 && payloadIsBcd(payloads, rawMask));
        msg.kind = numeric ? Kind::Numeric : Kind::Alphanumeric;
        msg.text = numeric ? decodeNumeric(payloads, rawMask) : decodeAlphanumeric(payloads, rawMask);
        // A raw last codeword is mostly padding: its trailing unknown characters are not shown (Phase 3c review)
        if (rawMask.back())
            while (!msg.text.empty() && msg.text.back() == '?') msg.text.pop_back();
        if (cut) msg.text += "\xE2\x80\xA6";  // the message may go on: it was cut by a damaged codeword (M-6)
    }
    payloads.clear();
    rawMask.clear();
    emit(msg);
}

void Decoder::codeword(uint32_t raw, int index) {
    uint32_t cw;
    int fixed = 0;
    if (!correctCodeword(raw, cw, &fixed)) {
        codewordsFailed++;
        // Any failure taints an unconfirmed lock (the second review's optional "only inside a message" let noise through:
        // 90 junk messages in 10 000 noise locks). Locks after a preamble are confirmed at once and never tainted.
        if (!confirmed) tainted = true;
        batchFailures++;
        if (++corruptRun >= 2) {
            // Two corrupt codewords in a row end the message; the raw codeword kept for alignment is not shown, since
            // nothing after it confirmed it
            if (rawPushed && !payloads.empty()) {
                payloads.pop_back();
                rawMask.pop_back();
            }
            rawPushed = false;
            endMessage(false);
        }
        else if ((raw >> 31) == 0) {
            // Review M-6: it looks like an address (flag bit 0; the flag was among the bits that could not be
            // corrected only with 3+ errors, as rarely as any other bit). A message codeword is never kept from it:
            // the message ends here, as an address would end it. A tone-only page still counts (it was followed by an
            // idle or an address, most likely); a message is marked as possibly cut (Phase 3c review)
            endMessage(true, true);
        }
        else if (pending && payloads.size() < static_cast<size_t>(kMaxPayloadCodewords)) {
            // One bad codeword inside a message: keep its raw bits, so the characters after it stay aligned (review I2)
            payloads.push_back((raw >> 11) & 0xFFFFF);
            rawMask.push_back(true);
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
    if (pending && payloads.size() < static_cast<size_t>(kMaxPayloadCodewords)) {
        payloads.push_back((cw >> 11) & 0xFFFFF);
        rawMask.push_back(false);
    }
}

void Decoder::process(const uint8_t* bits, int count) {
    for (int i = 0; i < count; i++) {
        const uint32_t b = bits[i] & 1u;
        switch (mode) {
            case Mode::Search: {
                history = (history << 1) | b;
                const uint32_t sync = static_cast<uint32_t>(history);
                const uint32_t before = static_cast<uint32_t>(history >> 32);
                // Review I1: an exact sync, or a nearly exact one right after a preamble. A lock after a preamble is a
                // real transmission start and confirmed at once (second review I-1: single-batch pages are not held);
                // only an exact sync without a preamble (joining mid-transmission, or noise) waits for the next sync
                const bool exact = sync == kSyncCodeword;
                const bool preambleOk = std::popcount(before ^ kPreambleWord) <= kPreambleDistance;
                const bool afterPreamble = preambleOk && std::popcount(sync ^ kSyncCodeword) <= kSearchSyncDistance;
                if (exact || afterPreamble) {
                    mode = Mode::Batch;
                    bitCount = 0;
                    cwBits = 0;
                    cwIndex = 0;
                    confirmed = preambleOk;
                    syncs++;
                    if (preambleOk) confirmedSyncs++;
                    tainted = false;
                    batchFailures = 0;
                    lastBatchBad = false;
                }
                break;
            }
            case Mode::Batch:
                cwBits = (cwBits << 1) | b;
                if (++bitCount == 32) {
                    codeword(cwBits, cwIndex);
                    bitCount = 0;
                    cwBits = 0;
                    if (++cwIndex == kBatchCodewords) {
                        mode = Mode::ExpectSync;
                        finishBatch();
                    }
                }
                break;
            case Mode::ExpectSync:
                cwBits = (cwBits << 1) | b;
                if (++bitCount == 32) {
                    if (std::popcount(cwBits ^ kSyncCodeword) <= kContinueSyncDistance) {
                        mode = Mode::Batch;
                        cwIndex = 0;
                        nextSync();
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
