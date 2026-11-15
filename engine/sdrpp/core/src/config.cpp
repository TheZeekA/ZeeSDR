#include <config.h>
#include <utils/flog.h>
#include <fstream>

#include <filesystem>
#include <stdexcept>

// ZeeSDR: atomic config replacement (MoveFileExW)
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <atomic>

// ZeeSDR: retry state of failed saves, per manager (the header is unchanged). A failed save makes autoSaveWorker retry
// with exponential back-off (1, 2, 4 ... capped at 60 s); only the first failure and the recovery are logged, so a
// read-only disk does not flood the log. Accessed under the manager's mutex.
#include <chrono>
#include <map>
#include <vector>
namespace {
struct SaveRetry {
    int failures = 0;
    std::chrono::steady_clock::time_point nextTry{};
};
std::mutex retryMtx;
std::map<const ConfigManager*, SaveRetry> retryState;
std::vector<long long> saveAttemptMs;  // test seam: steady-clock ms of every save attempt (capped)
long long nowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
}  // namespace
// ZeeSDR: test seam, see test_config.cpp
std::vector<long long> zsdrSaveAttemptTimesMs() {
    std::lock_guard<std::mutex> lk(retryMtx);
    return saveAttemptMs;
}

// ZeeSDR: config paths are UTF-8 std::strings (core::args["root"] is UTF-8). Convert explicitly: the narrow
// std::filesystem / fstream overloads use the ANSI code page and fail on non-ASCII paths.
static std::filesystem::path zsdrPath(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }
static std::string zsdrUtf8(const std::filesystem::path& p) { std::u8string s = p.u8string(); return std::string(s.begin(), s.end()); }

ConfigManager::ConfigManager() {
}

ConfigManager::~ConfigManager() {
    disableAutoSave();
    std::lock_guard<std::mutex> lk(retryMtx);
    retryState.erase(this);
}

void ConfigManager::setPath(std::string file) {
    // ZeeSDR: std::filesystem::absolute throws on over-long or invalid paths; leave the path empty instead
    try {
        path = zsdrUtf8(std::filesystem::absolute(zsdrPath(file)));
    }
    catch (const std::exception& e) {
        flog::error("Invalid config path: {}", e.what());
        path.clear();
    }
}

void ConfigManager::load(json def, bool lock) {
    // ZeeSDR: scoped lock, so no early return or exception leaves the mutex held
    std::unique_lock<std::mutex> lk(mtx, std::defer_lock);
    if (lock) { lk.lock(); }
    if (path == "") {
        flog::error("Config manager tried to load file with no path specified");
        return;
    }
    if (!std::filesystem::exists(zsdrPath(path))) {
        flog::warn("Config file '{0}' does not exist, creating it", path);
        conf = def;
        save(false);
    }
    if (!std::filesystem::is_regular_file(zsdrPath(path))) {
        flog::error("Config file '{0}' isn't a file", path);
        return;
    }

    try {
        std::ifstream file(zsdrPath(path));
        file >> conf;
        file.close();
    }
    catch (const std::exception& e) {
        flog::error("Config file '{}' is corrupted, resetting it: {}", path, e.what());
        conf = def;
        save(false);
    }
}

// ZeeSDR: the text is serialised first (invalid UTF-8 in strings is replaced by U+FFFD instead of throwing), written to
// "<path>.tmp" and then moved over the config in one step, so a failed or interrupted save never truncates or
// corrupts the existing file. Failures are logged; save() never throws.
void ConfigManager::save(bool lock) {
    std::unique_lock<std::mutex> lk(mtx, std::defer_lock);
    if (lock) { lk.lock(); }
    std::filesystem::path tmp;
    {
        std::lock_guard<std::mutex> rl(retryMtx);
        if (saveAttemptMs.size() < 1000) { saveAttemptMs.push_back(nowMs()); }
    }
    std::string failure;
    if (path.empty()) {
        failure = "no valid path";
    }
    else
    try {
        const std::string text = conf.dump(4, ' ', false, json::error_handler_t::replace);
        const std::filesystem::path target = zsdrPath(path);
        tmp = target;
        tmp += ".tmp";
#ifdef _WIN32
        // ZeeSDR: write + FlushFileBuffers so the data is on disk before it replaces the config
        {
            HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE) { throw std::runtime_error("could not create " + zsdrUtf8(tmp) + " (error " + std::to_string(GetLastError()) + ")"); }
            bool ok = true;
            size_t off = 0;
            while (ok && off < text.size()) {
                DWORD n = 0;
                ok = WriteFile(h, text.data() + off, (DWORD)(std::min<size_t>)(text.size() - off, 1u << 20), &n, nullptr) && n > 0;
                off += n;
            }
            ok = ok && FlushFileBuffers(h);
            const DWORD err = GetLastError();
            CloseHandle(h);
            if (!ok) { throw std::runtime_error("could not write " + zsdrUtf8(tmp) + " (error " + std::to_string(err) + ")"); }
        }
        if (!MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            throw std::runtime_error("could not replace the config file (error " + std::to_string(GetLastError()) + ")");
        }
#else
        {
            std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
            file << text;
            file.flush();
            if (!file) { throw std::runtime_error("could not write " + zsdrUtf8(tmp)); }
        }
        std::filesystem::rename(tmp, target);
#endif
    }
    catch (const std::exception& e) {
        failure = e.what();
        std::error_code ec;
        if (!tmp.empty()) { std::filesystem::remove(tmp, ec); }
    }

    std::lock_guard<std::mutex> rl(retryMtx);
    SaveRetry& st = retryState[this];
    if (failure.empty()) {
        if (st.failures > 0) { flog::info("Config '{}' saved again after {} failed attempt(s)", path, st.failures); }
        st = SaveRetry{};
        return;
    }
    if (st.failures == 0) { flog::error("Could not save config '{}': {}", path, failure); }
    st.failures++;
    const int shift = (std::min)(st.failures - 1, 6);
    st.nextTry = std::chrono::steady_clock::now() + std::chrono::seconds((std::min)(60, 1 << shift));
}

void ConfigManager::enableAutoSave() {
    if (autoSaveEnabled) { return; }
    autoSaveEnabled = true;
    termFlag = false;
    autoSaveThread = std::thread(&ConfigManager::autoSaveWorker, this);
}

void ConfigManager::disableAutoSave() {
    if (!autoSaveEnabled) { return; }
    {
        std::lock_guard<std::mutex> lock(termMtx);
        autoSaveEnabled = false;
        termFlag = true;
    }
    termCond.notify_one();
    if (autoSaveThread.joinable()) { autoSaveThread.join(); }
}

void ConfigManager::acquire() {
    mtx.lock();
}

void ConfigManager::release(bool modified) {
    changed |= modified;
    mtx.unlock();
}

void ConfigManager::autoSaveWorker() {
    while (autoSaveEnabled) {
        // ZeeSDR: nothing may escape this thread (an exception here would terminate the process)
        try {
            std::unique_lock<std::mutex> lk(mtx, std::try_to_lock);
            if (!lk.owns_lock()) {
                flog::warn("ConfigManager locked, waiting...");
                std::this_thread::sleep_for(std::chrono::milliseconds(1000));
                continue;
            }
            bool backingOff = false;
            {
                std::lock_guard<std::mutex> rl(retryMtx);
                auto it = retryState.find(this);
                backingOff = it != retryState.end() && it->second.failures > 0 && std::chrono::steady_clock::now() < it->second.nextTry;
            }
            if (changed && !backingOff) {
                changed = false;
                save(false);
                std::lock_guard<std::mutex> rl(retryMtx);
                auto it = retryState.find(this);
                if (it != retryState.end() && it->second.failures > 0) { changed = true; }
            }
        }
        catch (...) {
            flog::error("Config auto-save failed");
        }

        // Sleep but listen for wakeup call
        {
            std::unique_lock<std::mutex> lock(termMtx);
            termCond.wait_for(lock, std::chrono::milliseconds(1000), [this]() { return termFlag; });
        }
    }
}
