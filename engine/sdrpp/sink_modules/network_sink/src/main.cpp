// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR: SDR++'s network sink ported to the headless engine (Phase 3c Task 15). It sends a receiver's sound to another
// program: as UDP datagrams to an address, or as a TCP byte stream to programs that connect. The ImGui menu and
// utils/networking.h go. Settings are descriptors (owner "sink.<stream>.Network"); sockets come from zeesdr_net. Off by
// default and on this computer only unless "Allow other computers" is on (Phase 3b Security baseline).
//
// Data path (ruling I7): the DSP handler converts to int16 into a buffer allocated up front and copies it into byte rings
// (zeesdr/net/byte_ring.h). It never blocks, allocates or makes a system call. Each TCP program has its own ring of one
// second, drained by its connection thread; UDP has one ring drained by the worker thread (ruling I6: UdpSender).
// A full ring drops its oldest sound (counted in the "droppedBytes" readout). A program that stops reading is
// disconnected once a send has made no progress for 3 s, with a notice; every end the server causes closes abortively.
// Data a program sends is read and thrown away (zeesdr/net/pump.h: bounded reads; sending goes on after a half-close).
//
// Lifetime: "sending" is cleared, then the handler is waited out (inFlight; both are sequentially consistent, so a
// handler either sees "sending" cleared or is waited for), then the listener and the worker are joined; only then are
// the rings rebuilt or freed.
#define NOMINMAX
#include <module.h>
#include <signal_path/signal_path.h>
#include <signal_path/sink.h>
#include <dsp/buffer/packer.h>
#include <dsp/convert/stereo_to_mono.h>
#include <dsp/sink/handler_sink.h>
#include <utils/flog.h>
#include <config.h>
#include <core.h>
#include <volk/volk.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <zeesdr/methods/method_registry.h>
#include <zeesdr/net/byte_ring.h>
#include <zeesdr/net/listener.h>
#include <zeesdr/net/policy.h>
#include <zeesdr/net/pump.h>
#include <zeesdr/net/udp_sender.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/telemetry/telemetry.h>

SDRPP_MOD_INFO{
    /* Name:            */ "network_sink",
    /* Description:     */ "Network sink module for SDR++",
    /* Author:          */ "Ryzerth",
    /* Version:         */ 0, 2, 0,  // ZeeSDR: 0.2 (headless)
    /* Max instances    */ 1
};

ConfigManager config;

namespace {

using nlohmann::json;
using zeesdr::SettingDescriptor;
using zeesdr::SettingType;
using zeesdr::Tier;
namespace net = zeesdr::net;
using namespace std::chrono;

constexpr const char* kGroup = "Send sound to another program";
constexpr int kDefaultPort = 7355;
constexpr int kMaxClients = 4;
constexpr int kFramesPerPacket = 512;  // upstream's packer size: one UDP datagram per packet
constexpr const char* kTurnOffFirst = "Turn the network output off before changing this.";
constexpr const char* kStalledNotice = "A program stopped reading, so ZeeSDR disconnected it.";
constexpr const char* kListenPortText = "Pick a port from 1024 to 65535 for programs to connect to.";

// Upstream's list: multiples of 12000 below 200 kHz and of 11025 below 192 kHz, sorted
std::vector<unsigned int> sampleRateList() {
    std::vector<unsigned int> r;
    for (unsigned int sr = 12000; sr < 200000; sr += 12000) r.push_back(sr);
    for (unsigned int sr = 11025; sr < 192000; sr += 11025) r.push_back(sr);
    std::sort(r.begin(), r.end());
    return r;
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

std::vector<SettingDescriptor> makeDescriptors() {
    std::vector<SettingDescriptor> out;
    auto enabled = base("enabled", "Turn on", SettingType::Bool);
    enabled.defaultValue = false;
    enabled.help = { "Sends this receiver's sound to another program over the network.",
                     "Programs such as decoders can take the sound from ZeeSDR this way instead of through a virtual audio "
                     "cable. With UDP, ZeeSDR sends to the address and port below; with TCP, programs connect to ZeeSDR.",
                     "The sound goes to the other program instead of the speakers while this output is chosen.",
                     "Turn it on when a decoder program is set up to receive the sound." };
    enabled.related = { "protocol", "port", "allowLan" };
    out.push_back(enabled);

    auto protocol = base("protocol", "How to send", SettingType::Enum);
    protocol.options = { { "udp", "Send packets (UDP)", "ZeeSDR sends the sound to one address and port." },
                         { "tcpServer", "Programs connect to ZeeSDR (TCP)", "Up to 4 programs connect to ZeeSDR's port." } };
    protocol.defaultValue = "udp";
    protocol.help = { "Whether ZeeSDR sends to a program, or programs connect to ZeeSDR.",
                      "UDP sends packets to the address and port you type; nothing waits for a slow program, but packets can "
                      "be lost. TCP lets up to 4 programs connect and receive the same sound.",
                      "Changes how the other program must be set up. It cannot be changed while the output is on.",
                      "Use what the other program expects. Most decoders that read network audio use UDP." };
    protocol.related = { "host", "port" };
    out.push_back(protocol);

    auto host = base("host", "Send to", SettingType::String);
    host.defaultValue = "127.0.0.1";
    host.visibleWhen = "protocol == 'udp'";
    host.help = { "The address of the computer running the other program. 127.0.0.1 means this computer.",
                  "Type an address such as 127.0.0.1 or localhost. Another computer's address only works when Allow other "
                  "computers is on; broadcast and multicast addresses are refused.",
                  "The sound packets go to this address. It cannot be changed while the output is on.",
                  "Only when the other program runs on another computer." };
    host.related = { "port", "allowLan" };
    out.push_back(host);

    auto port = base("port", "Port", SettingType::Int);
    port.min = 1;
    port.max = 65535;
    port.step = 1;
    port.defaultValue = kDefaultPort;
    port.help = { "The network port the sound goes to (UDP) or that programs connect to (TCP). Usually 7355.",
                  "A port is a number that tells programs on a computer apart. Both programs must use the same port. For "
                  "TCP it must be 1024 or higher.",
                  "Changes where the sound goes. It cannot be changed while the output is on.",
                  "Only if the other program uses another port, or 7355 is taken." };
    port.related = { "protocol", "enabled" };
    out.push_back(port);

    auto lan = base("allowLan", "Allow other computers", SettingType::Bool);
    lan.defaultValue = false;
    lan.help = { "Lets the sound go to other computers on your network, not just to programs on this computer.",
                 "There is no password: with TCP, anyone on your network could listen. Only turn this on at home or on "
                 "another network you trust. Windows may ask whether to allow ZeeSDR through the firewall: choose private "
                 "networks only.",
                 "Other computers can receive the sound. Turning it off stops sending to them at once.",
                 "Only when the program that takes the sound runs on another computer." };
    lan.related = { "enabled" };
    out.push_back(lan);

    auto stereo = base("stereo", "Stereo", SettingType::Bool);
    stereo.defaultValue = false;
    stereo.help = { "Sends left and right channels instead of one mono channel.",
                    "Mono is what most decoders expect. Stereo sends interleaved left and right samples.",
                    "Doubles the amount of data. Changing it while on restarts the output for a moment.",
                    "Only when the other program expects stereo, for example to record FM stereo broadcasts." };
    out.push_back(stereo);

    auto sr = base("sampleRate", "Sample rate", SettingType::Enum);
    sr.unit = "Hz";
    for (unsigned int r : sampleRateList()) sr.options.push_back({ std::to_string(r), std::to_string(r) + " Hz", "" });
    sr.defaultValue = "48000";
    sr.help = { "How many sound samples per second are sent. Samples are 16-bit signed integers.",
                "48000 suits most programs. Some decoders want a particular rate, such as 12000 or 22050.",
                "The other program must expect the same rate, or the sound plays at the wrong speed.",
                "Only when the other program asks for another rate." };
    out.push_back(sr);

    auto readout = [&](const char* key, const char* label, SettingType t, const char* help) {
        auto r = base(key, label, t);
        r.readOnly = true;
        r.help.shortText = help;
        out.push_back(r);
    };
    readout("status", "Status", SettingType::String, "Whether the output is on, and where the sound goes.");
    readout("clients", "Programs connected", SettingType::Int, "How many programs are connected now (TCP).");
    readout("address", "Address", SettingType::String, "The address programs connect to (TCP), such as 127.0.0.1:7355.");
    readout("notice", "Message", SettingType::String, "The last thing that went wrong, such as a program that stopped reading.");
    readout("droppedBytes", "Sound dropped", SettingType::Int, "Bytes of sound thrown away because the network or a program was too slow.");
    return out;
}

}  // namespace

class NetworkSink : SinkManager::Sink {
public:
    NetworkSink(SinkManager::Stream* stream, std::string streamName) : _stream(stream), _streamName(std::move(streamName)) {
        owner = "sink." + _streamName + ".Network";
        sampleRates = sampleRateList();
        loadConfig();

        netBuf.resize(STREAM_BUFFER_SIZE * 2);
        packer.init(_stream->sinkOut, kFramesPerPacket);
        s2m.init(&packer.out);
        monoSink.init(&s2m.out, monoHandler, this);
        stereoSink.init(&packer.out, stereoHandler, this);
        _stream->setSampleRate(sampleRate);

        ownerRegistered = zeesdr::settings().registerOwner(owner, makeDescriptors(),
                                                           [this](const std::string& k, json& v) { return onSetting(k, v); });
        if (!ownerRegistered) return;
        pushValues();
        zeesdr::methods().registerMethod(owner, "connections", [this](const json&, json& r) {
            json arr = json::array();
            for (const auto& c : listener.connections())
                arr.push_back({ { "peer", c.peer }, { "sinceMs", c.sinceMs }, { "bytesIn", c.bytesIn }, { "bytesOut", c.bytesOut } });
            r = { { "connections", arr } };
            return ZSE_OK;
        });
        zeesdr::methods().registerMethod(owner, "disconnectAll", [this](const json&, json&) {
            listener.cancelAll();  // only cancels; the connection threads end on their own
            return ZSE_OK;
        });
        publishOff();
        zeesdr::telemetry().publishNow(owner, "notice", "");
        zeesdr::telemetry().publishNow(owner, "clients", 0);
        zeesdr::telemetry().publishNow(owner, "droppedBytes", 0);
        // "enabled" as the user left it (a failure turns it off with the sentence). Ruling I2: started by itself with
        // "Allow other computers" on, it says so.
        if (enabled) {
            std::lock_guard<std::mutex> lk(mtx);
            restartAfterStopLocked();
            if (enabled && allowLan) zeesdr::telemetry().publishNow(owner, "notice", net::lanTurnedOnEarlierText());
            saveConfig();
        }
    }

    ~NetworkSink() {
        // No setting or method may reach a half-destroyed sink
        if (ownerRegistered) {
            zeesdr::settings().unregisterOwner(owner);
            zeesdr::methods().unregisterOwner(owner);
        }
        {
            std::lock_guard<std::mutex> lk(mtx);
            stopSendingLocked();
        }
        stop();
        if (ownerRegistered) zeesdr::telemetry().clearOwner(owner);
    }

    void start() {
        std::lock_guard<std::mutex> lk(runMtx);
        if (running) return;
        doStart();
        running = true;
    }

    void stop() {
        std::lock_guard<std::mutex> lk(runMtx);
        if (!running) return;
        doStop();
        running = false;
    }

    void menuHandler() {}  // ZeeSDR: settings descriptors instead of the ImGui menu

private:
    struct Slot {
        std::unique_ptr<net::ByteRing> ring;
        std::atomic<bool> active{ false };  // a connection drains this ring
        bool taken = false;                 // guarded by slotMtx
    };

    // ---- config: upstream's keys ("hostname", "port", "protocol" 0 TCP / 1 UDP, "sampleRate", "stereo", "listening"),
    // plus "allowLan". Wrong types fall back to the defaults. ----
    void loadConfig() {
        config.acquire();
        if (!config.conf.is_object()) config.conf = json::object();
        json& c = config.conf[_streamName];
        if (!c.is_object()) c = json::object();
        if (c.contains("hostname") && c["hostname"].is_string()) host = c["hostname"].get<std::string>().substr(0, 253);
        if (c.contains("port") && c["port"].is_number_integer()) {
            const long long p = c["port"].get<long long>();
            if (p >= 1 && p <= 65535) port = static_cast<int>(p);
        }
        if (c.contains("protocol") && c["protocol"].is_number_integer()) tcp = c["protocol"].get<long long>() == 0;
        if (c.contains("sampleRate") && c["sampleRate"].is_number()) {
            // Range-checked before the cast (M7): a hand-edited 1e300 or -1 must not reach static_cast
            const double r = c["sampleRate"].get<double>();
            if (std::isfinite(r) && r > 0 && r < 1e6) {
                const auto u = static_cast<unsigned int>(r);
                if (std::find(sampleRates.begin(), sampleRates.end(), u) != sampleRates.end()) sampleRate = u;
            }
        }
        auto flag = [&](const char* k, bool def) { return c.contains(k) && c[k].is_boolean() ? c[k].get<bool>() : def; };
        stereo = flag("stereo", false);
        enabled = flag("listening", false);
        allowLan = flag("allowLan", false);
        writeConfig(c);
        config.release(true);
    }
    void writeConfig(json& c) {
        c["hostname"] = host;
        c["port"] = port;
        c["protocol"] = tcp ? 0 : 1;
        c["sampleRate"] = static_cast<double>(sampleRate);
        c["stereo"] = stereo.load();
        c["listening"] = enabled.load();
        c["allowLan"] = allowLan.load();
    }
    void saveConfig() {
        config.acquire();
        writeConfig(config.conf[_streamName]);
        config.release(true);
    }
    void pushValues() {
        auto& s = zeesdr::settings();
        s.setFromModule(owner, "enabled", enabled.load());
        s.setFromModule(owner, "protocol", tcp ? "tcpServer" : "udp");
        s.setFromModule(owner, "host", host);
        s.setFromModule(owner, "port", port);
        s.setFromModule(owner, "allowLan", allowLan.load());
        s.setFromModule(owner, "stereo", stereo.load());
        s.setFromModule(owner, "sampleRate", std::to_string(sampleRate));
    }

    void publishOff() {
        zeesdr::telemetry().publishNow(owner, "status", net::statusOff());
        zeesdr::telemetry().publishNow(owner, "address", "");
    }

    // ---- start / stop sending (mtx held) ----
    size_t frameBytes() const { return stereo ? 4 : 2; }

    // "" on success, else the sentence. Never throws (I-2): an allocation or thread failure runs the stop path.
    std::string startSendingLocked() {
        try {
            return startSendingImplLocked();
        }
        catch (const std::exception& e) {
            flog::error("Network sink: couldn't start: {}", e.what());
            stopSendingLocked();
            return "ZeeSDR couldn't start the network output (out of memory or resources). Try again.";
        }
    }
    std::string startSendingImplLocked() {
        const size_t unit = frameBytes();
        const size_t oneSecond = static_cast<size_t>(sampleRate) * unit;
        packetBytes = static_cast<size_t>(kFramesPerPacket) * unit;
        if (tcp) {
            if (!net::portValid(port, 1024)) return kListenPortText;
            for (auto& s : slots) {
                s.ring = std::make_unique<net::ByteRing>(oneSecond, unit);
                s.active = false;
                s.taken = false;
            }
            net::ListenerLimits lim;
            lim.maxConnections = kMaxClients;
            lim.keepAlive = true;
            const auto st = listener.start(allowLan ? net::Scope::Network : net::Scope::ThisComputer, port, lim,
                                           [this](net::Connection& c) { handle(c); },
                                           [this](const std::string& n) { zeesdr::telemetry().publish(owner, "notice", n); });
            if (!st.ok) {
                for (auto& s : slots) s.ring.reset();
                return st.error;
            }
            zeesdr::telemetry().publishNow(owner, "status", allowLan ? net::statusNetwork(st.boundPort) : net::statusLocal(st.address));
            zeesdr::telemetry().publishNow(owner, "address", st.address);
        }
        else {
            const std::string err = udp.open(host, port, allowLan);
            if (!err.empty()) return err;
            udpRing = std::make_unique<net::ByteRing>(oneSecond, unit);
            // M7: the address actually used, and whether it is this computer
            zeesdr::telemetry().publishNow(owner, "status", "Sending to " + udp.destination() +
                                                                (udp.toThisComputer() ? " (this computer)." : " (another computer)."));
            zeesdr::telemetry().publishNow(owner, "address", "");
        }
        workerStop = false;
        worker = std::thread([this] { workerLoop(); });
        sending.store(true);
        return "";
    }

    void stopSendingLocked() {
        sending.store(false);
        while (inFlight.load() > 0) std::this_thread::yield();  // one handler call: a conversion and a few memcpys
        listener.stop();
        workerStop = true;
        if (worker.joinable()) worker.join();
        udp.close();
        udpRing.reset();
        for (auto& s : slots) {
            s.active = false;
            s.ring.reset();
        }
        zeesdr::telemetry().publish(owner, "clients", 0);
        publishOff();
    }

    // After a stop while "enabled": start again; a failure turns the output off with the sentence in "status".
    void restartAfterStopLocked() {
        const std::string err = startSendingLocked();
        if (!err.empty()) {
            enabled = false;
            zeesdr::settings().setFromModule(owner, "enabled", false);
            zeesdr::telemetry().publishNow(owner, "status", err);
        }
    }

    // The UDP sender (drains udpRing) and, in both modes, the droppedBytes readout every 500 ms.
    void workerLoop() {
        std::vector<uint8_t> pkt(packetBytes);
        auto lastReport = steady_clock::now();
        while (!workerStop) {
            bool sent = false;
            if (udpRing) {
                while (!workerStop) {
                    const size_t n = udpRing->pop(pkt.data(), pkt.size());
                    if (n == 0) break;
                    udp.send(pkt.data(), n);  // a full socket buffer drops the datagram
                    sent = true;
                }
            }
            const auto now = steady_clock::now();
            if (now - lastReport >= milliseconds(500)) {
                lastReport = now;
                uint64_t dropped = udpRing ? udpRing->droppedBytes() : 0;
                for (auto& s : slots)
                    if (s.ring) dropped += s.ring->droppedBytes();
                zeesdr::telemetry().publish(owner, "droppedBytes", dropped);
            }
            // M6: UDP drains every 5 ms; in TCP mode this thread only reports
            if (!sent) std::this_thread::sleep_for(udpRing ? milliseconds(5) : milliseconds(100));
        }
    }

    // ---- TCP connections ----
    void handle(net::Connection& conn) {
        Slot* slot = nullptr;
        {
            std::lock_guard<std::mutex> lk(slotMtx);
            for (auto& s : slots)
                if (!s.taken && s.ring) {
                    s.taken = true;
                    slot = &s;
                    break;
                }
        }
        if (!slot) {  // cannot happen: the listener admits at most kMaxClients
            conn.cancel();
            return;
        }
        // M8: the slot is released however this ends (also by an exception), and the connection is always ended
        // abortively by the server side (I-1: cancel() before the socket closes, so no TIME_WAIT blocks a rebind)
        struct Release {
            NetworkSink* self;
            Slot* slot;
            net::Connection& conn;
            ~Release() {
                slot->active.store(false);
                {
                    std::lock_guard<std::mutex> lk(self->slotMtx);
                    slot->taken = false;
                }
                conn.cancel();
                zeesdr::telemetry().publish(self->owner, "clients", std::max(0, self->listener.count() - 1));
            }
        } release{ this, slot, conn };
        slot->ring->clear();
        slot->active.store(true);
        zeesdr::telemetry().publish(owner, "clients", listener.count());
        if (net::pumpRing(*slot->ring, conn) == net::PumpEnd::Stalled) zeesdr::telemetry().publish(owner, "notice", kStalledNotice);
    }

    // ---- settings ----
    bool onSetting(const std::string& key, json& v) {
        std::lock_guard<std::mutex> lk(mtx);
        auto refuse = [](const std::string& why) {
            zeesdr::SettingsRegistry::rejectReason(why);
            return false;
        };
        if (key == "enabled") {
            const bool on = v.get<bool>();
            if (on == enabled) return true;
            if (on) {
                const std::string err = startSendingLocked();
                if (!err.empty()) {
                    zeesdr::telemetry().publishNow(owner, "status", err);
                    return refuse(err);  // ruling I9(g): a synchronous refusal; "enabled" never becomes true
                }
            }
            else stopSendingLocked();
            enabled = on;
        }
        else if (key == "protocol") {
            const bool t = v.get<std::string>() == "tcpServer";
            if (t != tcp && enabled) return refuse(kTurnOffFirst);
            tcp = t;
        }
        else if (key == "host") {
            const std::string h = v.get<std::string>();
            if (h != host && enabled) return refuse(kTurnOffFirst);
            if (h.size() > 253) return refuse("That address is too long.");
            for (unsigned char ch : h)
                if (ch < 0x20 || ch == 0x7F) return refuse("Type the address without spaces or control characters.");  // M7
            host = h;
        }
        else if (key == "port") {
            const int p = v.get<int>();
            if (p != port && enabled) return refuse(kTurnOffFirst);
            port = p;
        }
        else if (key == "allowLan") {
            const bool lan = v.get<bool>();
            if (lan != allowLan) {
                allowLan = lan;
                // Rebind, or check the address again, at once; connected programs are dropped
                if (enabled) {
                    stopSendingLocked();
                    restartAfterStopLocked();
                }
            }
        }
        else if (key == "stereo") {
            const bool st = v.get<bool>();
            if (st != stereo) {
                if (enabled) stopSendingLocked();
                stereo = st;
                {
                    // The DSP side switches between the mono and the stereo handler
                    std::lock_guard<std::mutex> rl(runMtx);
                    if (running) {
                        doStop();
                        doStart();
                    }
                }
                if (enabled) restartAfterStopLocked();  // the rings change frame size
            }
        }
        else if (key == "sampleRate") {
            unsigned int r = 0;
            try {
                r = static_cast<unsigned int>(std::stoul(v.get<std::string>()));
            }
            catch (const std::exception&) {
                return false;
            }
            if (std::find(sampleRates.begin(), sampleRates.end(), r) == sampleRates.end()) return false;
            if (r != sampleRate) {
                if (enabled) stopSendingLocked();
                sampleRate = r;
                _stream->setSampleRate(sampleRate);
                if (enabled) restartAfterStopLocked();  // the rings hold one second
            }
        }
        else return false;
        saveConfig();
        return true;
    }

    // ---- DSP (ruling I7: no blocking, no allocation, no system call) ----
    void doStart() {
        packer.start();
        if (stereo) stereoSink.start();
        else {
            s2m.start();
            monoSink.start();
        }
    }
    void doStop() {
        packer.stop();
        s2m.stop();
        monoSink.stop();
        stereoSink.stop();
    }

    void deliver(const float* samples, int values) {
        inFlight.fetch_add(1);
        if (sending.load()) {
            const int n = std::min(values, static_cast<int>(netBuf.size()));
            volk_32f_s32f_convert_16i(netBuf.data(), samples, 32768.0f, static_cast<unsigned int>(n));
            const auto* bytes = reinterpret_cast<const uint8_t*>(netBuf.data());
            const size_t len = static_cast<size_t>(n) * sizeof(int16_t);
            if (udpRing) udpRing->push(bytes, len);
            for (auto& s : slots)
                if (s.active.load()) s.ring->push(bytes, len);
        }
        inFlight.fetch_sub(1);
    }
    static void monoHandler(float* samples, int count, void* ctx) { static_cast<NetworkSink*>(ctx)->deliver(samples, count); }
    static void stereoHandler(dsp::stereo_t* samples, int count, void* ctx) {
        static_cast<NetworkSink*>(ctx)->deliver(reinterpret_cast<const float*>(samples), count * 2);
    }

    SinkManager::Stream* _stream;
    std::string _streamName, owner;
    bool ownerRegistered = false;
    dsp::buffer::Packer<dsp::stereo_t> packer;
    dsp::convert::StereoToMono s2m;
    dsp::sink::Handler<float> monoSink;
    dsp::sink::Handler<dsp::stereo_t> stereoSink;
    std::vector<int16_t> netBuf;  // allocated once (ruling I7)
    std::mutex runMtx;            // start/stop of the DSP side
    bool running = false;

    std::mutex mtx;  // settings and the sending state below (taken before runMtx)
    std::vector<unsigned int> sampleRates;
    std::string host = "127.0.0.1";
    int port = kDefaultPort;
    bool tcp = false;
    unsigned int sampleRate = 48000;
    std::atomic<bool> stereo{ false }, enabled{ false }, allowLan{ false };
    size_t packetBytes = 0;

    std::atomic<bool> sending{ false };
    std::atomic<int> inFlight{ 0 };
    std::unique_ptr<net::ByteRing> udpRing;
    net::UdpSender udp;
    std::array<Slot, kMaxClients> slots;
    std::mutex slotMtx;
    net::TcpListener listener;
    std::thread worker;
    std::atomic<bool> workerStop{ false };
};

class NetworkSinkModule : public ModuleManager::Instance {
public:
    NetworkSinkModule(std::string name) {
        this->name = name;
        provider.create = create_sink;
        provider.ctx = this;

        sigpath::sinkManager.registerSinkProvider("Network", provider);
    }

    ~NetworkSinkModule() {
        // Unregister sink, this will automatically stop and delete all instances of the network sink
        sigpath::sinkManager.unregisterSinkProvider("Network");
    }

    void postInit() {}

    void enable() {
        enabled = true;
    }

    void disable() {
        enabled = false;
    }

    bool isEnabled() {
        return enabled;
    }

private:
    static SinkManager::Sink* create_sink(SinkManager::Stream* stream, std::string streamName, void* ctx) {
        return (SinkManager::Sink*)(new NetworkSink(stream, streamName));
    }

    std::string name;
    bool enabled = true;
    SinkManager::SinkProvider provider;
};

MOD_EXPORT void _INIT_() {
    json def = json({});
    config.setPath(core::args["root"].s() + "/network_sink_config.json");
    config.load(def);
    // ZeeSDR: a config that is not a JSON object (hand-edited) starts over
    config.acquire();
    if (!config.conf.is_object()) config.conf = json::object();
    config.release(false);
    config.enableAutoSave();
}

MOD_EXPORT void* _CREATE_INSTANCE_(std::string name) {
    NetworkSinkModule* instance = new NetworkSinkModule(name);
    return instance;
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (NetworkSinkModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
