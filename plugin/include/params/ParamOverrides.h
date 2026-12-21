#pragma once
// Parameter values → engine calls (plan 34.5-08, REVIEW R-13, R-15).
// STUB for the red tests: every function returns a neutral value.

#include "PluginTypes.h"
#include "params/ParamSpec.h"
#include "dsp/NativeRemixEngines.h"
#include "dsp/NativeEffectChainEngine.h"
#include "dsp/NativeStructuredRemixEngine.h"
#include "dsp/NativePresetTypes.h"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace autoremix::params {

namespace eng = autoremix::dsp::engines;
namespace pre = autoremix::dsp::presets;
namespace sep = autoremix::dsp::separators;

inline float effective_gain(float gain, bool, bool, bool) { return gain; }
inline std::array<float, 4> effective_gains(const autoremix::RemixParams& p)
{ return { p.vocals_gain, p.drums_gain, p.bass_gain, p.other_gain }; }

inline float target_bpm(float, float) { return 0.0f; }
inline float chop_interval_ms(float, float, float) { return 0.0f; }
inline float chop_beats_from_ms(float, float, float) { return 2.0f; }

inline autoremix::RemixParams params_from_preset(const pre::NativeRemixPreset& pr, float)
{ autoremix::RemixParams p; p.engine_id = pr.id; return p; }

inline eng::RemixParams engine_params(const autoremix::RemixParams&, const eng::RemixParams& base,
                                      const std::string&)
{ return base; }

inline std::vector<eng::EffectStep> override_chain(const std::vector<eng::EffectStep>& chain,
                                                   const eng::RemixParams&,
                                                   const autoremix::RemixParams&)
{ return chain; }

inline std::optional<eng::EffectStep> chop_post_step(const autoremix::RemixParams&, const std::string&)
{ return std::nullopt; }

inline bool param_applies(const std::string&, std::string_view) { return true; }

inline juce::AudioBuffer<float> render_stems(sep::NativeStems, double,
                                             const pre::NativeRemixPreset*,
                                             const autoremix::RemixParams&,
                                             juce::AudioFormatManager&)
{ return {}; }

} // namespace autoremix::params
