// SPDX-License-Identifier: GPL-3.0-or-later
#include "support/capture_sink.h"

#include <map>
#include <mutex>
#include <dsp/sink/handler_sink.h>
#include <signal_path/signal_path.h>

namespace zeesdr::test {

namespace {

constexpr size_t kMaxFloats = static_cast<size_t>(kCaptureSampleRate) * 2 * 120;  // 120 s of stereo

struct Store {
    std::mutex mtx;
    std::map<std::string, std::vector<float>> audio;
};

Store& store() {
    static Store s;
    return s;
}

class CaptureSink : public SinkManager::Sink {
public:
    CaptureSink(SinkManager::Stream* stream, std::string name) : name_(std::move(name)) {
        sink_.init(stream->sinkOut, &CaptureSink::handler, this);
    }
    ~CaptureSink() override { stop(); }

    void start() override {
        if (running_) return;
        sink_.start();
        running_ = true;
    }
    void stop() override {
        if (!running_) return;
        sink_.stop();
        running_ = false;
    }
    void menuHandler() override {}

    static SinkManager::Sink* create(SinkManager::Stream* stream, std::string streamName, void*) {
        stream->setSampleRate(static_cast<float>(kCaptureSampleRate));
        return new CaptureSink(stream, std::move(streamName));
    }

private:
    static void handler(dsp::stereo_t* data, int count, void* ctx) {
        auto* self = static_cast<CaptureSink*>(ctx);
        std::lock_guard<std::mutex> lk(store().mtx);
        std::vector<float>& buf = store().audio[self->name_];
        for (int i = 0; i < count; i++) {
            buf.push_back(data[i].l);
            buf.push_back(data[i].r);
        }
        if (buf.size() > kMaxFloats) buf.erase(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(buf.size() - kMaxFloats));
    }

    std::string name_;
    dsp::sink::Handler<dsp::stereo_t> sink_;
    bool running_ = false;
};

}  // namespace

void registerCaptureSink() {
    static std::once_flag once;
    std::call_once(once, [] {
        SinkManager::SinkProvider prov;
        prov.create = &CaptureSink::create;
        prov.ctx = nullptr;
        sigpath::sinkManager.registerSinkProvider(kCaptureProvider, prov);
    });
}

std::vector<float> takeCapturedAudio(const std::string& stream) {
    std::lock_guard<std::mutex> lk(store().mtx);
    std::vector<float> out;
    auto it = store().audio.find(stream);
    if (it != store().audio.end()) out.swap(it->second);
    return out;
}

}  // namespace zeesdr::test
