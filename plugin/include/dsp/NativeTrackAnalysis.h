#pragma once
// TrackAnalysis — one analysis result for every consumer (plan 35-01, D9).
//
// Stage 1 is computed from the mix when a file loads; stage 2 (plans 35-02..04)
// refines it from the stems. Every estimated value carries a confidence
// (0 = unknown). Engines and the cue overlay read the SongStructure view
// (to_song_structure), the UI reads FileAnalysis (to_file_analysis).
// Saved as JSON in the analysis cache (session/AnalysisCache.h).

#include "PluginTypes.h"
#include "dsp/NativeAnalysis.h"
#include "dsp/NativeLoudness.h"
#include "dsp/NativeTimbre.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace autoremix::dsp::analysis {

/** Bump when the analysis changes: cached results of another version are
 *  ignored and computed again. */
inline constexpr int kAnalysisVersion = 2;   // 2: rhythm (35-02)

struct TrackAnalysis {
    int    analysis_version = kAnalysisVersion;
    int    stage            = 1;        // 1 = mix, 2 = refined from stems
    double duration_sec     = 0.0;
    double sample_rate      = 0.0;

    double tempo_bpm        = 0.0;      // 0 = unknown
    double tempo_confidence = 0.0;
    double tempo_alt_bpm    = 0.0;      // other octave, 0 = none
    double tempo_alt_score  = 0.0;
    int    beats_per_bar    = 4;        // meter (3 or 4)
    double meter_confidence = 0.0;
    double downbeat_confidence = 0.0;
    // Stage 2: bar 1 as the drums and bass stems see it. Recorded only: bars
    // stay on the mix's downbeat (35-02 listening check: the stems did not
    // improve bar 1 on real music and moved one track to beat 3).
    double stem_downbeat_sec        = -1.0;   // first bar start, −1 = not measured
    double stem_downbeat_confidence = 0.0;
    std::string key;                    // "" = unknown
    double key_confidence   = 0.0;
    double tuning_cents     = 0.0;
    int    key_wheel        = 0;        // 1..12 on the wheel of fifths, 0 = unknown
    bool   key_minor        = false;
    // Stage 2: key of the vocals + other + bass stems (drums left out).
    std::string stem_key;
    double stem_key_confidence = 0.0;

    // Per-bar timbre curves (35-03), on structure.bar_times.
    struct Curves {
        std::vector<float> low, mid, high;        // spectral balance shares
        double low_mean = 0.0, mid_mean = 0.0, high_mean = 0.0;
        std::vector<float> percussive;            // P / (H + P)
        std::vector<float> energy_db, onset_density, energy;
        std::vector<float> vocal_presence_mix;    // stage-1 mix heuristic, kept after stage 2
    } curves;
    std::string vocal_source = "mix";   // where structure.vocal_presence_per_bar comes from: mix | stems

    loudness::Loudness loudness;

    SongStructure structure;            // beats, bars, phrases, per-bar curves, sections, cues

    bool valid() const { return duration_sec > 0.0; }
};

/** Stage-1 analysis of a decoded mix (any channel count; ≤ 2 used for loudness). */
inline TrackAnalysis analyze_mix(const juce::AudioBuffer<float>& audio, double sr,
                                 const std::function<bool()>& cancelled = {})
{
    TrackAnalysis a;
    const int n = audio.getNumSamples();
    if (n == 0 || sr <= 0.0) return a;
    auto stop = [&] { return cancelled && cancelled(); };

    juce::AudioBuffer<float> mono(1, n);
    mono.clear();
    for (int c = 0; c < audio.getNumChannels(); ++c)
        mono.addFrom(0, 0, audio, c, 0, n, 1.0f / (float) audio.getNumChannels());

    a.duration_sec = n / sr;
    a.sample_rate  = sr;
    const auto rhythm = analyze_rhythm(mono, sr);
    a.tempo_bpm           = rhythm.tempo.bpm;
    a.tempo_confidence    = rhythm.tempo.confidence;
    a.tempo_alt_bpm       = rhythm.tempo.alt_bpm;
    a.tempo_alt_score     = rhythm.tempo.alt_score;
    a.beats_per_bar       = rhythm.meter.beats_per_bar;
    a.meter_confidence    = rhythm.meter.confidence;
    a.downbeat_confidence = rhythm.downbeat.confidence;
    if (stop()) return a;
    const auto key = estimate_key(mono, sr);
    a.key            = key.key;
    a.key_confidence = key.confidence;
    if (stop()) return a;
    a.loudness = loudness::measure(audio, sr);
    if (stop()) return a;
    a.structure = analyze_structure(mono, sr, rhythm);
    return a;
}

/** Stage 2 (35-02): records bar 1 as the drums and bass stems (buffers at
 *  `sr`, same timeline as the mix) see it. Bars are not changed. Marks the
 *  analysis stage 2. */
inline void refine_with_stems(TrackAnalysis& a, const juce::AudioBuffer<float>& drums,
                              const juce::AudioBuffer<float>& bass, double sr)
{
    a.stage = 2;
    const auto& beats = a.structure.beat_times;
    const int m = a.beats_per_bar;
    if ((int) beats.size() < 2 * m) return;
    const auto d = estimate_downbeat_stems(drums, bass, sr, beats, m);
    a.stem_downbeat_sec        = beats[(size_t) d.phase];
    a.stem_downbeat_confidence = d.confidence;
}

/** Stage 2 (35-03): bar 1 from drums + bass (recorded), key from vocals + other +
 *  bass, vocal presence from the vocal stem. RED STAGE: downbeat only. */
inline void refine_with_stems(TrackAnalysis& a, const juce::AudioBuffer<float>& vocals,
                              const juce::AudioBuffer<float>& drums, const juce::AudioBuffer<float>& bass,
                              const juce::AudioBuffer<float>& other, double sr)
{
    juce::ignoreUnused(vocals, other);
    refine_with_stems(a, drums, bass, sr);
}

inline const SongStructure& to_song_structure(const TrackAnalysis& a) { return a.structure; }

inline autoremix::FileAnalysis to_file_analysis(const TrackAnalysis& a)
{
    autoremix::FileAnalysis fa;
    if (!a.valid()) return fa;
    fa.bpm            = (float) a.tempo_bpm;
    fa.bpm_confidence = (float) a.tempo_confidence;
    fa.key            = a.key;
    fa.key_confidence = (float) a.key_confidence;
    fa.lufs           = (float) a.loudness.integrated_lufs;
    fa.duration_sec   = (float) a.duration_sec;
    fa.loaded         = true;
    return fa;
}

// ── JSON ────────────────────────────────────────────────────────────────────
// NaN has no JSON form: written as null, read back as NaN.

namespace json_detail {

inline nlohmann::json num(double v) { return std::isfinite(v) ? nlohmann::json(v) : nlohmann::json(nullptr); }
inline double num(const nlohmann::json& j, const char* k)
{
    if (!j.contains(k) || j[k].is_null()) return loudness::kNaN;
    return j[k].get<double>();
}
template <typename T> std::vector<T> vec(const nlohmann::json& j, const char* k)
{
    if (!j.contains(k) || !j[k].is_array()) return {};
    return j[k].get<std::vector<T>>();
}

} // namespace json_detail

inline nlohmann::json to_json(const TrackAnalysis& a)
{
    using json_detail::num;
    const auto& s = a.structure;
    nlohmann::json cues = nlohmann::json::array();
    for (const auto& c : s.cue_points)
        cues.push_back({ { "name", c.name }, { "position_sec", c.position_sec },
                         { "color_rgb", c.color_rgb }, { "source", c.source } });
    return {
        { "analysis_version", a.analysis_version },
        { "stage", a.stage },
        { "duration_sec", a.duration_sec },
        { "sample_rate", a.sample_rate },
        { "tempo", { { "bpm", a.tempo_bpm }, { "confidence", a.tempo_confidence },
                     { "alt_bpm", a.tempo_alt_bpm }, { "alt_score", a.tempo_alt_score } } },
        { "meter", { { "beats_per_bar", a.beats_per_bar }, { "confidence", a.meter_confidence } } },
        { "downbeat", { { "confidence", a.downbeat_confidence },
                        { "stems_sec", a.stem_downbeat_sec },
                        { "stems_confidence", a.stem_downbeat_confidence } } },
        { "key", { { "name", a.key }, { "confidence", a.key_confidence } } },
        { "loudness", { { "integrated_lufs", num(a.loudness.integrated_lufs) },
                        { "short_term_max", num(a.loudness.short_term_max) },
                        { "lra_lu", num(a.loudness.lra_lu) },
                        { "true_peak_dbtp", num(a.loudness.true_peak_dbtp) },
                        { "sample_peak_dbfs", num(a.loudness.sample_peak_dbfs) } } },
        { "structure", {
            { "bpm", s.bpm }, { "key", s.key },
            { "beat_times", s.beat_times }, { "bar_times", s.bar_times }, { "phrase_times", s.phrase_times },
            { "energy_per_bar", s.energy_per_bar }, { "energy_peaks", s.energy_peaks },
            { "brightness_per_bar", s.brightness_per_bar },
            { "vocal_presence_per_bar", s.vocal_presence_per_bar },
            { "section_boundaries", s.section_boundaries },
            { "cue_points", cues },
            { "duration_seconds", s.duration_seconds }, { "num_bars", s.num_bars } } },
    };
}

/** Returns nothing for JSON that is not a TrackAnalysis of this version. Never throws. */
inline std::optional<TrackAnalysis> from_json(const nlohmann::json& j)
{
    using json_detail::num;
    using json_detail::vec;
    try {
        if (!j.is_object() || j.value("analysis_version", -1) != kAnalysisVersion) return std::nullopt;
        TrackAnalysis a;
        a.stage            = j.at("stage").get<int>();
        a.duration_sec     = j.at("duration_sec").get<double>();
        a.sample_rate      = j.at("sample_rate").get<double>();
        a.tempo_bpm        = j.at("tempo").at("bpm").get<double>();
        a.tempo_confidence = j.at("tempo").at("confidence").get<double>();
        a.tempo_alt_bpm    = j.at("tempo").at("alt_bpm").get<double>();
        a.tempo_alt_score  = j.at("tempo").at("alt_score").get<double>();
        a.beats_per_bar    = j.at("meter").at("beats_per_bar").get<int>();
        a.meter_confidence = j.at("meter").at("confidence").get<double>();
        a.downbeat_confidence = j.at("downbeat").at("confidence").get<double>();
        a.stem_downbeat_sec        = j.at("downbeat").at("stems_sec").get<double>();
        a.stem_downbeat_confidence = j.at("downbeat").at("stems_confidence").get<double>();
        a.key              = j.at("key").at("name").get<std::string>();
        a.key_confidence   = j.at("key").at("confidence").get<double>();
        const auto& l = j.at("loudness");
        a.loudness.integrated_lufs  = num(l, "integrated_lufs");
        a.loudness.short_term_max   = num(l, "short_term_max");
        a.loudness.lra_lu           = num(l, "lra_lu");
        a.loudness.true_peak_dbtp   = num(l, "true_peak_dbtp");
        a.loudness.sample_peak_dbfs = num(l, "sample_peak_dbfs");
        const auto& s = j.at("structure");
        auto& o = a.structure;
        o.bpm                    = s.at("bpm").get<double>();
        o.key                    = s.at("key").get<std::string>();
        o.beat_times             = vec<double>(s, "beat_times");
        o.bar_times              = vec<double>(s, "bar_times");
        o.phrase_times           = vec<double>(s, "phrase_times");
        o.energy_per_bar         = vec<float>(s, "energy_per_bar");
        o.energy_peaks           = vec<int>(s, "energy_peaks");
        o.brightness_per_bar     = vec<float>(s, "brightness_per_bar");
        o.vocal_presence_per_bar = vec<float>(s, "vocal_presence_per_bar");
        o.section_boundaries     = vec<int>(s, "section_boundaries");
        o.duration_seconds       = s.at("duration_seconds").get<double>();
        o.num_bars               = s.at("num_bars").get<int>();
        for (const auto& c : s.at("cue_points")) {
            CuePoint cp;
            cp.name         = c.at("name").get<std::string>();
            cp.position_sec = c.at("position_sec").get<double>();
            cp.color_rgb    = c.at("color_rgb").get<uint32_t>();
            cp.source       = c.at("source").get<std::string>();
            o.cue_points.push_back(std::move(cp));
        }
        return a;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

} // namespace autoremix::dsp::analysis
