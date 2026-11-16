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
#include <cstring>
#include <ctime>
#include <iterator>
#include <atomic>

// ZeeSDR: retry state of failed saves, per manager (the header is unchanged). A failed save makes autoSaveWorker retry
// with exponential back-off (1, 2, 4 ... capped at 60 s); only the first failure and the recovery are logged, so a
// read-only disk does not flood the log. Accessed under the manager's mutex.
#include <chrono>
#include <map>
#include <set>
#include <vector>
namespace {
struct SaveRetry {
    int failures = 0;
    std::chrono::steady_clock::time_point nextTry{};
};
std::mutex retryMtx;
std::map<const ConfigManager*, SaveRetry> retryState;
std::set<const ConfigManager*> savesBlocked;  // a corrupt config that could not be renamed: never overwrite it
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

// ZeeSDR: maximum nesting of '{' / '[' in a config file (root object = level 1). Real configs use about 5.
static constexpr int kMaxConfigDepth = 64;

// ZeeSDR: iterative scan of the raw text (strings and escapes skipped), so an over-deep file is refused before a
// json tree exists. Malformed text is left to the parser.
static bool zsdrNestingTooDeep(const std::string& text) {
    int depth = 0;
    bool inString = false, escaped = false;
    for (char c : text) {
        if (inString) {
            if (escaped) { escaped = false; }
            else if (c == '\\') { escaped = true; }
            else if (c == '"') { inString = false; }
            continue;
        }
        if (c == '"') { inString = true; }
        else if (c == '{' || c == '[') {
            if (++depth > kMaxConfigDepth) { return true; }
        }
        else if ((c == '}' || c == ']') && depth > 0) { depth--; }
    }
    return false;
}

// ZeeSDR: renames a corrupt config to "<file>.corrupt-<YYYYMMDD-HHMMSS>" (local time) and deletes all but the newest
// three such backups. Returns the backup path (UTF-8), or "" when the rename failed (the corrupt file is then still
// in place). Only names whose suffix is exactly a YYYYMMDD-HHMMSS stamp are pruned (a user's "config.json.corrupt-keep"
// is never deleted); a failed prune is logged and does not affect the result. Never throws.
static bool zsdrIsBackupStamp(const std::u8string& s) {
    if (s.size() != 15 || s[8] != u8'-') { return false; }
    for (size_t i = 0; i < s.size(); i++) {
        if (i != 8 && (s[i] < u8'0' || s[i] > u8'9')) { return false; }
    }
    return true;
}

static std::string zsdrBackupCorrupt(const std::string& utf8Path) {
    std::filesystem::path backup;
    std::u8string prefix;
    std::filesystem::path file;
    try {
        file = zsdrPath(utf8Path);
        const std::time_t now = std::time(nullptr);
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &now);
#else
        localtime_r(&now, &tm);
#endif
        char stamp[32];
        std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
        prefix = file.filename().u8string() + u8".corrupt-";
        backup = file;
        backup.replace_filename(std::filesystem::path(prefix + std::u8string(stamp, stamp + std::strlen(stamp))));
        std::filesystem::rename(file, backup);  // replaces a backup made in the same second
    }
    catch (const std::exception& e) {
        flog::error("Could not rename the corrupt config '{}' to keep it: {}", utf8Path, e.what());
        return "";
    }
    try {
        std::vector<std::filesystem::path> backups;
        for (const auto& e : std::filesystem::directory_iterator(file.parent_path())) {
            const std::u8string name = e.path().filename().u8string();
            if (name.size() > prefix.size() && name.compare(0, prefix.size(), prefix) == 0 &&
                zsdrIsBackupStamp(name.substr(prefix.size()))) {
                backups.push_back(e.path());
            }
        }
        std::sort(backups.begin(), backups.end());  // the stamp sorts by time
        for (size_t i = 0; i + 3 < backups.size(); i++) {
            std::error_code ec;
            std::filesystem::remove(backups[i], ec);
        }
    }
    catch (const std::exception& e) {
        flog::warn("Could not remove old backups of the corrupt config '{}': {}", utf8Path, e.what());
    }
    return zsdrUtf8(backup);
}

ConfigManager::ConfigManager() {
}

ConfigManager::~ConfigManager() {
    disableAutoSave();
    // ZeeSDR: drop this manager's save-retry state (file-local map keyed by the manager's address)
    std::lock_guard<std::mutex> lk(retryMtx);
    retryState.erase(this);
    savesBlocked.erase(this);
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

    // ZeeSDR: read the whole file and refuse nesting deeper than kMaxConfigDepth before parsing (copying or dumping
    // a json tree recurses once per level: a hand-edited or hostile config overflowed the stack on every start).
    // An unparseable or over-deep file is renamed to "<name>.corrupt-<YYYYMMDD-HHMMSS>" (newest 3 kept), then the
    // defaults are loaded and saved.
    std::string failure;
    {
        std::lock_guard<std::mutex> rl(retryMtx);
        savesBlocked.erase(this);  // a new load decides again
    }
    try {
        std::ifstream file(zsdrPath(path), std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if (file.bad()) { throw std::runtime_error("read error"); }
        file.close();
        if (zsdrNestingTooDeep(text)) {
            failure = "nested deeper than " + std::to_string(kMaxConfigDepth) + " levels";
        }
        else {
            conf = json::parse(text);
        }
    }
    catch (const std::exception& e) {
        failure = e.what();
    }
    if (!failure.empty()) {
        const std::string backup = zsdrBackupCorrupt(path);
        conf = def;
        if (backup.empty()) {
            // ZeeSDR: the bad file could not be moved aside: run on the defaults in memory and never overwrite it in
            // this session (save() refuses for this manager), so the user's file is not lost
            {
                std::lock_guard<std::mutex> rl(retryMtx);
                savesBlocked.insert(this);
            }
            flog::warn("Config file '{}' is corrupt ({}) and could not be renamed; using defaults for this session "
                       "without saving, the file is left as it is", path, failure);
            return;
        }
        flog::warn("Config file '{}' is corrupt ({}), resetting it to defaults; the bad file was kept as '{}'", path, failure, backup);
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
    bool blocked;
    {
        std::lock_guard<std::mutex> rl(retryMtx);
        if (saveAttemptMs.size() < 1000) { saveAttemptMs.push_back(nowMs()); }
        blocked = savesBlocked.count(this) != 0;
    }
    std::string failure;
    if (path.empty()) {
        failure = "no valid path";
    }
    else if (blocked) {
        failure = "the corrupt file could not be moved aside, so it is not overwritten in this session";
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
            // ZeeSDR: scoped try-lock (upstream: mtx.try_lock()/unlock())
            std::unique_lock<std::mutex> lk(mtx, std::try_to_lock);
            if (!lk.owns_lock()) {
                flog::warn("ConfigManager locked, waiting...");
                std::this_thread::sleep_for(std::chrono::milliseconds(1000));
                continue;
            }
            // ZeeSDR: skip the save while a failed save is backing off; a save that fails again keeps `changed` set
            // so it is retried (upstream: if (changed) { changed = false; save(false); })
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
