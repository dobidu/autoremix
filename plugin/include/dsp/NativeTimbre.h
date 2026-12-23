#pragma once
// Timbre curves per bar (plan 35-03): spectral balance (AN-08), percussive
// ratio (AN-11), energy curve (EN-02), vocal presence from the vocal stem (AN-06).
// RED STAGE: stubs.

#include "dsp/NativeAnalysis.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <vector>

namespace autoremix::dsp::analysis {

struct BandBalance {
    std::vector<float> low, mid, high;          // shares per bar, sum 1 (0 for silent bars)
    double low_mean = 0.0, mid_mean = 0.0, high_mean = 0.0;
};

inline BandBalance band_balance_per_bar(const juce::AudioBuffer<float>&, double,
                                        const std::vector<double>& bars)
{
    BandBalance b;
    b.low.assign(bars.size(), 0.0f); b.mid = b.low; b.high = b.low;
    return b;
}

inline std::vector<float> percussive_ratio_per_bar(const juce::AudioBuffer<float>&, double,
                                                   const std::vector<double>& bars)
{
    return std::vector<float>(bars.size(), 0.0f);
}

struct EnergyCurve {
    std::vector<float> db;              // K-weighted level per bar (LUFS-like dB)
    std::vector<float> onset_density;   // onsets per second
    std::vector<float> score;           // 0..1
};

inline EnergyCurve energy_curve(const juce::AudioBuffer<float>& audio, double sr,
                                const std::vector<double>& bars)
{
    EnergyCurve e;
    e.score = energy_per_bar(audio, sr, bars);
    e.db.assign(bars.size(), 0.0f);
    e.onset_density.assign(bars.size(), 0.0f);
    return e;
}

inline std::vector<float> vocal_presence_from_stem(const juce::AudioBuffer<float>&,
                                                   const juce::AudioBuffer<float>&, double,
                                                   const std::vector<double>& bars)
{
    return std::vector<float>(bars.size(), 0.0f);
}

} // namespace autoremix::dsp::analysis
