#pragma once
// Loudness measures beyond integrated loudness (plan 35-01, AN-01).
//   short-term loudness (EBU Tech 3341: 3 s window), maximum short-term
//   loudness range LRA (EBU Tech 3342)
//   true peak (ITU-R BS.1770-4 Annex 2: 4x oversampled peak)
// Integrated loudness stays in NativeAnalysis.h (34.5-04). Unmeasurable
// values (silence, too short) are NaN, never a number.

#include "dsp/NativeAnalysis.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace autoremix::dsp::loudness {

inline constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

struct Loudness {
    double integrated_lufs  = kNaN;   // BS.1770 gated
    double short_term_max   = kNaN;   // LUFS, 3 s window
    double lra_lu           = kNaN;   // EBU 3342
    double true_peak_dbtp   = kNaN;   // 4x oversampled
    double sample_peak_dbfs = kNaN;
};

namespace detail {

/** K-weighted copy of up to two channels (BS.1770 stereo weights = 1). */
inline std::vector<std::vector<float>> k_weighted(const juce::AudioBuffer<float>& audio, double sr)
{
    namespace an = autoremix::dsp::analysis;
    const int ch = std::min(audio.getNumChannels(), 2);
    const int n  = audio.getNumSamples();
    std::vector<std::vector<float>> w((size_t) ch, std::vector<float>((size_t) n));
    const auto kw = an::k_weighting(sr);
    for (int c = 0; c < ch; ++c) {
        an::Biquad pre(kw.pre), rlb(kw.rlb);
        const float* p = audio.getReadPointer(c);
        for (int i = 0; i < n; ++i) w[(size_t) c][(size_t) i] = rlb.process(pre.process(p[i]));
    }
    return w;
}

/** Mean-square power (summed over channels) of windows of `window_s`
 *  every `hop_s`, computed with a running sum. */
inline std::vector<double> block_power(const std::vector<std::vector<float>>& w, double sr,
                                       double window_s, double hop_s)
{
    std::vector<double> out;
    if (w.empty()) return out;
    const int n   = (int) w[0].size();
    const int win = (int) std::llround(window_s * sr);
    const int hop = std::max(1, (int) std::llround(hop_s * sr));
    if (win <= 0 || n < win) return out;

    // Per-sample power summed over channels, as a prefix sum (double).
    std::vector<double> prefix((size_t) n + 1, 0.0);
    for (int i = 0; i < n; ++i) {
        double s = 0.0;
        for (const auto& c : w) s += (double) c[(size_t) i] * (double) c[(size_t) i];
        prefix[(size_t) i + 1] = prefix[(size_t) i] + s;
    }
    for (int start = 0; start + win <= n; start += hop)
        out.push_back(std::max(0.0, prefix[(size_t) (start + win)] - prefix[(size_t) start]) / win);
    return out;
}

inline double lufs_of(double power) { return power > 0.0 ? -0.691 + 10.0 * std::log10(power) : -HUGE_VAL; }

/** Short-term (3 s, 100 ms hop) block powers of the K-weighted signal. */
inline std::vector<double> short_term_powers(const juce::AudioBuffer<float>& audio, double sr)
{
    return block_power(k_weighted(audio, sr), sr, 3.0, 0.1);
}

} // namespace detail

/** Short-term loudness series (3 s window, 100 ms hop), LUFS per block. */
inline std::vector<double> short_term_series(const juce::AudioBuffer<float>& audio, double sr)
{
    std::vector<double> out;
    for (double p : detail::short_term_powers(audio, sr)) out.push_back(detail::lufs_of(p));
    return out;
}

namespace detail {

inline double short_term_max_of(const std::vector<double>& powers)
{
    double best = -HUGE_VAL;
    for (double p : powers) best = std::max(best, lufs_of(p));
    return best > -70.0 ? best : kNaN;
}

/** Loudness range (EBU Tech 3342) of short-term block powers: absolute gate
 *  −70 LUFS, relative gate −20 LU below their power mean, then the spread
 *  between the 10th and 95th percentiles. */
inline double lra_of(const std::vector<double>& powers)
{
    std::vector<double> gated;
    double sum = 0.0;
    for (double p : powers)
        if (lufs_of(p) > -70.0) { gated.push_back(p); sum += p; }
    if (gated.size() < 2) return kNaN;
    const double rel = lufs_of(sum / (double) gated.size()) - 20.0;
    std::vector<double> l;
    for (double p : gated)
        if (lufs_of(p) > rel) l.push_back(lufs_of(p));
    if (l.size() < 2) return kNaN;
    std::sort(l.begin(), l.end());
    auto pct = [&](double q) { return l[(size_t) std::llround(q * (double) (l.size() - 1))]; };
    return pct(0.95) - pct(0.10);
}

} // namespace detail

inline double short_term_max(const juce::AudioBuffer<float>& audio, double sr)
{
    return detail::short_term_max_of(detail::short_term_powers(audio, sr));
}

inline double loudness_range(const juce::AudioBuffer<float>& audio, double sr)
{
    return detail::lra_of(detail::short_term_powers(audio, sr));
}

namespace detail {

inline constexpr int kTpHalf = 12;   // taps each side: 24 per phase

/** Windowed-sinc (Kaiser, beta 8) interpolation coefficients for the three
 *  in-between phases of 4x oversampling: coef[p][k] multiplies x[n + k - 11]
 *  to give the value at n + (p + 1) / 4. */
inline const std::array<std::array<double, 2 * kTpHalf>, 3>& true_peak_coefs()
{
    static const auto table = [] {
        std::array<std::array<double, 2 * kTpHalf>, 3> t {};
        const double beta = 8.0;
        auto bessel_i0 = [](double x) {
            double s = 1.0, term = 1.0;
            for (int k = 1; k < 50; ++k) { term *= (x / (2.0 * k)) * (x / (2.0 * k)); s += term; }
            return s;
        };
        const double i0b = bessel_i0(beta);
        for (int p = 0; p < 3; ++p) {
            const double frac = (p + 1) / 4.0;
            double norm = 0.0;
            for (int k = 0; k < 2 * kTpHalf; ++k) {
                const double t_ = (double) (k - (kTpHalf - 1)) - frac;   // offset of x[n+k-11] from the point
                const double sinc = std::abs(t_) < 1e-12 ? 1.0 : std::sin(juce::MathConstants<double>::pi * t_)
                                                                 / (juce::MathConstants<double>::pi * t_);
                const double r = t_ / (double) kTpHalf;
                const double win = std::abs(r) >= 1.0 ? 0.0 : bessel_i0(beta * std::sqrt(1.0 - r * r)) / i0b;
                t[(size_t) p][(size_t) k] = sinc * win;
                norm += t[(size_t) p][(size_t) k];
            }
            for (auto& c : t[(size_t) p]) c /= norm;                      // unity gain at DC
        }
        return t;
    }();
    return table;
}

} // namespace detail

/** Sample peak and true peak (4x oversampled), linear. Interpolation runs only
 *  next to samples within 12 dB of the sample peak: an inter-sample peak
 *  cannot be higher than that far above its neighbours in band-limited audio. */
inline std::pair<double, double> peaks(const juce::AudioBuffer<float>& audio)
{
    const int ch = audio.getNumChannels();
    const int n  = audio.getNumSamples();
    double sample_peak = 0.0;
    for (int c = 0; c < ch; ++c)
        sample_peak = std::max(sample_peak, (double) audio.getMagnitude(c, 0, n));
    if (sample_peak <= 0.0) return { 0.0, 0.0 };

    const auto& coef = detail::true_peak_coefs();
    const double gate = sample_peak * 0.25;
    double tp = sample_peak;
    for (int c = 0; c < ch; ++c) {
        const float* x = audio.getReadPointer(c);
        for (int i = 0; i + 1 < n; ++i) {
            if (std::max(std::abs(x[i]), std::abs(x[i + 1])) < gate) continue;
            for (int p = 0; p < 3; ++p) {
                double y = 0.0;
                for (int k = 0; k < 2 * detail::kTpHalf; ++k) {
                    const int j = i + k - (detail::kTpHalf - 1);
                    if (j >= 0 && j < n) y += coef[(size_t) p][(size_t) k] * (double) x[j];
                }
                tp = std::max(tp, std::abs(y));
            }
        }
    }
    return { sample_peak, tp };
}

inline double to_db(double lin) { return lin > 0.0 ? 20.0 * std::log10(lin) : kNaN; }

inline Loudness measure(const juce::AudioBuffer<float>& audio, double sr)
{
    Loudness l;
    if (audio.getNumSamples() == 0 || sr <= 0.0) return l;
    l.integrated_lufs = autoremix::dsp::analysis::integrated_loudness(audio, sr);
    const auto st     = detail::short_term_powers(audio, sr);   // one K-weighting pass for both
    l.short_term_max  = detail::short_term_max_of(st);
    l.lra_lu          = detail::lra_of(st);
    const auto [sp, tp] = peaks(audio);
    l.sample_peak_dbfs = to_db(sp);
    l.true_peak_dbtp   = to_db(tp);
    return l;
}

} // namespace autoremix::dsp::loudness
