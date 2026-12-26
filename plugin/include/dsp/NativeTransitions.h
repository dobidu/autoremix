#pragma once
// Transition primitives (plan 36-02): STUBS for the red run.

#include "dsp/NativeTrackAnalysis.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <cstdint>
#include <string>
#include <utility>

namespace autoremix::dsp::transitions {

enum class Curve { linear, equal_power, s_curve, cut };

inline Curve curve_from(const std::string& name)
{
    (void) name;
    return Curve::equal_power;
}

/** (outgoing gain, incoming gain) at x in [0, 1]; `ramp` = cut's ramp as a fraction of the window. */
inline std::pair<double, double> curve_gains(Curve c, double x, double ramp = 0.0)
{
    (void) c; (void) x; (void) ramp;
    return { 1.0, 0.0 };
}

/** The transition window on the source bar grids. */
struct Window {
    int    a_start_bar = 0;   // first bar of the window in A
    int    bars        = 0;   // length in A's bars (B enters on its bar 0)
    double a_start_sec = 0.0, a_end_sec = 0.0;   // A's time
    double b_end_sec   = 0.0;                    // B's time at the window end
};

inline Window transition_window(const analysis::TrackAnalysis& a, const analysis::TrackAnalysis& b,
                                int user_bars = 0)
{
    (void) b; (void) user_bars;
    Window w;
    w.bars = (int) a.structure.bar_times.size();
    w.a_end_sec = a.duration_sec;
    return w;
}

/** Multiplies [start, start + len) of `buf` by the curve (incoming or outgoing); outside the window the
 *  outgoing track is 1 before and 0 after, the incoming 0 before and 1 after. */
inline void apply_curve(juce::AudioBuffer<float>& buf, int start, int len, Curve c, bool incoming, double sr)
{
    (void) buf; (void) start; (void) len; (void) c; (void) incoming; (void) sr;
}

/** Bass swap gain: outgoing 1 → 0 and incoming 0 → 1 over `ramp` samples centred on `at`. */
inline void apply_swap(juce::AudioBuffer<float>& buf, int at, int ramp, bool incoming)
{
    (void) buf; (void) at; (void) ramp; (void) incoming;
}

/** Echo-out: the dry signal stops at `gate`; a one-`delay` feedback echo (HPF in the loop) fed from
 *  [from, gate) rings on after it. */
inline void echo_out(juce::AudioBuffer<float>& buf, double sr, int from, int gate, int delay,
                     double feedback = 0.55, double hpf_hz = 300.0)
{
    (void) buf; (void) sr; (void) from; (void) gate; (void) delay; (void) feedback; (void) hpf_hz;
}

/** Filter sweep over [start, start + len): high-pass (f0 → f1) or low-pass, log ramp; bypassed outside. */
inline void filter_sweep(juce::AudioBuffer<float>& buf, double sr, int start, int len, bool highpass,
                         double f0, double f1)
{
    (void) buf; (void) sr; (void) start; (void) len; (void) highpass; (void) f0; (void) f1;
}

/** Riser of `len` samples ending at its last sample (bars of `bar_samples`) followed by an impact of
 *  `impact_len` samples: returns one buffer of len + impact_len, the boundary at sample `len`. */
inline juce::AudioBuffer<float> riser_impact(int len, int bar_samples, double sr, uint32_t seed,
                                             int channels = 2)
{
    (void) bar_samples; (void) sr; (void) seed;
    return juce::AudioBuffer<float>(channels, len);
}

} // namespace autoremix::dsp::transitions
