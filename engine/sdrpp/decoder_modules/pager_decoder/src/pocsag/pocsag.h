#pragma once
// ZeeSDR: the POCSAG decode logic, rewritten (Phase 4a ruling B1). Upstream's pocsag.cpp did framing only: no error
// correction, alphanumeric messages only, and its message type and desync handling were TODOs. This version:
//  - corrects up to 2 bit errors per codeword with the BCH(31,21) syndrome, plus the even-parity bit (the extended
//    code then detects 3 errors), and drops a codeword it cannot correct;
//  - ends a message on two corrupt codewords in a row (after one, the raw bits are kept so the 7-bit character
//    alignment survives), and flushes it when sync is lost;
//  - takes the message kind from the function bits: 0 = numbers, 3 = text, 1 and 2 = text unless the payload looks
//    numeric: every 4-bit character is a valid numeric character (0-9, space, -, U, *, brackets), at least one is a
//    digit, and the same bits read as 7-bit text contain a control character (real text does not). This is a
//    heuristic: networks use the function bits differently, and numeric pagers are usually sent on function 0;
//  - reports tone-only pages: an address followed by the idle codeword or by another address, with no message;
//  - guards against noise (review I1): searching, it locks only on an exact sync codeword, or on one with up to 2
//    differing bits right after a preamble (32 bits of 1010...). Messages from a lock that is not yet confirmed by
//    the next batch's sync are held back; if the lock ends without that confirmation and one of its codewords could
//    not be corrected, they are dropped;
//  - is pure (no DSP, no logging): bits in, messages out through onMessage.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace pocsag {

constexpr uint32_t kSyncCodeword = 0x7CD215D8;
constexpr uint32_t kIdleCodeword = 0x7A89C197;
constexpr uint32_t kPreambleWord = 0xAAAAAAAA;  // the preamble's last 32 bits before the sync codeword
constexpr int kBatchCodewords = 16;
constexpr int kSearchSyncDistance = 2;      // differing sync bits accepted when searching, and only after a preamble
constexpr int kPreambleDistance = 2;        // differing preamble bits accepted in those 32 bits
constexpr int kContinueSyncDistance = 4;    // ... where the next batch's sync is expected
constexpr int kMaxPayloadCodewords = 512;   // about 1 460 characters; longer messages are cut (text cells hold 1 KB)

enum class Kind { Numeric, Alphanumeric, ToneOnly };

struct Message {
    uint32_t address = 0;  // 21 bits: the 18-bit address field and the frame number
    int function = 0;      // 0-3
    Kind kind = Kind::Alphanumeric;
    std::string text;      // raw characters (not cleaned); empty for tone-only
};

// The codeword for 21 data bits (bit 20 of data21 becomes bit 31): BCH(31,21) check bits and even parity appended.
uint32_t encodeCodeword(uint32_t data21);
// The 10-bit BCH syndrome of bits 31..1 (0 for a valid codeword; parity not checked).
uint32_t bchSyndrome(uint32_t codeword);
// Corrects up to 2 bit errors (the parity bit counts). False when the codeword cannot be corrected.
bool correctCodeword(uint32_t in, uint32_t& out, int* bitsCorrected = nullptr);

// Text of message codeword payloads (20 bits each; the first transmitted bit is bit 19)
std::string decodeAlphanumeric(const std::vector<uint32_t>& payloads);  // 7-bit characters, LSB first; ends at ETX/EOT
std::string decodeNumeric(const std::vector<uint32_t>& payloads);       // 4-bit BCD characters, LSB first; padding trimmed
bool payloadIsBcd(const std::vector<uint32_t>& payloads);               // the numeric heuristic above

class Decoder {
public:
    std::function<void(const Message&)> onMessage;

    // Sliced bits (0/1), one per symbol.
    void process(const uint8_t* bits, int count);

    // Counters (decoder thread only)
    int64_t codewordsCorrected = 0, codewordsFailed = 0;

private:
    enum class Mode { Search, Batch, ExpectSync };
    void codeword(uint32_t cw, int index);
    void endMessage(bool toneOnlyAllowed);
    void emit(const Message& m);
    void lockConfirmed();
    void lockLost();

    Mode mode = Mode::Search;
    uint64_t history = 0;   // Search: the last 64 bits (preamble + sync candidate)
    int bitCount = 0;       // bits in the current codeword (Batch, ExpectSync)
    uint32_t cwBits = 0;
    int cwIndex = 0;        // codeword index in the batch
    int corruptRun = 0;
    bool rawPushed = false;  // the last payload is the raw bits of an uncorrected codeword (review I2)

    bool confirmed = false;  // the lock was confirmed by an expected sync
    bool tainted = false;    // an uncorrectable codeword since the (unconfirmed) lock
    std::vector<Message> held;

    bool pending = false;   // an address was received
    Message msg;
    std::vector<uint32_t> payloads;
};

}  // namespace pocsag
