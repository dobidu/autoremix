#pragma once
// APVTS layout and helpers (plan 34.5-08). STUB for the red tests.

#include "PluginTypes.h"
#include "params/ParamSpec.h"

#include <juce_audio_processors/juce_audio_processors.h>

namespace autoremix::params {

inline constexpr int kStateVersion = 1;

inline juce::AudioProcessorValueTreeState::ParameterLayout make_layout() { return {}; }

/** Writes the render values of `p` into the APVTS (caller opens the undo transaction). */
inline void apply_remix_values(juce::AudioProcessorValueTreeState&, const autoremix::RemixParams&) {}

/** Reads the render values from the APVTS. */
inline autoremix::RemixParams snapshot_remix(const juce::AudioProcessorValueTreeState&) { return {}; }

} // namespace autoremix::params
