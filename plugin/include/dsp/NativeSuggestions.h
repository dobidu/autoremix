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

#include <algorithm>
#include <array>
#include <cmath>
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

namespace detail {

inline const compat::Term* term(const compat::Compatibility& c, const char* name)
{
    for (const auto& t : c.terms) if (t.name == name) return &t;
    return nullptr;
}

inline double value(const compat::Compatibility& c, const char* name)
{
    const auto* t = term(c, name);
    return t ? t->value : 0.5;
}

inline std::string reason(const compat::Compatibility& c, const char* name)
{
    const auto* t = term(c, name);
    return t ? t->reason : std::string();
}

inline std::string pct(double v) { return compat::detail::pct(std::clamp(v, 0.0, 1.0)); }

/** Mean of a per-bar curve over [from, to) (NaN when nothing is measured). */
inline double mean_over(const std::vector<float>& v, int from, int to)
{
    std::vector<int> bars;
    for (int b = std::max(0, from); b < to; ++b) bars.push_back(b);
    return compat::detail::mean_at(v, bars);
}

inline bool has_label(const TrackAnalysis& a, const char* label)
{
    for (const auto& s : a.sections) if (s.label == label) return true;
    return false;
}

inline constexpr std::array<float, 4> kAll { 1.0f, 1.0f, 1.0f, 1.0f };
inline constexpr std::array<float, 4> kVocalSide { 1.0f, 0.0f, 0.0f, 1.0f };   // vocals + other
inline constexpr std::array<float, 4> kBeatSide  { 0.0f, 1.0f, 1.0f, 0.0f };   // drums + bass

} // namespace detail

/** Every applicable suggestion for A (first track) and B, best first. */
inline std::vector<Suggestion> suggest(const TrackAnalysis& a, const TrackAnalysis& b)
{
    using namespace detail;
    std::vector<Suggestion> out;
    if (!a.valid() || !b.valid()) return out;

    const auto c = compat::compatibility(a, b);
    // The roles' stems: the vocal track gives vocals + other, the other drums + bass.
    Settings base;
    base.gains_a = c.roles.a_vocal ? kVocalSide : kBeatSide;
    base.gains_b = c.roles.a_vocal ? kBeatSide : kVocalSide;
    const std::string roles = c.roles.reason;

    auto add = [&](const char* type, const char* title, double fit, std::vector<std::string> reasons,
                   const Settings& st) {
        Suggestion sg;
        sg.type = type;
        sg.title = title;
        sg.fit = std::clamp(fit, 0.0, 1.0);
        sg.score = std::clamp(c.score * sg.fit, 0.0, 1.0);
        for (auto& r : reasons) if (!r.empty()) sg.reasons.push_back(std::move(r));
        sg.settings = st;
        out.push_back(std::move(sg));
    };

    // 1. Harmonic blend: both tracks together, B matched in key, tempo and loudness.
    add("harmonic_blend", "Harmonic blend", value(c, "harmony"),
        { "Both tracks play together, B matched to A in key, tempo and loudness: harmony "
              + pct(value(c, "harmony")) + ".",
          reason(c, "harmony"), c.tempo.reason, roles, c.gain_reason },
        base);

    // 2. Key-shifted blend: only when B needs a shift.
    if (c.key.known && c.key.semitones != 0)
        add("key_shifted", "Key-shifted blend", std::clamp(c.key.score, 0.0, 1.0),
            { "B moves " + compat::detail::semis(c.key.semitones) + " so the keys fit.", c.key.reason,
              c.tempo.reason, c.gain_reason },
            base);

    // 3. Vocal over instrumental (AR-02): one track's vocal over the other's music.
    if (c.roles.known && std::max(c.roles.score_a_vocal, c.roles.score_b_vocal) >= 0.2) {
        Settings st = base;
        st.arrangement = "vocal_over_instrumental";
        st.swap_ab = !c.roles.a_vocal;
        st.gains_a = { 1.0f, 0.0f, 0.0f, 0.0f };     // after the swap, A is the vocal track
        st.gains_b = { 0.0f, 1.0f, 1.0f, 1.0f };
        add("vocal_over_instrumental", "Vocal over instrumental",
            c.roles.confidence * value(c, "vocal_fit"),
            { std::string(c.roles.a_vocal ? "A's vocal" : "B's vocal") + " over "
                  + (c.roles.a_vocal ? "B's" : "A's") + " music, with room carved for the voice.",
              roles, reason(c, "spectral_clash"), c.key.reason },
            st);
    }

    // 4. Drum swap (AR-01): B's drums take over in A's drops.
    if (has_label(a, "drop")) {
        Settings st = base;
        st.arrangement = "drum_swap";
        st.gains_a = kAll;
        st.gains_b = { 0.0f, 1.0f, 0.0f, 0.0f };
        add("drum_swap", "Drum swap", value(c, "rhythm"),
            { "B's drums replace A's in A's drops, switching on 8-bar phrases.", reason(c, "rhythm") },
            st);
    }

    // 5. Energy transition (TR-08 + EN-01): A hands over to B on the phrase grid.
    {
        Settings st = base;
        st.mode = "transition";
        st.gains_a = kAll;
        st.gains_b = kAll;
        const auto ma = compat::main_bars(a), mb = compat::main_bars(b);
        const double la = compat::detail::mean_at(a.curves.low, ma), lb = compat::detail::mean_at(b.curves.low, mb);
        const int na = compat::detail::bar_count(a);
        const double tail_vocal = mean_over(a.structure.vocal_presence_per_bar, na - 8, na);
        std::string how;
        if (std::isfinite(la) && std::isfinite(lb) && la > 0.2 && lb > 0.2) {
            st.transition_type = "bass_swap";
            how = "Both have a strong low end: the bass lines swap on a downbeat.";
        } else if (std::isfinite(tail_vocal) && tail_vocal > 0.5) {
            st.transition_type = "echo_out";
            how = "A ends with vocals: A echoes out as B comes in.";
        } else {
            how = "A crossfades into B over the window.";
        }
        st.riser = c.gain_db < -3.0;
        add("energy_transition", "Energy transition", value(c, "energy"),
            { "A hands over to B on the phrase grid. " + how
                  + (st.riser ? " B comes in louder, so a riser leads into it." : ""),
              reason(c, "energy"), c.gain_reason },
            st);
    }

    // 6. Half-time (AR-03): only when half or double time fits.
    if (const double r = arrangements::half_time_ratio(a.tempo_bpm, b.tempo_bpm); r != 0.0) {
        const double x = b.tempo_bpm * r / a.tempo_bpm;
        const double dev = std::max(x, 1.0 / x) - 1.0;
        Settings st = base;
        st.arrangement = "half_time";
        add("half_time", "Half-time", 1.0 - dev / arrangements::kHalfTimeMaxStretch,
            { compat::detail::fmt("B at %.0f BPM", b.tempo_bpm)
                  + compat::detail::fmt(r == 2.0 ? " is half of A's %.0f BPM: each of B's beats spans two of A's."
                                                 : " is double A's %.0f BPM: each of A's beats spans two of B's.",
                                        a.tempo_bpm),
              c.key.reason },
            st);
    }

    // 7. Breakdown to drop (AR-04): A's build hands over to B's drop.
    if (const auto h = arrangements::breakdown_to_drop(a, b); h.bars > 0) {
        Settings st = base;
        st.mode = "transition";
        st.arrangement = "breakdown_to_drop";
        st.gains_a = kAll;
        st.gains_b = kAll;
        st.riser = true;
        add("breakdown_to_drop", "Breakdown to drop", 0.9,
            { "A's build-up (" + std::to_string(h.bars) + " bars) leads straight into B's drop.", h.note,
              c.tempo.reason, c.key.reason },
            st);
    }

    std::stable_sort(out.begin(), out.end(),
                     [](const Suggestion& x, const Suggestion& y) { return x.score > y.score; });
    return out;
}

} // namespace autoremix::dsp::suggestions
