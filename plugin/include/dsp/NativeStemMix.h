#pragma once
// STUB for the red run of 34.5-06 (replaced by the real implementation).
#include <span>
#include <juce_audio_basics/juce_audio_basics.h>

namespace autoremix::dsp {

inline juce::AudioBuffer<float>
mix_weighted(std::span<const juce::AudioBuffer<float>* const>, std::span<const float>)
{
    return {};
}

} // namespace autoremix::dsp
