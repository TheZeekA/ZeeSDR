// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR: SDR++'s rigctl server ported to the headless engine (Phase 3b Task 12). The ImGui menu, utils/networking.h,
// gui::waterfall, tuner:: and the modCom interfaces go. Settings are descriptors (owner = the instance name, bundled
// instance "Rigctl Server"); the socket side is zeesdr_net's bounded TcpListener (4 programs, 127.0.0.1 unless
// "Allow other computers"); parsing and reply bytes are rigctl_proto.h (upstream's bytes). Off by default.
//
// Threads (ruling B1/B2): connection threads never take the API mutex. A request that needs the engine is posted as an
// engine task holding a shared Pending; a guard marks it done ("RPRT 1") if the task is dropped without running. The
// connection thread waits for done, its cancel or the module's stop, in slices of at most 50 ms, for at most 2 s; at
// most one task per connection is in flight. disconnectAll only cancels; turning off and the "Allow other computers"
// rebind call stop(), which sets moduleStop and then joins the listener. The destructor follows the hard rule:
// listener.stop() joins every connection thread (the posters), then methods().unregisterOwner, then cancelEngineTasks.
// Ruling I4: commands are never logged at info; invalid ones at most once a second per connection, escaped and cut at
// 80 bytes; the "notice" and "clients" telemetry are coalesced to at most 4 updates a second. Ruling I5: the idle timer
// (300 s) restarts only on a complete line, and a partial line older than 30 s is dropped.
#define NOMINMAX
#include <module.h>
#include <config.h>
#include <core.h>
#include <signal_path/signal_path.h>
#include <utils/flog.h>
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <span>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <zeesdr/engine.h>
#include <zeesdr/methods/method_registry.h>
#include <zeesdr/net/listener.h>
#include <zeesdr/net/policy.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/telemetry/telemetry.h>
#include <zeesdr/tuning/tuner.h>
#include <zeesdr/view/vfo_registry.h>
#include "rigctl_proto.h"

SDRPP_MOD_INFO{
    /* Name:            */ "rigctl_server",
    /* Description:     */ "My test module for SDR++",
    /* Author:          */ "Ryzerth",
    /* Version:         */ 0, 2, 0,  // ZeeSDR: 0.2 (headless)
    /* Max instances    */ 1         // ZeeSDR: one server (upstream: any number)
};

ConfigManager config;

namespace {

using nlohmann::json;
using zeesdr::SettingDescriptor;
using zeesdr::SettingType;
using zeesdr::Tier;
namespace net = zeesdr::net;
namespace rig = zeesdr::rigctl;
using namespace std::chrono;

constexpr const char* kGroup = "Rigctl server";
constexpr int kDefaultPort = 4532;
constexpr int kMaxConnections = 4;
constexpr milliseconds kTaskWait{2000};
constexpr milliseconds kWaitSlice{50};
constexpr const char* kStopFirst = "Turn the rigctl server off before changing the port.";

std::vector<std::string> vfoNames() {
    std::vector<std::string> names;
    for (const auto& v : zeesdr::vfos().list()) names.push_back(v.name);
    return names;
}

std::string escaped(std::string_view s) {
    std::string out;
    for (unsigned char c : s) {
        if (out.size() >= 80) break;
        if (c >= 0x20 && c < 0x7F && c != '\\') out.push_back(static_cast<char>(c));
        else {
            char b[8];
            std::snprintf(b, sizeof b, "\\x%02X", c);
            out += b;
        }
    }
    return out.substr(0, 80);
}

std::string mhz(double hz) {
    char b[48];
    std::snprintf(b, sizeof b, "%.6f MHz", hz / 1e6);
    return b;
}

SettingDescriptor base(const char* key, const char* label, SettingType type) {
    SettingDescriptor d;
    d.key = key;
    d.group = kGroup;
    d.label = label;
    d.type = type;
    d.tier = Tier::Advanced;
    return d;
}

std::vector<SettingDescriptor> makeDescriptors(const std::vector<std::string>& vfos) {
    std::vector<SettingDescriptor> out;
    auto enabled = base("enabled", "Turn on", SettingType::Bool);
    enabled.defaultValue = false;
    enabled.help = { "Lets programs control ZeeSDR through rigctl (the radio-control protocol used by WSJT-X, Gpredict and fldigi).",
                     "When on, ZeeSDR listens for those programs on the port below, on this computer only (127.0.0.1) unless "
                     "you also allow other computers. In the program, choose the rig \xE2\x80\x9CHamlib NET rigctl\xE2\x80\x9D and "
                     "the address 127.0.0.1 with this port.",
                     "Programs can read and set the frequency and mode of the receiver while it is on.",
                     "Turn it on when you use WSJT-X, Gpredict, fldigi or another program that talks rigctl." };
    enabled.related = { "port", "allowLan" };
    out.push_back(enabled);

    auto port = base("port", "Port", SettingType::Int);
    port.min = 1024;
    port.max = 65535;
    port.step = 1;
    port.defaultValue = kDefaultPort;
    port.help = { "The network port programs connect to. Usually 4532.",
                  "A port is a number that tells programs on a computer apart. rigctl programs use 4532 unless you change it "
                  "in both places.",
                  "Programs must use the same port. It cannot be changed while the server is on.",
                  "Only if another program already uses 4532." };
    port.related = { "enabled" };
    out.push_back(port);

    auto lan = base("allowLan", "Allow other computers", SettingType::Bool);
    lan.defaultValue = false;
    lan.help = { "Lets programs on other computers on your network connect, not just programs on this computer.",
                 "There is no password: anyone on your network could tune your radio. Only turn this on at home or on "
                 "another network you trust. Windows may ask whether to allow ZeeSDR through the firewall: choose private "
                 "networks only.",
                 "The server listens for other computers too. Turning it off disconnects them at once.",
                 "Only when the program that controls ZeeSDR runs on another computer." };
    lan.related = { "enabled" };
    out.push_back(lan);

    auto vfo = base("vfo", "Receiver", SettingType::Enum);
    vfo.options = { { "", "The selected receiver", "Programs control whichever receiver is selected." } };
    for (const auto& n : vfos) vfo.options.push_back({ n, n, "" });
    vfo.defaultValue = "";
    vfo.help = { "Which receiver the programs tune.",
                 "With several receivers, pick the one the program should follow.",
                 "Frequency and mode commands go to this receiver.",
                 "Leave it on The selected receiver unless you use more than one receiver." };
    out.push_back(vfo);

    auto control = base("control", "Let programs tune and change the mode", SettingType::Bool);
    control.defaultValue = true;
    control.help = { "Lets programs change the frequency and the mode, and start or stop the radio.",
                     "When off, programs can still read the frequency and mode, but changes they ask for are ignored.",
                     "Programs can change what you hear.",
                     "Turn it off if you only want a program to follow what you tune." };
    out.push_back(control);

    auto rec = base("recorderControl", "Let programs start and stop the recorder", SettingType::Bool);
    rec.defaultValue = false;
    rec.help = { "Lets programs start and stop recording (the AOS and LOS commands Gpredict sends when a satellite rises and sets).",
                 "Gpredict can record each satellite pass automatically when this is on.",
                 "Programs can start and stop the Recorder.",
                 "Turn it on to record satellite passes from Gpredict." };
    out.push_back(rec);

    auto readout = [&](const char* key, const char* label, SettingType t, const char* help) {
        auto r = base(key, label, t);
        r.readOnly = true;
        r.help.shortText = help;
        out.push_back(r);
    };
    readout("status", "Status", SettingType::String, "Whether the server is on, and where programs can reach it.");
    readout("clients", "Programs connected", SettingType::Int, "How many programs are connected now.");
    readout("address", "Address", SettingType::String, "The address programs connect to, such as 127.0.0.1:4532.");
    readout("notice", "Message", SettingType::String, "The last thing that went wrong, such as a refused connection.");
    return out;
}

// Ruling B2: one request handed to an engine task.
struct Pending {
    std::mutex m;
    std::condition_variable cv;
    bool done = false;
    std::string reply;
    void finish(std::string r) {
        {
            std::lock_guard<std::mutex> lk(m);
            if (done) return;
            reply = std::move(r);
            done = true;
        }
        cv.notify_all();
    }
};
// Marks the request done ("RPRT 1") if the task closure is destroyed without having run (cancelled, shutdown).
struct PendingGuard {
    std::shared_ptr<Pending> p;
    PendingGuard() = default;
    PendingGuard(const PendingGuard&) = delete;  // a copy would finish the request twice over
    PendingGuard& operator=(const PendingGuard&) = delete;
    ~PendingGuard() {
        if (p) p->finish("RPRT 1\n");
    }
};

}  // namespace

class RigctlServerModule : public ModuleManager::Instance {
public:
    RigctlServerModule(std::string instanceName) : name(std::move(instanceName)) {
        config.acquire();
        loadConfigLocked(config.conf);
        config.release(true);

#ifdef ZEESDR_TESTING  // test hooks exist only in Debug builds (security review)
        char flag[4] = {};
        testHooks = GetEnvironmentVariableA("ZEESDR_RIGCTL_TEST_HOOKS", flag, sizeof flag) == 1 && flag[0] == '1';
#endif

        knownVfos = vfoNames();
        ownerRegistered = zeesdr::settings().registerOwner(name, makeDescriptors(knownVfos),
                                                           [this](const std::string& k, json& v) { return onSetting(k, v); });
        if (!ownerRegistered) return;
        pushValues();
        zeesdr::methods().registerMethod(name, "connections", [this](const json&, json& r) {
            json arr = json::array();
            for (const auto& c : listener.connections())
                arr.push_back({ { "peer", c.peer }, { "sinceMs", c.sinceMs }, { "bytesIn", c.bytesIn }, { "bytesOut", c.bytesOut } });
            r = { { "connections", arr } };
            return ZSE_OK;
        });
        zeesdr::methods().registerMethod(name, "disconnectAll", [this](const json&, json&) {
            listener.cancelAll();  // only cancels (ruling B2)
            return ZSE_OK;
        });
#ifdef ZEESDR_TESTING
        if (testHooks) {
            // Test-only (Debug build and ZEESDR_RIGCTL_TEST_HOOKS=1 before zse_init): shorter idle/partial-line limits,
            // a task delay. Values are clamped to at least 1 ms (the delay to 0..5000 ms).
            zeesdr::methods().registerMethod(name, "_test", [this](const json& p, json&) {
                if (!p.is_object()) return ZSE_ERR_TYPE_MISMATCH;
                auto ms = [&](const char* k, std::atomic<int>& out, int lo, int hi) {
                    if (p.contains(k) && p[k].is_number_integer()) out = static_cast<int>(std::clamp<long long>(p[k].get<long long>(), lo, hi));
                };
                ms("idleMs", idleMs, 1, 300000);
                ms("partialMs", partialMs, 1, 30000);
                ms("taskDelayMs", taskDelayMs, 0, 5000);
                return ZSE_OK;
            });
        }
#endif
        alive = std::make_shared<Alive>();
        alive->self = this;
        vfoSub = zeesdr::vfos().onChanged.subscribe([a = alive](const std::string&) {
            std::lock_guard<std::mutex> lk(a->m);
            if (a->self) a->self->refreshVfoOptions();
        });
        coalescer = std::thread([this] { coalesceLoop(); });
        publish("status", net::statusOff(), true);
        publish("address", "", true);
        publishNotice("");
        publishClients(0);
    }

    ~RigctlServerModule() {
        // Hard rule (engine.h): the listener's connection threads are the posters: join them first, then cancel
        stop();
        if (alive) {
            zeesdr::vfos().onChanged.unsubscribe(vfoSub);
            std::lock_guard<std::mutex> lk(alive->m);
            alive->self = nullptr;
        }
        {
            std::lock_guard<std::mutex> lk(coalesceMtx);
            coalesceStop = true;
        }
        coalesceCv.notify_all();
        if (coalescer.joinable()) coalescer.join();
        if (ownerRegistered) {
            zeesdr::methods().unregisterOwner(name);
            zeesdr::cancelEngineTasks(name);
            zeesdr::telemetry().clearOwner(name);
            zeesdr::settings().unregisterOwner(name);
        }
    }

    void postInit() {
        refreshVfoOptions();
        // "enabled" as the user left it: listen again (a failure turns it off with the sentence)
        if (ownerRegistered && enabled && !start()) {
            enabled = false;
            zeesdr::settings().setFromModule(name, "enabled", false);
            saveConfig();
        }
    }
    void enable() {
        instanceEnabled = true;
        // After disable(), listen again if the user left the server on (a failure turns it off with the sentence)
        if (ownerRegistered && enabled && !listener.running() && !start()) {
            enabled = false;
            zeesdr::settings().setFromModule(name, "enabled", false);
            saveConfig();
        }
    }
    void disable() {
        // Same order as the destructor (ruling B2)
        stop();
        zeesdr::cancelEngineTasks(name);
        instanceEnabled = false;
    }
    bool isEnabled() { return instanceEnabled; }

private:
    struct Alive {
        std::mutex m;
        RigctlServerModule* self = nullptr;
    };

    // ---- config: upstream's per-instance keys; "host" and "recorder" are dropped (no typed bind address) ----
    void loadConfigLocked(json& all) {
        if (!all.is_object()) all = json::object();
        json& c = all[name];
        if (!c.is_object()) c = json::object();
        port = kDefaultPort;
        if (c.contains("port") && c["port"].is_number_integer()) {
            const long long p = c["port"].get<long long>();
            if (net::portValid(static_cast<int>(std::clamp<long long>(p, 0, 70000)), 1024)) port = static_cast<int>(p);
        }
        auto flag = [&](const char* k, bool def) { return c.contains(k) && c[k].is_boolean() ? c[k].get<bool>() : def; };
        control = flag("tuning", true);
        recorderControl = flag("recording", false);
        enabled = flag("autoStart", false);
        allowLan = flag("allowLan", false);
        vfoSetting = c.contains("vfo") && c["vfo"].is_string() ? c["vfo"].get<std::string>() : "";
        c.erase("host");
        c.erase("recorder");
        writeConfigLocked(c);
    }
    void writeConfigLocked(json& c) {
        c["port"] = port.load();
        c["tuning"] = control.load();
        c["recording"] = recorderControl.load();
        c["autoStart"] = enabled.load();
        c["allowLan"] = allowLan.load();
        c["vfo"] = vfoSetting;
    }
    void saveConfig() {
        config.acquire();
        {
            std::lock_guard<std::mutex> lk(mtx);
            writeConfigLocked(config.conf[name]);
        }
        config.release(true);
    }
    void pushValues() {
        std::string v;
        {
            std::lock_guard<std::mutex> lk(mtx);
            v = vfoSetting;
        }
        zeesdr::settings().setFromModule(name, "enabled", enabled.load());
        zeesdr::settings().setFromModule(name, "port", port.load());
        zeesdr::settings().setFromModule(name, "allowLan", allowLan.load());
        zeesdr::settings().setFromModule(name, "control", control.load());
        zeesdr::settings().setFromModule(name, "recorderControl", recorderControl.load());
        refreshVfoOptions();
    }
    void refreshVfoOptions() {
        if (!ownerRegistered) return;
        std::vector<std::string> names = vfoNames();
        std::string chosen;
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (names == knownVfos && optionsPushed) return;
            knownVfos = names;
            optionsPushed = true;
            chosen = vfoSetting;
        }
        const bool exists = chosen.empty() || std::find(names.begin(), names.end(), chosen) != names.end();
        zeesdr::settings().replaceDescriptors(name, makeDescriptors(names), { { "vfo", exists ? chosen : std::string() } });
    }

    // ---- telemetry (ruling I4: notice and clients at most 4 updates a second) ----
    void publish(const char* key, json v, bool now) {
        if (now) zeesdr::telemetry().publishNow(name, key, std::move(v));
        else zeesdr::telemetry().publish(name, key, std::move(v));
    }
    void publishNotice(const std::string& n) {
        {
            std::lock_guard<std::mutex> lk(coalesceMtx);
            pendingNotice = n;
            noticeDirty = true;
        }
        coalesceCv.notify_all();
    }
    void publishClients(int n) {
        {
            std::lock_guard<std::mutex> lk(coalesceMtx);
            pendingClients = n;
            clientsDirty = true;
        }
        coalesceCv.notify_all();
    }
    void coalesceLoop() {
        auto last = steady_clock::now() - seconds(1);
        std::unique_lock<std::mutex> lk(coalesceMtx);
        while (!coalesceStop) {
            coalesceCv.wait(lk, [&] { return coalesceStop || noticeDirty || clientsDirty; });
            if (coalesceStop) break;
            const auto next = last + milliseconds(250);
            if (steady_clock::now() < next) {
                coalesceCv.wait_until(lk, next, [&] { return coalesceStop.load(); });
                if (coalesceStop) break;
            }
            const bool n = noticeDirty, c = clientsDirty;
            const std::string notice = pendingNotice;
            const int clients = pendingClients;
            noticeDirty = clientsDirty = false;
            last = steady_clock::now();
            lk.unlock();
            if (n) publish("notice", notice, true);
            if (c) publish("clients", clients, true);
            lk.lock();
        }
        // The final values are published on the way out, so the last one always arrives
        if (noticeDirty) zeesdr::telemetry().publishNow(name, "notice", pendingNotice);
        if (clientsDirty) zeesdr::telemetry().publishNow(name, "clients", pendingClients);
    }

    // ---- start / stop ----
    // Binds and starts accepting. On failure: false, with the sentence as rejectReason and in "status".
    bool start() {
        moduleStop = false;
        const net::Scope scope = allowLan ? net::Scope::Network : net::Scope::ThisComputer;
        net::ListenerLimits lim;
        lim.maxConnections = kMaxConnections;
        lim.keepAlive = true;  // idle and partial lines are timed by the handler on complete lines (ruling I5)
        lim.firstByteTimeout = seconds(30);  // a connection that never sends anything frees its slot (security review)
        const auto st = listener.start(scope, port, lim, [this](net::Connection& c) { handle(c); },
                                       [this](const std::string& n) { publishNotice(n); });
        if (!st.ok) {
            zeesdr::SettingsRegistry::rejectReason(st.error);
            publish("status", st.error, true);
            publish("address", "", true);
            return false;
        }
        publish("status", allowLan ? net::statusNetwork(st.boundPort) : net::statusLocal(st.address), true);
        publish("address", st.address, true);
        return true;
    }

    // Ruling B2: wakes every waiter (moduleStop) and joins the listener and its connection threads.
    void stop() {
        moduleStop = true;
        listener.stop();
        // A revoked client's queued command never runs (security review): the posters are joined, so drop their tasks
        zeesdr::cancelEngineTasks(name);
        publishClients(0);
        publish("status", net::statusOff(), true);
        publish("address", "", true);
    }

    // ---- settings ----
    bool onSetting(const std::string& key, json& v) {
        if (key == "enabled") {
            const bool on = v.get<bool>();
            if (on == enabled) return true;
            if (on) {
                if (!start()) return false;  // ruling I9(g): synchronous refusal; enabled never becomes true
            }
            else stop();
            enabled = on;
            saveConfig();
            return true;
        }
        if (key == "port") {
            if (enabled) {
                zeesdr::SettingsRegistry::rejectReason(kStopFirst);
                return false;
            }
            port = v.get<int>();
        }
        else if (key == "allowLan") {
            const bool lan = v.get<bool>();
            if (lan != allowLan) {
                allowLan = lan;
                if (enabled) {
                    // Rebind at once; every connection is dropped (turning it off drops the remote ones too)
                    stop();
                    if (!start()) {
                        enabled = false;
                        zeesdr::settings().setFromModule(name, "enabled", false);
                    }
                }
            }
        }
        else if (key == "vfo") {
            std::lock_guard<std::mutex> lk(mtx);
            vfoSetting = v.get<std::string>();
        }
        else if (key == "control") control = v.get<bool>();
        else if (key == "recorderControl") recorderControl = v.get<bool>();
        saveConfig();
        return true;
    }

    // ---- connections ----
    void handle(net::Connection& conn) {
        publishClients(listener.count());
        rig::LineSplitter splitter;
        std::vector<std::pair<rig::LineSplitter::Kind, std::string>> lines;
        uint8_t buf[1024];
        auto lastLine = steady_clock::now();
        auto partialSince = steady_clock::now();
        bool hadPartial = false;
        auto lastInvalidLog = steady_clock::now() - seconds(2);
        std::shared_ptr<Pending> inflight;
        bool quit = false;
        while (!quit && !moduleStop && !conn.cancelled()) {
            const int n = conn.recvSome(buf, sizeof buf, milliseconds(200));
            if (n < 0) break;
            const auto now = steady_clock::now();
            if (n > 0) {
                lines.clear();
                splitter.feed(std::span<const uint8_t>(buf, static_cast<size_t>(n)), lines);
                for (auto& [kind, line] : lines) {
                    if (kind == rig::LineSplitter::Kind::Overlong || !line.empty()) lastLine = now;  // ruling I5: only
                                                                                               // complete, non-empty lines
                    if (kind == rig::LineSplitter::Kind::Overlong) {
                        if (!sendText(conn, "RPRT 1\n")) return finishConn();
                        continue;
                    }
                    for (const rig::Request& r : rig::parseLine(line)) {
                        if (r.op == rig::Op::Invalid && now - lastInvalidLog >= seconds(1)) {
                            lastInvalidLog = now;
                            flog::info("Rigctl server: a program sent an invalid command: '{0}'", escaped(line));
                        }
                        if (r.op == rig::Op::Quit) {
                            quit = true;
                            break;
                        }
                        const std::string reply = answer(conn, r, inflight);
                        if (!reply.empty() && !sendText(conn, reply)) return finishConn();
                    }
                    if (quit) break;
                }
            }
            // Ruling I5: a partial line older than partialMs is dropped; idle counts from the last complete line
            if (splitter.hasPartial()) {
                if (!hadPartial) partialSince = now;
                hadPartial = true;
                if (now - partialSince >= milliseconds(partialMs.load())) {
                    splitter.dropPartial();
                    hadPartial = false;
                }
            }
            else hadPartial = false;
            if (now - lastLine >= milliseconds(idleMs.load())) break;
        }
        finishConn();
    }
    void finishConn() { publishClients(std::max(0, listener.count() - 1)); }

    bool sendText(net::Connection& c, const std::string& s) {
        return c.sendAll(reinterpret_cast<const uint8_t*>(s.data()), s.size());
    }

    // The reply for one request. Pure replies answer at once; the rest run as an engine task (ruling B1/B2).
    std::string answer(net::Connection& conn, const rig::Request& r, std::shared_ptr<Pending>& inflight) {
        switch (r.op) {
            case rig::Op::SetFreq:
            case rig::Op::GetFreq:
            case rig::Op::SetMode:
            case rig::Op::GetMode:
            case rig::Op::Start:
            case rig::Op::Stop:
            case rig::Op::RecorderStart:
            case rig::Op::RecorderStop: break;
            default: return rig::reply(r.op, 0, "", 0, 0);  // pure (dump_state, vfo, split, invalid...)
        }
        const auto deadline = steady_clock::now() + kTaskWait;
        // At most one task per connection: a late one from an earlier timeout must finish (or be dropped) first
        if (inflight && !waitDone(conn, *inflight, deadline)) return failedReply(r.op);
        inflight = std::make_shared<Pending>();
        auto guard = std::make_shared<PendingGuard>();  // built in place: a temporary guard would fire at once
        guard->p = inflight;
        const rig::Request req = r;
        zeesdr::postEngineTask(name, [this, guard, req] {
#ifdef ZEESDR_TESTING
            if (const int d = taskDelayMs.load()) std::this_thread::sleep_for(milliseconds(d));  // test hook
#endif
            guard->p->finish(run(req));
        });
        guard.reset();  // the task holds the only guard now
        if (!waitDone(conn, *inflight, deadline)) return failedReply(r.op);
        std::lock_guard<std::mutex> lk(inflight->m);
        return inflight->reply;
    }
    static std::string failedReply(rig::Op op) {
        return (op == rig::Op::Start || op == rig::Op::Stop) ? std::string() : std::string("RPRT 1\n");
    }
    // Waits for the task, the connection's cancel or the module's stop, in slices of at most 50 ms (ruling B2).
    bool waitDone(net::Connection& conn, Pending& p, steady_clock::time_point deadline) {
        std::unique_lock<std::mutex> lk(p.m);
        while (!p.done) {
            if (conn.cancelled() || moduleStop || steady_clock::now() >= deadline) return false;
            p.cv.wait_for(lk, kWaitSlice);
        }
        return true;
    }

    // ---- engine task bodies (API mutex held) ----
    std::string resolveVfo() {
        std::string v;
        {
            std::lock_guard<std::mutex> lk(mtx);
            v = vfoSetting;
        }
        if (v.empty()) {
            auto sel = zeesdr::vfos().selected();
            if (sel) v = *sel;
        }
        return zeesdr::vfos().get(v) ? v : std::string();
    }

    std::string run(const rig::Request& r) {
        const std::string vfo = resolveVfo();
        switch (r.op) {
            case rig::Op::SetFreq: {
                if (control) {
                    const int res = zeesdr::Engine::tuneVfo(vfo, r.hz);
                    // Byte rule: RPRT 0 even when the tune is refused, with a notice saying why
                    if (res != zeesdr::Engine::OK)
                        publishNotice("A program asked for " + mhz(r.hz) + ", which the radio can't tune to now.");
                }
                return rig::reply(r.op, 0, "", 0, 0);
            }
            case rig::Op::GetFreq: {
                double hz = zeesdr::vfos().viewCenterHz.load();
                if (auto st = zeesdr::vfos().get(vfo)) hz += st->offsetHz;
                return rig::reply(r.op, hz, "", 0, 0);
            }
            case rig::Op::SetMode: {
                if (control && !vfo.empty() && zeesdr::settings().get(vfo, "mode")) {
                    zeesdr::settings().set(vfo, "mode", r.mode);
                    if (r.bandwidth > 0) zeesdr::settings().set(vfo, "bandwidth", static_cast<double>(r.bandwidth));
                }
                return rig::reply(r.op, 0, "", 0, 0);
            }
            case rig::Op::GetMode: {
                std::string mode = "RAW";
                if (!vfo.empty()) {
                    auto m = zeesdr::settings().get(vfo, "mode");
                    if (m && m->is_string()) {
                        const std::string zm = m->get<std::string>();  // kept alive: modeToRig returns a view into it
                        const auto rm = rig::modeToRig(zm);
                        if (!rm.empty()) mode = std::string(rm);
                    }
                }
                int bw = 0;
                if (auto st = zeesdr::vfos().get(vfo)) bw = static_cast<int>(st->bandwidthHz);
                return rig::reply(r.op, 0, mode, bw, 0);
            }
            case rig::Op::Start: {
                if (control) {
                    std::string err;
                    zeesdr::Engine::startSource(err);
                }
                return "";
            }
            case rig::Op::Stop: {
                if (control) zeesdr::Engine::stopSource();
                return "";
            }
            case rig::Op::RecorderStart:
            case rig::Op::RecorderStop: {
                if (recorderControl && zeesdr::settings().hasOwner("Recorder"))
                    zeesdr::settings().set("Recorder", r.op == rig::Op::RecorderStart ? "start" : "stop", json());
                return rig::reply(r.op, 0, "", 0, 0);
            }
            default: return rig::reply(r.op, 0, "", 0, 0);
        }
    }

    std::string name;
    bool instanceEnabled = true;
    bool ownerRegistered = false;
    bool testHooks = false;

    std::mutex mtx;  // guards vfoSetting, knownVfos, optionsPushed
    std::atomic<bool> enabled{ false }, allowLan{ false }, control{ true }, recorderControl{ false };
    std::atomic<int> port{ kDefaultPort };
    std::string vfoSetting;
    std::vector<std::string> knownVfos;
    bool optionsPushed = false;
    std::shared_ptr<Alive> alive;
    uint64_t vfoSub = 0;

    net::TcpListener listener;
    std::atomic<bool> moduleStop{ false };
    std::atomic<int> idleMs{ 300000 }, partialMs{ 30000 }, taskDelayMs{ 0 };

    std::thread coalescer;
    std::mutex coalesceMtx;
    std::condition_variable coalesceCv;
    std::atomic<bool> coalesceStop{ false };
    bool noticeDirty = false, clientsDirty = false;
    std::string pendingNotice;
    int pendingClients = 0;
};

MOD_EXPORT void _INIT_() {
    config.setPath(core::args["root"].s() + "/rigctl_server_config.json");
    config.load(json::object());
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new RigctlServerModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (RigctlServerModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
