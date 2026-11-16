// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR hook in SDR++'s flog (defined in sdrpp/core/src/utils/flog.cpp; upstream flog has none).
#pragma once
#include <string>
#include <utils/flog.h>

namespace flog {
    // Called for every log line after formatting, on the logging thread, with no flog lock held. The sink must not block.
    using ZeeSdrSink = void (*)(Type type, const std::string& message);
    // nullptr removes the sink. Atomic store.
    void zeesdrSetSink(ZeeSdrSink sink);
}
