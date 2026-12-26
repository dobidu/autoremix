#pragma once
// Compatibility of two analysed tracks (plan 36-01): STUBS for the red run.

#include "dsp/NativeAnalysis.h"
#include "dsp/NativeTrackAnalysis.h"

#include <string>
#include <vector>

namespace autoremix::dsp::compat {

using analysis::TrackAnalysis;

struct KeyShift {
    int         semitones = 0;     // shift for B
    double      score     = 0.0;
    std::string relation;          // same | fifth | relative | parallel | other | unknown
    bool        known     = false;
    std::string reason;
};

struct TempoRatio {
    double      ratio         = 1.0;   // B's beats counted × ratio
    double      effective_bpm = 0.0;   // bpm_B · ratio
    double      stretch       = 0.0;   // |ln(bpm_A / effective_bpm)|
    bool        known         = false;
    std::string reason;
};

struct Term {
    std::string name;
    double      value  = 0.5;
    double      weight = 0.0;
    std::string reason;
};

struct Roles {
    bool        a_vocal      = true;   // A gives the vocal, B the instrumental
    double      confidence   = 0.0;
    double      score_a_vocal = 0.0, score_b_vocal = 0.0;
    std::string reason;
};

struct Compatibility {
    double            score = 0.0;
    std::vector<Term> terms;
    KeyShift          key;
    TempoRatio        tempo;
    Roles             roles;
    double            gain_db = 0.0;   // for B
    std::string       gain_reason;
};

inline double key_shift_score(const std::string& key_a, const std::string& key_b, int s)
{
    (void) key_a; (void) key_b; (void) s;
    return 0.0;
}

inline KeyShift best_key_shift(const std::string& key_a, const std::string& key_b)
{
    KeyShift k;
    k.semitones = analysis::semitone_delta(key_b, key_a);
    return k;
}

inline TempoRatio tempo_ratio(double bpm_a, double bpm_b)
{
    TempoRatio t;
    t.effective_bpm = bpm_b;
    (void) bpm_a;
    return t;
}

inline Roles suggest_roles(const TrackAnalysis& a, const TrackAnalysis& b)
{
    (void) a; (void) b;
    return {};
}

inline double main_section_gain_db(const TrackAnalysis& a, const TrackAnalysis& b)
{
    (void) a; (void) b;
    return 0.0;
}

inline Compatibility compatibility(const TrackAnalysis& a, const TrackAnalysis& b)
{
    (void) a; (void) b;
    return {};
}

} // namespace autoremix::dsp::compat
