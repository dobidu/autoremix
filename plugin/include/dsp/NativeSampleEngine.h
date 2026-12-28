#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// NativeSampleEngine — Phase 33-02
//
// Placement resolution + sample mixing using SongStructure from Phase 31.
//
// Pipeline:
//   resolve_placement(anchor, SongStructure, SampleEntry) → source position_sec
//   resolve_output_placement(anchor, song, ArrangementMap, entry) → output sec
//   load_and_stretch_sample(SampleEntry, target_sr, target_bpm, fmt) → AudioBuffer
//   mix_sample_into(dest, sample, position_sec, sr, gain, fade_ms)
//   apply_samples(dest, sr, dest_bpm, SongStructure, placements, fmt)
// ─────────────────────────────────────────────────────────────────────────────

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include "NativeAnalysis.h"
#include "NativeSampleLibrary.h"
#include "TimePitchStretcher.h"
#include "NativeResample.h"

namespace autoremix::dsp::samples {

// ─────────────────────────────────────────────────────────────────────────────
// SamplePlacement — resolved position for one sample in the output buffer
// ─────────────────────────────────────────────────────────────────────────────

struct SamplePlacement {
    SampleEntry entry;
    double      position_sec = 0.0;
    float       gain         = 1.0f;
    float       fade_ms      = 10.0f;
};

// ─────────────────────────────────────────────────────────────────────────────
// resolve_placement — anchor string → position in seconds
// ─────────────────────────────────────────────────────────────────────────────

inline double
resolve_placement(const std::string& anchor,
                  const analysis::SongStructure& song,
                  const SampleEntry& entry,
                  const std::vector<analysis::Section>* sections = nullptr,
                  const std::vector<analysis::CuePoint>* user_cues = nullptr)
{
    // Cues and the labelled drop (36-03) when the analysis' sections are given.
    if (anchor.rfind("cue:", 0) == 0) {
        static const std::vector<analysis::Section> kNone;
        static const std::vector<analysis::CuePoint> kNoCues;
        const auto h = analysis::resolve_section_anchor(anchor, sections ? *sections : kNone, song.bar_times,
                                                        user_cues ? *user_cues : kNoCues, song.cue_points);
        if (h.bar >= 0) return song.bar_time_at(h.bar);
        juce::Logger::writeToLog("[SampleEngine] cue not found, fallback to the drop: " + juce::String(anchor));
        return resolve_placement("drop", song, entry);
    }
    if (sections && (anchor == "drop" || anchor == "pre_drop")) {
        for (const auto& s : *sections)
            if (s.label == "drop")
                return song.bar_time_at(anchor == "drop" ? s.start_bar : std::max(0, s.start_bar - 2));
    }
    if (anchor == "pre_drop") {
        if (song.energy_peaks.empty()) return 0.0;
        const int bar = std::max(0, song.energy_peaks[0] - 2);
        return song.bar_time_at(bar);
    }
    if (anchor == "drop" || anchor == "energy_peak") {
        if (song.energy_peaks.empty()) return song.duration_seconds * 0.5;
        return song.bar_time_at(song.energy_peaks[0]);
    }
    if (anchor == "vocal_gap") {
        for (int i = 0; i < (int)song.vocal_presence_per_bar.size(); ++i)
            if (song.vocal_presence_per_bar[(size_t)i] < 0.3f)
                return song.bar_time_at(i);
        return 0.0;
    }
    if (anchor.size() > 4 && anchor.substr(0, 4) == "bar:") {
        try {
            int n = std::stoi(anchor.substr(4));
            return song.bar_time_at(n);
        } catch (...) {}
    }
    if (anchor.size() > 7 && anchor.substr(0, 7) == "phrase:") {
        try {
            size_t n = (size_t)std::stoi(anchor.substr(7));
            if (n < song.phrase_times.size()) return song.phrase_times[n];
        } catch (...) {}
    }
    if (anchor == "end") {
        const double dur = entry.end_sec > 0.0 ? entry.end_sec - entry.start_sec
                                                : entry.duration_sec;
        return std::max(0.0, song.duration_seconds - dur);
    }
    return 0.0;
}

// ─────────────────────────────────────────────────────────────────────────────
// ArrangementMap — where each source range landed in the rearranged output
// (Phase 34.5-06, REVIEW R-27). The structured remix reorders and loops
// sections, so a source time is not an output time.
// ─────────────────────────────────────────────────────────────────────────────

struct ArrangementSegment {
    double src_start = 0.0;   // seconds in the source
    double src_end   = 0.0;
    double out_start = 0.0;   // seconds in the output
};

struct ArrangementMap {
    std::vector<ArrangementSegment> segments;       // one per appended copy
    std::vector<double>             out_bar_times;  // output bar grid
    double                          out_duration = 0.0;

    /** Record one appended copy of source bars [first_bar, end_bar) that
     *  starts at src_start and lasts `length` seconds. */
    void append(const analysis::SongStructure& song, int first_bar, int end_bar,
                double src_start, double length)
    {
        const double out_start = out_duration;
        segments.push_back({ src_start, src_start + length, out_start });
        for (int b = std::max(0, first_bar);
             b < end_bar && b < (int) song.bar_times.size(); ++b) {
            const double t = song.bar_times[(size_t) b] - src_start;
            if (t >= 0.0 && t < length) out_bar_times.push_back(out_start + t);
        }
        out_duration += length;
    }
};

/** Output time of a source time: the first copy that contains it; if none
 *  does, the start of the copy whose source range is nearest. An empty map
 *  returns the source time unchanged. */
inline double
map_to_output(const ArrangementMap& map, double src_sec)
{
    if (map.segments.empty()) return src_sec;
    for (const auto& seg : map.segments)
        if (src_sec >= seg.src_start && src_sec < seg.src_end)
            return seg.out_start + (src_sec - seg.src_start);

    const ArrangementSegment* best = &map.segments.front();
    double best_d = 1e300;
    for (const auto& seg : map.segments) {
        const double d = src_sec < seg.src_start ? seg.src_start - src_sec
                                                 : src_sec - seg.src_end;
        if (d < best_d) { best_d = d; best = &seg; }
    }
    return best->out_start;
}

/** Placement on the output timeline. "bar:N" / "phrase:N" count output bars
 *  (a phrase is 4 bars), "end" is the output end; source-feature anchors
 *  (drop, pre_drop, energy_peak, vocal_gap) are found in the source song and
 *  mapped through the arrangement. Returns a negative value when the anchor
 *  points past the output (caller skips the sample). */
inline double
resolve_output_placement(const std::string& anchor,
                         const analysis::SongStructure& song,
                         const ArrangementMap& map,
                         const SampleEntry& entry,
                         const std::vector<analysis::Section>* sections = nullptr,
                         const std::vector<analysis::CuePoint>* user_cues = nullptr)
{
    auto output_bar = [&](long n) {
        if (n < 0 || n >= (long) map.out_bar_times.size()) return -1.0;
        return map.out_bar_times[(size_t) n];
    };
    if (anchor.size() > 4 && anchor.substr(0, 4) == "bar:") {
        try { return output_bar(std::stol(anchor.substr(4))); } catch (...) {}
        return -1.0;
    }
    if (anchor.size() > 7 && anchor.substr(0, 7) == "phrase:") {
        try { return output_bar(4 * std::stol(anchor.substr(7))); } catch (...) {}
        return -1.0;
    }
    if (anchor == "end") {
        const double dur = entry.end_sec > 0.0 ? entry.end_sec - entry.start_sec
                                                : entry.duration_sec;
        return std::max(0.0, map.out_duration - dur);
    }
    if (anchor == "pre_drop" || anchor == "drop" || anchor == "energy_peak"
        || anchor == "vocal_gap")
        return map_to_output(map, resolve_placement(anchor, song, entry, sections, user_cues));
    if (anchor.rfind("cue:", 0) == 0)
        return map_to_output(map, resolve_placement(anchor, song, entry, sections, user_cues));
    return 0.0;
}

// ─────────────────────────────────────────────────────────────────────────────
// load_and_stretch_sample — load audio at the render rate; stretch loops only
// ─────────────────────────────────────────────────────────────────────────────

inline juce::AudioBuffer<float>
load_and_stretch_sample(const SampleEntry& entry,
                        double             target_sr,
                        double             target_bpm,
                        juce::AudioFormatManager& fmt)
{
    juce::AudioBuffer<float> empty;
    std::unique_ptr<juce::AudioFormatReader> reader(
        fmt.createReaderFor(juce::File(entry.path)));
    if (!reader) return empty;

    const double sr      = reader->sampleRate;
    const double cue_in  = entry.start_sec;
    const double cue_out = (entry.end_sec > 0.0) ? entry.end_sec : entry.duration_sec;
    const int    start   = (int)(cue_in  * sr);
    const int    len     = std::max(1, (int)((cue_out - cue_in) * sr));

    const int ch = std::min((int)reader->numChannels, 2);
    juce::AudioBuffer<float> buf(ch, len);
    buf.clear();
    reader->read(&buf, 0, len, start, true, ch > 1);
    if (ch == 1) {
        buf.setSize(2, len, true, false, true);
        buf.copyFrom(1, 0, buf, 0, 0, len);
    }

    // Bring the sample to the render rate (R-26): a 48 kHz riser in a
    // 44.1 kHz render must keep its pitch and length.
    double out_sr = sr;
    if (target_sr > 0.0 && std::abs(sr - target_sr) > 0.5) {
        buf    = resample(buf, sr, target_sr);
        out_sr = target_sr;
    }

    // Only loops have a meaningful tempo. One-shots, risers, impacts, fx...
    // keep their length whatever BPM the scan guessed for them.
    if (entry.category == "loop" && entry.bpm > 0.0 && target_bpm > 0.0
        && std::abs(entry.bpm - target_bpm) > 1.0)
    {
        // Time ratio = output/input duration: bpm/target (90 → 120 = 0.75).
        const double ratio = std::clamp(entry.bpm / target_bpm, 0.5, 2.0);
        TimePitchStretcher tps((int) out_sr, 2, stretch::Quality::fast);   // D14: samples stay R2
        tps.setTimeRatio(ratio);
        buf = tps.process(buf);
    }

    return buf;
}

// ─────────────────────────────────────────────────────────────────────────────
// mix_sample_into — add sample to dest at position_sec with gain + fade
// ─────────────────────────────────────────────────────────────────────────────

inline void
mix_sample_into(juce::AudioBuffer<float>&       dest,
                const juce::AudioBuffer<float>& sample,
                double  position_sec,
                double  dest_sr,
                float   gain,
                float   fade_ms)
{
    const int dest_N   = dest.getNumSamples();
    const int dest_ch  = dest.getNumChannels();
    const int samp_N   = sample.getNumSamples();
    const int samp_ch  = sample.getNumChannels();
    const int start    = (int)(position_sec * dest_sr);
    const int fade_n   = std::max(1, (int)(fade_ms / 1000.0 * dest_sr));

    for (int i = 0; i < samp_N; ++i) {
        const int dst_i = start + i;
        if (dst_i < 0 || dst_i >= dest_N) continue;

        // Linear fade-in / fade-out envelope
        float env = 1.0f;
        if (i < fade_n)
            env = (float)i / (float)fade_n;
        else if (i >= samp_N - fade_n)
            env = (float)(samp_N - 1 - i) / (float)fade_n;

        for (int c = 0; c < dest_ch; ++c) {
            const int src_c = (samp_ch == 1) ? 0 : std::min(c, samp_ch - 1);
            const float s   = sample.getSample(src_c, i) * gain * env;
            dest.setSample(c, dst_i, dest.getSample(c, dst_i) + s);   // no clamp: the output stage holds the peak (R-39)
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// apply_samples — apply all placements to the rendered output buffer
// ─────────────────────────────────────────────────────────────────────────────

inline void
apply_samples(juce::AudioBuffer<float>&             dest,
              double                                dest_sr,
              double                                dest_bpm,
              const analysis::SongStructure&        song,
              const std::vector<SamplePlacement>&   placements,
              juce::AudioFormatManager&             fmt)
{
    juce::ignoreUnused(song);  // reserved for future per-placement analysis
    // Samples are added sound: in a stem render (37-02) they go to the fx stem only.
    if (!tape::additive()) return;

    for (const auto& p : placements) {
        auto buf = load_and_stretch_sample(p.entry, dest_sr, dest_bpm, fmt);
        if (buf.getNumSamples() == 0) {
            juce::Logger::writeToLog("[SampleEngine] skip (load failed): "
                + p.entry.path);
            continue;
        }
        mix_sample_into(dest, buf, p.position_sec, dest_sr, p.gain, p.fade_ms);
    }
}

} // namespace autoremix::dsp::samples
