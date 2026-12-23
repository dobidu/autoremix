#pragma once
// Timbre curves per bar (plan 35-03):
//   band_balance_per_bar       low / mid / high energy shares (AN-08)
//   percussive_ratio_per_bar   P / (H + P) energy after HPSS (AN-11)
//   energy_curve               K-weighted level in dB, onsets per second and a
//                              0..1 score (EN-02)
//   vocal_presence_from_stem   vocal stem's share of the mix's K-weighted energy,
//                              gated (AN-06)
// Bars are given as start times; the last bar ends at the end of the audio.

#include "dsp/NativeAnalysis.h"
#include "dsp/NativeLoudness.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>
#include <vector>

namespace autoremix::dsp::analysis {

namespace timbre_detail {

inline constexpr int kBarFft = 2048, kBarHop = 1024;   // one STFT for balance and HPSS

/** Sample range [start, end) of bar i. */
inline std::pair<int, int> bar_range(const std::vector<double>& bars, size_t i, double sr, int n)
{
    const int start = std::clamp((int) std::llround(bars[i] * sr), 0, n);
    const int end   = i + 1 < bars.size() ? std::clamp((int) std::llround(bars[i + 1] * sr), start, n) : n;
    return { start, end };
}

/** Frame range of bar i: frames whose centre falls in the bar. */
inline std::pair<int, int> frame_range(const std::vector<double>& bars, size_t i, double sr, int n, int frames)
{
    const auto [s, e] = bar_range(bars, i, sr, n);
    auto frame_at = [&](int sample) {
        return std::clamp((int) std::ceil((double) (sample - kBarFft / 2) / (double) kBarHop), 0, frames);
    };
    return { frame_at(s), frame_at(e) };
}

/** Percentile rank (0..1, ties averaged) of each value. */
inline std::vector<float> ranks(const std::vector<float>& v)
{
    const size_t n = v.size();
    std::vector<float> r(n, 0.0f);
    if (n < 2) { std::fill(r.begin(), r.end(), n ? 1.0f : 0.0f); return r; }
    std::vector<size_t> idx(n);
    std::iota(idx.begin(), idx.end(), 0);
    std::stable_sort(idx.begin(), idx.end(), [&](size_t a, size_t b) { return v[a] < v[b]; });
    for (size_t i = 0; i < n;) {
        size_t j = i;
        while (j + 1 < n && !(v[idx[i]] < v[idx[j + 1]])) ++j;   // equal (sorted)
        const float rank = (float) (i + j) * 0.5f / (float) (n - 1);
        for (size_t k = i; k <= j; ++k) r[idx[k]] = rank;
        i = j + 1;
    }
    return r;
}

/** Per-sample K-weighted power summed over (up to two) channels, as a prefix sum. */
inline std::vector<double> k_power_prefix(const juce::AudioBuffer<float>& audio, double sr)
{
    const auto w = loudness::detail::k_weighted(audio, sr);
    const int n = audio.getNumSamples();
    std::vector<double> prefix((size_t) n + 1, 0.0);
    for (int i = 0; i < n; ++i) {
        double s = 0.0;
        for (const auto& c : w) s += (double) c[(size_t) i] * (double) c[(size_t) i];
        prefix[(size_t) i + 1] = prefix[(size_t) i] + s;
    }
    return prefix;
}

inline double mean_power(const std::vector<double>& prefix, int s, int e)
{
    return e > s ? std::max(0.0, prefix[(size_t) e] - prefix[(size_t) s]) / (double) (e - s) : 0.0;
}

} // namespace timbre_detail

struct BandBalance {
    std::vector<float> low, mid, high;          // shares per bar, sum 1 (0 for silent bars)
    double low_mean = 0.0, mid_mean = 0.0, high_mean = 0.0;   // whole track
};

namespace timbre_detail {

inline BandBalance balance_from(const std::vector<std::vector<float>>& mag, int n, double sr,
                                const std::vector<double>& bars)
{
    BandBalance out;
    out.low.assign(bars.size(), 0.0f); out.mid = out.low; out.high = out.low;
    if (mag.empty() || bars.empty()) return out;
    const int F = (int) mag.size(), B = (int) mag[0].size();
    const int b_low = (int) std::lround(250.0 * kBarFft / sr), b_mid = (int) std::lround(4000.0 * kBarFft / sr);
    double tl = 0.0, tm = 0.0, th = 0.0;
    for (size_t i = 0; i < bars.size(); ++i) {
        const auto [f0, f1] = frame_range(bars, i, sr, n, F);
        double l = 0.0, m = 0.0, h = 0.0;
        for (int f = f0; f < f1; ++f)
            for (int b = 1; b < B; ++b) {
                const double e = (double) mag[(size_t) f][(size_t) b] * mag[(size_t) f][(size_t) b];
                (b < b_low ? l : b < b_mid ? m : h) += e;
            }
        const double t = l + m + h;
        if (t > 1e-12) {
            out.low[i] = (float) (l / t); out.mid[i] = (float) (m / t); out.high[i] = (float) (h / t);
        }
        tl += l; tm += m; th += h;
    }
    if (const double t = tl + tm + th; t > 1e-12) {
        out.low_mean = tl / t; out.mid_mean = tm / t; out.high_mean = th / t;
    }
    return out;
}

/** HPSS on bins up to 8 kHz; percussive energy share per bar. */
inline std::vector<float> percussive_from(std::vector<std::vector<float>> mag, int n, double sr,
                                          const std::vector<double>& bars)
{
    std::vector<float> out(bars.size(), 0.0f);
    if (mag.empty() || bars.empty()) return out;
    const int top = std::min((int) mag[0].size(), (int) std::lround(8000.0 * kBarFft / sr) + 1);
    for (auto& f : mag) f.resize((size_t) top);
    const auto split = hpss(mag, 17, 17);
    const int F = (int) mag.size();
    for (size_t i = 0; i < bars.size(); ++i) {
        const auto [f0, f1] = frame_range(bars, i, sr, n, F);
        double h = 0.0, p = 0.0;
        for (int f = f0; f < f1; ++f)
            for (int b = 1; b < top; ++b) {
                const double hv = split.harmonic[(size_t) f][(size_t) b], pv = split.percussive[(size_t) f][(size_t) b];
                h += hv * hv; p += pv * pv;
            }
        out[i] = h + p > 1e-12 ? (float) (p / (h + p)) : 0.0f;
    }
    return out;
}

} // namespace timbre_detail

/** Energy shares below 250 Hz, 250 Hz–4 kHz and above 4 kHz, per bar and for the track. */
inline BandBalance band_balance_per_bar(const juce::AudioBuffer<float>& audio, double sr,
                                        const std::vector<double>& bars)
{
    using namespace timbre_detail;
    const auto mono = to_mono(audio);
    return balance_from(stft_magnitudes(mono, kBarFft, kBarHop), (int) mono.size(), sr, bars);
}

/** Percussive share of each bar's energy (bins up to 8 kHz) after HPSS. */
inline std::vector<float> percussive_ratio_per_bar(const juce::AudioBuffer<float>& audio, double sr,
                                                   const std::vector<double>& bars)
{
    using namespace timbre_detail;
    const auto mono = to_mono(audio);
    return percussive_from(stft_magnitudes(mono, kBarFft, kBarHop), (int) mono.size(), sr, bars);
}

/** Both of the above from one STFT. */
inline std::pair<BandBalance, std::vector<float>>
balance_and_percussive(const juce::AudioBuffer<float>& audio, double sr, const std::vector<double>& bars)
{
    using namespace timbre_detail;
    const auto mono = to_mono(audio);
    auto mag = stft_magnitudes(mono, kBarFft, kBarHop);
    auto balance = balance_from(mag, (int) mono.size(), sr, bars);
    return { std::move(balance), percussive_from(std::move(mag), (int) mono.size(), sr, bars) };
}

struct EnergyCurve {
    std::vector<float> db;              // K-weighted level per bar (LUFS-like dB, −70 floor)
    std::vector<float> onset_density;   // onsets per second
    std::vector<float> score;           // 0..1: 0.7 · level rank + 0.3 · density rank
};

inline EnergyCurve energy_curve(const juce::AudioBuffer<float>& audio, double sr,
                                const std::vector<double>& bars)
{
    using namespace timbre_detail;
    EnergyCurve out;
    const int n = audio.getNumSamples();
    if (bars.empty() || n == 0) return out;
    const auto prefix = k_power_prefix(audio, sr);
    const auto onsets = detect_onsets(audio, sr);
    const bool any_onset = !(onsets.size() == 1 && onsets[0] <= 0.0);   // detect_onsets' "none"
    for (size_t i = 0; i < bars.size(); ++i) {
        const auto [s, e] = bar_range(bars, i, sr, n);
        const double p = mean_power(prefix, s, e);
        out.db.push_back((float) std::max(-70.0, loudness::detail::lufs_of(p)));
        int count = 0;
        if (any_onset)
            for (double t : onsets) count += t * sr >= s && t * sr < e;
        const double dur = (double) (e - s) / sr;
        out.onset_density.push_back(dur > 0.0 ? (float) (count / dur) : 0.0f);
    }
    const auto rl = ranks(out.db), rd = ranks(out.onset_density);
    for (size_t i = 0; i < bars.size(); ++i)
        out.score.push_back(std::clamp(0.7f * rl[i] + 0.3f * rd[i], 0.0f, 1.0f));
    return out;
}

/** Vocal presence per bar from the vocal stem: its share of the mix's
 *  K-weighted energy, 20 % or more = 1. A bar where the vocal stem is below
 *  −50 LUFS (separation bleed) is 0. */
inline std::vector<float> vocal_presence_from_stem(const juce::AudioBuffer<float>& vocals,
                                                   const juce::AudioBuffer<float>& mix, double sr,
                                                   const std::vector<double>& bars)
{
    using namespace timbre_detail;
    std::vector<float> out(bars.size(), 0.0f);
    const int n = std::min(vocals.getNumSamples(), mix.getNumSamples());
    if (bars.empty() || n == 0) return out;
    const auto pv = k_power_prefix(vocals, sr), pm = k_power_prefix(mix, sr);
    for (size_t i = 0; i < bars.size(); ++i) {
        const auto [s, e] = bar_range(bars, i, sr, n);
        const double v = mean_power(pv, s, e), m = mean_power(pm, s, e);
        if (loudness::detail::lufs_of(v) < -50.0 || m <= 0.0) continue;
        out[i] = (float) std::clamp(v / m / 0.2, 0.0, 1.0);
    }
    return out;
}

} // namespace autoremix::dsp::analysis
