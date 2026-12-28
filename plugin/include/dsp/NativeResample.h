#pragma once
// NativeResample — offline sample-rate conversion (REVIEW R-10, R-11, R-26;
// plan 34.5-05). One resampler for the mashup (B to A's rate), the Demucs
// path (any rate ↔ 44.1 kHz) and the sample engine (sample → render rate).
//
// Band-limited interpolation with a Kaiser-windowed sinc kernel:
//   y[j] = Σ_k x[k] · h(t_j − k),   t_j = j · from/to,
//   h(d) = fc · sinc(fc · d) · kaiser(d / H)
// fc (cutoff, as a fraction of the input Nyquist) is scaled by to/from when
// downsampling, so content above the new Nyquist is removed instead of
// aliasing. The kernel is symmetric and t_0 = 0, so there is no delay: output
// sample j sits exactly at input time j · from/to.
//
// Quality (plan 37-03, EX-04, measured in test_resample_mashup.cpp): Kaiser
// β = 10.5 (~105 dB sidelobes), 96 zero crossings per side, so the transition
// band sits between ~0.92 and ~0.99 of the lower Nyquist. Up to 0.9 of the
// lower Nyquist the ripple is ≤ 0.01 dB and noise + images + distortion are
// ≤ -100 dB; tones above the new Nyquist are attenuated ≥ 100 dB. The kernel
// is tabulated (1024 points per input sample, linear interpolation).
// Offline only: allocates, not for the audio thread.

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace autoremix::dsp {

namespace resample_detail {

/** Zeroth-order modified Bessel function of the first kind (series). */
inline double bessel_i0(double x)
{
    double sum = 1.0, term = 1.0;
    const double q = x * x / 4.0;
    for (int k = 1; k < 64; ++k) {
        term *= q / ((double) k * (double) k);
        sum += term;
        if (term < sum * 1e-17) break;
    }
    return sum;
}

struct Kernel {
    std::vector<float> table;   // h(d) for d = i / kPhases, i = 0 .. half * kPhases (+1 guard)
    double half = 0.0;          // kernel half-width in input samples
    static constexpr int kPhases = 1024;

    float at(double d) const
    {
        d = std::abs(d);
        if (d >= half) return 0.0f;
        const double p   = d * (double) kPhases;
        const auto   i   = (size_t) p;
        const float  fr  = (float) (p - (double) i);
        return table[i] + fr * (table[i + 1] - table[i]);
    }
};

inline Kernel make_kernel(double from_sr, double to_sr)
{
    constexpr double kZeroCrossings = 96.0;   // per side, at the cutoff
    constexpr double kBeta          = 10.5;   // Kaiser: ~105 dB sidelobes
    constexpr double kCutoff        = 0.955;  // of the lower Nyquist
    constexpr double pi             = 3.14159265358979323846;

    const double scale = std::min(1.0, to_sr / from_sr);
    const double fc    = kCutoff * scale;
    Kernel k;
    k.half = kZeroCrossings / scale;
    const auto n = (size_t) std::ceil(k.half * Kernel::kPhases) + 2;
    k.table.resize(n);
    const double i0b = bessel_i0(kBeta);
    for (size_t i = 0; i < n; ++i) {
        const double d = (double) i / (double) Kernel::kPhases;
        if (d >= k.half) { k.table[i] = 0.0f; continue; }
        const double x    = pi * fc * d;
        const double sinc = (d == 0.0) ? 1.0 : std::sin(x) / x;
        const double r    = d / k.half;
        const double w    = bessel_i0(kBeta * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0b;
        k.table[i] = (float) (fc * sinc * w);
    }
    return k;
}

} // namespace resample_detail

/** Resample `in` from `from_sr` to `to_sr`. Output length is
 *  round(n · to/from); channel count is unchanged. Equal rates (or a
 *  non-positive rate) return an exact copy. */
inline juce::AudioBuffer<float>
resample(const juce::AudioBuffer<float>& in, double from_sr, double to_sr)
{
    juce::AudioBuffer<float> out;
    if (from_sr <= 0.0 || to_sr <= 0.0 || std::abs(from_sr - to_sr) < 1e-9
        || in.getNumSamples() == 0) {
        out.makeCopyOf(in);
        return out;
    }

    const int    n_in  = in.getNumSamples();
    const int    n_out = (int) std::llround((double) n_in * to_sr / from_sr);
    const double step  = from_sr / to_sr;          // input samples per output sample
    const auto   kern  = resample_detail::make_kernel(from_sr, to_sr);
    const int    reach = (int) std::ceil(kern.half);

    out.setSize(in.getNumChannels(), n_out, false, false, true);
    for (int ch = 0; ch < in.getNumChannels(); ++ch) {
        const float* x = in.getReadPointer(ch);
        float*       y = out.getWritePointer(ch);
        for (int j = 0; j < n_out; ++j) {
            const double t  = (double) j * step;
            const int    ic = (int) std::floor(t);
            const int    k0 = std::max(0, ic - reach + 1);
            const int    k1 = std::min(n_in - 1, ic + reach);
            double acc = 0.0;
            for (int k = k0; k <= k1; ++k)
                acc += (double) x[k] * (double) kern.at(t - (double) k);
            y[j] = (float) acc;
        }
    }
    return out;
}

} // namespace autoremix::dsp
