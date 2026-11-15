// SPDX-License-Identifier: GPL-3.0-or-later
// Definitions of the core:: globals declared in upstream core.h. Upstream defines them in core.cpp, which
// ZeeSDR does not build (it is sdrpp_main + GUI startup); keeping them here leaves core.h unchanged.
#include <core.h>
#include <signal_path/signal_path.h>
#include <utils/flog.h>
#include <zeesdr/engine_internal.h>
#include <zeesdr/events/event_bus.h>
#include <zeesdr/view/vfo_registry.h>

namespace core {
    ConfigManager configManager;
    ModuleManager moduleManager;
    ModuleComManager modComManager;
    CommandArgsParser args;

    // Called by source modules when their sample rate changes. Upstream also forwarded to the server and reset
    // gui::waterfall/mainWindow zoom; ZeeSDR announces it as ZSE_EVT_SAMPLE_RATE_CHANGED, then clamps the VFOs into
    // the band and, if the rate changed, resets the view (zeesdr::detail::onSampleRateChanged: VFO_CHANGED,
    // VIEW_CHANGED).
    void setInputSampleRate(double samplerate) {
        sigpath::iqFrontEnd.setSampleRate(samplerate);
        double effectiveSr = sigpath::iqFrontEnd.getEffectiveSamplerate();
        const double previousSr = zeesdr::vfos().viewBandwidthHz.exchange(effectiveSr);
        flog::info("New DSP samplerate: {0} (source samplerate is {1})", effectiveSr, samplerate);
        zeesdr::events().emit(ZSE_EVT_SAMPLE_RATE_CHANGED, "core",
                              json{{"sampleRate", samplerate}, {"effectiveSampleRate", effectiveSr}}.dump());
        zeesdr::detail::onSampleRateChanged(previousSr, effectiveSr);
    }
};
