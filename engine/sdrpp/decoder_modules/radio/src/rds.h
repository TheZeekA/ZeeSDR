#pragma once
#include <stdint.h>
#include <string>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <string.h>

#define RDS_BLOCK_A_TIMEOUT_MS  5000.0
#define RDS_BLOCK_B_TIMEOUT_MS  5000.0
#define RDS_GROUP_0_TIMEOUT_MS  5000.0
#define RDS_GROUP_2_TIMEOUT_MS  5000.0
#define RDS_GROUP_10_TIMEOUT_MS 5000.0

namespace rds {
    // ZeeSDR: tells a retune from the receiver's absolute frequency (centre + offset), sampled once per telemetry tick
    // by one thread (no lock), so the DSP side can ask without the engine's API lock. A new frequency counts only once
    // two consecutive samples agree on it (within 1 Hz): a centre move and the offset that compensates it are not
    // stored together, and the momentary sum in between must not clear the station (review M5). The first frequency
    // and changes under 1 Hz are not retunes; an unknown (non-finite) frequency is ignored.
    struct RetuneWatch {
        bool changed(double hz) {
            if (!std::isfinite(hz)) { return false; }
            if (!std::isfinite(settled)) {
                settled = hz;
                return false;
            }
            if (std::fabs(hz - settled) < 1.0) {
                candidate = NAN;  // back where it was: a transient
                return false;
            }
            if (std::isfinite(candidate) && std::fabs(hz - candidate) < 1.0) {
                settled = hz;
                candidate = NAN;
                return true;
            }
            candidate = hz;
            return false;
        }
        double settled = NAN, candidate = NAN;
    };

    enum BlockType {
        BLOCK_TYPE_A,
        BLOCK_TYPE_B,
        BLOCK_TYPE_C,
        BLOCK_TYPE_CP,
        BLOCK_TYPE_D,
        _BLOCK_TYPE_COUNT
    };

    enum GroupVersion {
        GROUP_VER_A,
        GROUP_VER_B
    };

    enum AreaCoverage {
        AREA_COVERAGE_INVALID           = -1,
        AREA_COVERAGE_LOCAL             = 0,
        AREA_COVERAGE_INTERNATIONAL     = 1,
        AREA_COVERAGE_NATIONAL          = 2,
        AREA_COVERAGE_SUPRA_NATIONAL    = 3,
        AREA_COVERAGE_REGIONAL1         = 4,
        AREA_COVERAGE_REGIONAL2         = 5,
        AREA_COVERAGE_REGIONAL3         = 6,
        AREA_COVERAGE_REGIONAL4         = 7,
        AREA_COVERAGE_REGIONAL5         = 8,
        AREA_COVERAGE_REGIONAL6         = 9,
        AREA_COVERAGE_REGIONAL7         = 10,
        AREA_COVERAGE_REGIONAL8         = 11,
        AREA_COVERAGE_REGIONAL9         = 12,
        AREA_COVERAGE_REGIONAL10        = 13,
        AREA_COVERAGE_REGIONAL11        = 14,
        AREA_COVERAGE_REGIONAL12        = 15  
    };

    inline const char* AREA_COVERAGE_TO_STR[] = {
        "Local",
        "International",
        "National",
        "Supra-National",
        "Regional 1",
        "Regional 2",
        "Regional 3",
        "Regional 4",
        "Regional 5",
        "Regional 6",
        "Regional 7",
        "Regional 8",
        "Regional 9",
        "Regional 10",
        "Regional 11",
        "Regional 12",
    };

    enum ProgramType {
        // US Types
        PROGRAM_TYPE_US_NONE = 0,
        PROGRAM_TYPE_US_NEWS = 1,
        PROGRAM_TYPE_US_INFOMATION = 2,
        PROGRAM_TYPE_US_SPORTS = 3,
        PROGRAM_TYPE_US_TALK = 4,
        PROGRAM_TYPE_US_ROCK = 5,
        PROGRAM_TYPE_US_CLASSIC_ROCK = 6,
        PROGRAM_TYPE_US_ADULT_HITS = 7,
        PROGRAM_TYPE_US_SOFT_ROCK = 8,
        PROGRAM_TYPE_US_TOP_40 = 9,
        PROGRAM_TYPE_US_COUNTRY = 10,
        PROGRAM_TYPE_US_OLDIES = 11,
        PROGRAM_TYPE_US_SOFT = 12,
        PROGRAM_TYPE_US_NOSTALGIA = 13,
        PROGRAM_TYPE_US_JAZZ = 14,
        PROGRAM_TYPE_US_CLASSICAL = 15,
        PROGRAM_TYPE_US_RHYTHM_AND_BLUES = 16,
        PROGRAM_TYPE_US_SOFT_RHYTHM_AND_BLUES = 17,
        PROGRAM_TYPE_US_FOREIGN_LANGUAGE = 18,
        PROGRAM_TYPE_US_RELIGIOUS_MUSIC = 19,
        PROGRAM_TYPE_US_RELIGIOUS_TALK = 20,
        PROGRAM_TYPE_US_PERSONALITY = 21,
        PROGRAM_TYPE_US_PUBLIC = 22,
        PROGRAM_TYPE_US_COLLEGE = 23,
        PROGRAM_TYPE_US_UNASSIGNED0 = 24,
        PROGRAM_TYPE_US_UNASSIGNED1 = 25,
        PROGRAM_TYPE_US_UNASSIGNED2 = 26,
        PROGRAM_TYPE_US_UNASSIGNED3 = 27,
        PROGRAM_TYPE_US_UNASSIGNED4 = 28,
        PROGRAM_TYPE_US_WEATHER = 29,
        PROGRAM_TYPE_US_EMERGENCY_TEST = 30,
        PROGRAM_TYPE_US_EMERGENCY = 31,

        // EU Types
        PROGRAM_TYPE_EU_NONE = 0,
        PROGRAM_TYPE_EU_NEWS = 1,
        PROGRAM_TYPE_EU_CURRENT_AFFAIRS = 2,
        PROGRAM_TYPE_EU_INFORMATION = 3,
        PROGRAM_TYPE_EU_SPORTS = 4,
        PROGRAM_TYPE_EU_EDUCATION = 5,
        PROGRAM_TYPE_EU_DRAMA = 6,
        PROGRAM_TYPE_EU_CULTURE = 7,
        PROGRAM_TYPE_EU_SCIENCE = 8,
        PROGRAM_TYPE_EU_VARIED = 9,
        PROGRAM_TYPE_EU_POP_MUSIC = 10,
        PROGRAM_TYPE_EU_ROCK_MUSIC = 11,
        PROGRAM_TYPE_EU_EASY_LISTENING_MUSIC = 12,
        PROGRAM_TYPE_EU_LIGHT_CLASSICAL = 13,
        PROGRAM_TYPE_EU_SERIOUS_CLASSICAL = 14,
        PROGRAM_TYPE_EU_OTHER_MUSIC = 15,
        PROGRAM_TYPE_EU_WEATHER = 16,
        PROGRAM_TYPE_EU_FINANCE = 17,
        PROGRAM_TYPE_EU_CHILDRENS_PROGRAM = 18,
        PROGRAM_TYPE_EU_SOCIAL_AFFAIRS = 19,
        PROGRAM_TYPE_EU_RELIGION = 20,
        PROGRAM_TYPE_EU_PHONE_IN = 21,
        PROGRAM_TYPE_EU_TRAVEL = 22,
        PROGRAM_TYPE_EU_LEISURE = 23,
        PROGRAM_TYPE_EU_JAZZ_MUSIC = 24,
        PROGRAM_TYPE_EU_COUNTRY_MUSIC = 25,
        PROGRAM_TYPE_EU_NATIONAL_MUSIC = 26,
        PROGRAM_TYPE_EU_OLDIES_MUSIC = 27,
        PROGRAM_TYPE_EU_FOLK_MUSIC = 28,
        PROGRAM_TYPE_EU_DOCUMENTARY = 29,
        PROGRAM_TYPE_EU_ALARM_TEST = 30,
        PROGRAM_TYPE_EU_ALARM = 31
    };

    inline const char* PROGRAM_TYPE_EU_TO_STR[] = {
        "None",
        "News",
        "Current Affairs",
        "Information",
        "Sports",
        "Education",
        "Drama",
        "Culture",
        "Science",
        "Varied",
        "Pop Music",
        "Rock Music",
        "Easy Listening Music",
        "Light Classical",
        "Serious Classical",
        "Other Music",
        "Weather",
        "Finance",
        "Children Program",
        "Social Affairs",
        "Religion",
        "Phone-in",
        "Travel",
        "Leisure",
        "Jazz Music",
        "Country Music",
        "National Music",
        "Oldies Music",
        "Folk Music",
        "Documentary",
        "Alarm Test",
        "Alarm",
    };

    inline const char* PROGRAM_TYPE_US_TO_STR[] = {
        "None",
        "News",
        "Information",
        "Sports",
        "Talk",
        "Rock",
        "Classic Rock",
        "Adult Hits",
        "Soft Rock",
        "Top 40",
        "Country",
        "Oldies",
        "Soft",
        "Nostalgia",
        "Jazz",
        "Classical",
        "Rythm and Blues",
        "Soft Rythm and Blues",
        "Foreign Language",
        "Religious Music",
        "Religious Talk",
        "Personality",
        "Public",
        "College",
        "Unassigned",
        "Unassigned",
        "Unassigned",
        "Unassigned",
        "Unassigned",
        "Weather",
        "Emergency Test",
        "Emergency",
    };

    enum DecoderIdentification {
        DECODER_IDENT_STEREO = (1 << 0),
        DECODER_IDENT_ARTIFICIAL_HEAD = (1 << 1),
        DECODER_IDENT_COMPRESSED = (1 << 2),
        DECODER_IDENT_VARIABLE_PTY = (1 << 0)
    };

    class Decoder {
    public:
        void process(uint8_t* symbols, int count);

        // ZeeSDR: forget the station (call on a retune). Any thread, lock-free: every readout is invalid from this
        // call on, and the next process() (DSP thread) clears the decoded state and the block sync before decoding,
        // so the new station's first segments are never mixed with the old station's name or text. For
        // kResetSettleMs after the request process() discards its input (samples of the old station still in flight
        // through the DSP chain, review I2) and the readouts stay invalid.
        static constexpr int64_t kResetSettleMs = 150;
        void requestReset() {
            lastResetNs.store(steadyNs());
            resetRequests.fetch_add(1);
        }

        // ZeeSDR, tests only: makes `ps` the valid station name and `pi` the valid PI code, as if just decoded (the
        // radio's Debug-build test hook; it takes the readout locks, so it may run beside process()).
        void injectForTest(uint16_t pi, const std::string& ps);

        bool piCodeValid() { std::lock_guard<std::mutex> lck(blockAMtx); return blockAValid(); }
        uint16_t getPICode() { std::lock_guard<std::mutex> lck(blockAMtx); return piCode; }
        uint8_t getCountryCode() { std::lock_guard<std::mutex> lck(blockAMtx); return countryCode; }
        uint8_t getProgramCoverage() { std::lock_guard<std::mutex> lck(blockAMtx); return programCoverage; }
        uint8_t getProgramRefNumber() { std::lock_guard<std::mutex> lck(blockAMtx); return programRefNumber; }
        std::string getCallsign() { std::lock_guard<std::mutex> lck(blockAMtx); return callsign; }
        
        bool programTypeValid() { std::lock_guard<std::mutex> lck(blockBMtx); return blockBValid(); }
        ProgramType getProgramType() { std::lock_guard<std::mutex> lck(blockBMtx); return programType; }

        bool musicValid() { std::lock_guard<std::mutex> lck(group0Mtx); return group0Valid(); }
        bool getMusic() { std::lock_guard<std::mutex> lck(group0Mtx); return music; }
        bool PSNameValid() { std::lock_guard<std::mutex> lck(group0Mtx); return group0Valid() && psNameAcceptable(programServiceNameFullUpdate); }
        // Both modes return only a complete, twice-confirmed name (never partial segments); blank until then.
        std::string getPSName(bool incremental) { std::lock_guard<std::mutex> lck(group0Mtx); return (incremental ? programServiceName : programServiceNameFullUpdate); }

        bool radioTextValid() { std::lock_guard<std::mutex> lck(group2Mtx); return group2Valid(); }
        std::string getRadioText(bool incremental) { std::lock_guard<std::mutex> lck(group2Mtx); return (incremental ? radioText : radioTextFullUpdate); }

        bool programTypeNameValid() { std::lock_guard<std::mutex> lck(group10Mtx); return group10Valid(); }
        std::string getProgramTypeName() { std::lock_guard<std::mutex> lck(group10Mtx); return programTypeName; }

    private:
        static uint16_t calcSyndrome(uint32_t block);
        // ZeeSDR: a complete 8-character name is shown only if every character is printable (0x20..0x7E), with at least two
        // non-space characters, two of them different (rejects blank, one-letter and "aaaaaaaa" names).
        static bool psNameAcceptable(const std::string& ps);
        static uint32_t correctErrors(uint32_t block, BlockType type, bool& recovered, bool& clean);
        void decodeBlockA();
        void decodeBlockB();
        void decodeGroup0();
        void decodeGroup2();
        void decodeGroup10();
        void decodeGroup();

        static std::string base26ToCall(uint16_t pi);
        static std::string decodeCallsign(uint16_t pi);

        bool blockAValid();
        bool blockBValid();
        bool group0Valid();
        bool group2Valid();
        bool group10Valid();

        // ZeeSDR: requestReset() bookkeeping. A reset is pending while the counters differ or the settle window of the
        // last request runs; process() clears the state first and only then marks the requests it saw as done, so no
        // readout is valid in between.
        static int64_t steadyNs() {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }
        bool settling() const { return steadyNs() - lastResetNs.load() < kResetSettleMs * 1000000; }
        bool resetPending() const { return resetRequests.load() != resetsDone.load() || settling(); }
        void resetState();
        std::atomic<uint32_t> resetRequests{ 0 }, resetsDone{ 0 };
        std::atomic<int64_t> lastResetNs{ INT64_MIN / 2 };

        // State machine
        uint32_t shiftReg = 0;
        int sync = 0;
        int skip = 0;
        BlockType lastType = BLOCK_TYPE_A;
        int contGroup = 0;
        uint32_t blocks[_BLOCK_TYPE_COUNT];
        bool blockAvail[_BLOCK_TYPE_COUNT];
        // ZeeSDR: true only when the block's checkword matched exactly (no burst correction needed). The station name
        // and the PI code trust only such blocks: burst correction lets about 1 noise block in 32 through.
        bool blockClean[_BLOCK_TYPE_COUNT] = {};

        // Block A (All groups)
        std::mutex blockAMtx;
        std::chrono::time_point<std::chrono::high_resolution_clock> blockALastUpdate{};  // 1970-01-01
        uint16_t piCode = 0;
        uint8_t countryCode;
        AreaCoverage programCoverage;
        uint8_t programRefNumber;
        std::string callsign;

        // Block B (All groups)
        std::mutex blockBMtx;
        std::chrono::time_point<std::chrono::high_resolution_clock> blockBLastUpdate{};  // 1970-01-01
        uint8_t groupType;
        GroupVersion groupVer;
        bool trafficProgram;
        ProgramType programType;

        // Group type 0
        std::mutex group0Mtx;
        std::chrono::time_point<std::chrono::high_resolution_clock> group0LastUpdate{};  // 1970-01-01
        bool trafficAnnouncement;
        bool music;
        uint8_t decoderIdent;
        uint16_t alternateFrequency;
        std::string programServiceName = "        ";
        std::string programServiceNameFullUpdate = "        ";
        // ZeeSDR: the name is published only when all four 2-character segments arrived clean and printable, each the
        // same twice in a row (psSegCount >= 2), and the whole name passes psNameAcceptable().
        char psSeg[4][2] = {};
        uint8_t psSegCount[4] = {};
        void psClearSegments() { memset(psSeg, 0, sizeof(psSeg)); memset(psSegCount, 0, sizeof(psSegCount)); }

        // Group type 2
        std::mutex group2Mtx;
        std::chrono::time_point<std::chrono::high_resolution_clock> group2LastUpdate{};  // 1970-01-01
        bool rtAB = false;
        std::string radioText = "                                                                ";
        std::string radioTextFullUpdate = "                                                                ";

        // Group type 10
        std::mutex group10Mtx;
        std::chrono::time_point<std::chrono::high_resolution_clock> group10LastUpdate{};  // 1970-01-01
        bool ptnAB = false;
        std::string programTypeName = "        ";

    };
}