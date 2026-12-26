#pragma once
// Mashup arrangements (plan 36-03): phrase lock (former 34-04), drum swap by
// phrase (AR-01), vocal over instrumental with a 1–4 kHz carve-out and vocal
// riding (AR-02), half-time pairing (AR-03) and the breakdown-to-drop handoff
// window (AR-04). Pure DSP and bar maths on buffers and TrackAnalysis values;
// header-only, no UI. The renders live in NativeMashupEngine.h /
// NativeTransitionRender.h.

#include "dsp/NativeAnalysis.h"
#include "dsp/NativeCompatibility.h"
#include "dsp/NativeTrackAnalysis.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace autoremix::dsp::arrangements {

// ── Phrase lock ─────────────────────────────────────────────────────────────

/** Where B's sample 0 lands on A's output timeline, and why. */
struct Lock {
    double      offset_sec = 0.0;   // > 0: B starts later (padded), < 0: B's head is dropped
    std::string anchor;             // "cue NAME" | "main sections" | "bar 0"
};

/** B shifted so one of its downbeats lands on one of A's (both after their
 *  stretch). Anchor, first that exists: a user cue name on both tracks
 *  (case-insensitive; auto cues ignored), B's first main bar on A's first main
 *  bar (compat::main_bars), B's bar 0 on A's bar 0. */
inline Lock phrase_lock(const analysis::TrackAnalysis& a, const analysis::TrackAnalysis& b,
                        double stretch_a, double stretch_b,
                        const std::vector<analysis::CuePoint>& cues_a = {},
                        const std::vector<analysis::CuePoint>& cues_b = {})
{
    (void) a; (void) b; (void) stretch_a; (void) stretch_b; (void) cues_a; (void) cues_b;
    return {};
}

// ── AR-01 drum swap ─────────────────────────────────────────────────────────

inline constexpr int kSwapPhraseBars = 8;

/** Bar spans [start, end) of A where B's drums play: A's main sections with
 *  their edges snapped to the nearest phrase of `phrase_bars`. */
inline std::vector<std::pair<int, int>> drum_swap_spans(const analysis::TrackAnalysis& a,
                                                        int phrase_bars = kSwapPhraseBars)
{
    (void) a; (void) phrase_bars;
    return {};
}

// ── AR-02 vocal over instrumental ───────────────────────────────────────────

inline constexpr double kCarveHz       = 2000.0;
inline constexpr double kCarveQ        = 0.7;
inline constexpr double kCarveMaxDb    = 6.0;
inline constexpr double kRideOverDb    = 3.0;   // vocal over the instrumental, 1–4 kHz
inline constexpr double kRideMaxDb     = 6.0;

/** Dynamic peaking cut at 2 kHz (Q 0.7) on the instrumental, its depth
 *  following the vocal's 1–4 kHz envelope, at most kCarveMaxDb. */
inline void vocal_carve(juce::AudioBuffer<float>& instrumental, const juce::AudioBuffer<float>& vocal, double sr)
{
    (void) instrumental; (void) vocal; (void) sr;
}

/** Vocal gain so its 400 ms level in 1–4 kHz sits kRideOverDb over the
 *  instrumental's there, limited to ±kRideMaxDb, smoothed 300 ms, held where
 *  the vocal is silent. */
inline void vocal_ride(juce::AudioBuffer<float>& vocal, const juce::AudioBuffer<float>& instrumental, double sr)
{
    (void) vocal; (void) instrumental; (void) sr;
}

// ── AR-03 half-time ─────────────────────────────────────────────────────────

inline constexpr double kHalfTimeMaxStretch = 0.25;

/** B's tempo ratio for half-time pairing, as compat::tempo_ratio counts it
 *  (B's beats × ratio): 2 (B at half A's tempo) or ½ (B at double), whichever
 *  needs the smaller stretch; 0 when that stretch is above 25 %. */
inline double half_time_ratio(double bpm_a, double bpm_b)
{
    (void) bpm_a; (void) bpm_b;
    return 1.0;
}

// ── AR-04 breakdown to drop ─────────────────────────────────────────────────

struct Handoff {
    int         a_start_bar = -1, a_end_bar = -1;   // window on A's bars, end = A's drop downbeat
    int         bars        = 0;                     // 0 = no window
    int         b_drop_bar  = -1;                    // B enters here, on the window end
    std::string note;                                // fallbacks, or why there is no window
};

/** A's last build (else breakdown) followed by a drop, after A's first drop if
 *  there is one; length snapped down to 8 or 4 bars, ending on the drop. B's
 *  first drop (else its first main bar). */
inline Handoff breakdown_to_drop(const analysis::TrackAnalysis& a, const analysis::TrackAnalysis& b)
{
    (void) a; (void) b;
    return {};
}

} // namespace autoremix::dsp::arrangements
