// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <vector>

namespace zeesdr {

// Thread-safe signal. Handlers are copied under the lock and invoked after it is released,
// so handlers may subscribe/unsubscribe/emit re-entrantly.
template <class T>
class Signal {
public:
    using Handler = std::function<void(const T&)>;

    uint64_t subscribe(Handler h) {
        std::lock_guard<std::mutex> lk(mtx_);
        uint64_t id = ++nextId_;
        handlers_.emplace(id, std::move(h));
        return id;
    }

    void unsubscribe(uint64_t id) {
        std::lock_guard<std::mutex> lk(mtx_);
        handlers_.erase(id);
    }

    void emit(const T& v) const {
        std::vector<Handler> copy;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            copy.reserve(handlers_.size());
            for (auto& [id, h] : handlers_) copy.push_back(h);
        }
        for (auto& h : copy) h(v);
    }

private:
    mutable std::mutex mtx_;
    std::map<uint64_t, Handler> handlers_;
    uint64_t nextId_ = 0;
};

} // namespace zeesdr
