#pragma once
// Harmony analysis (plan 35-03, AN-05/AN-11): median-filter HPSS, tuning,
// key from harmonic content with a choice of key profiles, the key's position
// on the wheel of fifths and a distance between keys.
//
// Included at the end of NativeAnalysis.h (before NativeRhythm.h).
// RED STAGE: stubs with today's behaviour.

#include "dsp/NativeAnalysis.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <string>
#include <vector>

namespace autoremix::dsp::analysis {

enum class KeyProfile { krumhansl, temperley, electronic };

struct KeyOptions {
    KeyProfile profile       = KeyProfile::krumhansl;
    bool       harmonic_only = true;    // HPSS: drop the percussive part
    bool       tuning        = true;    // shift the pitch grid by the measured tuning
    double     bass_weight   = 1.0;     // weight of bins below 250 Hz
};

inline KeyEstimate estimate_key(const juce::AudioBuffer<float>& audio, double sr, const KeyOptions&)
{
    return estimate_key(audio, sr);
}

struct Hpss { std::vector<std::vector<float>> harmonic, percussive; };

inline Hpss hpss(const std::vector<std::vector<float>>& mag, int = 17, int = 17)
{
    Hpss h;
    h.harmonic = mag;
    h.percussive.assign(mag.size(), std::vector<float>(mag.empty() ? 0 : mag[0].size(), 0.0f));
    return h;
}

inline double estimate_tuning(const juce::AudioBuffer<float>&, double) { return 0.0; }

struct WheelPos { int number = 0; bool minor = false; };   // number 1..12, 0 = unknown

inline WheelPos wheel_of(const std::string&) { return {}; }

inline int key_distance(const std::string&, const std::string&) { return -1; }

} // namespace autoremix::dsp::analysis
