#pragma once
// Transition primitives (plan 36-02). Header-only offline DSP on whole
// buffers (render jobs, never the audio thread):
//
//   curve_gains / apply_curve   TR-05  linear, equal-power, S-curve, cut
//   transition_window           TR-08  A's outro against B's intro, on 32/16/8 bars
//   apply_swap                  TR-01  bass swap on a downbeat
//   echo_out                    TR-02  feedback echo whose input closes on a downbeat
//   filter_sweep                TR-03  time-varying state-variable high/low-pass
//   riser_impact                TR-09  synthesised riser into a boundary + impact on it

#include "dsp/NativeTrackAnalysis.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace autoremix::dsp::transitions {

inline constexpr double kPi = 3.14159265358979323846;

enum class Curve { linear, equal_power, s_curve, cut };

inline Curve curve_from(const std::string& name)
{
    if (name == "linear")  return Curve::linear;
    if (name == "s_curve") return Curve::s_curve;
    if (name == "cut")     return Curve::cut;
    return Curve::equal_power;
}

/** (outgoing gain, incoming gain) at x in [0, 1]. `ramp` is the cut's ramp as
 *  a fraction of the window, centred on x = 0.5 (0 = hard switch). */
inline std::pair<double, double> curve_gains(Curve c, double x, double ramp = 0.0)
{
    if (x <= 0.0) return { 1.0, 0.0 };
    if (x >= 1.0) return { 0.0, 1.0 };
    switch (c) {
        case Curve::linear: return { 1.0 - x, x };
        case Curve::s_curve: {
            const double s = x * x * (3.0 - 2.0 * x);
            return { 1.0 - s, s };
        }
        case Curve::cut: {
            const double g = ramp > 0.0 ? std::clamp((x - 0.5) / ramp + 0.5, 0.0, 1.0) : (x < 0.5 ? 0.0 : 1.0);
            return { 1.0 - g, g };
        }
        case Curve::equal_power:
        default: return { std::cos(0.5 * kPi * x), std::sin(0.5 * kPi * x) };
    }
}

// ── TR-08: window ────────────────────────────────────────────────────────────

/** The transition window on the source bar grids. B enters on its bar 0. */
struct Window {
    int    a_start_bar = 0;   // first bar of the window in A
    int    bars        = 0;   // length in bars (0 = no window)
    double a_start_sec = 0.0, a_end_sec = 0.0;   // A's time
    double b_end_sec   = 0.0;                    // B's time at the window end
};

inline constexpr int kDefaultWindowBars = 16;

/** A's exit = its last outro section (else its last 16 bars); B's entry = its
 *  intro (first section labelled intro, else its first 16 bars). Length = the
 *  shorter, snapped down to 32, 16 or 8 bars (a shorter one is kept as is);
 *  `user_bars` > 0 overrides it. The window ends no later than A's last bar. */
inline Window transition_window(const analysis::TrackAnalysis& a, const analysis::TrackAnalysis& b,
                                int user_bars = 0)
{
    Window w;
    const auto& ba = a.structure.bar_times;
    const auto& bb = b.structure.bar_times;
    const int na = (int) ba.size(), nb = (int) bb.size();
    if (na == 0 || nb == 0) return w;

    int exit_start = -1;
    for (const auto& s : a.sections)
        if (s.label == "outro" && s.start_bar >= 0 && s.start_bar < na) exit_start = s.start_bar;
    if (exit_start < 0) exit_start = std::max(0, na - kDefaultWindowBars);
    const int exit_len = na - exit_start;
    const int intro_len = !b.sections.empty() && b.sections[0].label == "intro"
                        ? std::clamp(b.sections[0].end_bar, 1, nb) : std::min(kDefaultWindowBars, nb);

    int bars = std::min(exit_len, intro_len);
    for (int s : { 32, 16, 8 })
        if (bars >= s) { bars = s; break; }
    if (user_bars > 0) bars = std::min(user_bars, na);
    bars = std::max(1, bars);

    w.bars        = bars;
    w.a_start_bar = std::max(0, std::min(exit_start, na - bars));
    w.a_start_sec = ba[(size_t) w.a_start_bar];
    w.a_end_sec   = w.a_start_bar + bars < na ? ba[(size_t) (w.a_start_bar + bars)] : a.duration_sec;
    w.b_end_sec   = bars < nb ? bb[(size_t) bars] : b.duration_sec;
    return w;
}

// ── TR-05: gain envelopes ─────────────────────────────────────────────────────

/** Multiplies `buf` by the curve over [start, start + len): the outgoing track is
 *  1 before the window and 0 after it, the incoming one the reverse. A cut
 *  switches over 5 ms in the middle. */
inline void apply_curve(juce::AudioBuffer<float>& buf, int start, int len, Curve c, bool incoming, double sr)
{
    const int n = buf.getNumSamples();
    len = std::max(1, len);
    const double ramp = 0.005 * sr / (double) len;
    for (int i = 0; i < n; ++i) {
        double g;
        if (i < start)             g = incoming ? 0.0 : 1.0;
        else if (i >= start + len) g = incoming ? 1.0 : 0.0;
        else {
            const auto gg = curve_gains(c, (double) (i - start) / (double) len, ramp);
            g = incoming ? gg.second : gg.first;
        }
        if (g == 1.0) continue;
        for (int ch = 0; ch < buf.getNumChannels(); ++ch) buf.getWritePointer(ch)[i] *= (float) g;
    }
}

/** Bass swap: the outgoing track goes 1 → 0 and the incoming 0 → 1 over `ramp`
 *  samples centred on `at` (raised cosine). */
inline void apply_swap(juce::AudioBuffer<float>& buf, int at, int ramp, bool incoming)
{
    const int n = buf.getNumSamples();
    ramp = std::max(1, ramp);
    const int s = at - ramp / 2;
    for (int i = 0; i < n; ++i) {
        const double x = std::clamp((double) (i - s) / (double) ramp, 0.0, 1.0);
        const double up = 0.5 - 0.5 * std::cos(kPi * x);
        const double g = incoming ? up : 1.0 - up;
        if (g == 1.0) continue;
        for (int ch = 0; ch < buf.getNumChannels(); ++ch) buf.getWritePointer(ch)[i] *= (float) g;
    }
}

// ── TR-02: echo-out ──────────────────────────────────────────────────────────

/** Echo-out: a feedback delay of `delay` samples (one-pole high-pass at `hpf_hz`
 *  in the loop, wet 0.6) is fed from [from, gate); the dry signal and the feed
 *  stop at `gate` (5 ms fade), the echoes ring on. */
inline void echo_out(juce::AudioBuffer<float>& buf, double sr, int from, int gate, int delay,
                     double feedback = 0.55, double hpf_hz = 300.0)
{
    const int n = buf.getNumSamples();
    if (delay <= 0 || n == 0) return;
    constexpr double kWet = 0.6;
    const int fade = std::max(1, (int) (0.005 * sr));
    const double a = std::exp(-2.0 * kPi * hpf_hz / sr);   // one-pole high-pass
    for (int ch = 0; ch < buf.getNumChannels(); ++ch) {
        float* x = buf.getWritePointer(ch);
        std::vector<double> line((size_t) delay, 0.0);
        double hx = 0.0, hy = 0.0;
        for (int i = 0; i < n; ++i) {
            const double g_in = i < gate - fade ? 1.0 : i >= gate ? 0.0 : (double) (gate - i) / fade;
            const double dry = x[i] * g_in;
            const double feed = i >= from ? dry : 0.0;
            const size_t k = (size_t) (i % delay);
            const double y = line[k];                         // written `delay` samples ago
            const double h = a * (hy + y - hx);               // high-pass of the echo
            hx = y; hy = h;
            line[k] = feed + feedback * h;
            x[i] = (float) (dry + kWet * y);
        }
    }
}

// ── TR-03: filter sweep ──────────────────────────────────────────────────────

namespace detail {

/** Topology-preserving state-variable filter (Zavalishin), Q = 0.707. */
struct Svf {
    double ic1 = 0.0, ic2 = 0.0, a1 = 0.0, a2 = 0.0, a3 = 0.0, k = 1.4142135623730951;
    void set(double fc, double sr, double q = 0.70710678118654752)
    {
        const double g = std::tan(kPi * std::clamp(fc, 10.0, 0.45 * sr) / sr);
        k = 1.0 / q;
        a1 = 1.0 / (1.0 + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    /** Returns (low, band, high). */
    std::array<double, 3> run(double x)
    {
        const double v3 = x - ic2;
        const double v1 = a1 * ic1 + a2 * v3;
        const double v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0 * v1 - ic1;
        ic2 = 2.0 * v2 - ic2;
        return { v2, v1, x - k * v1 - v2 };
    }
};

inline uint32_t lcg(uint32_t& s) { s = s * 1664525u + 1013904223u; return s; }
inline double white(uint32_t& s) { return ((double) (lcg(s) >> 8) / (double) (1u << 24)) * 2.0 - 1.0; }

} // namespace detail

/** High-pass (or low-pass) whose cutoff moves f0 → f1 on a log scale over
 *  [start, start + len); coefficients every 32 samples. The audio outside the
 *  window is not touched. */
inline void filter_sweep(juce::AudioBuffer<float>& buf, double sr, int start, int len, bool highpass,
                         double f0, double f1)
{
    const int n = buf.getNumSamples();
    start = std::clamp(start, 0, n);
    const int end = std::clamp(start + len, start, n);
    if (end <= start) return;
    for (int ch = 0; ch < buf.getNumChannels(); ++ch) {
        float* x = buf.getWritePointer(ch);
        detail::Svf f;
        for (int i = start; i < end; ++i) {
            if ((i - start) % 32 == 0)
                f.set(f0 * std::pow(f1 / f0, (double) (i - start) / (double) len), sr);
            const auto o = f.run(x[i]);
            x[i] = (float) (highpass ? o[2] : o[0]);
        }
    }
}

// ── TR-09: riser + impact ────────────────────────────────────────────────────

/** A riser of `len` samples ending at the boundary (sample `len`), then an
 *  impact: returns len + 0.6 s. Riser: white noise through a band-pass rising
 *  300 Hz → 8 kHz, a sine rising 220 → 440 Hz, level +12 dB over its length,
 *  noise hits on quarters, then eighths, then sixteenths (by thirds of its
 *  bars), and a reversed swell of white noise over its last 0.5 s. Impact: a
 *  50 → 30 Hz sine with a 0.25 s decay. Riser peak 0.6, impact peak ≈ 1.
 *  Same seed → same audio. */
inline juce::AudioBuffer<float> riser_impact(int len, int bar_samples, double sr, uint32_t seed,
                                             int channels = 2)
{
    const int impact = (int) (0.6 * sr);
    len = std::max(1, len);
    bar_samples = std::max(1, bar_samples);
    juce::AudioBuffer<float> out(std::max(1, channels), len + impact);
    out.clear();
    std::vector<double> m((size_t) (len + impact), 0.0);

    uint32_t st = seed * 2654435761u + 12345u;
    detail::Svf bp;
    double phase = 0.0;
    const int nbars = std::max(1, len / bar_samples);
    const int beat = std::max(1, bar_samples / 4);
    const int swell = std::min(len, (int) (0.5 * sr));
    int hit_left = 0;
    for (int i = 0; i < len; ++i) {
        const double t = (double) i / (double) len;
        if (i % 32 == 0) bp.set(300.0 * std::pow(8000.0 / 300.0, t), sr, 2.0);
        const double amp = std::pow(10.0, (-12.0 + 12.0 * t) / 20.0);
        const double noise = bp.run(detail::white(st))[1];
        phase += 2.0 * kPi * (220.0 * std::pow(2.0, t)) / sr;
        const int bar = std::min(nbars - 1, i / bar_samples);
        const int per_beat = 1 << std::min(2, bar * 3 / nbars);        // 1, 2, 4 hits per beat
        const int step = std::max(1, beat / per_beat);
        if (i % step == 0) hit_left = (int) (0.06 * sr);
        double hit = 0.0;
        if (hit_left > 0) { hit = detail::white(st) * std::exp(-((0.06 * sr) - hit_left) / (0.015 * sr)); --hit_left; }
        double v = amp * (0.5 * noise + 0.15 * std::sin(phase) + 0.25 * hit);
        if (i >= len - swell) v += 0.4 * detail::white(st) * std::exp((double) (i - len) / (0.12 * sr));
        m[(size_t) i] = v;
    }
    double peak = 0.0;
    for (int i = 0; i < len; ++i) peak = std::max(peak, std::abs(m[(size_t) i]));
    if (peak > 0.0)
        for (int i = 0; i < len; ++i) m[(size_t) i] *= 0.6 / peak;

    double ph = 0.0;
    for (int i = 0; i < impact; ++i) {
        const double t = (double) i / sr;
        ph += 2.0 * kPi * (50.0 - 20.0 * std::min(1.0, t / 0.5)) / sr;
        m[(size_t) (len + i)] = std::sin(ph) * std::exp(-t / 0.25);
    }
    for (int ch = 0; ch < out.getNumChannels(); ++ch)
        for (size_t i = 0; i < m.size(); ++i) out.setSample(ch, (int) i, (float) m[i]);
    return out;
}

} // namespace autoremix::dsp::transitions
