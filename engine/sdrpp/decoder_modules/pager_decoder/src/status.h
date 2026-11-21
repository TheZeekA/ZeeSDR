#pragma once
// ZeeSDR: what the pager decoder tells the user it is doing (pure logic, tested without a radio). Never carries message
// content or addresses: only counts, a protocol name and a speed.
#include <cstdint>
#include <string>

namespace pagerstatus {

// A rough "something is on this channel" detector from the decoder's own signal level (dBFS, sampled a few times a
// second): the floor follows the lowest level seen and creeps up slowly, a level well above it counts as a carrier.
class CarrierTracker {
public:
    static constexpr double kRiseDbPerSample = 0.1;
    static constexpr double kAboveFloorDb = 6.0;
    bool update(double dbfs) {
        if (!init_ || dbfs < floor_) {
            floor_ = dbfs;
            init_ = true;
        }
        else {
            floor_ += kRiseDbPerSample;
            if (floor_ > dbfs) floor_ = dbfs;
        }
        return dbfs > floor_ + kAboveFloorDb;
    }
    void reset() { init_ = false; }

private:
    bool init_ = false;
    double floor_ = 0;
};

struct Snapshot {
    int64_t messages = 0;
    int64_t locks = 0;            // POCSAG syncs found (any speed, either tone order)
    int64_t confirmedLocks = 0;   // ... confirmed by a second batch or a preamble
    int64_t codewordsCorrected = 0, codewordsFailed = 0;
    int lockBaud = 0;             // the speed that locked last (0 = none yet)
    bool lockSwapped = false;     // ... and whether the tones were the other way round
    int64_t msSinceMessage = -1;  // -1 = never
    int64_t msSinceLock = -1;
    int64_t msSinceCarrier = -1;
    bool toneOnlyHidden = true;
};

constexpr int64_t kReceivingMs = 10000, kLockMs = 30000, kCarrierMs = 15000;

inline std::string describe(const Snapshot& s) {
    const std::string speed = s.lockBaud ? "POCSAG at " + std::to_string(s.lockBaud) + " baud" : "POCSAG";
    const std::string order = s.lockSwapped ? " The tones were the other way round; the decoder handled that." : "";
    if (s.messages > 0 && s.msSinceMessage >= 0 && s.msSinceMessage < kReceivingMs) {
        std::string t = "Receiving pager messages (" + speed + "). " + std::to_string(s.messages) + " so far.";
        if (s.codewordsFailed > 0) t += " " + std::to_string(s.codewordsFailed) + " damaged pieces were lost.";
        return t + order;
    }
    if (s.locks > 0 && s.msSinceLock >= 0 && s.msSinceLock < kLockMs) {
        std::string t = "Heard " + speed + " but no message has come through yet.";
        if (s.toneOnlyHidden) t += " Tone-only pages are hidden (see Show pages that carry no message).";
        if (s.codewordsFailed > s.codewordsCorrected + 2) t += " The signal is probably too weak or too noisy.";
        return t + order;
    }
    if (s.msSinceCarrier >= 0 && s.msSinceCarrier < kCarrierMs)
        return "A signal is there, but it isn't pager data this decoder understands. It may be FLEX (not supported yet), "
               "encrypted, or off the channel's exact frequency.";
    if (s.messages > 0) return "Listening for pager messages. " + std::to_string(s.messages) + " so far.";
    return "Looking for pager signals (POCSAG at 512, 1200 and 2400 baud). Tune the decoder onto a channel with short "
           "chirping bursts.";
}

}  // namespace pagerstatus
