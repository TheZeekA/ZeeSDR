// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR: the recorder's WAV writer (replaces upstream utils/wav.h for the recorder). Files are opened from a UTF-8
// path through std::filesystem / CreateFileW with CREATE_NEW, so an existing file is never overwritten (ruling I2),
// and the RIFF and data sizes can be rewritten while recording (patchHeader, ruling I1) so a recording cut short by a
// crash or a pulled drive is still readable up to the last patch. Not thread-safe: the recorder holds its writer
// mutex around every call.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <vector>
#include <volk/volk.h>
#include "recorder_logic.h"

namespace zeesdr::rec {

class WavFile {
public:
    enum class OpenResult { Ok, Exists, Failed };

    WavFile() = default;
    WavFile(const WavFile&) = delete;
    WavFile& operator=(const WavFile&) = delete;
    ~WavFile() { close(); }

    // Creates `path` (never replaces it) and writes a header with zero sizes. The path goes through longPath, so a deep
    // folder plus a long name may pass MAX_PATH.
    OpenResult open(const std::filesystem::path& path, uint32_t rate, int channels, SampleType type) {
        close();
        lastError_ = 0;
        h_ = CreateFileW(longPath(path).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h_ == INVALID_HANDLE_VALUE) {
            const DWORD e = GetLastError();
            lastError_ = e;
            return (e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS) ? OpenResult::Exists : OpenResult::Failed;
        }
        rate_ = rate;
        channels_ = channels;
        type_ = type;
        dataBytes_ = 0;
        uint8_t hdr[44];
        makeHeader(hdr, 0);
        if (!writeAll(hdr, sizeof hdr)) {
            close();
            return OpenResult::Failed;
        }
        return OpenResult::Ok;
    }

    bool isOpen() const { return h_ != INVALID_HANDLE_VALUE; }

    // Writes `frames` interleaved frames of `channels_` floats. False when the write failed (the file stays open; the
    // caller stops the recording).
    bool write(const float* samples, size_t frames) {
        if (!isOpen()) return false;
        const size_t n = frames * static_cast<size_t>(channels_);
        // NaN and infinities become 0 (a WAV player cannot take them); then float32 as is, or int16 through volk, which
        // saturates (upstream wav::Writer uses the same conversion)
        clean_.assign(samples, samples + n);
        for (float& v : clean_)
            if (!std::isfinite(v)) v = 0.0f;
        if (type_ == SampleType::Float32) {
            if (!writeAll(clean_.data(), n * sizeof(float))) return false;
            dataBytes_ += n * sizeof(float);
            return true;
        }
        buf_.resize(n);
        volk_32f_s32f_convert_16i(buf_.data(), clean_.data(), 32767.0f, static_cast<unsigned int>(n));
        if (!writeAll(buf_.data(), n * sizeof(int16_t))) return false;
        dataBytes_ += n * sizeof(int16_t);
        return true;
    }

    // Rewrites the RIFF and data sizes for what was written so far, then returns to the end. False on an I/O error.
    bool patchHeader() {
        if (!isOpen()) return false;
        uint8_t hdr[44];
        makeHeader(hdr, dataBytes_);
        LARGE_INTEGER zero{}, end{};
        if (!SetFilePointerEx(h_, zero, nullptr, FILE_BEGIN)) return false;
        const bool ok = writeAll(hdr, sizeof hdr);
        SetFilePointerEx(h_, zero, &end, FILE_END);
        return ok;
    }

    // Patches the header and closes. Safe to call when not open.
    void close() {
        if (!isOpen()) return;
        patchHeader();
        CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
    }

    uint64_t dataBytes() const { return dataBytes_; }
    uint32_t rate() const { return rate_; }
    int channels() const { return channels_; }
    // Seconds of audio or IQ written.
    double seconds() const {
        const uint64_t bpf = static_cast<uint64_t>(channels_) * (type_ == SampleType::Float32 ? 4u : 2u);
        return rate_ && bpf ? static_cast<double>(dataBytes_ / bpf) / rate_ : 0.0;
    }

    // Test hook (recorder "_test" method): every later write fails as if the drive had gone.
    void failWrites(bool f) { failWrites_ = f; }

    // The Win32 error of the last failed open or write (0 if none or a simulated failure).
    DWORD lastError() const { return lastError_; }
    bool diskFull() const { return lastError_ == ERROR_DISK_FULL || lastError_ == ERROR_HANDLE_DISK_FULL; }

    // An absolute drive path as "\\?\C:\...", so the file system takes it past MAX_PATH (260); other paths unchanged.
    static std::filesystem::path longPath(const std::filesystem::path& p) {
        std::error_code ec;
        const std::wstring s = std::filesystem::absolute(p, ec).lexically_normal().wstring();
        if (ec || s.rfind(L"\\\\?\\", 0) == 0) return ec ? p : std::filesystem::path(s);
        if (s.size() >= 3 && s[1] == L':' && s[2] == L'\\') return std::filesystem::path(L"\\\\?\\" + s);
        return p;
    }

private:
    bool writeAll(const void* p, size_t n) {
        if (failWrites_) return false;
        const auto* b = static_cast<const uint8_t*>(p);
        while (n > 0) {
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(n, 1u << 30));
            DWORD done = 0;
            if (!WriteFile(h_, b, chunk, &done, nullptr) || done == 0) {
                lastError_ = GetLastError();
                return false;
            }
            b += done;
            n -= done;
        }
        return true;
    }

    void makeHeader(uint8_t* h, uint64_t data) const {
        const uint16_t bits = type_ == SampleType::Float32 ? 32 : 16;
        const uint16_t align = static_cast<uint16_t>(channels_ * bits / 8);
        const uint32_t d = static_cast<uint32_t>(std::min<uint64_t>(data, 0xFFFFFFFFull - 36));
        auto u32 = [&](size_t at, uint32_t v) { std::memcpy(h + at, &v, 4); };
        auto u16 = [&](size_t at, uint16_t v) { std::memcpy(h + at, &v, 2); };
        std::memcpy(h, "RIFF", 4);
        u32(4, 36 + d);
        std::memcpy(h + 8, "WAVEfmt ", 8);
        u32(16, 16);
        u16(20, type_ == SampleType::Float32 ? 3 : 1);
        u16(22, static_cast<uint16_t>(channels_));
        u32(24, rate_);
        u32(28, rate_ * align);
        u16(32, align);
        u16(34, bits);
        std::memcpy(h + 36, "data", 4);
        u32(40, d);
    }

    HANDLE h_ = INVALID_HANDLE_VALUE;
    uint32_t rate_ = 0;
    int channels_ = 2;
    SampleType type_ = SampleType::Int16;
    uint64_t dataBytes_ = 0;
    std::vector<int16_t> buf_;
    std::vector<float> clean_;
    DWORD lastError_ = 0;
    bool failWrites_ = false;
};

}  // namespace zeesdr::rec
