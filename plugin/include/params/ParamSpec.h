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
    const char* id;
    const char* name;
    int         def;
};

inline constexpr std::array<FloatSpec, 24> kFloats {{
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
    // (24th row reserved below for the chop interval used by legacy presets)
    { "chop_interval_ms_preset", "Preset chop interval", 0.0f, 10000.0f, 0.0f, 0.0f, "ms" },
}};

inline constexpr std::array<BoolSpec, 8> kBools {{
    { id::mute[0], "Mute vocals", false }, { id::mute[1], "Mute drums", false },
    { id::mute[2], "Mute bass",   false }, { id::mute[3], "Mute other", false },
    { id::solo[0], "Solo vocals", false }, { id::solo[1], "Solo drums", false },
    { id::solo[2], "Solo bass",   false }, { id::solo[3], "Solo other", false },
}};

inline constexpr std::array<ChoiceSpec, 1> kChoices {{
    { id::chop_mode, "Chop mode", 0 },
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
