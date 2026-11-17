// SPDX-License-Identifier: GPL-3.0-or-later
// GPU timing (Task 14): a ring of 4 query sets, each one D3D11_QUERY_TIMESTAMP_DISJOINT plus one D3D11_QUERY_TIMESTAMP
// for the frame start and one per marked pass. collect() never blocks (GetData with D3D11_ASYNC_GETDATA_DONOTFLUSH): a
// frame whose queries are not ready yet stays in the ring and is picked up by a later call. A set that is still
// pending when the ring wraps around makes beginFrame() skip that frame instead of overwriting it. A frame whose
// disjoint query reports a clock discontinuity is discarded.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <utility>
#include <vector>

namespace zsr::gpu {

class GpuTimer {
public:
    static constexpr int kSets = 4;
    static constexpr int kMaxMarks = 8;

    // Creates the queries on `dev`. Calling it again (a new device after zsr_recover) discards the old ones.
    HRESULT init(ID3D11Device* dev);
    void release();
    bool ready() const { return ready_; }

    // Frame bracket on the rendering thread. mark() timestamps the end of the pass `pass`, a string literal that must
    // outlive the timer (collect() hands the pointer back). Marks beyond kMaxMarks are ignored.
    void beginFrame(ID3D11DeviceContext* ctx);
    void mark(ID3D11DeviceContext* ctx, const char* pass);
    void endFrame(ID3D11DeviceContext* ctx);
    // Closes an open frame without recording it. Its set is retired and freed by a later collect() (no flush here: an
    // aborted frame is never worth a command-buffer submission).
    void abortFrame(ID3D11DeviceContext* ctx);
    bool frameOpen() const { return open_ >= 0; }

    // The oldest finished frame whose results are ready: totalMs from the frame start to the last mark and the
    // per-pass durations (each mark minus the previous one). False when none is ready (or the frame was disjoint).
    bool collect(ID3D11DeviceContext* ctx, float& totalMs, std::vector<std::pair<const char*, float>>& passes);

private:
    struct Set {
        Microsoft::WRL::ComPtr<ID3D11Query> disjoint;
        std::array<Microsoft::WRL::ComPtr<ID3D11Query>, kMaxMarks + 1> stamp;  // [0] = frame start
        std::array<const char*, kMaxMarks> names{};
        int marks = 0;
        bool pending = false;
        bool discard = false;  // an aborted frame: its results are never reported
    };
    std::array<Set, kSets> sets_;
    int head_ = 0;   // the next set beginFrame() uses
    int tail_ = 0;   // the oldest pending set
    int open_ = -1;  // the set of the open frame, -1 when none
    bool ready_ = false;
};

}  // namespace zsr::gpu
