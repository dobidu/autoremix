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
#include "dsp/NativeTransitions.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cctype>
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
    auto lower = [](std::string x) {
        for (auto& ch : x) ch = (char) std::tolower((unsigned char) ch);
        return x;
    };
    Lock l;
    for (const auto& ca : cues_a) {
        if (ca.source == "auto") continue;
        for (const auto& cb : cues_b) {
            if (cb.source == "auto" || lower(ca.name) != lower(cb.name)) continue;
            l.offset_sec = ca.position_sec * stretch_a - cb.position_sec * stretch_b;
            l.anchor = "cue " + lower(ca.name);
            return l;
        }
    }
    const auto& A = a.structure.bar_times;
    const auto& B = b.structure.bar_times;
    if (A.empty() || B.empty()) {
        l.anchor = "bar 0";
        return l;
    }
    const auto ma = compat::main_bars(a), mb = compat::main_bars(b);
    if (!ma.empty() && !mb.empty() && ma.front() < (int) A.size() && mb.front() < (int) B.size()) {
        l.offset_sec = A[(size_t) ma.front()] * stretch_a - B[(size_t) mb.front()] * stretch_b;
        l.anchor = "main sections";
        return l;
    }
    l.offset_sec = A.front() * stretch_a - B.front() * stretch_b;
    l.anchor = "bar 0";
    return l;
}

// ── AR-01 drum swap ─────────────────────────────────────────────────────────

inline constexpr int kSwapPhraseBars = 8;

/** Bar spans [start, end) of A where B's drums play: A's main sections with
 *  their edges snapped to the nearest phrase of `phrase_bars`. */
inline std::vector<std::pair<int, int>> drum_swap_spans(const analysis::TrackAnalysis& a,
                                                        int phrase_bars = kSwapPhraseBars)
{
    std::vector<std::pair<int, int>> out;
    const int n = (int) a.structure.bar_times.size();
    const auto main = compat::main_bars(a);
    if (n == 0 || main.empty()) return out;
    phrase_bars = std::max(1, phrase_bars);
    auto snap = [&](int bar) {
        return std::clamp((int) std::lround((double) bar / phrase_bars) * phrase_bars, 0, n);
    };
    size_t i = 0;
    while (i < main.size()) {
        size_t j = i;
        while (j + 1 < main.size() && main[j + 1] == main[j] + 1) ++j;
        const int s0 = snap(main[i]), e0 = snap(main[j] + 1);
        if (e0 > s0) {
            if (!out.empty() && s0 <= out.back().second) out.back().second = std::max(out.back().second, e0);
            else out.push_back({ s0, e0 });
        }
        i = j + 1;
    }
    return out;
}

// ── AR-02 vocal over instrumental ───────────────────────────────────────────

inline constexpr double kCarveHz       = 2000.0;
inline constexpr double kCarveQ        = 0.7;
inline constexpr double kCarveMaxDb    = 6.0;
inline constexpr double kRideOverDb    = 3.0;   // vocal over the instrumental, 1–4 kHz
inline constexpr double kRideMaxDb     = 6.0;

/** Dynamic peaking cut at 2 kHz (Q 0.7) on the instrumental, its depth
 *  following the vocal's 1–4 kHz envelope, at most kCarveMaxDb. */
namespace detail {

constexpr int    kBlock  = 32;
constexpr double kGateDb = -45.0;

/** Mono 1–4 kHz band of `b` (SVF band-pass at 2 kHz, Q 0.7, unity peak). */
inline std::vector<double> mid_band(const juce::AudioBuffer<float>& b, double sr)
{
    const int n = b.getNumSamples(), ch = b.getNumChannels();
    std::vector<double> out((size_t) n, 0.0);
    if (n == 0 || ch == 0) return out;
    transitions::detail::Svf f;
    f.set(kCarveHz, sr, kCarveQ);
    for (int i = 0; i < n; ++i) {
        double x = 0.0;
        for (int c = 0; c < ch; ++c) x += b.getSample(c, i);
        out[(size_t) i] = f.k * f.run(x / ch)[1];
    }
    return out;
}

inline double one_pole(double tau_sec, double rate) { return std::exp(-1.0 / (tau_sec * rate)); }

} // namespace detail

inline void vocal_carve(juce::AudioBuffer<float>& instrumental, const juce::AudioBuffer<float>& vocal, double sr)
{
    const int n = std::min(instrumental.getNumSamples(), vocal.getNumSamples());
    if (n <= 0 || sr <= 0.0) return;
    // Vocal envelope in the band, one value per block.
    const auto band = detail::mid_band(vocal, sr);
    const double att = detail::one_pole(0.010, sr), rel = detail::one_pole(0.150, sr);
    const double gate = std::pow(10.0, detail::kGateDb / 20.0);
    std::vector<double> env((size_t) (n + detail::kBlock - 1) / detail::kBlock, 0.0);
    double e = 0.0;
    for (int i = 0; i < n; ++i) {
        const double x = std::abs(band[(size_t) i]);
        e = x > e ? att * e + (1.0 - att) * x : rel * e + (1.0 - rel) * x;
        if (i % detail::kBlock == 0) env[(size_t) (i / detail::kBlock)] = e;
    }
    std::vector<double> sung;
    for (double v : env) if (v > gate) sung.push_back(v);
    if (sung.empty()) return;
    const size_t k = (size_t) std::floor(0.95 * (double) (sung.size() - 1));
    std::nth_element(sung.begin(), sung.begin() + (std::ptrdiff_t) k, sung.end());
    const double p95 = std::max(sung[k], gate);

    // Peaking cut, coefficients per block (RBJ), direct form I per channel.
    const double w0 = 2.0 * transitions::kPi * kCarveHz / sr, cw = std::cos(w0);
    const double alpha = std::sin(w0) / (2.0 * kCarveQ);
    for (int c = 0; c < instrumental.getNumChannels(); ++c) {
        float* y = instrumental.getWritePointer(c);
        double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        for (int i = 0; i < n; ++i) {
            if (i % detail::kBlock == 0) {
                const double v = env[(size_t) (i / detail::kBlock)];
                const double depth = v > gate ? std::min(1.0, v / p95) : 0.0;
                const double A = std::pow(10.0, -kCarveMaxDb * depth / 40.0);
                const double a0 = 1.0 + alpha / A;
                b0 = (1.0 + alpha * A) / a0;
                b1 = -2.0 * cw / a0;
                b2 = (1.0 - alpha * A) / a0;
                a1 = -2.0 * cw / a0;
                a2 = (1.0 - alpha / A) / a0;
            }
            const double x = y[i];
            const double o = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = x; y2 = y1; y1 = o;
            y[i] = (float) o;
        }
    }
}

/** Vocal gain so its 400 ms level in 1–4 kHz sits kRideOverDb over the
 *  instrumental's there, limited to ±kRideMaxDb, smoothed 300 ms, held where
 *  the vocal is silent. */
inline void vocal_ride(juce::AudioBuffer<float>& vocal, const juce::AudioBuffer<float>& instrumental, double sr)
{
    const int n = vocal.getNumSamples();
    if (n <= 0 || sr <= 0.0) return;
    const auto bv = detail::mid_band(vocal, sr);
    const auto bi = detail::mid_band(instrumental, sr);
    const double ms_a = detail::one_pole(0.400, sr);
    const double g_a  = detail::one_pole(0.300, sr / detail::kBlock);
    double msv = 0.0, msi = 0.0, target = 0.0, g_db = 0.0;
    std::vector<float> gain((size_t) n, 1.0f);
    double g_prev = 1.0;
    for (int i0 = 0; i0 < n; i0 += detail::kBlock) {
        const int i1 = std::min(n, i0 + detail::kBlock);
        for (int i = i0; i < i1; ++i) {
            msv = ms_a * msv + (1.0 - ms_a) * bv[(size_t) i] * bv[(size_t) i];
            const double xi = i < (int) bi.size() ? bi[(size_t) i] : 0.0;
            msi = ms_a * msi + (1.0 - ms_a) * xi * xi;
        }
        const double lv = 10.0 * std::log10(msv + 1e-30), li = 10.0 * std::log10(msi + 1e-30);
        if (lv > detail::kGateDb)
            target = std::clamp(li + kRideOverDb - lv, -kRideMaxDb, kRideMaxDb);   // else held
        g_db = g_a * g_db + (1.0 - g_a) * target;
        const double g = std::pow(10.0, g_db / 20.0);
        for (int i = i0; i < i1; ++i)
            gain[(size_t) i] = (float) (g_prev + (g - g_prev) * (double) (i - i0 + 1) / (double) (i1 - i0));
        g_prev = g;
    }
    for (int c = 0; c < vocal.getNumChannels(); ++c) {
        float* y = vocal.getWritePointer(c);
        for (int i = 0; i < n; ++i) y[i] *= gain[(size_t) i];
    }
}

// ── AR-03 half-time ─────────────────────────────────────────────────────────

inline constexpr double kHalfTimeMaxStretch = 0.25;

/** B's tempo ratio for half-time pairing, as compat::tempo_ratio counts it
 *  (B's beats × ratio): 2 (B at half A's tempo) or ½ (B at double), whichever
 *  needs the smaller stretch; 0 when that stretch is above 25 %. */
inline double half_time_ratio(double bpm_a, double bpm_b)
{
    if (bpm_a <= 0.0 || bpm_b <= 0.0) return 0.0;
    double best = 0.0, best_dev = 1e9;
    for (double r : { 2.0, 0.5 }) {
        const double x = bpm_b * r / bpm_a;
        const double dev = std::max(x, 1.0 / x) - 1.0;
        if (dev < best_dev) { best_dev = dev; best = r; }
    }
    return best_dev <= kHalfTimeMaxStretch + 1e-12 ? best : 0.0;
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
    Handoff h;
    const auto& S = a.sections;
    const int n = (int) S.size();
    int first_drop = -1;
    for (int i = 0; i < n; ++i) if (S[(size_t) i].label == "drop") { first_drop = i; break; }
    auto pick = [&](const char* label, int after) {
        for (int i = n - 2; i > after; --i)
            if (S[(size_t) i].label == label && S[(size_t) i + 1].label == "drop") return i;
        return -1;
    };
    int w = pick("build", first_drop);
    if (w < 0) w = pick("breakdown", first_drop);
    if (w < 0) w = pick("build", -1);
    if (w < 0) w = pick("breakdown", -1);
    if (w < 0) {
        h.note = "No breakdown in A";
        return h;
    }
    const int end = S[(size_t) w + 1].start_bar;
    const int len = end - S[(size_t) w].start_bar;
    h.bars = len >= 8 ? 8 : len >= 4 ? 4 : std::max(1, len);
    h.a_end_bar = end;
    h.a_start_bar = end - h.bars;

    for (const auto& s : b.sections)
        if (s.label == "drop") { h.b_drop_bar = s.start_bar; break; }
    if (h.b_drop_bar < 0) {
        const auto mb = compat::main_bars(b);
        h.b_drop_bar = mb.empty() ? 0 : mb.front();
        h.note = "B has no drop: it enters on its first main bar";
    }
    return h;
}

} // namespace autoremix::dsp::arrangements
