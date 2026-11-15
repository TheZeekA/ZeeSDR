#pragma once

#pragma once
#include <stdint.h>
#include <string.h>
#include <filesystem>
#include <fstream>
#include <algorithm>

#define WAV_SIGNATURE       "RIFF"
#define WAV_TYPE            "WAVE"
#define WAV_FORMAT_MARK     "fmt "
#define WAV_DATA_MARK       "data"
#define WAV_SAMPLE_TYPE_PCM 1

class WavReader {
public:
    // ZeeSDR: std::filesystem::path instead of std::string (a narrow path is opened in the ANSI code page)
    WavReader(const std::filesystem::path& path) {
        file = std::ifstream(path, std::ios::binary);
        file.read((char*)&hdr, sizeof(WavHeader_t));
        valid = false;
        // ZeeSDR: a missing or truncated header is invalid (hdr is zero-initialised, never read uninitialised)
        if (!file || file.gcount() != (std::streamsize)sizeof(WavHeader_t)) { return; }
        if (memcmp(hdr.signature, "RIFF", 4) != 0) { return; }
        if (memcmp(hdr.fileType, "WAVE", 4) != 0) { return; }
        valid = true;
    }

    uint16_t getBitDepth() {
        return hdr.bitDepth;
    }

    // ZeeSDR: WAV format tag (1 = integer PCM, 3 = IEEE float)
    uint16_t getSampleType() {
        return hdr.sampleType;
    }

    uint16_t getChannelCount() {
        return hdr.channelCount;
    }

    uint32_t getSampleRate() {
        return hdr.sampleRate;
    }

    bool isValid() {
        return valid;
    }

    void readSamples(void* data, size_t size) {
        char* _data = (char*)data;
        file.read(_data, size);
        int read = file.gcount();
        if (read < size) {
            file.clear();
            file.seekg(sizeof(WavHeader_t));
            file.read(&_data[read], size - read);
            // ZeeSDR: a file shorter than one block (or with no samples) leaves the rest unread: zero it rather than
            // play whatever the buffer held before
            const size_t got = (size_t)read + (size_t)std::max<std::streamsize>(file.gcount(), 0);
            if (got < size) {
                memset(&_data[got], 0, size - got);
                file.clear();
            }
        }
        bytesRead += size;
    }

    void rewind() {
        file.seekg(sizeof(WavHeader_t));
    }

    void close() {
        file.close();
    }

private:
    struct WavHeader_t {
        char signature[4];           // "RIFF"
        uint32_t fileSize;           // data bytes + sizeof(WavHeader_t) - 8
        char fileType[4];            // "WAVE"
        char formatMarker[4];        // "fmt "
        uint32_t formatHeaderLength; // Always 16
        uint16_t sampleType;         // PCM (1)
        uint16_t channelCount;
        uint32_t sampleRate;
        uint32_t bytesPerSecond;
        uint16_t bytesPerSample;
        uint16_t bitDepth;
        char dataMarker[4]; // "data"
        uint32_t dataSize;
    };

    bool valid = false;
    std::ifstream file;
    size_t bytesRead = 0;
    WavHeader_t hdr{}; // ZeeSDR: zero-initialised
};