#pragma once
// NativeOutputStage — plan 37-01 (REVIEW R-39).
//
// The one stage every render goes through before it is written:
//   1. non-finite samples (NaN / Inf) become 0;
//   2. the true peak (ITU-R BS.1770-4, 4x oversampled, NativeLoudness) is held
//      at the ceiling (default −1 dBTP) by a plain gain trim.
// Engines keep their loudness step (−14 LUFS where they use it); the stage only
// ever turns a render down, never up. Ops no longer clamp at ±1 (R-39), so the
// render stays in float up to here. A limiter would keep more loudness on hot
// material; that is EN-03, later.

#include <juce_audio_basics/juce_audio_basics.h>

#include <cmath>

#include "NativeLoudness.h"
#include "NativeRenderTape.h"

namespace autoremix::dsp::output {

struct OutputReport {
    double gain_db      = 0.0;      // trim applied (≤ 0)
    double true_peak_db = -200.0;   // after the stage
    int    scrubbed     = 0;        // non-finite samples replaced by 0
};

inline OutputReport finish_output(juce::AudioBuffer<float>& buf, double ceiling_dbtp = -1.0)
{
    OutputReport rep;
    const int n = buf.getNumSamples();
    for (int c = 0; c < buf.getNumChannels(); ++c) {
        float* d = buf.getWritePointer(c);
        for (int i = 0; i < n; ++i)
            if (!std::isfinite(d[i])) { d[i] = 0.0f; ++rep.scrubbed; }
    }
    if (n == 0) return rep;

    // The trim; a render tape (37-02) replays the mix's trim in stem renders,
    // so their levels match the mix file (no per-stem ceiling).
    const double ceiling = std::pow(10.0, ceiling_dbtp / 20.0);
    const double g = tape::decide<double>("output_trim", [&] {
        const double peak = loudness::peaks(buf).second;
        return peak > ceiling ? ceiling / peak : 1.0;
    });
    if (g != 1.0) {
        buf.applyGain((float) g);
        rep.gain_db = 20.0 * std::log10(g);
    }
    double tp = loudness::peaks(buf).second;
    rep.true_peak_db = tp > 0.0 ? 20.0 * std::log10(tp) : -200.0;
    return rep;
}

} // namespace autoremix::dsp::output
