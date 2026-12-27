#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <string>
#include <filesystem>
#include <unordered_map>
#include <vector>

namespace autoremix {

// --- Stem collection: paths to separated WAV files ---
struct StemPaths {
    std::filesystem::path vocals;
    std::filesystem::path drums;
    std::filesystem::path bass;
    std::filesystem::path other;
    bool valid = false;
    std::string source_hash;    // SHA-256 of the source file (34.5-09 stem cache)
    std::string separator_id;   // separator that made these stems
    bool from_cache = false;    // found in the stem cache, not separated now
};

// --- Remix parameters ---
struct RemixParams {
    float tempo_factor       = 1.0f;   // e.g. 0.7 = slowed 30%
    float pitch_shift_semi   = 0.0f;   // semitones, e.g. -4.0
    float reverb_mix         = 0.0f;   // 0.0–1.0
    float chop_interval_ms   = 0.0f;   // 0 = no chop
    float bass_boost_db      = 0.0f;
    float drums_tempo_factor = 1.0f;   // independent drum channel tempo
    std::string engine_id;             // "chopped_screwed" | "slowed_reverb" | "drum_and_bass"
    std::string separator_id;          // "spleeter" | "algorithmic"
    float vocals_gain = 1.0f;
    float drums_gain  = 1.0f;
    float bass_gain   = 1.0f;
    float other_gain  = 1.0f;
    // Mute / solo per stem, in vocals, drums, bass, other order (34.5-08).
    bool  muted[4] = { false, false, false, false };
    bool  solo[4]  = { false, false, false, false };
    // Chop (34.5-08): params::ChopMode as int (0 = Off), length in beats, and
    // the analysed source tempo the beat length is measured against (0 = unknown).
    int   chop_mode    = 0;
    float chop_beats   = 2.0f;
    float detected_bpm = 0.0f;
    // Plan 37-01: output file format ("wav24" | "wav16" | "wav32f").
    std::string export_format = "wav24";
};

// --- Processing result ---
struct ProcessResult {
    bool success = false;
    std::string error_message;
    std::filesystem::path output_path;
};

// --- Mashup parameters (pairwise mashup: combine track A and track B) ---
struct MashupParams {
    std::filesystem::path file_a;
    std::filesystem::path file_b;
    std::string separator_id = "algorithmic";
    // Per-stem gain for each track. Keys: "vocals", "drums", "bass", "other".
    // 0.0 = silent, 1.0 = unity, 2.0 = +6 dB. Missing keys default to 1.0.
    std::unordered_map<std::string, float> stem_gains_a;
    std::unordered_map<std::string, float> stem_gains_b;
    float       target_bpm     = 0.0f;
    bool        has_target_bpm = false;
    std::string target_key;            // empty = anchor to A
    // Feel knobs (Phase 21-05). Defaults preserve pre-21-05 behavior.
    float bpm_modifier             = 1.0f;
    float master_pitch_offset_semi = 0.0f;
    float master_reverb_mix        = 0.0f;
    float master_reverb_room       = 0.5f;
    float highpass_b_hz            = 0.0f;
    // Plan 36-01: opt-in auto match of B (tempo ratio, key shift within ±3,
    // main-section gain). Off until the Phase 38 UI; a user target wins.
    bool auto_tempo_ratio = false;
    bool auto_key_shift   = false;
    bool auto_gain_match  = false;
    // Plan 36-02: "overlay" (default) or "transition" (B takes over from A).
    std::string mode            = "overlay";
    std::string transition_type = "crossfade";
    int         transition_bars = 0;
    std::string crossfade_curve = "equal_power";
    bool        add_riser       = false;
    // Plan 36-03: arrangement template (none | drum_swap |
    // vocal_over_instrumental | half_time | breakdown_to_drop) and the opt-in
    // phrase lock of the overlay.
    std::string arrangement = "none";
    bool        phrase_lock = false;
    // Plan 36-04: B's vocal over A's music (the tracks swap before the
    // engine), and the transition-only preview (window ±8 bars, EX-06).
    bool        swap_ab = false;
    bool        preview = false;
    // Plan 37-01: output file format ("wav24" | "wav16" | "wav32f").
    std::string export_format = "wav24";
};

// --- Mashup preset metadata ---
struct MashupPresetInfo {
    std::string id;
    std::string name;
    std::string description;
    std::unordered_map<std::string, float> stem_gains_a;
    std::unordered_map<std::string, float> stem_gains_b;
    std::string target_bpm_mode      = "anchor_a";
    float       target_bpm_absolute  = 0.0f;     // 0 = unset
    std::string target_key_mode      = "anchor_a";
    std::string target_key_absolute;
    float       bpm_modifier             = 1.0f;
    float       master_pitch_offset_semi = 0.0f;
    float       master_reverb_mix        = 0.0f;
    float       master_reverb_room       = 0.5f;
    float       highpass_b_hz            = 0.0f;
};

// --- Mashup result ---
struct MashupResult {
    bool        success = false;
    std::string error_message;
    std::filesystem::path output_path;
    float       target_bpm = 0.0f;
    std::string target_key;
    float       length_sec = 0.0f;
    std::string note;                   // engine note (fallbacks, swapped tracks)
    float       preview_start_sec = 0.0f;   // where a preview starts in the full render
};

// --- Stem export bundle (37-02, EX-01) ---
struct StemExportResult {
    bool                    success = false;
    std::string             error_message;
    std::string             note;       // stems over full scale, tape mismatches
    juce::File              folder;     // "<name> stems"
    std::vector<juce::File> files;      // mix first, then the stems, then fx
};

// --- Preset metadata ---
struct PresetInfo {
    std::string id;
    std::string name;
    RemixParams default_params;
};

// --- Separator metadata ---
struct SeparatorInfo {
    std::string id;           // "algorithmic", "demucs"
    std::string display_name; // "Fast split (FFT)", "Demucs ML (higher quality)"
};

// --- Audio file analysis result ---
struct FileAnalysis {
    float       bpm            = 0.0f;   // 0 = unknown (silence, no clear pulse)
    float       bpm_confidence = 0.0f;   // 0..1
    std::string key;                      // "" = unknown
    float       key_confidence = 0.0f;   // 0..1
    float       lufs           = 0.0f;   // integrated loudness (NaN if unmeasurable)
    float       duration_sec   = 0.0f;
    bool        loaded         = false;  // the file was decoded
    bool        valid() const { return bpm > 0.0f; }
};

} // namespace autoremix
