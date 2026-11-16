// SPDX-License-Identifier: GPL-3.0-or-later
// Helpers shared by the C ABI test executables.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX  // core.h pulls in windows.h; keep std::min/max usable in every test TU
#endif
#include <gtest/gtest.h>
#include <core.h>
#include <signal_path/signal_path.h>
#include <zeesdr/abi/zeesdr_engine.h>
#include <zeesdr/engine.h>
#include <zeesdr/settings/registry.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <json.hpp>

namespace abitest {

namespace fs = std::filesystem;

// UTF-8 bytes of a path, as the ABI expects them.
inline std::string u8(const fs::path& p) {
    std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

// Temp directory whose name contains non-ASCII characters (Latin-1 and CJK): "zeesdr_tëst_用户_<tag>_<stamp>".
inline fs::path unicodeTempDir(const char* tag) {
    auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::u8string name = u8"zeesdr_tëst_用户_";
    for (char c : std::string(tag) + "_" + std::to_string(stamp)) name.push_back(static_cast<char8_t>(c));
    return fs::temp_directory_path() / fs::path(name);
}

// Calls a (buf, cap, needed) function twice (size query, then fetch) and parses the result.
template <class F>
nlohmann::json fetchJson(F f) {
    size_t needed = 0;
    EXPECT_EQ(f(nullptr, 0, &needed), ZSE_ERR_BUFFER_TOO_SMALL);
    std::string buf(needed, 'x');
    EXPECT_EQ(f(buf.data(), buf.size(), &needed), ZSE_OK) << zse_last_error();
    EXPECT_EQ(buf.size(), needed);
    return nlohmann::json::parse(buf.c_str());
}

// Records events delivered to the ABI callback. Installs itself as the callback; the destructor clears it (which
// waits until an in-flight invocation has returned).
class Recorder {
public:
    struct Event {
        zse_event_type type;
        std::string owner;
        nlohmann::json payload;
    };
    using Handler = std::function<void(const Event&)>;

    // onEvent (optional) runs on the dispatcher thread before an event is recorded. It is fixed at construction,
    // before the callback is installed, so the dispatcher never reads it while it is being assigned.
    explicit Recorder(Handler onEvent = {}) : onEvent_(std::move(onEvent)) {
        EXPECT_EQ(zse_set_event_callback(&Recorder::cb, this), ZSE_OK);
    }
    ~Recorder() { zse_set_event_callback(nullptr, nullptr); }

    // Waits until an event matching pred has been recorded; returns it (type 0 on timeout).
    Event waitFor(std::function<bool(const Event&)> pred, std::chrono::milliseconds timeout = std::chrono::seconds(5)) {
        std::unique_lock<std::mutex> lk(m_);
        Event found{};
        cv_.wait_for(lk, timeout, [&] {
            for (auto& e : events_)
                if (pred(e)) { found = e; return true; }
            return false;
        });
        return found;
    }
    std::vector<Event> snapshot() {
        std::lock_guard<std::mutex> lk(m_);
        return events_;
    }

private:
    static void cb(zse_event_type type, const char* owner, const char* payload, void* user) {
        auto* self = static_cast<Recorder*>(user);
        Event e{type, owner ? owner : "", nlohmann::json::parse(payload ? payload : "null", nullptr, false)};
        if (self->onEvent_) self->onEvent_(e);
        {
            std::lock_guard<std::mutex> lk(self->m_);
            self->events_.push_back(std::move(e));
        }
        self->cv_.notify_all();
    }
    const Handler onEvent_;
    std::mutex m_;
    std::condition_variable cv_;
    std::vector<Event> events_;
};


// One live engine per process: the executable registers ONE global environment of this type
// (::testing::AddGlobalTestEnvironment(new abitest::AbiEnv)) so zse_init runs once.
class AbiEnv : public ::testing::Environment {
public:
    static inline fs::path root;
    static inline zse_status initResult = ZSE_ERR_INTERNAL;

    void SetUp() override {
        root = unicodeTempDir("abi");
        fs::create_directories(root / "modules");
        initResult = zse_init(u8(root / "config").c_str(), u8(root / "modules").c_str());
        if (initResult != ZSE_OK) ADD_FAILURE() << "zse_init: " << zse_last_error();
    }
    void TearDown() override {
        zse_set_event_callback(nullptr, nullptr);
        EXPECT_EQ(zse_shutdown(), ZSE_OK);
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};
#define REQUIRE_ABI_ENGINE() ASSERT_EQ(AbiEnv::initResult, ZSE_OK) << "engine failed to initialise"

// config.json of the AbiEnv engine (a discarded value if it cannot be read or parsed).
inline nlohmann::json readConfig() {
    std::ifstream f(AbiEnv::root / "config" / "config.json", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return nlohmann::json::parse(text, nullptr, false);
}

// config.json is autosaved about once a second: polls it for up to 6 s.
inline bool waitForConfig(const std::function<bool(const nlohmann::json&)>& pred) {
    for (int i = 0; i < 60; i++) {
        nlohmann::json j = readConfig();
        if (j.is_object() && pred(j)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return false;
}

inline zeesdr::SettingDescriptor floatSetting(const std::string& key, double min, double max) {
    zeesdr::SettingDescriptor d;
    d.key = key;
    d.label = key;
    d.type = zeesdr::SettingType::Float;
    d.min = min;
    d.max = max;
    d.defaultValue = min;
    d.help.shortText = "Test setting " + key;
    return d;
}

// Registers a settings owner for the duration of a test.
struct TestOwner {
    std::string name;
    std::vector<std::pair<std::string, nlohmann::json>> applied;  // handler calls
    std::mutex m;
    bool reject = false;

    explicit TestOwner(std::string n) : name(std::move(n)) {
        zeesdr::SettingDescriptor reset;
        reset.key = "reset";
        reset.label = "Reset";
        reset.type = zeesdr::SettingType::Action;
        reset.help.shortText = "Test action";
        zeesdr::settings().registerOwner(name, {floatSetting("gain", 0, 50), floatSetting("other", 0, 10), reset},
                                         [this](const std::string& key, nlohmann::json& v) {
                                             std::lock_guard<std::mutex> lk(m);
                                             applied.emplace_back(key, v);
                                             return !reject;
                                         });
    }
    ~TestOwner() { zeesdr::settings().unregisterOwner(name); }
};

inline std::string getValue(const char* owner, const char* key) {
    char buf[256];
    size_t needed = 0;
    zse_status s = zse_get_value(owner, key, buf, sizeof buf, &needed);
    return s == ZSE_OK ? std::string(buf) : "<status " + std::to_string(s) + ">";
}

// A source registered with SDR++'s SourceManager for the duration of a test.
struct FakeSource {
    std::string name;
    dsp::stream<dsp::complex_t> stream;
    SourceManager::SourceHandler handler{};
    std::atomic<int> starts{0}, stops{0}, tunes{0};
    std::atomic<double> tuned{0};  // last frequency the tune handler got
    bool failStart = false;

    explicit FakeSource(std::string n, bool fail = false) : name(std::move(n)), failStart(fail) {
        handler.stream = &stream;
        handler.ctx = this;
        handler.menuHandler = handler.selectHandler = handler.deselectHandler = [](void*) {};
        handler.startHandler = [](void* ctx) {
            auto* self = static_cast<FakeSource*>(ctx);
            if (self->failStart) {
                zeesdr::reportSourceStartFailed(self->name, "no device plugged in");
                return;
            }
            self->starts++;
        };
        handler.stopHandler = [](void* ctx) { static_cast<FakeSource*>(ctx)->stops++; };
        handler.tuneHandler = [](double f, void* ctx) {
            auto* self = static_cast<FakeSource*>(ctx);
            self->tuned = f;
            self->tunes++;
        };
        sigpath::sourceManager.registerSource(name, &handler);
    }
    ~FakeSource() {
        zse_stop();
        sigpath::sourceManager.unregisterSource(name);
    }
};

// A source whose start handler spawns a worker thread and whose stop handler joins it, like a hardware source. While
// `loseNextRun` is set, the next worker calls zeesdr::reportSourceLost(name, "unplugged") and returns (clearing it).
// A stop handler running on the worker itself could not join it: that is recorded in `stoppedOnWorker` instead.
// `loseInStart`: the start handler itself reports the loss (reportSourceLost(name, "lost during start", {"code": -4}))
// before starting the worker; `failStart`: the start handler then reports a start failure and starts no worker.
struct FakeLost {
    std::string name;
    dsp::stream<dsp::complex_t> stream;
    SourceManager::SourceHandler handler{};
    std::atomic<bool> loseNextRun{false};
    std::atomic<bool> loseInStart{false};
    std::atomic<bool> failStart{false};
    std::atomic<bool> stopRequested{false};
    std::atomic<bool> stoppedOnWorker{false};
    std::atomic<int> starts{0}, stops{0};
    std::thread worker;

    explicit FakeLost(std::string n) : name(std::move(n)) {
        handler.stream = &stream;
        handler.ctx = this;
        handler.menuHandler = handler.selectHandler = handler.deselectHandler = [](void*) {};
        handler.tuneHandler = [](double, void*) {};
        handler.startHandler = [](void* ctx) {
            auto* self = static_cast<FakeLost*>(ctx);
            self->starts++;
            self->stopRequested = false;
            if (self->loseInStart) zeesdr::reportSourceLost(self->name, "lost during start", {{"code", -4}});
            if (self->failStart) {
                zeesdr::reportSourceStartFailed(self->name, "no device plugged in");
                return;
            }
            self->worker = std::thread([self] {
                while (!self->stopRequested) {
                    if (self->loseNextRun.exchange(false)) {
                        zeesdr::reportSourceLost(self->name, "unplugged");
                        return;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            });
        };
        handler.stopHandler = [](void* ctx) {
            auto* self = static_cast<FakeLost*>(ctx);
            self->stops++;
            self->stopRequested = true;
            if (!self->worker.joinable()) return;
            if (self->worker.get_id() == std::this_thread::get_id()) {
                self->stoppedOnWorker = true;
                self->worker.detach();
                return;
            }
            self->worker.join();
        };
        sigpath::sourceManager.registerSource(name, &handler);
    }
    ~FakeLost() {
        zse_stop();
        sigpath::sourceManager.unregisterSource(name);
        stopRequested = true;
        if (worker.joinable()) worker.join();
    }
};


}  // namespace abitest
