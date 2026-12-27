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

#include <algorithm>
#include <cmath>
#include <array>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace autoremix::dsp::analysis {

/** Bump when the analysis changes: cached results of another version are
 *  ignored and computed again. */
inline constexpr int kAnalysisVersion = 6;   // 2: rhythm (35-02), 3: harmony + timbre (35-03), 4: sections (35-04), 5: chroma (36-01), 6: quieter first chorus = drop (36-03)

/** The chroma as stored: empty when nothing was measured. */
inline std::vector<float> stored_chroma(const std::array<float, 12>& c)
{
    float sum = 0.0f;
    for (float v : c) sum += v;
    return sum > 0.0f ? std::vector<float>(c.begin(), c.end()) : std::vector<float>{};
}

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
    // Stage 2: key of the vocals + other + bass stems (drums left out). It
    // replaces `key` (35-03 key_eval: 0.604 → 0.692 on 25 tracks); the mix's
    // estimate stays in mix_key.
    std::string stem_key;
    double stem_key_confidence = 0.0;
    std::string mix_key;
    double mix_key_confidence  = 0.0;
    std::string key_source = "mix";     // where `key` comes from: mix | stems
    // Mean 12-bin chroma (C first, L1-normalised) of the key estimate (36-01):
    // stage 1 from the mix, stage 2 from vocals + other + bass. Empty = not measured.
    std::vector<float> chroma, stem_chroma;

    // Per-bar timbre curves (35-03), on structure.bar_times.
    struct Curves {
        std::vector<float> low, mid, high;        // spectral balance shares
        double low_mean = 0.0, mid_mean = 0.0, high_mean = 0.0;
        std::vector<float> percussive;            // P / (H + P)
        std::vector<float> energy_db, onset_density, energy;
        std::vector<float> vocal_presence_mix;    // stage-1 mix heuristic, kept after stage 2
    } curves;
    std::string vocal_source = "mix";   // where structure.vocal_presence_per_bar comes from: mix | stems

    // Sections (35-04) on structure.bar_times: boundaries from self-similarity
    // of the mix; stage 1 labels from the curves above, stage 2 labels from
    // the stems' energy shares (same boundaries). Auto cues follow `sections`.
    std::vector<Section> sections, stem_sections;

    loudness::Loudness loudness;

    SongStructure structure;            // beats, bars, phrases, per-bar curves, sections, cues

    bool valid() const { return duration_sec > 0.0; }
};

/** The SongStructure's sections as a Segmentation (first start = bar 0). */
inline Segmentation segmentation_of(const SongStructure& s)
{
    Segmentation g;
    g.starts.push_back(0);
    g.confidence.push_back(1.0f);
    for (size_t i = 0; i < s.section_boundaries.size(); ++i) {
        g.starts.push_back(s.section_boundaries[i]);
        g.confidence.push_back(i < s.section_confidence.size() ? s.section_confidence[i] : 0.0f);
    }
    g.group = s.section_group;
    g.group.resize(g.starts.size(), 0);
    return g;
}

inline LabelInputs label_inputs_of(const TrackAnalysis& a)
{
    LabelInputs in;
    in.energy        = a.curves.energy;
    in.percussive    = a.curves.percussive;
    in.low           = a.curves.low;
    in.onset_density = a.curves.onset_density;
    return in;
}

/** Each stem's share of the four stems' power, per bar of `bars`. */
inline std::array<std::vector<float>, 4>
stem_shares_per_bar(const std::array<const juce::AudioBuffer<float>*, 4>& stems, double sr,
                    const std::vector<double>& bars)
{
    std::array<std::vector<float>, 4> out;
    int n = std::numeric_limits<int>::max();
    for (const auto* b : stems) n = std::min(n, b->getNumSamples());
    for (auto& v : out) v.assign(bars.size(), 0.0f);
    for (size_t i = 0; i < bars.size(); ++i) {
        const int s = std::clamp((int) (bars[i] * sr), 0, n);
        const int e = std::clamp(i + 1 < bars.size() ? (int) (bars[i + 1] * sr) : n, s, n);
        std::array<double, 4> p{};
        for (size_t k = 0; k < 4; ++k)
            for (int c = 0; c < stems[k]->getNumChannels(); ++c) {
                const float* x = stems[k]->getReadPointer(c);
                for (int j = s; j < e; ++j) p[k] += (double) x[j] * x[j];
            }
        const double t = p[0] + p[1] + p[2] + p[3];
        if (t > 1e-12)
            for (size_t k = 0; k < 4; ++k) out[k][i] = (float) (p[k] / t);
    }
    return out;
}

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
    a.tuning_cents   = key.tuning_cents;
    const auto wheel = wheel_of(a.key);
    a.key_wheel = wheel.number;
    a.key_minor = wheel.minor;
    a.mix_key            = a.key;
    a.mix_key_confidence = a.key_confidence;
    a.chroma             = stored_chroma(key.chroma);
    if (stop()) return a;
    a.loudness = loudness::measure(audio, sr);
    if (stop()) return a;
    a.structure = analyze_structure(mono, sr, rhythm);
    if (stop()) return a;
    const auto& bars = a.structure.bar_times;
    auto& c = a.curves;
    auto [balance, percussive] = balance_and_percussive(mono, sr, bars);
    c.low = balance.low; c.mid = balance.mid; c.high = balance.high;
    c.low_mean = balance.low_mean; c.mid_mean = balance.mid_mean; c.high_mean = balance.high_mean;
    c.percussive = std::move(percussive);
    if (stop()) return a;
    auto energy = energy_curve(audio, sr, bars);
    c.energy_db = std::move(energy.db);
    c.onset_density = std::move(energy.onset_density);
    c.energy = std::move(energy.score);
    c.vocal_presence_mix = a.structure.vocal_presence_per_bar;
    a.sections = label_sections(segmentation_of(a.structure), a.structure.num_bars, label_inputs_of(a));
    a.structure.cue_points = section_cues(a.sections, bars);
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

/** Stage 2 (35-03), all four stems (same length and timeline as the mix):
 *  bar 1 from drums + bass (recorded only, as above); the key of vocals +
 *  other + bass, drums left out, which becomes the key; vocal presence per bar
 *  from the vocal stem, which replaces the mix heuristic in the SongStructure
 *  (the mix heuristic stays in curves.vocal_presence_mix). */
inline void refine_with_stems(TrackAnalysis& a, const juce::AudioBuffer<float>& vocals,
                              const juce::AudioBuffer<float>& drums, const juce::AudioBuffer<float>& bass,
                              const juce::AudioBuffer<float>& other, double sr)
{
    refine_with_stems(a, drums, bass, sr);
    const int n = std::min({ vocals.getNumSamples(), drums.getNumSamples(), bass.getNumSamples(),
                             other.getNumSamples() });
    const int ch = std::min({ vocals.getNumChannels(), drums.getNumChannels(), bass.getNumChannels(),
                              other.getNumChannels() });
    if (n == 0 || ch == 0) return;

    juce::AudioBuffer<float> tonal(ch, n), mix(ch, n);
    for (int c = 0; c < ch; ++c) {
        tonal.copyFrom(c, 0, vocals, c, 0, n);
        tonal.addFrom(c, 0, other, c, 0, n);
        tonal.addFrom(c, 0, bass, c, 0, n);
        mix.copyFrom(c, 0, tonal, c, 0, n);
        mix.addFrom(c, 0, drums, c, 0, n);
    }
    const auto k = estimate_key(tonal, sr, stem_key_options());
    a.stem_key            = k.key;
    a.stem_key_confidence = k.confidence;
    a.stem_chroma         = stored_chroma(k.chroma);
    if (!k.key.empty()) {
        a.key            = k.key;
        a.key_confidence = k.confidence;
        const auto wheel = wheel_of(k.key);
        a.key_wheel = wheel.number;
        a.key_minor = wheel.minor;
        a.structure.key = k.key;
        a.key_source = "stems";
    }

    a.structure.vocal_presence_per_bar = vocal_presence_from_stem(vocals, mix, sr, a.structure.bar_times);
    a.vocal_source = "stems";

    // Sections relabelled from the stems (35-04); boundaries and cues stay.
    const auto shares = stem_shares_per_bar({ &vocals, &drums, &bass, &other }, sr, a.structure.bar_times);
    auto in = label_inputs_of(a);
    in.vocals = shares[0];
    in.drums  = shares[1];
    in.bass   = shares[2];
    a.stem_sections = label_sections(segmentation_of(a.structure), a.structure.num_bars, in);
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
    auto sections = [](const std::vector<Section>& v) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& x : v)
            arr.push_back({ { "start_bar", x.start_bar }, { "end_bar", x.end_bar }, { "label", x.label },
                            { "group", x.group }, { "boundary_confidence", x.boundary_confidence },
                            { "label_confidence", x.label_confidence } });
        return arr;
    };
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
        { "key", { { "name", a.key }, { "confidence", a.key_confidence },
                   { "tuning_cents", a.tuning_cents }, { "wheel", a.key_wheel }, { "minor", a.key_minor },
                   { "stems_name", a.stem_key }, { "stems_confidence", a.stem_key_confidence },
                   { "mix_name", a.mix_key }, { "mix_confidence", a.mix_key_confidence },
                   { "source", a.key_source },
                   { "chroma", a.chroma }, { "stems_chroma", a.stem_chroma } } },
        { "curves", {
            { "low", a.curves.low }, { "mid", a.curves.mid }, { "high", a.curves.high },
            { "low_mean", a.curves.low_mean }, { "mid_mean", a.curves.mid_mean }, { "high_mean", a.curves.high_mean },
            { "percussive", a.curves.percussive },
            { "energy_db", a.curves.energy_db }, { "onset_density", a.curves.onset_density },
            { "energy", a.curves.energy },
            { "vocal_presence_mix", a.curves.vocal_presence_mix },
            { "vocal_source", a.vocal_source } } },
        { "sections", sections(a.sections) },
        { "stem_sections", sections(a.stem_sections) },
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
            { "section_confidence", s.section_confidence },
            { "section_group", s.section_group },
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
        a.tuning_cents     = j.at("key").at("tuning_cents").get<double>();
        a.key_wheel        = j.at("key").at("wheel").get<int>();
        a.key_minor        = j.at("key").at("minor").get<bool>();
        a.stem_key            = j.at("key").at("stems_name").get<std::string>();
        a.stem_key_confidence = j.at("key").at("stems_confidence").get<double>();
        a.mix_key             = j.at("key").at("mix_name").get<std::string>();
        a.mix_key_confidence  = j.at("key").at("mix_confidence").get<double>();
        a.key_source          = j.at("key").at("source").get<std::string>();
        a.chroma              = vec<float>(j.at("key"), "chroma");
        a.stem_chroma         = vec<float>(j.at("key"), "stems_chroma");
        const auto& cv = j.at("curves");
        a.curves.low       = vec<float>(cv, "low");
        a.curves.mid       = vec<float>(cv, "mid");
        a.curves.high      = vec<float>(cv, "high");
        a.curves.low_mean  = cv.at("low_mean").get<double>();
        a.curves.mid_mean  = cv.at("mid_mean").get<double>();
        a.curves.high_mean = cv.at("high_mean").get<double>();
        a.curves.percussive    = vec<float>(cv, "percussive");
        a.curves.energy_db     = vec<float>(cv, "energy_db");
        a.curves.onset_density = vec<float>(cv, "onset_density");
        a.curves.energy        = vec<float>(cv, "energy");
        a.curves.vocal_presence_mix = vec<float>(cv, "vocal_presence_mix");
        a.vocal_source = cv.at("vocal_source").get<std::string>();
        auto read_sections = [](const nlohmann::json& arr) {
            std::vector<Section> v;
            for (const auto& x : arr) {
                Section sec;
                sec.start_bar = x.at("start_bar").get<int>();
                sec.end_bar   = x.at("end_bar").get<int>();
                sec.label     = x.at("label").get<std::string>();
                sec.group     = x.at("group").get<int>();
                sec.boundary_confidence = x.at("boundary_confidence").get<float>();
                sec.label_confidence    = x.at("label_confidence").get<float>();
                v.push_back(std::move(sec));
            }
            return v;
        };
        a.sections      = read_sections(j.at("sections"));
        a.stem_sections = read_sections(j.at("stem_sections"));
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
        o.section_confidence     = vec<float>(s, "section_confidence");
        o.section_group          = vec<int>(s, "section_group");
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
