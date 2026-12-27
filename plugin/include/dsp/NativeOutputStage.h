#pragma once
// NativeOutputStage — plan 37-01 (REVIEW R-39). STUB: red tests.

#include <juce_audio_basics/juce_audio_basics.h>

namespace autoremix::dsp::output {

struct OutputReport {
    double gain_db       = 0.0;   // trim applied (≤ 0)
    double true_peak_db  = -200.0; // after the stage
    int    scrubbed      = 0;     // non-finite samples replaced by 0
};

inline OutputReport finish_output(juce::AudioBuffer<float>& /*buf*/, double /*ceiling_dbtp*/ = -1.0)
{
    return {};
}

} // namespace autoremix::dsp::output
