// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR: SDR++'s IQ exporter ported to the headless engine (Phase 3c Task 14). It sends the raw radio signal (IQ) to
// other programs: the whole band (baseband, iqFrontEnd.bindIQStream) or one channel through its own VFO, as TCP to
// programs that connect, TCP to a program ZeeSDR connects to, or UDP datagrams. The ImGui menu and utils/net.h go.
// Settings are descriptors (owner = the instance name, bundled instance "IQ Exporter"); sockets come from zeesdr_net.
// Off by default; this computer only unless "Allow other computers" is on (Phase 3b Security baseline). The wire format
// is upstream's: interleaved I/Q of the chosen sample type, little-endian, in packets of `packetSize` bytes.
//
// Nothing exists while off: the IQ stream is bound (or the VFO created, never selectable) only while sending.
// Data path (ruling I7): the DSP handler converts each packet once into a buffer allocated up front and copies it into
// byte rings (zeesdr/net/byte_ring.h, whole packets) without blocking, allocating or making a system call. Each TCP
// program has its own ring, limited to one second of signal and 8 MiB, drained by its connection thread; the TCP client
// mode has one ring drained by its connector thread; UDP has one ring drained by the worker thread (ruling I6:
// UdpSender). A full ring drops its oldest packets (`droppedBytes`). A program whose send makes no progress for 3 s is
// disconnected with a notice. Bytes a program sends are read and thrown away in reads of at most 4 KiB.
//
// Locks and threads: `mtx` guards the settings and the sending state; the API thread holds it in onSetting. Connection,
// connector and worker threads never take it. The connector (TCP client mode) turns the exporter off after a failure by
// posting an engine task that sets "enabled" to false. Stop order (engine.h hard rule): "sending" cleared, the handler
// waited out (inFlight), the DSP stopped and unbound, the listener, connector and worker joined, cancelEngineTasks.
#define NOMINMAX
#include <module.h>
#include <config.h>
#include <core.h>
#include <signal_path/signal_path.h>
#include <dsp/buffer/reshaper.h>
#include <dsp/sink/handler_sink.h>
#include <utils/flog.h>
#include <volk/volk.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <zeesdr/engine.h>
#include <zeesdr/methods/method_registry.h>
#include <zeesdr/net/byte_ring.h>
#include <zeesdr/net/listener.h>
#include <zeesdr/net/policy.h>
#include <zeesdr/net/pump.h>
#include <zeesdr/net/resolve.h>
#include <zeesdr/net/udp_sender.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/telemetry/telemetry.h>
#include <zeesdr/view/vfo_registry.h>

SDRPP_MOD_INFO{
    /* Name:            */ "iq_exporter",
    /* Description:     */ "Export raw IQ through TCP or UDP",
    /* Author:          */ "Ryzerth",
    /* Version:         */ 0, 2, 0,  // ZeeSDR: 0.2 (headless)
    /* Max instances    */ 1         // ZeeSDR: one exporter, "IQ Exporter" (upstream: any number)
};

ConfigManager config;

namespace {

using nlohmann::json;
using zeesdr::SettingDescriptor;
using zeesdr::SettingType;
using zeesdr::Tier;
namespace net = zeesdr::net;
using namespace std::chrono;

constexpr const char* kGroup = "Send the radio signal to another program";
constexpr int kDefaultPort = 1234;
constexpr int kMaxClients = 4;
constexpr size_t kMaxQueue = 8u << 20;  // 8 MiB per program
constexpr size_t kMaxPacket = 32768;
constexpr const char* kTurnOffFirst = "Turn the IQ exporter off before changing this.";
constexpr const char* kStalledNotice = "A program stopped reading, so ZeeSDR disconnected it.";
constexpr const char* kListenPortText = "Pick a port from 1024 to 65535 for programs to connect to.";

enum class Proto { TcpServer, TcpClient, Udp };

// Upstream's VFO sample rates
std::vector<int> vfoRateList() {
    std::vector<int> r;
    for (int i = 3000; i <= 192000; i <<= 1) r.push_back(i);
    for (int i = 250000; i < 1000000; i += 250000) r.push_back(i);
    for (int i = 1000000; i < 10000000; i += 500000) r.push_back(i);
    for (int i = 10000000; i <= 100000000; i += 5000000) r.push_back(i);
    return r;
}
std::vector<int> packetSizeList() {
    std::vector<int> r;
    for (int i = 8; i <= 32768; i <<= 1) r.push_back(i);
    return r;
}
std::string rateLabel(double sr) {
    char b[64];
    if (sr >= 1e6) std::snprintf(b, sizeof b, "%.1f MS/s", sr / 1e6);
    else if (sr >= 1e3) std::snprintf(b, sizeof b, "%.1f kS/s", sr / 1e3);
    else std::snprintf(b, sizeof b, "%.0f S/s", sr);
    return b;
}
// Bytes per IQ sample (I and Q) of a sample type
size_t sampleBytes(const std::string& t) {
    if (t == "int8") return 2;
    if (t == "int32") return 8;
    if (t == "float32") return 8;
    return 4;  // int16
}
// Upstream's config strings
const char* protoKey(Proto p) { return p == Proto::TcpServer ? "TCP (Server)" : p == Proto::TcpClient ? "TCP (Client)" : "UDP"; }
const char* protoValue(Proto p) { return p == Proto::TcpServer ? "tcpServer" : p == Proto::TcpClient ? "tcpClient" : "udp"; }
const char* typeKey(const std::string& t) { return t == "int8" ? "Int8" : t == "int32" ? "Int32" : t == "float32" ? "Float32" : "Int16"; }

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
    enabled.help = { "Sends the raw radio signal (IQ samples) to another program over the network.",
                     "Programs that decode signals themselves can take the radio signal from ZeeSDR this way. With "
                     "'Programs connect to ZeeSDR', up to 4 programs connect to the port; with the other choices ZeeSDR "
                     "sends to the address and port below.",
                     "The signal is sent while this is on. The whole band can be several megabytes per second.",
                     "Turn it on when the other program is set up to receive the signal." };
    enabled.related = { "protocol", "port", "allowLan" };
    out.push_back(enabled);

    auto mode = base("mode", "What to send", SettingType::Enum);
    mode.options = { { "baseband", "The whole band (raw radio signal, IQ)", "Everything the radio receives, at its sample rate." },
                     { "vfo", "One channel, with its own VFO", "A slice of the band around its own tuning marker." } };
    mode.defaultValue = "baseband";
    mode.help = { "Whether to send everything the radio receives, or one channel.",
                  "The whole band is everything shown in the spectrum. One channel gets its own tuning marker (VFO) "
                  "that you place on the signal, and is sent at the channel sample rate below.",
                  "Changes what the other program receives. It cannot be changed while on.",
                  "Use one channel when the other program needs just one signal, to save bandwidth." };
    mode.related = { "vfoSampleRate" };
    out.push_back(mode);

    auto vsr = base("vfoSampleRate", "Channel sample rate", SettingType::Enum);
    for (int r : vfoRateList()) vsr.options.push_back({ std::to_string(r), rateLabel(r), "" });
    vsr.defaultValue = "1000000";
    vsr.visibleWhen = "mode == 'vfo'";
    vsr.help = { "How wide the channel is, as IQ samples per second.",
                 "The channel's width equals its sample rate. It must not be higher than the radio's own sample rate.",
                 "A higher rate sends a wider slice and more data.",
                 "Pick what the other program expects." };
    vsr.related = { "mode" };
    out.push_back(vsr);

    auto protocol = base("protocol", "How to send", SettingType::Enum);
    protocol.options = { { "tcpServer", "Programs connect to ZeeSDR (TCP)", "Up to 4 programs connect to ZeeSDR's port." },
                         { "tcpClient", "ZeeSDR connects to a program (TCP)", "ZeeSDR connects to the address and port below." },
                         { "udp", "Send packets (UDP)", "ZeeSDR sends packets to the address and port below." } };
    protocol.defaultValue = "tcpServer";
    protocol.help = { "Whether programs connect to ZeeSDR, ZeeSDR connects to a program, or ZeeSDR sends packets.",
                      "TCP delivers every byte in order; UDP never waits for a slow program but can lose packets.",
                      "Changes how the other program must be set up. It cannot be changed while on.",
                      "Use what the other program expects." };
    protocol.related = { "host", "port" };
    out.push_back(protocol);

    auto host = base("host", "Send to", SettingType::String);
    host.defaultValue = "127.0.0.1";
    host.visibleWhen = "protocol != 'tcpServer'";
    host.help = { "The address of the computer running the other program. 127.0.0.1 means this computer.",
                  "Type an address such as 127.0.0.1 or localhost. Another computer's address only works when Allow other "
                  "computers is on; broadcast and multicast addresses are refused.",
                  "The signal goes to this address. It cannot be changed while on.",
                  "Only when the other program runs on another computer." };
    host.related = { "port", "allowLan" };
    out.push_back(host);

    auto port = base("port", "Port", SettingType::Int);
    port.min = 1;
    port.max = 65535;
    port.step = 1;
    port.defaultValue = kDefaultPort;
    port.help = { "The network port of the connection. Usually 1234.",
                  "A port is a number that tells programs on a computer apart. Both programs must use the same port. When "
                  "programs connect to ZeeSDR it must be 1024 or higher.",
                  "Changes where the signal goes. It cannot be changed while on.",
                  "Only if the other program uses another port, or 1234 is taken." };
    port.related = { "protocol", "enabled" };
    out.push_back(port);

    auto lan = base("allowLan", "Allow other computers", SettingType::Bool);
    lan.defaultValue = false;
    lan.help = { "Lets the signal go to other computers on your network, not just to programs on this computer.",
                 "There is no password: anyone on your network could receive the radio signal. Only turn this on at home "
                 "or on another network you trust. Windows may ask whether to allow ZeeSDR through the firewall: choose "
                 "private networks only.",
                 "Other computers can receive the signal. Turning it off disconnects them at once.",
                 "Only when the program that takes the signal runs on another computer." };
    lan.related = { "enabled" };
    out.push_back(lan);

    auto type = base("sampleType", "Sample type", SettingType::Enum);
    type.options = { { "int8", "8-bit integers", "Smallest; enough for an RTL-SDR." },
                     { "int16", "16-bit integers", "The usual choice." },
                     { "int32", "32-bit integers", "" },
                     { "float32", "32-bit floating point", "What SDR++ uses inside; the largest." } };
    type.defaultValue = "int16";
    type.help = { "How each I and Q value is written.",
                  "Values are little-endian; I and Q alternate. Integers are scaled so that full scale is the largest value.",
                  "Larger types send more data. Changing it while on restarts the output for a moment.",
                  "Pick what the other program expects." };
    out.push_back(type);

    auto pkt = base("packetSize", "Packet size", SettingType::Enum);
    for (int s : packetSizeList()) pkt.options.push_back({ std::to_string(s), std::to_string(s) + " bytes", "" });
    pkt.defaultValue = "1024";
    pkt.help = { "How many bytes are sent at a time (one UDP packet).",
                 "Small packets lower the delay; large ones lower the overhead. UDP packets above about 1400 bytes may be "
                 "split by the network.",
                 "Changing it while on restarts the output for a moment.",
                 "Only when the other program asks for a particular size." };
    out.push_back(pkt);

    auto readout = [&](const char* key, const char* label, SettingType t, const char* help) {
        auto r = base(key, label, t);
        r.readOnly = true;
        r.help.shortText = help;
        out.push_back(r);
    };
    readout("status", "Status", SettingType::String, "Whether the exporter is on, and where the signal goes.");
    readout("clients", "Programs connected", SettingType::Int, "How many programs are connected now.");
    readout("address", "Address", SettingType::String, "The address programs connect to, such as 127.0.0.1:1234.");
    readout("notice", "Message", SettingType::String, "The last thing that went wrong, such as a program that stopped reading.");
    readout("bytesPerSecond", "Data rate", SettingType::Int, "How many bytes per second the signal needs at the current settings.");
    readout("droppedBytes", "Data dropped", SettingType::Int, "Bytes of signal thrown away because the network or a program was too slow.");
    return out;
}

}  // namespace

class IQExporterModule : public ModuleManager::Instance {
public:
    IQExporterModule(std::string instanceName) : name(std::move(instanceName)) {
        vfoRates = vfoRateList();
        packetSizes = packetSizeList();
        config.acquire();
        loadConfigLocked(config.conf);
        config.release(true);

        buffer.resize(kMaxPacket);
        reshape.init(&iqStream, static_cast<int>(packetSize / sampleBytes(sampleType)), 0);
        handler.init(&reshape.out, dataHandler, this);

        ownerRegistered = zeesdr::settings().registerOwner(name, makeDescriptors(),
                                                           [this](const std::string& k, json& v) { return onSetting(k, v); });
        if (!ownerRegistered) return;
        pushValues();
        zeesdr::methods().registerMethod(name, "connections", [this](const json&, json& r) {
            json arr = json::array();
            for (const auto& c : listener.connections())
                arr.push_back({ { "peer", c.peer }, { "sinceMs", c.sinceMs }, { "bytesIn", c.bytesIn }, { "bytesOut", c.bytesOut } });
            {
                std::lock_guard<std::mutex> lk(clientMtx);
                if (clientConn) {
                    const auto c = clientConn->info();
                    arr.push_back({ { "peer", c.peer }, { "sinceMs", c.sinceMs }, { "bytesIn", c.bytesIn }, { "bytesOut", c.bytesOut } });
                }
            }
            r = { { "connections", arr } };
            return ZSE_OK;
        });
        zeesdr::methods().registerMethod(name, "disconnectAll", [this](const json&, json&) {
            listener.cancelAll();  // only cancels; the connection threads end on their own
            std::lock_guard<std::mutex> lk(clientMtx);
            if (clientConn) clientConn->cancel();
            return ZSE_OK;
        });
        zeesdr::methods().registerMethod(name, "estimate", [this](const json&, json& r) {
            const double bps = currentBytesPerSecond();
            r = { { "bytesPerSecond", static_cast<long long>(bps) }, { "text", net::bandwidthText(bps) } };
            return ZSE_OK;
        });
        publishOff();
        zeesdr::telemetry().publishNow(name, "notice", "");
        zeesdr::telemetry().publishNow(name, "clients", 0);
        zeesdr::telemetry().publishNow(name, "droppedBytes", 0);
        zeesdr::telemetry().publishNow(name, "bytesPerSecond", static_cast<long long>(currentBytesPerSecond()));
    }

    ~IQExporterModule() {
        if (ownerRegistered) {
            zeesdr::settings().unregisterOwner(name);
            {
                std::lock_guard<std::mutex> lk(mtx);
                stopSendingLocked();  // joins the connector (the only poster) ...
            }
            zeesdr::methods().unregisterOwner(name);  // ... then cancels (engine.h hard rule)
            zeesdr::cancelEngineTasks(name);
            zeesdr::telemetry().clearOwner(name);
        }
    }

    void postInit() {
        // "enabled" as the user left it (a failure turns it off with the sentence)
        std::lock_guard<std::mutex> lk(mtx);
        if (ownerRegistered && enabled && instanceEnabled) autoStartLocked();
    }
    void enable() {
        std::lock_guard<std::mutex> lk(mtx);
        if (instanceEnabled) return;
        instanceEnabled = true;
        if (ownerRegistered && enabled) autoStartLocked();
    }
    void disable() {
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (!instanceEnabled) return;
            stopSendingLocked();
            instanceEnabled = false;
        }
        zeesdr::cancelEngineTasks(name);
    }
    bool isEnabled() { return instanceEnabled; }

private:
    struct Slot {
        std::unique_ptr<net::ByteRing> ring;  // allocated by the first connection that uses the slot; freed on stop
        std::atomic<bool> active{ false };
        bool taken = false;  // guarded by slotMtx
    };

    // ---- config: upstream's keys ("mode" "Baseband"/"VFO", "samplerate", "protocol" "TCP (Server)"/..., "sampleType"
    // "Int8"/..., "packetSize", "host", "port", "running"), plus "allowLan". Unknown values fall back to the defaults. ----
    void loadConfigLocked(json& all) {
        if (!all.is_object()) all = json::object();
        json& c = all[name];
        if (!c.is_object()) c = json::object();
        auto str = [&](const char* k) { return c.contains(k) && c[k].is_string() ? c[k].get<std::string>() : std::string(); };
        vfoMode = str("mode") == "VFO";
        if (c.contains("samplerate") && c["samplerate"].is_number_integer()) {
            const long long r = c["samplerate"].get<long long>();
            if (std::find(vfoRates.begin(), vfoRates.end(), r) != vfoRates.end()) vfoRate = static_cast<int>(r);
        }
        const std::string p = str("protocol");
        proto = p == "TCP (Client)" ? Proto::TcpClient : p == "UDP" ? Proto::Udp : Proto::TcpServer;
        const std::string t = str("sampleType");
        sampleType = t == "Int8" ? "int8" : t == "Int32" ? "int32" : t == "Float32" ? "float32" : "int16";
        if (c.contains("packetSize") && c["packetSize"].is_number_integer()) {
            const long long s = c["packetSize"].get<long long>();
            if (std::find(packetSizes.begin(), packetSizes.end(), s) != packetSizes.end()) packetSize = static_cast<size_t>(s);
        }
        if (const std::string h = str("host"); !h.empty() && h.size() <= 253) host = h;
        if (c.contains("port") && c["port"].is_number_integer()) {
            const long long v = c["port"].get<long long>();
            if (v >= 1 && v <= 65535) port = static_cast<int>(v);
        }
        enabled = c.contains("running") && c["running"].is_boolean() && c["running"].get<bool>();
        allowLan = c.contains("allowLan") && c["allowLan"].is_boolean() && c["allowLan"].get<bool>();
        writeConfigLocked(c);
    }
    void writeConfigLocked(json& c) {
        c["mode"] = vfoMode ? "VFO" : "Baseband";
        c["samplerate"] = vfoRate;
        c["protocol"] = protoKey(proto);
        c["sampleType"] = typeKey(sampleType);
        c["packetSize"] = packetSize;
        c["host"] = host;
        c["port"] = port;
        c["running"] = enabled.load();
        c["allowLan"] = allowLan.load();
    }
    void saveConfig() {
        config.acquire();
        writeConfigLocked(config.conf[name]);
        config.release(true);
    }
    void pushValues() {
        auto& s = zeesdr::settings();
        s.setFromModule(name, "enabled", enabled.load());
        s.setFromModule(name, "mode", vfoMode ? "vfo" : "baseband");
        s.setFromModule(name, "vfoSampleRate", std::to_string(vfoRate));
        s.setFromModule(name, "protocol", protoValue(proto));
        s.setFromModule(name, "host", host);
        s.setFromModule(name, "port", port);
        s.setFromModule(name, "allowLan", allowLan.load());
        s.setFromModule(name, "sampleType", sampleType);
        s.setFromModule(name, "packetSize", std::to_string(packetSize));
    }
    void publishOff() {
        zeesdr::telemetry().publishNow(name, "status", net::statusOff());
        zeesdr::telemetry().publishNow(name, "address", "");
    }

    double signalRate() const { return vfoMode ? static_cast<double>(vfoRate) : sigpath::iqFrontEnd.getSampleRate(); }
    double currentBytesPerSecond() const { return std::max(0.0, signalRate()) * static_cast<double>(sampleBytes(sampleType)); }
    // One second of signal, at most 8 MiB, at least 4 packets; whole packets
    size_t queueLimit() const {
        const size_t oneSecond = static_cast<size_t>(currentBytesPerSecond());
        return std::clamp(oneSecond, 4 * packetSize, kMaxQueue);
    }

    // ---- start / stop (mtx held) ----
    // "" on success, else the sentence. Never throws: an allocation or thread failure runs the stop path.
    std::string startSendingLocked() {
        try {
            return startSendingImplLocked();
        }
        catch (const std::exception& e) {
            flog::error("IQ exporter: couldn't start: {}", e.what());
            stopSendingLocked();
            return "ZeeSDR couldn't start the IQ exporter (out of memory or resources). Try again.";
        }
    }
    // Started by itself (at launch, or the module turned on again): ruling I2 says so when other computers can connect
    void autoStartLocked() {
        restartAfterStopLocked();
        if (enabled && allowLan) zeesdr::telemetry().publishNow(name, "notice", net::lanTurnedOnEarlierText());
    }
    std::string startSendingImplLocked() {
        const std::string hp = host + ":" + std::to_string(port);
        sendingGen++;
        if (proto == Proto::TcpServer) {
            if (!net::portValid(port, 1024)) return kListenPortText;
            for (auto& s : slots) {
                s.active = false;
                s.taken = false;
            }
            net::ListenerLimits lim;
            lim.maxConnections = kMaxClients;
            lim.keepAlive = true;
            const auto st = listener.start(allowLan ? net::Scope::Network : net::Scope::ThisComputer, port, lim,
                                           [this](net::Connection& c) { handle(c); },
                                           [this](const std::string& n) { zeesdr::telemetry().publish(name, "notice", n); });
            if (!st.ok) return st.error;
            zeesdr::telemetry().publishNow(name, "status", allowLan ? net::statusNetwork(st.boundPort) : net::statusLocal(st.address));
            zeesdr::telemetry().publishNow(name, "address", st.address);
        }
        else if (proto == Proto::Udp) {
            const std::string err = udp.open(host, port, allowLan);
            if (!err.empty()) return err;
            mainRing = std::make_unique<net::ByteRing>(kMaxQueue, packetSize);
            mainRing->setLimit(queueLimit());
            zeesdr::telemetry().publishNow(name, "status", "Sending to " + udp.destination() + (udp.toThisComputer() ? " (this computer)." : " (another computer)."));
            zeesdr::telemetry().publishNow(name, "address", "");
        }
        else {
            // The address is judged now (a refusal is synchronous); the lookup and the connect run on the connector
            if (std::string p = net::destinationProblem(host, allowLan); !p.empty()) return p;
            if (!net::portValid(port, 1)) return "Pick a port from 1 to 65535.";
            mainRing = std::make_unique<net::ByteRing>(kMaxQueue, packetSize);
            mainRing->setLimit(queueLimit());
            connectorStop = false;
            const uint64_t gen = sendingGen;
            connector = std::thread([this, gen, h = host, p = port, lan = allowLan.load()] { connectorLoop(gen, h, p, lan); });
            zeesdr::telemetry().publishNow(name, "status", "Connecting to " + hp + "\xE2\x80\xA6");
            zeesdr::telemetry().publishNow(name, "address", "");
        }

        // DSP: bind the IQ stream or create the VFO (nothing exists while off)
        const int keep = static_cast<int>(packetSize / sampleBytes(sampleType));
        reshape.setKeep(keep);
        if (vfoMode) {
            vfo = sigpath::vfoManager.createVFO(name, zeesdr::VfoRef::Center, 0, vfoRate, vfoRate, vfoRate, vfoRate, true, false);
            if (!vfo) {
                stopNetworkLocked();
                return "The IQ exporter couldn't add its channel: another receiver already uses its name.";
            }
            reshape.setInput(vfo->output);
        }
        else {
            sigpath::iqFrontEnd.bindIQStream(&iqStream);
            streamBound = true;
            reshape.setInput(&iqStream);
        }
        udpMode = proto == Proto::Udp;
        sampleBytesNow = sampleBytes(sampleType);
        typeNow = sampleType == "int8" ? 0 : sampleType == "int16" ? 1 : sampleType == "int32" ? 2 : 3;
        workerStop = false;
        worker = std::thread([this] { workerLoop(); });
        sending.store(true);
        reshape.start();
        handler.start();
        return "";
    }

    void stopNetworkLocked() {
        listener.stop();
        connectorStop = true;
        {
            std::lock_guard<std::mutex> lk(clientMtx);
            if (clientConn) clientConn->cancel();
        }
        if (connector.joinable()) connector.join();
        {
            std::lock_guard<std::mutex> lk(clientMtx);
            clientConn.reset();
        }
        workerStop = true;
        if (worker.joinable()) worker.join();
        udp.close();
    }

    void stopSendingLocked() {
        sending.store(false);
        while (inFlight.load() > 0) std::this_thread::yield();  // one handler call: a conversion and a few memcpys
        reshape.stop();
        handler.stop();
        if (vfo) {
            sigpath::vfoManager.deleteVFO(vfo);
            vfo = nullptr;
        }
        if (streamBound) {
            sigpath::iqFrontEnd.unbindIQStream(&iqStream);
            streamBound = false;
        }
        reshape.setInput(&iqStream);
        stopNetworkLocked();
        mainRing.reset();
        for (auto& s : slots) {
            s.active = false;
            s.ring.reset();
        }
        sendingGen++;  // a turn-off task posted by the old connector does nothing
        zeesdr::telemetry().publish(name, "clients", 0);
        publishOff();
    }

    // After a stop while "enabled": start again; a failure turns the exporter off with the sentence in "status".
    void restartAfterStopLocked() {
        const std::string err = startSendingLocked();
        if (!err.empty()) {
            enabled = false;
            zeesdr::settings().setFromModule(name, "enabled", false);
            zeesdr::telemetry().publishNow(name, "status", err);
            saveConfig();
        }
    }

    // The UDP sender (drains mainRing), and in every mode the readouts and the queue limit every 500 ms.
    void workerLoop() {
        std::vector<uint8_t> pkt(packetSize);
        auto lastReport = steady_clock::now() - seconds(1);
        while (!workerStop) {
            bool sent = false;
            if (proto == Proto::Udp && mainRing) {
                while (!workerStop) {
                    const size_t n = mainRing->pop(pkt.data(), pkt.size());
                    if (n == 0) break;
                    udp.send(pkt.data(), n);  // a full socket buffer drops the datagram
                    sent = true;
                }
            }
            const auto now = steady_clock::now();
            if (now - lastReport >= milliseconds(500)) {
                lastReport = now;
                const size_t limit = queueLimit();  // follows the radio's sample rate
                uint64_t dropped = 0;
                if (mainRing) {
                    mainRing->setLimit(limit);
                    dropped += mainRing->droppedBytes();
                }
                {
                    std::lock_guard<std::mutex> lk(slotMtx);
                    for (auto& s : slots)
                        if (s.ring) {
                            s.ring->setLimit(limit);
                            dropped += s.ring->droppedBytes();
                        }
                }
                zeesdr::telemetry().publish(name, "droppedBytes", dropped);
                zeesdr::telemetry().publish(name, "bytesPerSecond", static_cast<long long>(currentBytesPerSecond()));
            }
            // UDP drains every 5 ms; otherwise this thread only reports
            if (!sent) std::this_thread::sleep_for(proto == Proto::Udp ? milliseconds(5) : milliseconds(100));
        }
    }

    // ---- TCP server connections ----
    void handle(net::Connection& conn) {
        Slot* slot = nullptr;
        {
            std::lock_guard<std::mutex> lk(slotMtx);
            for (auto& s : slots)
                if (!s.taken) {
                    // Allocated here, on the connection's thread (never the DSP's), and kept until the exporter stops
                    try {
                        if (!s.ring) s.ring = std::make_unique<net::ByteRing>(kMaxQueue, packetSize);
                    }
                    catch (const std::bad_alloc&) {
                        break;
                    }
                    s.ring->setLimit(queueLimit());
                    s.taken = true;
                    slot = &s;
                    break;
                }
        }
        if (!slot) {  // out of memory (the listener admits at most kMaxClients)
            conn.cancel();
            return;
        }
        // The slot is released however this ends, and the server always ends the connection abortively (ruling I1)
        struct Release {
            IQExporterModule* self;
            Slot* slot;
            net::Connection& conn;
            ~Release() {
                slot->active.store(false);
                {
                    std::lock_guard<std::mutex> lk(self->slotMtx);
                    slot->taken = false;
                }
                conn.cancel();
                zeesdr::telemetry().publish(self->name, "clients", std::max(0, self->listener.count() - 1));
            }
        } release{ this, slot, conn };
        slot->ring->clear();
        slot->active.store(true);
        zeesdr::telemetry().publish(name, "clients", listener.count());
        if (net::pumpRing(*slot->ring, conn) == net::PumpEnd::Stalled) zeesdr::telemetry().publish(name, "notice", kStalledNotice);
    }

    // ---- TCP client: connect (bounded), then send until the connection ends ----
    void connectorLoop(uint64_t gen, std::string h, int p, bool lan) {
        const std::string hp = h + ":" + std::to_string(p);
        net::Connected c = net::connectTcp(h, p, lan, &connectorStop);
        if (connectorStop) return;
        if (!c.conn) return turnOffLater(gen, c.error);
        {
            std::lock_guard<std::mutex> lk(clientMtx);
            clientConn = c.conn;
        }
        zeesdr::telemetry().publishNow(name, "status", "Connected to " + hp + ".");
        zeesdr::telemetry().publish(name, "clients", 1);
        mainRing->clear();
        clientActive.store(true);
        const bool stalled = net::pumpRing(*mainRing, *c.conn, &connectorStop) == net::PumpEnd::Stalled;
        clientActive.store(false);
        c.conn->cancel();  // the server's end is abortive (ruling I1)
        zeesdr::telemetry().publish(name, "clients", 0);
        if (connectorStop) return;
        if (stalled) zeesdr::telemetry().publish(name, "notice", kStalledNotice);
        turnOffLater(gen, "Lost the connection to " + hp + ". Turn it off and on to try again.");
    }
    // From the connector: "enabled" goes back to false on the engine task thread (never from here: the API thread may
    // be joining this thread while holding mtx), then the sentence goes to "status".
    void turnOffLater(uint64_t gen, std::string why) {
        zeesdr::telemetry().publishNow(name, "status", why);
        zeesdr::postEngineTask(name, [this, gen, why] {
            {
                std::lock_guard<std::mutex> lk(mtx);
                if (gen != sendingGen || !enabled) return;
            }
            zeesdr::settings().set(name, "enabled", false);
            zeesdr::telemetry().publishNow(name, "status", why);
        });
    }

    // ---- settings ----
    bool onSetting(const std::string& key, json& v) {
        std::lock_guard<std::mutex> lk(mtx);
        auto refuse = [](const std::string& why) {
            zeesdr::SettingsRegistry::rejectReason(why);
            return false;
        };
        const bool on = enabled && sending.load();
        if (key == "enabled") {
            const bool want = v.get<bool>();
            if (want == enabled) return true;
            if (want) {
                if (!instanceEnabled) return refuse("The IQ exporter is turned off in the module list.");
                const std::string err = startSendingLocked();
                if (!err.empty()) {
                    zeesdr::telemetry().publishNow(name, "status", err);
                    return refuse(err);  // ruling I9(g): a synchronous refusal; "enabled" never becomes true
                }
            }
            else stopSendingLocked();
            enabled = want;
        }
        else if (key == "mode") {
            const bool m = v.get<std::string>() == "vfo";
            if (m != vfoMode && on) return refuse(kTurnOffFirst);
            vfoMode = m;
        }
        else if (key == "protocol") {
            const std::string s = v.get<std::string>();
            const Proto pr = s == "tcpClient" ? Proto::TcpClient : s == "udp" ? Proto::Udp : Proto::TcpServer;
            if (pr != proto && on) return refuse(kTurnOffFirst);
            proto = pr;
        }
        else if (key == "host") {
            const std::string h = v.get<std::string>();
            if (h != host && on) return refuse(kTurnOffFirst);
            if (h.size() > 253) return refuse("That address is too long.");
            for (unsigned char ch : h)
                if (ch < 0x20 || ch == 0x7F) return refuse("Type the address without spaces or control characters.");
            host = h;
        }
        else if (key == "port") {
            const int p = v.get<int>();
            if (p != port && on) return refuse(kTurnOffFirst);
            port = p;
        }
        else if (key == "allowLan") {
            const bool lan = v.get<bool>();
            if (lan != allowLan) {
                allowLan = lan;
                if (on) {
                    stopSendingLocked();
                    restartAfterStopLocked();  // rebind or check the address again at once; programs are dropped
                }
            }
        }
        else if (key == "vfoSampleRate" || key == "sampleType" || key == "packetSize") {
            const std::string s = v.get<std::string>();
            if (key == "sampleType") {
                if (s == sampleType) return true;
            }
            else {
                long long n = 0;
                try {
                    n = std::stoll(s);
                }
                catch (const std::exception&) {
                    return false;
                }
                if (key == "vfoSampleRate" && n == vfoRate) return true;
                if (key == "packetSize" && static_cast<size_t>(n) == packetSize) return true;
            }
            // Packets change shape: restart the output for a moment
            if (on) stopSendingLocked();
            if (key == "sampleType") sampleType = s;
            else if (key == "vfoSampleRate") vfoRate = std::stoi(s);
            else packetSize = static_cast<size_t>(std::stoll(s));
            if (on) restartAfterStopLocked();
            zeesdr::telemetry().publish(name, "bytesPerSecond", static_cast<long long>(currentBytesPerSecond()));
        }
        else return false;
        if (key == "mode") zeesdr::telemetry().publish(name, "bytesPerSecond", static_cast<long long>(currentBytesPerSecond()));
        saveConfig();
        return true;
    }

    // ---- DSP (ruling I7: no blocking, no allocation, no system call) ----
    static void dataHandler(dsp::complex_t* data, int count, void* ctx) {
        auto* self = static_cast<IQExporterModule*>(ctx);
        self->inFlight.fetch_add(1);
        if (self->sending.load()) self->deliver(data, count);
        self->inFlight.fetch_sub(1);
    }
    void deliver(const dsp::complex_t* data, int count) {
        const int values = std::min(count * 2, static_cast<int>(kMaxPacket / (sampleBytesNow / 2)));
        const uint8_t* bytes = buffer.data();
        switch (typeNow) {
            case 0: volk_32f_s32f_convert_8i(reinterpret_cast<int8_t*>(buffer.data()), reinterpret_cast<const float*>(data), 128.0f, values); break;
            case 1: volk_32f_s32f_convert_16i(reinterpret_cast<int16_t*>(buffer.data()), reinterpret_cast<const float*>(data), 32768.0f, values); break;
            case 2: volk_32f_s32f_convert_32i(reinterpret_cast<int32_t*>(buffer.data()), reinterpret_cast<const float*>(data), 2147483647.0f, values); break;
            default: bytes = reinterpret_cast<const uint8_t*>(data); break;
        }
        const size_t len = static_cast<size_t>(values) * (sampleBytesNow / 2);
        if (mainRing && (udpMode.load() || clientActive.load())) mainRing->push(bytes, len);
        for (auto& s : slots)
            if (s.active.load()) s.ring->push(bytes, len);
    }

    std::string name;
    bool ownerRegistered = false;
    std::atomic<bool> instanceEnabled{ true };

    std::mutex mtx;  // settings and the sending state
    std::vector<int> vfoRates, packetSizes;
    bool vfoMode = false;
    int vfoRate = 1000000;
    Proto proto = Proto::TcpServer;
    std::string sampleType = "int16";
    size_t packetSize = 1024;
    std::string host = "127.0.0.1";
    int port = kDefaultPort;
    std::atomic<bool> enabled{ false }, allowLan{ false };
    uint64_t sendingGen = 0;  // guarded by mtx

    // DSP
    VFOManager::VFO* vfo = nullptr;
    bool streamBound = false;
    dsp::stream<dsp::complex_t> iqStream;
    dsp::buffer::Reshaper<dsp::complex_t> reshape;
    dsp::sink::Handler<dsp::complex_t> handler;
    std::vector<uint8_t> buffer;  // allocated once (ruling I7)
    size_t sampleBytesNow = 4;    // fixed while sending
    int typeNow = 1;
    std::atomic<bool> sending{ false };
    std::atomic<int> inFlight{ 0 };

    // Network
    std::unique_ptr<net::ByteRing> mainRing;  // UDP and TCP client
    std::atomic<bool> clientActive{ false }, udpMode{ false };  // udpMode: fixed while sending
    net::UdpSender udp;
    std::array<Slot, kMaxClients> slots;
    std::mutex slotMtx;
    net::TcpListener listener;
    std::thread connector, worker;
    std::atomic<bool> connectorStop{ false }, workerStop{ false };
    std::mutex clientMtx;
    std::shared_ptr<net::Connection> clientConn;
};

MOD_EXPORT void _INIT_() {
    json def = json({});
    config.setPath(core::args["root"].s() + "/iq_exporter_config.json");
    config.load(def);
    // ZeeSDR: a config that is not a JSON object (hand-edited) starts over
    config.acquire();
    if (!config.conf.is_object()) config.conf = json::object();
    config.release(false);
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new IQExporterModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (IQExporterModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
