#pragma once
// Mashup suggestions (plan 36-04): seven rule-based suggestion types built on
// the 36-01 compatibility (key shift, tempo ratio, roles, gain), the 36-02
// transitions and the 36-03 arrangements. Pure functions on TrackAnalysis, no
// audio and no UI. Each suggestion carries plain reasons and the settings that
// Apply writes into the host parameters (params::apply_suggestion).
//
//   harmonic_blend           overlay, auto tempo / key / gain, the roles' stems
//   key_shifted              the same, only when B needs a key shift
//   vocal_over_instrumental  AR-02 (swap_ab when B gives the vocal)
//   drum_swap                AR-01 (A needs labelled drops)
//   energy_transition        TR-08 + EN-01: A→B transition, type from the stems' roles
//   half_time                AR-03 (only when half or double time fits)
//   breakdown_to_drop        AR-04 (only when A's build hands over to B's drop)
//
// score = compatibility score × fit; the list is sorted by score, ties by the
// order above. Deterministic.

#include "dsp/NativeArrangements.h"
#include "dsp/NativeCompatibility.h"
#include "dsp/NativeTrackAnalysis.h"

#include <array>
#include <string>
#include <vector>

namespace autoremix::dsp::suggestions {

using analysis::TrackAnalysis;

/** What Apply sets. Gains in kStemNames order (vocals, drums, bass, other). */
struct Settings {
    std::string mode            = "overlay";      // overlay | transition
    std::string arrangement     = "none";         // none | drum_swap | vocal_over_instrumental | half_time | breakdown_to_drop
    std::string transition_type = "crossfade";    // crossfade | bass_swap | echo_out | vocal_echo_out | filter_sweep
    std::string crossfade_curve = "equal_power";  // equal_power | linear | s_curve | cut
    int         transition_bars = 0;              // 0 = from the sections
    bool        auto_tempo  = true;
    bool        auto_key    = true;
    bool        auto_gain   = true;
    bool        phrase_lock = false;
    bool        riser       = false;
    bool        swap_ab     = false;              // B's vocal over A's music: tracks swapped
    std::array<float, 4> gains_a { 1.0f, 0.0f, 0.0f, 1.0f };
    std::array<float, 4> gains_b { 0.0f, 1.0f, 1.0f, 0.0f };
};

struct Suggestion {
    std::string              type;      // see the file comment
    std::string              title;     // "Drum swap"
    double                   fit   = 0.0;
    double                   score = 0.0;
    std::vector<std::string> reasons;   // first = why this type; then the compatibility reasons
    Settings                 settings;
};

/** Every applicable suggestion for A (first track) and B, best first. */
inline std::vector<Suggestion> suggest(const TrackAnalysis& a, const TrackAnalysis& b)
{
    (void) a; (void) b;
    return {};
}

} // namespace autoremix::dsp::suggestions
