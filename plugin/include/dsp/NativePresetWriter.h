#pragma once
// Save as Preset (plan 34.5-08). STUB for the red tests.

#include "PluginTypes.h"
#include "dsp/NativePresetTypes.h"

#include <juce_core/juce_core.h>
#include <string>
#include <string_view>
#include <vector>

namespace autoremix::dsp::presets {

inline std::string unique_preset_id(std::string_view, const std::vector<NativeRemixPreset>&)
{ return {}; }

inline juce::Result write_user_preset(const NativeRemixPreset&, const autoremix::RemixParams&,
                                      const std::string&, const std::string&,
                                      const juce::File&)
{ return juce::Result::fail("not implemented"); }

} // namespace autoremix::dsp::presets
