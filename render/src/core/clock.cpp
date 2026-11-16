// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/clock.h"

#include <windows.h>

namespace zsr {

int64_t qpcToNs(int64_t counter, int64_t freq) {
    const auto c = static_cast<uint64_t>(counter);
    const auto f = static_cast<uint64_t>(freq);
    const uint64_t ns = (c / f) * 1000000000ULL + (c % f) * 1000000000ULL / f;
    return static_cast<int64_t>(ns);
}

int64_t qpcNowNs() {
    static const int64_t freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<int64_t>(f.QuadPart);
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return qpcToNs(static_cast<int64_t>(c.QuadPart), freq);
}

}  // namespace zsr
