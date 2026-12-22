#pragma once
// Rhythm analysis (plan 35-02: AN-03, AN-04, AN-07, AN-09).
// STUB for the red tests: today's behaviour (fixed grid, bar 1 = first beat, 4/4).

#include "dsp/NativeAnalysis.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <vector>

namespace autoremix::dsp::analysis {

struct MeterEstimate    { int beats_per_bar = 4; double confidence = 0.0; };
struct DownbeatEstimate { int phase = 0;         double confidence = 0.0; };   // index of the first downbeat in beats

struct Rhythm {
    std::vector<double> beats, bars, phrases;
    MeterEstimate    meter;
    DownbeatEstimate downbeat;
};

inline std::vector<double> track_beats(const juce::AudioBuffer<float>& audio, double sr, double /*bpm*/)
{
    return detect_beats(audio, sr);
}

inline MeterEstimate estimate_meter(const juce::AudioBuffer<float>&, double, const std::vector<double>&)
{
    return {};
}

inline DownbeatEstimate estimate_downbeat(const juce::AudioBuffer<float>&, double,
                                          const std::vector<double>&, int)
{
    return {};
}

inline DownbeatEstimate estimate_downbeat_stems(const juce::AudioBuffer<float>&, const juce::AudioBuffer<float>&,
                                                double, const std::vector<double>&, int)
{
    return {};
}

inline std::vector<double> bars_from(const std::vector<double>& beats, int beats_per_bar, int phase)
{
    std::vector<double> bars;
    for (size_t i = (size_t) std::max(0, phase); i < beats.size(); i += (size_t) std::max(1, beats_per_bar))
        bars.push_back(beats[i]);
    return bars;
}

inline Rhythm analyze_rhythm(const juce::AudioBuffer<float>& audio, double sr)
{
    Rhythm r;
    r.beats   = detect_beats(audio, sr);
    r.bars    = bars_from(r.beats, 4, 0);
    r.phrases = phrase_times(r.bars, 4);
    return r;
}

// Complete entry point — all SongStructure fields populated.
inline SongStructure
analyze_structure(const juce::AudioBuffer<float>& audio, double sr)
{
    SongStructure s;
    if (audio.getNumSamples() == 0 || sr <= 0.0) return s;

    s.duration_seconds       = audio.getNumSamples() / sr;
    s.bpm                    = detect_bpm(audio, sr);
    s.key                    = detect_key(audio, sr);
    const auto rhythm        = analyze_rhythm(audio, sr);
    s.beat_times             = rhythm.beats;
    s.bar_times              = rhythm.bars;
    s.phrase_times           = rhythm.phrases;
    s.num_bars               = (int) s.bar_times.size();
    s.energy_per_bar         = energy_per_bar(audio, sr, s.bar_times);
    s.energy_peaks           = energy_peaks(s.energy_per_bar, 4);
    s.brightness_per_bar     = spectral_centroid_per_bar(audio, sr, s.bar_times);
    s.vocal_presence_per_bar = vocal_presence_per_bar(audio, sr, s.bar_times);
    s.section_boundaries     = section_boundaries(s.energy_per_bar,
                                                   s.brightness_per_bar, 4);
    s.cue_points             = auto_detect_cues(s);
    return s;
}

} // namespace autoremix::dsp::analysis
