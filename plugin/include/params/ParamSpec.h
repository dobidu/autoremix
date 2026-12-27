#pragma once
// One table for every user-facing parameter (plan 34.5-08, REVIEW R-42).
//
// The APVTS layout (params/ParamLayout.h), the slider ranges in the screens,
// the clamps applied when a preset is loaded and the ranges in schema.json all
// come from here; tests/test_params.cpp checks schema.json against it.
//
// Plain C++ (no JUCE) so the pure DSP tests can use it.

#include <array>
#include <cstddef>
#include <string_view>

namespace autoremix::params {

// ── Chop modes ───────────────────────────────────────────────────────────────
enum class ChopMode : int { Off = 0, Fixed, Beat, Onset, Bar, Energy, Structural };
inline constexpr int kNumChopModes = 7;
inline constexpr std::array<const char*, kNumChopModes> kChopModeNames {
    "Off", "Fixed", "Beat", "Onset", "Bar", "Energy", "Structural"
};

// ── Stems ────────────────────────────────────────────────────────────────────
inline constexpr std::array<const char*, 4> kStemNames { "vocals", "drums", "bass", "other" };

// ── Parameter ids (stable: they are saved in host projects) ──────────────────
namespace id {
inline constexpr const char* tempo_ratio     = "tempo_ratio";
inline constexpr const char* pitch_semi      = "pitch_semi";
inline constexpr const char* reverb_mix      = "reverb_mix";
inline constexpr const char* chop_mode       = "chop_mode";
inline constexpr const char* chop_beats      = "chop_beats";
inline constexpr const char* bass_boost_db   = "bass_boost_db";
inline constexpr const char* drums_tempo     = "drums_tempo";

inline constexpr std::array<const char*, 4> gain { "gain_vocals", "gain_drums", "gain_bass", "gain_other" };
inline constexpr std::array<const char*, 4> mute { "mute_vocals", "mute_drums", "mute_bass", "mute_other" };
inline constexpr std::array<const char*, 4> solo { "solo_vocals", "solo_drums", "solo_bass", "solo_other" };

inline constexpr const char* mash_bpm_mod     = "mash_bpm_mod";
inline constexpr const char* mash_pitch       = "mash_pitch";
inline constexpr const char* mash_reverb_mix  = "mash_reverb_mix";
inline constexpr const char* mash_reverb_room = "mash_reverb_room";
inline constexpr const char* mash_hpf_b_hz    = "mash_hpf_b_hz";
inline constexpr std::array<const char*, 4> mash_gain_a {
    "mash_gain_a_vocals", "mash_gain_a_drums", "mash_gain_a_bass", "mash_gain_a_other" };
inline constexpr std::array<const char*, 4> mash_gain_b {
    "mash_gain_b_vocals", "mash_gain_b_drums", "mash_gain_b_bass", "mash_gain_b_other" };
// Plan 36-04: what a suggestion's Apply sets.
inline constexpr const char* mash_mode            = "mash_mode";
inline constexpr const char* mash_arrangement     = "mash_arrangement";
inline constexpr const char* mash_transition      = "mash_transition";
inline constexpr const char* mash_curve           = "mash_curve";
inline constexpr const char* mash_transition_bars = "mash_transition_bars";
inline constexpr const char* mash_auto_tempo      = "mash_auto_tempo";
inline constexpr const char* mash_auto_key        = "mash_auto_key";
inline constexpr const char* mash_auto_gain       = "mash_auto_gain";
inline constexpr const char* mash_phrase_lock     = "mash_phrase_lock";
inline constexpr const char* mash_riser           = "mash_riser";
inline constexpr const char* mash_swap_ab         = "mash_swap_ab";
inline constexpr const char* export_format        = "export_format";
} // namespace id

// ── Table ────────────────────────────────────────────────────────────────────
struct FloatSpec {
    const char* id;
    const char* name;
    float       min;
    float       max;
    float       step;     // 0 = continuous
    float       def;
    const char* unit;
};

struct BoolSpec {
    const char* id;
    const char* name;
    bool        def;
};

struct ChoiceSpec {
    const char*        id;
    const char*        name;
    int                def;
    const char* const* names;   // display names, `count` of them
    int                count;
};

// ── Mashup suggestion choices (plan 36-04): engine values and display names ──
inline constexpr std::array<const char*, 2> kMashModeValues  { "overlay", "transition" };
inline constexpr std::array<const char*, 2> kMashModeNames   { "Overlay", "Transition" };
inline constexpr std::array<const char*, 5> kArrangementValues {
    "none", "drum_swap", "vocal_over_instrumental", "half_time", "breakdown_to_drop" };
inline constexpr std::array<const char*, 5> kArrangementNames {
    "None", "Drum swap", "Vocal over instrumental", "Half-time", "Breakdown to drop" };
inline constexpr std::array<const char*, 5> kTransitionValues {
    "crossfade", "bass_swap", "echo_out", "vocal_echo_out", "filter_sweep" };
inline constexpr std::array<const char*, 5> kTransitionNames {
    "Crossfade", "Bass swap", "Echo out", "Vocal echo out", "Filter sweep" };
inline constexpr std::array<const char*, 4> kCurveValues { "equal_power", "linear", "s_curve", "cut" };
inline constexpr std::array<const char*, 4> kCurveNames  { "Equal power", "Linear", "S-curve", "Cut" };
// Output file format (plan 37-01): ids match dsp::wav::format_from_id.
inline constexpr std::array<const char*, 3> kExportFormatValues { "wav24", "wav16", "wav32f" };
inline constexpr std::array<const char*, 3> kExportFormatNames  { "WAV 24-bit", "WAV 16-bit", "WAV 32-bit float" };

/** Index of `value` in `values` (0 when not listed). */
template <std::size_t N>
inline constexpr int index_of(const std::array<const char*, N>& values, std::string_view value)
{
    for (std::size_t i = 0; i < N; ++i)
        if (value == values[i]) return (int) i;
    return 0;
}

inline constexpr std::array<FloatSpec, 25> kFloats {{
    // Remix
    { id::tempo_ratio,   "Tempo",           0.5f,   2.0f,  0.0f,  1.0f,  "x"  },
    { id::pitch_semi,    "Pitch",         -12.0f,  12.0f,  0.01f, 0.0f,  "st" },
    { id::reverb_mix,    "Reverb",          0.0f,   1.0f,  0.01f, 0.0f,  ""   },
    { id::chop_beats,    "Chop length",     0.25f,  8.0f,  0.25f, 2.0f,  "beats" },
    { id::bass_boost_db, "Bass boost",    -12.0f,  12.0f,  0.1f,  0.0f,  "dB" },
    { id::drums_tempo,   "Drums tempo",     0.5f,   2.0f,  0.0f,  1.0f,  "x"  },
    // Stem mix (render and live stems)
    { id::gain[0], "Vocals gain", 0.0f, 2.0f, 0.01f, 1.0f, "" },
    { id::gain[1], "Drums gain",  0.0f, 2.0f, 0.01f, 1.0f, "" },
    { id::gain[2], "Bass gain",   0.0f, 2.0f, 0.01f, 1.0f, "" },
    { id::gain[3], "Other gain",  0.0f, 2.0f, 0.01f, 1.0f, "" },
    // Mashup feel knobs
    { id::mash_bpm_mod,     "Mashup tempo",       0.5f,    2.0f, 0.0f,  1.0f, "x"  },
    { id::mash_pitch,       "Mashup pitch",     -12.0f,   12.0f, 0.01f, 0.0f, "st" },
    { id::mash_reverb_mix,  "Mashup reverb",      0.0f,    1.0f, 0.01f, 0.0f, ""   },
    { id::mash_reverb_room, "Mashup room",        0.0f,    1.0f, 0.01f, 0.5f, ""   },
    { id::mash_hpf_b_hz,    "Mashup HPF on B",    0.0f, 2000.0f, 1.0f,  0.0f, "Hz" },
    // Mashup per-stem gains (defaults: A vocals + other, B drums + bass)
    { id::mash_gain_a[0], "A vocals", 0.0f, 2.0f, 0.01f, 1.0f, "" },
    { id::mash_gain_a[1], "A drums",  0.0f, 2.0f, 0.01f, 0.0f, "" },
    { id::mash_gain_a[2], "A bass",   0.0f, 2.0f, 0.01f, 0.0f, "" },
    { id::mash_gain_a[3], "A other",  0.0f, 2.0f, 0.01f, 1.0f, "" },
    { id::mash_gain_b[0], "B vocals", 0.0f, 2.0f, 0.01f, 0.0f, "" },
    { id::mash_gain_b[1], "B drums",  0.0f, 2.0f, 0.01f, 1.0f, "" },
    { id::mash_gain_b[2], "B bass",   0.0f, 2.0f, 0.01f, 1.0f, "" },
    { id::mash_gain_b[3], "B other",  0.0f, 2.0f, 0.01f, 0.0f, "" },
    // Mashup transition length (36-04); 0 = from the sections
    { id::mash_transition_bars, "Mashup transition bars", 0.0f, 32.0f, 1.0f, 0.0f, "bars" },
    // (last row reserved for the chop interval used by legacy presets)
    { "chop_interval_ms_preset", "Preset chop interval", 0.0f, 10000.0f, 0.0f, 0.0f, "ms" },
}};

inline constexpr std::array<BoolSpec, 14> kBools {{
    { id::mute[0], "Mute vocals", false }, { id::mute[1], "Mute drums", false },
    { id::mute[2], "Mute bass",   false }, { id::mute[3], "Mute other", false },
    { id::solo[0], "Solo vocals", false }, { id::solo[1], "Solo drums", false },
    { id::solo[2], "Solo bass",   false }, { id::solo[3], "Solo other", false },
    // Mashup (36-04): off = today's behaviour
    { id::mash_auto_tempo,  "Mashup auto tempo ratio", false },
    { id::mash_auto_key,    "Mashup auto key shift",   false },
    { id::mash_auto_gain,   "Mashup auto gain match",  false },
    { id::mash_phrase_lock, "Mashup phrase lock",      false },
    { id::mash_riser,       "Mashup riser",            false },
    { id::mash_swap_ab,     "Mashup swap tracks",      false },
}};

inline constexpr std::array<ChoiceSpec, 6> kChoices {{
    { id::chop_mode,        "Chop mode",          0, kChopModeNames.data(),    kNumChopModes },
    { id::mash_mode,        "Mashup mode",        0, kMashModeNames.data(),    (int) kMashModeNames.size() },
    { id::mash_arrangement, "Mashup arrangement", 0, kArrangementNames.data(), (int) kArrangementNames.size() },
    { id::mash_transition,  "Mashup transition",  0, kTransitionNames.data(),  (int) kTransitionNames.size() },
    { id::mash_curve,       "Mashup curve",       0, kCurveNames.data(),       (int) kCurveNames.size() },
    { id::export_format,    "Export format",      0, kExportFormatNames.data(), (int) kExportFormatNames.size() },
}};

/** Rows that are host parameters. The last float row only bounds legacy
 *  preset values (loader clamp, schema) and is not exposed to the host. */
inline constexpr std::size_t kHostFloatCount = kFloats.size() - 1;

inline constexpr const FloatSpec* find_float(std::string_view key)
{
    for (const auto& f : kFloats)
        if (key == f.id) return &f;
    return nullptr;
}

inline constexpr float clamp_to(const FloatSpec& s, float v)
{
    return v < s.min ? s.min : (v > s.max ? s.max : v);
}

/** Clamp `v` to the row `key`; unknown keys pass through unchanged. */
inline constexpr float clamp_to(std::string_view key, float v)
{
    const auto* s = find_float(key);
    return s ? clamp_to(*s, v) : v;
}

/** Preset JSON field → table row, for the fields both share (loader + schema). */
struct PresetFieldMap { const char* json_key; const char* param_id; };
inline constexpr std::array<PresetFieldMap, 6> kPresetParamFields {{
    { "tempo_factor",       id::tempo_ratio   },
    { "pitch_shift_semi",   id::pitch_semi    },
    { "reverb_mix",         id::reverb_mix    },
    { "bass_boost_db",      id::bass_boost_db },
    { "drums_tempo_factor", id::drums_tempo   },
    { "chop_interval_ms",   "chop_interval_ms_preset" },
}};

inline constexpr std::array<PresetFieldMap, 5> kMashupFields {{
    { "bpm_modifier",             id::mash_bpm_mod     },
    { "master_pitch_offset_semi", id::mash_pitch       },
    { "master_reverb_mix",        id::mash_reverb_mix  },
    { "master_reverb_room",       id::mash_reverb_room },
    { "highpass_b_hz",            id::mash_hpf_b_hz    },
}};

} // namespace autoremix::params
