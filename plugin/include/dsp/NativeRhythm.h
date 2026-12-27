#pragma once
// Rhythm analysis (plan 35-02): meter flag (AN-09), downbeat (AN-03) from the
// mix or from the drums and bass stems, bars and phrases on the downbeat grid
// (AN-04). Beat tracking itself (track_beats, AN-07) is in NativeAnalysis.h,
// because the engines' detect_beats uses it.
//
// Included at the end of NativeAnalysis.h, so analyze_structure, which builds
// on this file, is available to everything that includes NativeAnalysis.h.

#include "dsp/NativeAnalysis.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace autoremix::dsp::analysis {

struct MeterEstimate    { int beats_per_bar = 4; double confidence = 0.0; };
struct DownbeatEstimate { int phase = 0;         double confidence = 0.0; };   // index of the first downbeat in beats

struct Rhythm {
    TempoEstimate       tempo;
    std::vector<double> beats, bars, phrases;
    MeterEstimate       meter;
    DownbeatEstimate    downbeat;
};

namespace rhythm_detail {

/** Low-passed copy (two cascaded RBJ 2nd-order sections at `hz`). */
inline std::vector<float> low_pass(const std::vector<float>& x, double sr, double hz)
{
    const double w0 = 2.0 * juce::MathConstants<double>::pi * hz / sr;
    const double alpha = std::sin(w0) / (2.0 * 0.7071067811865476);
    const double cw = std::cos(w0), a0 = 1.0 + alpha;
    const std::array<double, 5> c = { (1.0 - cw) / 2.0 / a0, (1.0 - cw) / a0, (1.0 - cw) / 2.0 / a0,
                                      -2.0 * cw / a0, (1.0 - alpha) / a0 };
    Biquad f1(c), f2(c);
    std::vector<float> y(x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = f2.process(f1.process(x[i]));
    return y;
}

inline double mean_square(const std::vector<float>& x, long a, long b)
{
    a = std::clamp(a, 0L, (long) x.size());
    b = std::clamp(b, 0L, (long) x.size());
    if (b <= a) return 0.0;
    double s = 0.0;
    for (long i = a; i < b; ++i) s += (double) x[(size_t) i] * x[(size_t) i];
    return s / (double) (b - a);
}

/** Energy rise at each beat: mean square in the 100 ms after it minus the 100 ms before, ≥ 0. */
inline std::vector<double> energy_rise(const std::vector<float>& x, double sr, const std::vector<double>& beats)
{
    const long w = (long) std::lround(0.100 * sr);
    std::vector<double> out;
    out.reserve(beats.size());
    for (double t : beats) {
        const long c = (long) std::lround(t * sr);
        out.push_back(std::max(0.0, mean_square(x, c, c + w) - mean_square(x, c - w, c)));
    }
    return out;
}

/** 12-bin chroma (100–2000 Hz) of up to 8192 samples from `start`. L2-normalised; zeros if silent. */
inline std::array<double, 12> chroma_at(const std::vector<float>& x, double sr, long start, long len)
{
    constexpr int order = 13, n = 1 << order;
    std::array<double, 12> c {};
    len = std::min<long>(len, n);
    if (start < 0 || len < 1024 || start + len > (long) x.size()) return c;
    juce::dsp::FFT fft(order);
    std::vector<float> buf((size_t) n * 2, 0.0f);
    for (long i = 0; i < len; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * (double) i / (double) (len - 1));
        buf[(size_t) i] = (float) (x[(size_t) (start + i)] * w);
    }
    fft.performFrequencyOnlyForwardTransform(buf.data());
    for (int b = 1; b < n / 2; ++b) {
        const double f = b * sr / n;
        if (f < 100.0 || f > 2000.0) continue;
        const int pc = ((int) std::lround(12.0 * std::log2(f / 440.0)) % 12 + 12 + 9) % 12;   // A = 9
        c[(size_t) pc] += buf[(size_t) b];
    }
    double norm = 0.0;
    for (double v : c) norm += v * v;
    norm = std::sqrt(norm);
    if (norm > 1e-9) for (double& v : c) v /= norm;
    return c;
}

/** Harmonic change at each beat: 1 − cosine between the chroma of the beat
 *  that starts there and the one before it. */
inline std::vector<double> chroma_change(const std::vector<float>& x, double sr, const std::vector<double>& beats)
{
    std::vector<double> out(beats.size(), 0.0);
    if (beats.size() < 3) return out;
    std::vector<std::array<double, 12>> ch(beats.size());
    for (size_t k = 0; k + 1 < beats.size(); ++k) {
        const long a = (long) std::lround(beats[k] * sr), b = (long) std::lround(beats[k + 1] * sr);
        const long skip = (long) std::lround(0.03 * sr);              // past the attack
        ch[k] = chroma_at(x, sr, a + skip, b - a - skip);
    }
    for (size_t k = 1; k + 1 < beats.size(); ++k) {
        double dot = 0.0, e1 = 0.0, e2 = 0.0;
        for (int i = 0; i < 12; ++i) {
            dot += ch[k][(size_t) i] * ch[k - 1][(size_t) i];
            e1 += ch[k][(size_t) i] * ch[k][(size_t) i];
            e2 += ch[k - 1][(size_t) i] * ch[k - 1][(size_t) i];
        }
        out[k] = e1 > 0.0 && e2 > 0.0 ? std::max(0.0, 1.0 - dot) : 0.0;
    }
    return out;
}

/** Scales a feature to mean 1 over the beats; all zeros stays zeros. */
inline std::vector<double> unit_mean(std::vector<double> v)
{
    double m = 0.0;
    for (double x : v) m += x;
    m /= std::max<size_t>(1, v.size());
    if (m > 1e-12) for (double& x : v) x /= m;
    else std::fill(v.begin(), v.end(), 0.0);
    return v;
}

/** Per-beat accent of the mix: bass-band energy rise + harmonic change. */
inline std::vector<double> mix_accent(const std::vector<float>& mono, double sr, const std::vector<double>& beats)
{
    const auto low = unit_mean(energy_rise(low_pass(mono, sr, 150.0), sr, beats));
    const auto chg = unit_mean(chroma_change(mono, sr, beats));
    std::vector<double> a(beats.size());
    for (size_t k = 0; k < beats.size(); ++k) a[k] = low[k] + chg[k];
    return a;
}

/** Best phase of a per-beat accent for bars of `m` beats; confidence is the
 *  margin of the best phase over the second, relative to the best. */
inline DownbeatEstimate best_phase(const std::vector<double>& accent, int m)
{
    DownbeatEstimate d;
    if (m < 2 || (int) accent.size() < 2 * m) return d;
    std::vector<double> s((size_t) m, 0.0);
    std::vector<int> n((size_t) m, 0);
    // The first and last beats lack a full neighbourhood: leave them out.
    for (size_t k = 1; k + 1 < accent.size(); ++k) { s[k % (size_t) m] += accent[k]; ++n[k % (size_t) m]; }
    for (int p = 0; p < m; ++p) s[(size_t) p] /= std::max(1, n[(size_t) p]);
    int best = 0;
    for (int p = 1; p < m; ++p) if (s[(size_t) p] > s[(size_t) best]) best = p;
    double second = 0.0;
    for (int p = 0; p < m; ++p) if (p != best) second = std::max(second, s[(size_t) p]);
    d.phase = best;
    d.confidence = s[(size_t) best] > 1e-9 ? std::clamp((s[(size_t) best] - second) / s[(size_t) best], 0.0, 1.0) : 0.0;
    return d;
}

/** Meter from the accent's periodicity: lags 3 and 6 against 4 and 8. */
inline MeterEstimate meter_of(const std::vector<double>& accent)
{
    MeterEstimate m;
    const int n = (int) accent.size();
    if (n < 16) return m;
    double mean = 0.0;
    for (double a : accent) mean += a;
    mean /= n;
    auto r = [&](int lag) {
        double s = 0.0, e = 0.0;
        for (int k = 1; k + 1 < n; ++k) e += (accent[(size_t) k] - mean) * (accent[(size_t) k] - mean);
        for (int k = 1; k + lag + 1 < n; ++k)
            s += (accent[(size_t) k] - mean) * (accent[(size_t) (k + lag)] - mean);
        return e > 1e-12 ? s / e * (double) (n - 2) / (double) (n - 2 - lag) : 0.0;
    };
    const double s3 = 0.5 * (r(3) + r(6)), s4 = 0.5 * (r(4) + r(8));
    if (s3 - s4 >= 0.3) { m.beats_per_bar = 3; m.confidence = std::clamp(s3 - s4, 0.0, 1.0); }
    else                { m.beats_per_bar = 4; m.confidence = std::clamp(s4 - s3, 0.0, 1.0); }
    return m;
}

inline std::vector<float> mono_of(const juce::AudioBuffer<float>& b)
{
    std::vector<float> m((size_t) b.getNumSamples(), 0.0f);
    const int ch = b.getNumChannels();
    for (int c = 0; c < ch; ++c) {
        const float* p = b.getReadPointer(c);
        for (int i = 0; i < b.getNumSamples(); ++i) m[(size_t) i] += p[i] / (float) ch;
    }
    return m;
}

} // namespace rhythm_detail

inline MeterEstimate estimate_meter(const juce::AudioBuffer<float>& audio, double sr,
                                    const std::vector<double>& beats)
{
    return rhythm_detail::meter_of(rhythm_detail::mix_accent(rhythm_detail::mono_of(audio), sr, beats));
}

/** Stage 1: downbeat from the mix (bass-band rise + harmonic change). */
inline DownbeatEstimate estimate_downbeat(const juce::AudioBuffer<float>& audio, double sr,
                                          const std::vector<double>& beats, int beats_per_bar)
{
    return rhythm_detail::best_phase(rhythm_detail::mix_accent(rhythm_detail::mono_of(audio), sr, beats),
                                     beats_per_bar);
}

/** Stage 2: downbeat from the stems: the kick band of the drums and the bass
 *  stem's note onsets (weighted twice: a bass line usually moves on bar 1). */
inline DownbeatEstimate estimate_downbeat_stems(const juce::AudioBuffer<float>& drums,
                                                const juce::AudioBuffer<float>& bass, double sr,
                                                const std::vector<double>& beats, int beats_per_bar)
{
    using namespace rhythm_detail;
    const auto kick = unit_mean(energy_rise(low_pass(mono_of(drums), sr, 150.0), sr, beats));
    const auto bmono = mono_of(bass);
    const auto bon  = unit_mean(energy_rise(bmono, sr, beats));
    const auto bchg = unit_mean(chroma_change(bmono, sr, beats));
    std::vector<double> a(beats.size());
    for (size_t k = 0; k < beats.size(); ++k) a[k] = kick[k] + 2.0 * bon[k] + bchg[k];
    return best_phase(a, beats_per_bar);
}

inline std::vector<double> bars_from(const std::vector<double>& beats, int beats_per_bar, int phase)
{
    std::vector<double> bars;
    for (size_t i = (size_t) std::max(0, phase); i < beats.size(); i += (size_t) std::max(1, beats_per_bar))
        bars.push_back(beats[i]);
    return bars;
}

/** Tempo, beats, meter, downbeat, bars and phrases of a mix. */
inline Rhythm analyze_rhythm(const juce::AudioBuffer<float>& audio, double sr)
{
    using namespace rhythm_detail;
    Rhythm r;
    r.tempo = estimate_tempo(audio, sr);
    const double bpm = r.tempo.confidence > 0.0 && r.tempo.bpm > 0.0 ? r.tempo.bpm : 120.0;
    r.beats = track_beats(audio, sr, bpm);
    if (r.beats.size() >= 8) {
        const auto accent = mix_accent(mono_of(audio), sr, r.beats);
        r.meter    = meter_of(accent);
        r.downbeat = best_phase(accent, r.meter.beats_per_bar);
    }
    r.bars    = bars_from(r.beats, r.meter.beats_per_bar, r.downbeat.phase);
    r.phrases = phrase_times(r.bars, 4);
    return r;
}

/** Per-bar curves, sections and auto cues from `s.bar_times` (and the mix).
 *  `first_tracked` is bar 1 of the music on that grid (phrase alignment). */
inline void fill_bar_features(SongStructure& s, const juce::AudioBuffer<float>& audio, double sr,
                              int first_tracked = 0)
{
    s.num_bars               = (int) s.bar_times.size();
    s.energy_per_bar         = energy_per_bar(audio, sr, s.bar_times);
    s.energy_peaks           = energy_peaks(s.energy_per_bar, 4);
    s.brightness_per_bar     = spectral_centroid_per_bar(audio, sr, s.bar_times);
    s.vocal_presence_per_bar = vocal_presence_per_bar(audio, sr, s.bar_times);
    // Sections from self-similarity (35-04); auto cues named from labels later by analyze_mix.
    const auto seg = segment(structure_features(to_mono(audio), sr, s.bar_times), first_tracked,
                             min_section_bars(s.bar_times));
    s.section_boundaries.assign(seg.starts.begin() + 1, seg.starts.end());
    s.section_confidence.assign(seg.confidence.begin() + 1, seg.confidence.end());
    s.section_group          = seg.group;
    s.cue_points             = auto_detect_cues(s);
}

/** All SongStructure fields, from a rhythm analysis of the same audio. The
 *  bar grid covers the whole track (extend_bar_grid, 35-04); phrases start
 *  every 4 bars from the first tracked bar. */
inline SongStructure
analyze_structure(const juce::AudioBuffer<float>& audio, double sr, const Rhythm& rhythm)
{
    SongStructure s;
    if (audio.getNumSamples() == 0 || sr <= 0.0) return s;
    s.duration_seconds = audio.getNumSamples() / sr;
    s.bpm              = rhythm.tempo.confidence > 0.0 && rhythm.tempo.bpm > 0.0 ? rhythm.tempo.bpm : 120.0;
    s.key              = detect_key(audio, sr);
    s.beat_times       = rhythm.beats;
    const auto grid    = extend_bar_grid(rhythm.bars, s.duration_seconds, s.bpm, rhythm.meter.beats_per_bar);
    s.bar_times        = grid.bars;
    s.phrase_times     = phrase_times_of(grid);
    fill_bar_features(s, audio, sr, grid.first_tracked);
    return s;
}

// Complete entry point — all SongStructure fields populated.
// A render tape (37-02) records or replays the result.
inline SongStructure
analyze_structure(const juce::AudioBuffer<float>& audio, double sr)
{
    if (audio.getNumSamples() == 0 || sr <= 0.0) return {};
    return tape::decide<SongStructure>("analyze_structure",
                                       [&] { return analyze_structure(audio, sr, analyze_rhythm(audio, sr)); });
}

} // namespace autoremix::dsp::analysis
