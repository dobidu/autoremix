#pragma once
#include <juce_core/juce_core.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>
#include "PluginTypes.h"
#include "dsp/NativeAnalysis.h"
#include "dsp/NativeTrackAnalysis.h"
#include "jobs/JobRunner.h"
#include "session/SessionState.h"

// ─────────────────────────────────────────────────────────────────────────────
// ScreenId — identifies which screen is currently displayed in the main area.
// ─────────────────────────────────────────────────────────────────────────────
enum class ScreenId {
    Empty,        // no file loaded; drag-drop zone
    Separating,   // stem separation in progress
    StemsReady,   // 4 stem rows with waveforms + mix controls
    ModeParams,   // preset + BPM/pitch/reverb/chop params
    Render,       // render progress + done state
    Mashup        // pairwise mashup: pick stems from A or B + target BPM/key
};

// ─────────────────────────────────────────────────────────────────────────────
// ScreenContext — single mutable state bag shared by all screens and the editor.
// The editor owns one instance; screens hold a reference.
// All fields are safe to read/write on the message thread only.
// ─────────────────────────────────────────────────────────────────────────────
struct ScreenContext {
    // ── Audio file state ──────────────────────────────────────────────────────
    juce::String           file_path;
    float                  detected_bpm  = 120.0f;
    juce::String           detected_key;
    autoremix::StemPaths   stems;         // populated after separation completes
    juce::String           output_path;   // populated after render completes
    autoremix::session::FileStamp stamp;  // of file_path, once analysed (34.5-09)

    // ── Session (plan 34.5-09) ────────────────────────────────────────────────
    // Screens call this after changing the file, analysis, stems or output;
    // the editor copies them into the processor's session (saved with the
    // plugin state). Navigation also copies them.
    std::function<void()> session_changed;
    // Set by the editor when it restores a finished remix: ScreenRender opens
    // on its done state instead of rendering again.
    bool render_restored = false;

    // ── Registry data (populated from sidecar on connect) ─────────────────────
    std::vector<autoremix::PresetInfo>    presets;
    std::vector<autoremix::SeparatorInfo> separators;
    int selected_preset_idx    = 0;
    int selected_separator_idx = 0;

    // ── Parameters (plan 34.5-08) ─────────────────────────────────────────────
    // Remix values, stem gain/mute/solo and the mashup knobs are host
    // parameters owned by the processor; screens bind controls to them with
    // APVTS attachments and read them with params::snapshot_remix().
    juce::AudioProcessorValueTreeState* params = nullptr;
    juce::UndoManager*                  undo   = nullptr;

    // Selects preset idx and writes its values as one undo step.
    std::function<void(int)> select_preset;
    // Saves the current values as a user preset derived from the selected one.
    // Completion gets an empty string on success, else the error.
    std::function<void(const juce::String& name, std::function<void(juce::String)>)> save_preset;
    // Called by the analysis when the source tempo changes (old, new; 0 = unknown).
    std::function<void(float, float)> tempo_detected;

    // ── Navigation callback — set by editor before first use ──────────────────
    std::function<void(ScreenId)> navigate;

    // ── Status bar callback — set by editor ───────────────────────────────────
    std::function<void(const juce::String&)> set_status;

    // ── Audio preview callbacks — set by editor, wired to processor ───────────
    // Preview (original / remix) — exclusive: one file at a time
    std::function<void(const juce::File&)> play_preview;   // load + start
    std::function<void()>                  stop_preview;
    std::function<bool()>                  is_preview_playing;

    // Stem playback — 4 simultaneous streams, mixable
    std::function<void(int, const juce::File&)> play_stem;
    std::function<void(int)>                    stop_stem;
    std::function<bool(int)>                    is_stem_playing;
    std::function<void()>                       stop_all_stems;

    // Playback positions (0.0–1.0) — for cursor rendering
    std::function<double()>    get_preview_position;
    std::function<double(int)> get_stem_position;

    // Seek (ratio 0.0–1.0) — click-to-seek on waveforms
    std::function<void(int, double)> seek_stem;    // (stem_idx, ratio)
    std::function<void(double)>      seek_preview; // (ratio)

    // ── Track B + mashup state (populated by mashup flow; see Phase 21) ──────
    juce::String         file_path_b;
    float                detected_bpm_b = 120.0f;
    juce::String         detected_key_b;
    autoremix::StemPaths stems_b;
    autoremix::session::FileStamp stamp_b;
    bool                 mashup_mode_separating = false;  // ScreenSeparating reads this
    bool                 render_is_mashup       = false;  // ScreenRender reads this
    juce::String         mashup_output_path;
    float                mashup_target_bpm = 0.0f;
    juce::String         mashup_target_key;
    // Mashup template registry (Phase 21-05). populated by the editor at startup.
    std::vector<autoremix::MashupPresetInfo> mashup_presets;
    int   selected_mashup_preset_idx       = -1;     // -1 = Custom
    // Mashup knobs and per-track stem gains are host parameters (params::id::mash_*).

    std::function<void(autoremix::MashupParams,
                       std::function<void(autoremix::MashupResult)>)> run_mashup;

    // Invoked by ScreenStemsReady to open the track-B file picker and
    // run the analyze+separate pipeline for the second track.
    std::function<void()> start_mashup_flow;

    // ── Stem export (37-02, EX-01) ────────────────────────────────────────────
    // Parameters of the render the Render screen shows: the export renders the
    // stems with these, not with values changed after the render.
    std::optional<autoremix::RemixParams>  shown_remix_params;
    std::optional<autoremix::MashupParams> shown_mashup_params;
    // Starts the export of the shown render into `dest` as a job. progress
    // (done, total) and done run on the message thread; done is not guarded
    // (the caller guards its own lifetime). Returns the job's cancel token.
    std::function<autoremix::jobs::CancelToken(juce::File dest, bool post_fx,
                                               std::function<void(int, int)> progress,
                                               std::function<void(autoremix::StemExportResult)> done)> export_stems;

    // Background job runner (owned by the processor, outlives every screen).
    // Screens submit work here and guard completions with their own Lifetime.
    autoremix::jobs::JobRunner* jobs = nullptr;

    // ── Structural analysis + cue points (Phase 34) ───────────────────────────
    autoremix::dsp::analysis::SongStructure              song_structure;
    // Full analysis of track A / B (35-01); null until it lands.
    std::shared_ptr<const autoremix::dsp::analysis::TrackAnalysis> analysis, analysis_b;
    std::vector<autoremix::dsp::analysis::CuePoint>      cue_points;
    std::function<void()>                                on_cues_changed;
};
