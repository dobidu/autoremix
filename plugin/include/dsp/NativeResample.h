#pragma once
// NativeResample — offline sample-rate conversion (REVIEW R-10, R-11, R-26).
// RED STUB (plan 34.5-05): returns a copy. Replaced by the real
// implementation in the next commit.

#include <juce_audio_basics/juce_audio_basics.h>

namespace autoremix::dsp {

inline juce::AudioBuffer<float>
resample(const juce::AudioBuffer<float>& in, double /*from_sr*/, double /*to_sr*/)
{
    juce::AudioBuffer<float> out;
    out.makeCopyOf(in);
    return out;
}

} // namespace autoremix::dsp
