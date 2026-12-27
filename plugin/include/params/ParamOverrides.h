#pragma once
// Parameter values → engine calls (plan 34.5-08, REVIEW R-13, R-15; decision D7).
//
// Pure functions, message-thread or job-thread only. The render job calls
// render_stems(); the screens use the rest to show and disable controls.
//
// Rules:
//  - Values within 1e-4 of the preset's baseline count as unchanged, so a
//    render at the preset's defaults is bit-identical to the preset itself
//    (the APVTS round-trips floats through 0..1 and may move the last bit).
//  - Effect chains are edited by delta from the baseline: time_stretch factor
//    is scaled, pitch_shift semitones / reverb mix / bass_boost dB are offset.
//    A control with no matching op appends one on all four stems.
//  - Chop: Off = none; Fixed = the engine's own chop for chopped_screwed, op
//    "chop" otherwise; other modes run their op on the mixed output.

#include "PluginTypes.h"
#include "params/ParamSpec.h"
#include "dsp/NativeRemixEngines.h"
#include "dsp/NativeEffectChainEngine.h"
#include "dsp/NativeStructuredRemixEngine.h"
#include "dsp/NativePresetTypes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace autoremix::params {

namespace eng = autoremix::dsp::engines;
namespace pre = autoremix::dsp::presets;
namespace sep = autoremix::dsp::separators;

inline constexpr float kSameAsBaseline = 1e-4f;
inline constexpr float kUnknownBpm     = 120.0f;   // used only to size chop in beats

// ── Stem mix ────────────────────────────────────────────────────────────────

/** Solo wins: with any stem soloed only soloed stems sound; otherwise mute silences. */
inline float effective_gain(float gain, bool muted, bool solo, bool any_solo)
{
    if (any_solo) return solo ? gain : 0.0f;
    return muted ? 0.0f : gain;
}

inline std::array<float, 4> effective_gains(const autoremix::RemixParams& p)
{
    const bool any_solo = p.solo[0] || p.solo[1] || p.solo[2] || p.solo[3];
    const std::array<float, 4> g { p.vocals_gain, p.drums_gain, p.bass_gain, p.other_gain };
    std::array<float, 4> out {};
    for (size_t i = 0; i < 4; ++i) out[i] = effective_gain(g[i], p.muted[i], p.solo[i], any_solo);
    return out;
}

// ── Tempo and chop length (R-15) ────────────────────────────────────────────

/** Target tempo shown to the user; 0 when the source tempo is unknown. */
inline float target_bpm(float detected_bpm, float ratio)
{
    return detected_bpm > 0.0f ? detected_bpm * ratio : 0.0f;
}

inline float chop_interval_ms(float beats, float detected_bpm, float ratio)
{
    const float bpm = (detected_bpm > 0.0f ? detected_bpm : kUnknownBpm) * std::max(ratio, 1e-3f);
    return beats * 60000.0f / bpm;
}

/** Chop length in beats for an interval in ms, snapped to the table's step and range. */
inline float chop_beats_from_ms(float ms, float detected_bpm, float ratio)
{
    const auto& row = *find_float(id::chop_beats);
    const float bpm = (detected_bpm > 0.0f ? detected_bpm : kUnknownBpm) * std::max(ratio, 1e-3f);
    const float beats = ms * bpm / 60000.0f;
    return clamp_to(row, std::round(beats / row.step) * row.step);
}

// ── Preset → parameter values ───────────────────────────────────────────────

inline autoremix::RemixParams params_from_preset(const pre::NativeRemixPreset& pr, float detected_bpm)
{
    autoremix::RemixParams p;
    p.engine_id          = pr.id;
    p.detected_bpm       = detected_bpm;
    p.tempo_factor       = clamp_to(id::tempo_ratio,   pr.params.tempo_factor);
    p.pitch_shift_semi   = clamp_to(id::pitch_semi,    pr.params.pitch_shift_semi);
    p.reverb_mix         = clamp_to(id::reverb_mix,    pr.params.reverb_mix);
    p.bass_boost_db      = clamp_to(id::bass_boost_db, pr.params.bass_boost_db);
    p.drums_tempo_factor = clamp_to(id::drums_tempo,   pr.params.drums_tempo_factor);
    if (pr.chop_mode >= 0 && pr.chop_mode < kNumChopModes) {
        p.chop_mode  = pr.chop_mode;
        p.chop_beats = clamp_to(id::chop_beats, pr.chop_beats);
    } else if (pr.params.chop_interval_ms > 0.0f) {
        p.chop_mode  = (int) ChopMode::Fixed;
        p.chop_beats = chop_beats_from_ms(pr.params.chop_interval_ms, detected_bpm, p.tempo_factor);
    } else {
        p.chop_mode  = (int) ChopMode::Off;
        p.chop_beats = find_float(id::chop_beats)->def;
    }
    return p;
}

// ── Engine parameters ───────────────────────────────────────────────────────

namespace detail {
inline float same_or(float v, float baseline)
{
    return std::abs(v - baseline) < kSameAsBaseline ? baseline : v;
}
} // namespace detail

inline eng::RemixParams engine_params(const autoremix::RemixParams& p, const eng::RemixParams& base,
                                      const std::string& /*engine*/)
{
    eng::RemixParams ep;
    ep.tempo_factor       = detail::same_or(p.tempo_factor,       base.tempo_factor);
    ep.pitch_shift_semi   = detail::same_or(p.pitch_shift_semi,   base.pitch_shift_semi);
    ep.reverb_mix         = detail::same_or(p.reverb_mix,         base.reverb_mix);
    ep.bass_boost_db      = detail::same_or(p.bass_boost_db,      base.bass_boost_db);
    ep.drums_tempo_factor = detail::same_or(p.drums_tempo_factor, base.drums_tempo_factor);

    ep.chop_interval_ms = 0.0f;
    if (p.chop_mode == (int) ChopMode::Fixed) {
        // The preset's own interval when the chop length is still the one it maps to.
        const bool unchanged_chop = base.chop_interval_ms > 0.0f
            && ep.tempo_factor == base.tempo_factor
            && p.chop_beats == chop_beats_from_ms(base.chop_interval_ms, p.detected_bpm, base.tempo_factor);
        ep.chop_interval_ms = unchanged_chop
            ? base.chop_interval_ms
            : chop_interval_ms(p.chop_beats, p.detected_bpm, ep.tempo_factor);
    }
    return ep;
}

// ── Effect-chain overrides (D7) ─────────────────────────────────────────────

inline std::vector<eng::EffectStep> override_chain(const std::vector<eng::EffectStep>& chain,
                                                   const eng::RemixParams& base,
                                                   const autoremix::RemixParams& p)
{
    const eng::RemixParams v = engine_params(p, base, "effect_chain");
    const double scale = (v.tempo_factor != base.tempo_factor && base.tempo_factor > 0.0f)
                             ? (double) v.tempo_factor / (double) base.tempo_factor : 1.0;
    const double d_pitch  = (double) v.pitch_shift_semi - (double) base.pitch_shift_semi;
    const double d_reverb = (double) v.reverb_mix       - (double) base.reverb_mix;
    const double d_bass   = (double) v.bass_boost_db    - (double) base.bass_boost_db;

    auto out = chain;
    bool has_ts = false, has_pitch = false, has_reverb = false, has_bass = false;
    for (auto& s : out) {
        if (s.op == "time_stretch") {
            has_ts = true;
            if (scale != 1.0) s.params.factor *= scale;
        } else if (s.op == "pitch_shift") {
            has_pitch = true;
            s.params.semitones += d_pitch;
        } else if (s.op == "reverb") {
            has_reverb = true;
            s.params.mix = std::clamp(s.params.mix + d_reverb, 0.0, 1.0);
        } else if (s.op == "bass_boost"
                   && std::find(s.stems.begin(), s.stems.end(), "bass") != s.stems.end()) {
            has_bass = true;
            s.params.db += d_bass;
        }
    }

    const std::vector<std::string> all { kStemNames.begin(), kStemNames.end() };
    auto append = [&](const char* op, std::vector<std::string> stems, auto&& set) {
        eng::EffectStep s;
        s.op = op;
        s.stems = std::move(stems);
        set(s.params);
        out.push_back(std::move(s));
    };
    if (!has_ts && scale != 1.0)
        append("time_stretch", all, [&](auto& q) { q.factor = scale; });
    if (!has_pitch && d_pitch != 0.0)
        append("pitch_shift", all, [&](auto& q) { q.semitones = d_pitch; });
    if (!has_reverb && d_reverb > 0.0)
        append("reverb", all, [&](auto& q) { q.mix = std::clamp(d_reverb, 0.0, 1.0); });
    if (!has_bass && d_bass != 0.0)
        append("bass_boost", { "bass" }, [&](auto& q) { q.db = d_bass; });
    return out;
}

// ── Chop (D7) ───────────────────────────────────────────────────────────────

/** The op run on the mixed output for the chop mode, if any. */
inline std::optional<eng::EffectStep> chop_post_step(const autoremix::RemixParams& p, const std::string& engine)
{
    eng::EffectStep s;
    s.stems = { "all" };
    switch ((ChopMode) p.chop_mode) {
        case ChopMode::Off:
            return std::nullopt;
        case ChopMode::Fixed:
            if (engine == "chopped_screwed") return std::nullopt;   // chops inside the engine
            s.op = "chop";
            s.params.interval_ms = chop_interval_ms(p.chop_beats, p.detected_bpm, p.tempo_factor);
            return s;
        case ChopMode::Beat:
            s.op = "chop_beats";
            s.params.division = p.chop_beats;
            return s;
        case ChopMode::Onset:      s.op = "chop_onsets";    return s;
        case ChopMode::Bar:        s.op = "chop_bars";      return s;
        case ChopMode::Energy:     s.op = "gate_energy";    return s;
        case ChopMode::Structural: s.op = "structural_cut"; return s;
    }
    return std::nullopt;
}

// ── Which controls an engine uses ───────────────────────────────────────────

inline bool param_applies(const std::string& engine, std::string_view param_id)
{
    if (param_id == id::drums_tempo)   return engine == "drum_and_bass";
    if (param_id == id::bass_boost_db) return engine == "drum_and_bass" || engine == "effect_chain";
    if (param_id == id::reverb_mix)    return engine != "drum_and_bass";   // the DnB engine has no reverb
    return true;
}

// ── Render ──────────────────────────────────────────────────────────────────

/** What the WAV writer needs to know about a remix render (plan 37-01). */
struct RenderInfo {
    std::vector<autoremix::dsp::wav::Marker> markers;   // on the output timeline
    double      tempo_bpm = 0.0;                          // 0 = unknown
    std::string key;                                      // "" = unknown
};

/** Stems (taken by value: gains are applied in place) → rendered remix. */
inline juce::AudioBuffer<float> render_stems(sep::NativeStems stems, double sr,
                                             const pre::NativeRemixPreset* preset,
                                             const autoremix::RemixParams& p,
                                             juce::AudioFormatManager& fmt,
                                             const autoremix::dsp::analysis::TrackAnalysis* track = nullptr,
                                             const std::vector<autoremix::dsp::analysis::CuePoint>& user_cues = {},
                                             RenderInfo* info = nullptr)
{
    if (info) *info = {};
    const auto g = effective_gains(p);
    juce::AudioBuffer<float>* parts[4] = { &stems.vocals, &stems.drums, &stems.bass, &stems.other };
    for (size_t i = 0; i < 4; ++i)
        if (g[i] != 1.0f) parts[i]->applyGain(g[i]);

    const std::string engine = preset ? preset->engine : p.engine_id;
    const eng::RemixParams base = preset ? preset->baseline : eng::RemixParams{};
    const eng::RemixParams ep   = engine_params(p, base, engine);

    juce::AudioBuffer<float> out;
    if      (engine == "chopped_screwed") out = eng::chopped_and_screwed(stems, sr, ep);
    else if (engine == "slowed_reverb")   out = eng::slowed_reverb(stems, sr, ep);
    else if (engine == "drum_and_bass")   out = eng::drum_and_bass(stems, sr, ep);
    else if (engine == "effect_chain" && preset)
        out = eng::process_effect_chain(stems, override_chain(preset->effects, base, p), preset->stem_mix, sr);
    else if (engine == "structured_remix" && preset)
        out = eng::structured_remix(stems, sr, ep, *preset, fmt, track, user_cues, info ? &info->markers : nullptr);
    else
        out = eng::chopped_and_screwed(stems, sr, ep);

    // Tempo and key of the output (EX-03), where the engine moves the whole
    // track by one tempo factor and pitch shift.
    if (info && track
        && (engine == "chopped_screwed" || engine == "slowed_reverb" || engine == "structured_remix")) {
        if (track->tempo_bpm > 0.0) info->tempo_bpm = track->tempo_bpm * (double) ep.tempo_factor;
        info->key = autoremix::dsp::wav::shift_key(track->key, (int) std::lround(ep.pitch_shift_semi));
    }

    if (const auto s = chop_post_step(p, engine)) {
        out = eng::detail::dispatch_op(s->op, out, sr, s->params);
        if (info) info->markers.clear();   // the chop reorders the timeline
    }
    return out;
}

} // namespace autoremix::params
