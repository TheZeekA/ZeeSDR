#pragma once
// ZeeSDR: the POCSAG decode logic, rewritten (Phase 4a ruling B1). Upstream's pocsag.cpp did framing only: no error
// correction, alphanumeric messages only, and its message type and desync handling were TODOs. This version:
//  - corrects up to 2 bit errors per codeword with the BCH(31,21) syndrome, plus the even-parity bit (the extended
//    code then detects 3 errors), and drops a codeword it cannot correct;
//  - ends a message on two corrupt codewords in a row, or on one that looks like an address (flag bit 0); after a
//    single corrupt message codeword its raw bits are kept so the 7-bit character alignment survives, and its
//    characters are shown as '?'; flushes a message when sync is lost;
//  - takes the message kind from the function bits: 0 = numbers, 3 = text, 1 and 2 = text unless the payload looks
//    numeric: every 4-bit character is a digit, a space or '-', at least one is a digit, and the same bits read as
//    7-bit text are not clean text (an ETX/EOT reached with only printable characters, TAB, CR, LF or NUL before
//    it). This is a heuristic: networks use the function bits differently, and numeric pagers usually use function 0;
//  - reports tone-only pages: an address followed by the idle codeword or by another address, with no message;
//  - guards against noise (review I1): searching, it locks only on an exact sync codeword, or on one with up to 2
//    differing bits right after a preamble (32 bits of 1010...). A lock after a preamble is confirmed at once. An
//    exact sync without a preamble (joining mid-transmission, or noise) is confirmed only by the next batch's sync:
//    its messages are held until then, and dropped if the lock ends first after an uncorrectable codeword. Messages
//    are delivered at the end of their batch; a batch with 2+ uncorrectable codewords (a fade) is held until the
//    next sync and dropped if the lock ends first (Phase 3c review). Known limit: a short text without ETX/EOT on
//    function 1 or 2 whose 7-bit reading happens to be only digits, spaces and '-' in 4-bit form shows as Numbers;
//  - is pure (no DSP, no logging): bits in, messages out through onMessage.
#include <atomic>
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
// raw: per payload, true when it is the raw bits of an uncorrected codeword; its characters come out as '?', it never
// ends a text (ETX/EOT) and never decides the numeric test (second review I-3)
std::string decodeAlphanumeric(const std::vector<uint32_t>& payloads, const std::vector<bool>& raw = {});  // 7-bit, LSB first; ends at ETX/EOT
std::string decodeNumeric(const std::vector<uint32_t>& payloads, const std::vector<bool>& raw = {});  // 4-bit BCD, LSB first; padding trimmed
bool payloadIsBcd(const std::vector<uint32_t>& payloads, const std::vector<bool>& raw = {});  // the numeric heuristic above

class Decoder {
public:
    std::function<void(const Message&)> onMessage;

    // Sliced bits (0/1), one per symbol.
    void process(const uint8_t* bits, int count);

    // Counters (written by the decoder thread, read by anyone)
    std::atomic<int64_t> codewordsCorrected{ 0 }, codewordsFailed{ 0 };
    std::atomic<int64_t> syncs{ 0 }, confirmedSyncs{ 0 };  // locks found / confirmed by a preamble or a next batch

private:
    enum class Mode { Search, Batch, ExpectSync };
    void codeword(uint32_t cw, int index);
    void endMessage(bool toneOnlyAllowed, bool cut = false);
    void emit(const Message& m);
    void deliver(std::vector<Message>& msgs);
    void finishBatch();  // after the 16th codeword of a batch
    void nextSync();     // the expected sync of the next batch came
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
    std::vector<Message> held;       // until the next sync: from an unconfirmed lock or a batch with 2+ bad codewords
    std::vector<Message> batchMsgs;  // ended in the current batch
    int batchFailures = 0;           // uncorrectable codewords in the current batch
    bool lastBatchBad = false;       // the batch just finished had 2+ uncorrectable codewords

    bool pending = false;   // an address was received
    Message msg;
    std::vector<uint32_t> payloads;
    std::vector<bool> rawMask;  // per payload: kept raw (uncorrected) for alignment
};

}  // namespace pocsag
