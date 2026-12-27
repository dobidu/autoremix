#pragma once
// APVTS layout and helpers built from params/ParamSpec.h (plan 34.5-08).
// Message thread only, except where noted.

#include "PluginTypes.h"
#include "dsp/NativeSuggestions.h"
#include "params/ParamSpec.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <memory>
#include <vector>

namespace autoremix::params {

/** Saved with the plugin state. 1 = parameters only (34.5-08); 2 = + session
 *  (34.5-09, session/SessionState.h, which migrates older states). */
inline constexpr int kStateVersion = 2;

inline juce::AudioProcessorValueTreeState::ParameterLayout make_layout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> ps;
    for (size_t i = 0; i < kHostFloatCount; ++i) {
        const auto& f = kFloats[i];
        // Decimals follow the step (continuous: 2), for the host and the UI.
        const int decimals = f.step >= 1.0f ? 0 : f.step >= 0.1f ? 1 : 2;
        ps.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID { f.id, 1 }, f.name,
            juce::NormalisableRange<float>(f.min, f.max, f.step), f.def,
            juce::AudioParameterFloatAttributes()
                .withLabel(f.unit)
                .withStringFromValueFunction([decimals](float v, int) { return juce::String(v, decimals); })));
    }
    for (const auto& c : kChoices) {
        juce::StringArray names;
        for (int i = 0; i < c.count; ++i) names.add(c.names[i]);
        ps.push_back(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID { c.id, 1 }, c.name, names, c.def));
    }
    for (const auto& b : kBools)
        ps.push_back(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID { b.id, 1 }, b.name, b.def));
    return { ps.begin(), ps.end() };
}

/** Sets a parameter from a plain value, as one host gesture. */
inline void set_plain(juce::AudioProcessorValueTreeState& s, const char* id, float v)
{
    if (auto* p = s.getParameter(id)) {
        p->beginChangeGesture();
        p->setValueNotifyingHost(p->convertTo0to1(v));
        p->endChangeGesture();
    }
}

/** Sets a parameter through the state tree, outside the undo history (used
 *  for values the user did not set: the first preset, a re-derived chop length). */
inline void set_plain_no_undo(juce::AudioProcessorValueTreeState& s, const char* id, float v)
{
    auto node = s.state.getChildWithProperty("id", juce::String(id));
    if (node.isValid()) node.setProperty("value", v, nullptr);
}

/** Selected preset id, kept in the saved state (not a host parameter). */
inline constexpr const char* kPresetIdProperty = "preset_id";

/** Plain value; safe on the audio thread (atomic read). */
inline float get_plain(const juce::AudioProcessorValueTreeState& s, const char* id)
{
    const auto* v = s.getRawParameterValue(id);
    return v != nullptr ? v->load() : 0.0f;
}

/** Writes the render values of `p` (not the stem mix). The caller opens the
 *  undo transaction, so selecting a preset is one undo step. */
inline void apply_remix_values(juce::AudioProcessorValueTreeState& s, const autoremix::RemixParams& p,
                               bool record_undo = true)
{
    auto set = record_undo ? &set_plain : &set_plain_no_undo;
    set(s, id::tempo_ratio,   p.tempo_factor);
    set(s, id::pitch_semi,    p.pitch_shift_semi);
    set(s, id::reverb_mix,    p.reverb_mix);
    set(s, id::bass_boost_db, p.bass_boost_db);
    set(s, id::drums_tempo,   p.drums_tempo_factor);
    set(s, id::chop_beats,    p.chop_beats);
    set(s, id::chop_mode,     (float) p.chop_mode);
}

/** Reads every render value, stem mix included. */
inline autoremix::RemixParams snapshot_remix(const juce::AudioProcessorValueTreeState& s)
{
    autoremix::RemixParams p;
    p.tempo_factor       = get_plain(s, id::tempo_ratio);
    p.pitch_shift_semi   = get_plain(s, id::pitch_semi);
    p.reverb_mix         = get_plain(s, id::reverb_mix);
    p.bass_boost_db      = get_plain(s, id::bass_boost_db);
    p.drums_tempo_factor = get_plain(s, id::drums_tempo);
    p.chop_beats         = get_plain(s, id::chop_beats);
    p.chop_mode          = (int) std::lround(get_plain(s, id::chop_mode));
    p.export_format      = kExportFormatValues[(size_t) std::clamp(
        (int) std::lround(get_plain(s, id::export_format)), 0, (int) kExportFormatValues.size() - 1)];
    float* gains[4] = { &p.vocals_gain, &p.drums_gain, &p.bass_gain, &p.other_gain };
    for (size_t i = 0; i < 4; ++i) {
        *gains[i]  = get_plain(s, id::gain[i]);
        p.muted[i] = get_plain(s, id::mute[i]) > 0.5f;
        p.solo[i]  = get_plain(s, id::solo[i]) > 0.5f;
    }
    return p;
}

/** Mashup knobs and per-stem gains from a template (one undo step for the caller). */
inline void apply_mashup_template(juce::AudioProcessorValueTreeState& s, const autoremix::MashupPresetInfo& t)
{
    set_plain(s, id::mash_bpm_mod,     t.bpm_modifier);
    set_plain(s, id::mash_pitch,       t.master_pitch_offset_semi);
    set_plain(s, id::mash_reverb_mix,  t.master_reverb_mix);
    set_plain(s, id::mash_reverb_room, t.master_reverb_room);
    set_plain(s, id::mash_hpf_b_hz,    t.highpass_b_hz);
    for (size_t i = 0; i < 4; ++i) {
        const auto a = t.stem_gains_a.find(kStemNames[i]);
        const auto b = t.stem_gains_b.find(kStemNames[i]);
        set_plain(s, id::mash_gain_a[i], a != t.stem_gains_a.end() ? a->second : 0.0f);
        set_plain(s, id::mash_gain_b[i], b != t.stem_gains_b.end() ? b->second : 0.0f);
    }
}

/** Writes a suggestion's settings (plan 36-04). The caller opens the undo
 *  transaction. */
inline void apply_suggestion(juce::AudioProcessorValueTreeState& s,
                             const autoremix::dsp::suggestions::Settings& st)
{
    set_plain(s, id::mash_mode,            (float) index_of(kMashModeValues, st.mode));
    set_plain(s, id::mash_arrangement,     (float) index_of(kArrangementValues, st.arrangement));
    set_plain(s, id::mash_transition,      (float) index_of(kTransitionValues, st.transition_type));
    set_plain(s, id::mash_curve,           (float) index_of(kCurveValues, st.crossfade_curve));
    set_plain(s, id::mash_transition_bars, (float) st.transition_bars);
    set_plain(s, id::mash_auto_tempo,      st.auto_tempo  ? 1.0f : 0.0f);
    set_plain(s, id::mash_auto_key,        st.auto_key    ? 1.0f : 0.0f);
    set_plain(s, id::mash_auto_gain,       st.auto_gain   ? 1.0f : 0.0f);
    set_plain(s, id::mash_phrase_lock,     st.phrase_lock ? 1.0f : 0.0f);
    set_plain(s, id::mash_riser,           st.riser       ? 1.0f : 0.0f);
    set_plain(s, id::mash_swap_ab,         st.swap_ab     ? 1.0f : 0.0f);
    set_plain(s, id::mash_pitch, 0.0f);
    for (size_t i = 0; i < 4; ++i) {
        set_plain(s, id::mash_gain_a[i], st.gains_a[i]);
        set_plain(s, id::mash_gain_b[i], st.gains_b[i]);
    }
}

/** Copies the mashup knobs and gains into `m`. */
inline void fill_mashup(const juce::AudioProcessorValueTreeState& s, autoremix::MashupParams& m)
{
    m.bpm_modifier             = get_plain(s, id::mash_bpm_mod);
    m.master_pitch_offset_semi = get_plain(s, id::mash_pitch);
    m.master_reverb_mix        = get_plain(s, id::mash_reverb_mix);
    m.master_reverb_room       = get_plain(s, id::mash_reverb_room);
    m.highpass_b_hz            = get_plain(s, id::mash_hpf_b_hz);
    for (size_t i = 0; i < 4; ++i) {
        m.stem_gains_a[kStemNames[i]] = get_plain(s, id::mash_gain_a[i]);
        m.stem_gains_b[kStemNames[i]] = get_plain(s, id::mash_gain_b[i]);
    }
    // Suggestion settings (36-04).
    auto pick = [&](const auto& values, const char* pid) {
        const int i = (int) std::lround(get_plain(s, pid));
        return std::string(values[(size_t) std::clamp(i, 0, (int) values.size() - 1)]);
    };
    m.mode             = pick(kMashModeValues, id::mash_mode);
    m.arrangement      = pick(kArrangementValues, id::mash_arrangement);
    m.transition_type  = pick(kTransitionValues, id::mash_transition);
    m.crossfade_curve  = pick(kCurveValues, id::mash_curve);
    m.export_format    = pick(kExportFormatValues, id::export_format);
    m.transition_bars  = (int) std::lround(get_plain(s, id::mash_transition_bars));
    m.auto_tempo_ratio = get_plain(s, id::mash_auto_tempo)  > 0.5f;
    m.auto_key_shift   = get_plain(s, id::mash_auto_key)    > 0.5f;
    m.auto_gain_match  = get_plain(s, id::mash_auto_gain)   > 0.5f;
    m.phrase_lock      = get_plain(s, id::mash_phrase_lock) > 0.5f;
    m.add_riser        = get_plain(s, id::mash_riser)       > 0.5f;
    m.swap_ab          = get_plain(s, id::mash_swap_ab)     > 0.5f;
}

} // namespace autoremix::params
