#pragma once
// Song structure (plan 35-04): section boundaries from bar-level
// self-similarity (AN-10), section labels and repetition groups (AN-12).
// RED STAGE: stubs with today's behaviour.

#include "dsp/NativeAnalysis.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <string>
#include <vector>

namespace autoremix::dsp::analysis {

/** Section starts (bar indices, first = 0), a confidence per start and a
 *  repetition group per section (0 = A, 1 = B, ...). */
struct Segmentation {
    std::vector<int>   starts;
    std::vector<float> confidence;
    std::vector<int>   group;
};

inline Segmentation segment_bars(const juce::AudioBuffer<float>&, double, const SongStructure& s)
{
    Segmentation out;
    out.starts.push_back(0);
    for (int b : s.section_boundaries) if (b > 0) out.starts.push_back(b);
    out.confidence.assign(out.starts.size(), 0.0f);
    for (size_t i = 0; i < out.starts.size(); ++i) out.group.push_back((int) i);
    return out;
}

/** Per-bar inputs for labelling. Stem shares are empty in stage 1. */
struct LabelInputs {
    std::vector<float> energy, percussive, low, onset_density;   // 35-03 curves
    std::vector<float> drums, bass, vocals;                      // stems' share of the mix energy
};

struct Section {
    int         start_bar = 0, end_bar = 0;   // [start, end)
    std::string label;                        // intro | verse | build | drop | breakdown | outro
    int         group = 0;                    // repetition group, 0 = A
    float       boundary_confidence = 0.0f;
    float       label_confidence    = 0.0f;
};

inline std::vector<Section> label_sections(const Segmentation& seg, int num_bars, const LabelInputs&)
{
    std::vector<Section> out;
    for (size_t i = 0; i < seg.starts.size(); ++i) {
        Section s;
        s.start_bar = seg.starts[i];
        s.end_bar   = i + 1 < seg.starts.size() ? seg.starts[i + 1] : num_bars;
        s.label     = "verse";
        s.group     = seg.group[i];
        out.push_back(s);
    }
    return out;
}

/** Group letter: 0 → "A". */
inline std::string group_name(int g) { return std::string(1, (char) ('A' + (g % 26))); }

} // namespace autoremix::dsp::analysis
