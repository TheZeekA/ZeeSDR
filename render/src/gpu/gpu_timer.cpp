// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/gpu_timer.h"

namespace zsr::gpu {

using Microsoft::WRL::ComPtr;

void GpuTimer::release() {
    for (Set& s : sets_) s = Set{};
    head_ = tail_ = 0;
    open_ = -1;
    ready_ = false;
}

HRESULT GpuTimer::init(ID3D11Device* dev) {
    release();
    if (!dev) return E_POINTER;
    D3D11_QUERY_DESC dd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    D3D11_QUERY_DESC td{D3D11_QUERY_TIMESTAMP, 0};
    for (Set& s : sets_) {
        HRESULT hr = dev->CreateQuery(&dd, &s.disjoint);
        for (auto& q : s.stamp) {
            if (FAILED(hr)) break;
            hr = dev->CreateQuery(&td, &q);
        }
        if (FAILED(hr)) {
            release();
            return hr;
        }
    }
    ready_ = true;
    return S_OK;
}

void GpuTimer::beginFrame(ID3D11DeviceContext* ctx) {
    if (!ready_ || !ctx || open_ >= 0) return;
    Set& s = sets_[static_cast<size_t>(head_)];
    if (s.pending) return;  // the ring is full: this frame goes unmeasured
    ctx->Begin(s.disjoint.Get());
    ctx->End(s.stamp[0].Get());
    s.marks = 0;
    s.discard = false;
    open_ = head_;
}

void GpuTimer::mark(ID3D11DeviceContext* ctx, const char* pass) {
    if (open_ < 0 || !ctx) return;
    Set& s = sets_[static_cast<size_t>(open_)];
    if (s.marks >= kMaxMarks) return;
    ctx->End(s.stamp[static_cast<size_t>(s.marks) + 1].Get());
    s.names[static_cast<size_t>(s.marks)] = pass;
    ++s.marks;
}

void GpuTimer::endFrame(ID3D11DeviceContext* ctx) {
    if (open_ < 0 || !ctx) return;
    Set& s = sets_[static_cast<size_t>(open_)];
    ctx->End(s.disjoint.Get());
    s.pending = true;
    head_ = (head_ + 1) % kSets;
    open_ = -1;
}

void GpuTimer::abortFrame(ID3D11DeviceContext* ctx) {
    if (open_ < 0) return;
    // A Begin needs its End. The set is retired like a finished one (collect() frees it without reporting), so a query
    // is never re-begun before its results were fetched.
    Set& s = sets_[static_cast<size_t>(open_)];
    if (ctx) {
        ctx->End(s.disjoint.Get());
        ctx->Flush();  // an idle iteration issues no other work: without it the retired set would stay unready
    }
    s.pending = true;
    s.discard = true;
    head_ = (head_ + 1) % kSets;
    open_ = -1;
}

bool GpuTimer::collect(ID3D11DeviceContext* ctx, float& totalMs, std::vector<std::pair<const char*, float>>& passes) {
    if (!ready_ || !ctx) return false;
    // Retires aborted and disjoint frames on the way; stops at the first set whose queries are not ready.
    while (sets_[static_cast<size_t>(tail_)].pending) {
        Set& s = sets_[static_cast<size_t>(tail_)];
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
        if (ctx->GetData(s.disjoint.Get(), &dj, sizeof dj, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return false;
        if (s.discard || dj.Disjoint || dj.Frequency == 0) {  // aborted, or a clock discontinuity: discard the frame
            s.pending = false;
            tail_ = (tail_ + 1) % kSets;
            continue;
        }
        UINT64 t[kMaxMarks + 1] = {};
        for (int i = 0; i <= s.marks; ++i)
            if (ctx->GetData(s.stamp[static_cast<size_t>(i)].Get(), &t[i], sizeof(UINT64),
                             D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
                return false;
        const int marks = s.marks;
        const double toMs = 1000.0 / static_cast<double>(dj.Frequency);
        passes.clear();
        for (int i = 0; i < marks; ++i)
            passes.emplace_back(s.names[static_cast<size_t>(i)],
                                static_cast<float>(static_cast<double>(t[i + 1] - t[i]) * toMs));
        totalMs = static_cast<float>(static_cast<double>(t[marks] - t[0]) * toMs);
        s.pending = false;
        tail_ = (tail_ + 1) % kSets;
        return true;
    }
    return false;
}

}  // namespace zsr::gpu
