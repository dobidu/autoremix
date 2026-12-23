#pragma once
// Phase 23-02 — Native audio analysis suite.
//
// Header-only port of sidecar/server/remix/analysis.py + parts of base.py.
// All functions are inline so multiple TUs can include without ODR violations.
//
//   estimate_tempo       (BPM + confidence; 0 = unknown. Plan 34.5-04)
//   detect_bpm           (engine tempo: estimate_tempo, 120 when unknown)
//   detect_beats         (sample-accurate beat grid, no frame drift)
//   detect_onsets        (replaces librosa.onset.onset_detect)
//   detect_bars          (every Nth beat — port of analysis.detect_bars)
//   detect_energy_gates  (RMS-threshold gating — port of analysis.detect_energy_gates)
//   estimate_key         (Krumhansl-Schmuckler + confidence; "" = unknown)
//   detect_key           (key name only)
//   semitone_delta       (shortest signed shift; relative/parallel keys = 0)
//   integrated_loudness  (ITU-R BS.1770-4, K-weighting for any sample rate,
//                         gating on mean-square power)
//   normalize_lufs       (in-place gain to a loudness target)
//
// No external lib. Uses juce::dsp::FFT + WindowingFunction only.

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <string>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

namespace autoremix::dsp::analysis {

// ───────────────────────────────────────────────────────────────────────────
// Constants
// ───────────────────────────────────────────────────────────────────────────

inline constexpr int kFftSize = 2048;
inline constexpr int kHop     = 512;

inline constexpr std::array<const char*, 12> kNoteNames = {
    "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"
};

// Krumhansl-Schmuckler key profiles (verbatim from analysis.py)
inline constexpr std::array<float, 12> kMajorProfile = {
    6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f,
    2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f
};
inline constexpr std::array<float, 12> kMinorProfile = {
    6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f,
    2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f
};

// ITU-R BS.1770-4 K-weighting, derived for any sample rate (R-35): a high-
// shelf pre-filter and the RLB high-pass, from their analogue prototypes via
// the bilinear transform. At 48 kHz this reproduces the coefficients printed
// in BS.1770-4 Annex 1. Coefficients: [b0, b1, b2, a1, a2], a0 = 1.
struct KWeighting { std::array<double, 5> pre; std::array<double, 5> rlb; };

inline KWeighting k_weighting(double sr)
{
    KWeighting k{};
    {
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        const double K  = std::tan(juce::MathConstants<double>::pi * f0 / sr);
        const double Vh = std::pow(10.0, G / 20.0);
        const double Vb = std::pow(Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        k.pre = { (Vh + Vb * K / Q + K * K) / a0, 2.0 * (K * K - Vh) / a0,
                  (Vh - Vb * K / Q + K * K) / a0, 2.0 * (K * K - 1.0) / a0,
                  (1.0 - K / Q + K * K) / a0 };
    }
    {
        const double f0 = 38.13547087602444, Q = 0.5003270373238773;
        const double K  = std::tan(juce::MathConstants<double>::pi * f0 / sr);
        const double a0 = 1.0 + K / Q + K * K;
        k.rlb = { 1.0, -2.0, 1.0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0 };
    }
    return k;
}

// ── CuePoint — Phase 34 ─────────────────────────────────────────────────────
struct CuePoint {
    std::string name;               // "drop", "intro_end", "chorus", "A", etc.
    double      position_sec = 0.0;
    uint32_t    color_rgb    = 0xFF4A9EDB; // default: blue (ARGB)
    std::string source;             // "auto" | "user" | "id3_geob" | "cue_sheet"
};

// ───────────────────────────────────────────────────────────────────────────
// SongStructure — Phase 31-01
// Runtime structural description of a song produced by analyze_structure().
// Used by the template engine to map arrangement slots to concrete bar indices.
// ───────────────────────────────────────────────────────────────────────────

struct SongStructure {
    // ── Rhythm ────────────────────────────────────────────────────────────
    double              bpm          = 0.0;
    std::vector<double> beat_times;    // seconds at each detected beat
    std::vector<double> bar_times;     // seconds at each bar (every 4 beats)
    std::vector<double> phrase_times;  // seconds at each phrase (every 4 bars)

    // ── Energy (parallel to bar_times) ────────────────────────────────────
    std::vector<float>  energy_per_bar;  // RMS energy per bar, normalized [0, 1]
    std::vector<int>    energy_peaks;    // indices into bar_times of local maxima

    // ── Tonal ─────────────────────────────────────────────────────────────
    std::string key;

    // ── Timbre (parallel to bar_times, filled in 31-02) ───────────────────
    std::vector<float>  brightness_per_bar;       // spectral centroid, [0, 1]
    std::vector<float>  vocal_presence_per_bar;   // 0=instrumental, 1=vocal

    // ── Sections (filled in 31-02) ────────────────────────────────────────
    std::vector<int>    section_boundaries;  // bar indices of structural transitions

    // ── Cue Points (filled in 34-01) ──────────────────────────────────────
    std::vector<CuePoint> cue_points;        // named structural markers (Phase 34)

    // ── Meta ──────────────────────────────────────────────────────────────
    double duration_seconds = 0.0;
    int    num_bars         = 0;

    // Helpers
    int bar_index_at(double time_sec) const noexcept
    {
        if (bar_times.empty()) return -1;
        auto it = std::lower_bound(bar_times.begin(), bar_times.end(), time_sec);
        if (it == bar_times.end()) return (int) bar_times.size() - 1;
        return (int) std::distance(bar_times.begin(), it);
    }

    double bar_time_at(int bar_idx) const noexcept
    {
        if (bar_idx < 0 || bar_idx >= (int) bar_times.size()) return -1.0;
        return bar_times[(size_t) bar_idx];
    }
};

// ───────────────────────────────────────────────────────────────────────────
// Private helpers (anonymous-namespace via static inline)
// ───────────────────────────────────────────────────────────────────────────

inline std::vector<float> to_mono(const juce::AudioBuffer<float>& in)
{
    const int n  = in.getNumSamples();
    const int ch = in.getNumChannels();
    std::vector<float> mono((size_t) n, 0.0f);
    if (ch == 0 || n == 0) return mono;
    for (int c = 0; c < ch; ++c) {
        const float* p = in.getReadPointer(c);
        for (int i = 0; i < n; ++i) mono[(size_t) i] += p[i];
    }
    const float inv = 1.0f / (float) ch;
    for (auto& s : mono) s *= inv;
    return mono;
}

// STFT magnitudes. Returns [frames][bins] where bins = fftSize/2 + 1.
inline std::vector<std::vector<float>>
stft_magnitudes(const std::vector<float>& mono, int fftSize, int hop)
{
    const int order   = (int) std::log2((double) fftSize);
    const int n       = (int) mono.size();
    if (n < fftSize) return {};

    juce::dsp::FFT fft(order);
    juce::dsp::WindowingFunction<float> window(
        (size_t) fftSize, juce::dsp::WindowingFunction<float>::hann);

    const int numFrames = 1 + (n - fftSize) / hop;
    const int bins      = fftSize / 2 + 1;

    std::vector<std::vector<float>> out((size_t) numFrames,
                                         std::vector<float>((size_t) bins, 0.0f));
    std::vector<float> buf((size_t) fftSize * 2, 0.0f);

    for (int f = 0; f < numFrames; ++f) {
        const int start = f * hop;
        std::fill(buf.begin(), buf.end(), 0.0f);
        for (int i = 0; i < fftSize; ++i)
            buf[(size_t) i] = mono[(size_t) (start + i)];
        window.multiplyWithWindowingTable(buf.data(), (size_t) fftSize);
        fft.performFrequencyOnlyForwardTransform(buf.data());
        for (int b = 0; b < bins; ++b)
            out[(size_t) f][(size_t) b] = buf[(size_t) b];
    }
    return out;
}

// Spectral flux onset envelope: sum of positive frame-to-frame
// magnitude differences. Returns one value per frame (first = 0).
inline std::vector<float>
onset_envelope(const std::vector<std::vector<float>>& mag)
{
    const size_t F = mag.size();
    std::vector<float> env(F, 0.0f);
    if (F < 2) return env;
    const size_t B = mag[0].size();
    for (size_t f = 1; f < F; ++f) {
        float flux = 0.0f;
        for (size_t b = 0; b < B; ++b) {
            const float diff = mag[f][b] - mag[f - 1][b];
            if (diff > 0.0f) flux += diff;
        }
        env[f] = flux;
    }
    // Normalize to [0, 1] for downstream peak picking
    const float maxv = *std::max_element(env.begin(), env.end());
    if (maxv > 1e-9f)
        for (auto& v : env) v /= maxv;
    return env;
}

// Single biquad direct-form II transposed
struct Biquad {
    double b0, b1, b2, a1, a2;
    double z1 = 0.0, z2 = 0.0;

    explicit Biquad(const std::array<double, 5>& c)
        : b0(c[0]), b1(c[1]), b2(c[2]), a1(c[3]), a2(c[4]) {}

    inline float process(float x) noexcept {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return (float) y;
    }
};

// ───────────────────────────────────────────────────────────────────────────
// Public API — rhythm
// ───────────────────────────────────────────────────────────────────────────

// ── Tempo (REVIEW R-20/R-21/R-22) ──────────────────────────────────────────
//
// estimate_tempo: onset-flux envelope → normalised autocorrelation.
//  * Silence gate: RMS below −60 dBFS, or an envelope without periodicity,
//    returns {0, 0}.
//  * Octave choice: the pulse is the fastest ACF peak (50–210 BPM) whose
//    normalised autocorrelation is at least 75 % of the strongest peak's.
//    A steady beat correlates at every multiple of its period, so the
//    strongest peak is often a half or quarter tempo (R-20).
//  * Precision: the period is refined from the peak near k·period for the
//    largest k that still correlates, with parabolic interpolation, so the
//    result is not quantised to whole frames (R-21).
//  * Confidence: 0..1 from the normalised ACF height at the chosen period.

struct TempoEstimate {
    double bpm        = 0.0;   // 0 = unknown
    double confidence = 0.0;   // 0..1
    double alt_bpm    = 0.0;   // the other octave (½× or 2×) in range, 0 = none (35-02)
    double alt_score  = 0.0;   // 0..1, its ACF height relative to the chosen period
};

inline double rms_dbfs(const std::vector<float>& mono)
{
    if (mono.empty()) return -300.0;
    double s = 0.0;
    for (float v : mono) s += (double) v * (double) v;
    const double r = std::sqrt(s / (double) mono.size());
    return r > 0.0 ? 20.0 * std::log10(r) : -300.0;
}

/** Parabolic peak position around integer index i of y (i-1, i, i+1 valid). */
inline double parabolic_peak(const std::vector<double>& y, int i)
{
    if (i <= 0 || i + 1 >= (int) y.size()) return (double) i;
    const double a = y[(size_t) (i - 1)], b = y[(size_t) i], c = y[(size_t) (i + 1)];
    const double den = a - 2.0 * b + c;
    if (std::abs(den) < 1e-12) return (double) i;
    const double d = 0.5 * (a - c) / den;
    return (double) i + std::clamp(d, -0.5, 0.5);
}

/** Onset envelope (spectral flux, mean removed) and the frame rate. */
// Tempo envelope: log-compressed flux (γ = 100) over 0–1 kHz. Kick and snare
// set the pulse; hats on every eighth would otherwise double slow tempos.
// Tuned on tests/test_analysis.cpp: stable for γ 10–100 and 0.5–2 kHz.
inline constexpr float kTempoLogGamma = 100.0f;
inline constexpr float kTempoMaxHz    = 1000.0f;

inline std::vector<float> tempo_envelope(const std::vector<float>& mono, float log_gamma,
                                         double sr = 44100.0, float max_hz = 0.0f)
{
    auto mag = stft_magnitudes(mono, kFftSize, kHop);
    if (max_hz > 0.0f && !mag.empty()) {
        const size_t keep = std::min(mag[0].size(),
                                     (size_t) std::ceil(max_hz * kFftSize / sr) + 1);
        for (auto& frame : mag) frame.resize(keep);
    }
    if (log_gamma > 0.0f)
        for (auto& frame : mag)
            for (auto& m : frame) m = std::log1p(log_gamma * m);
    auto env = onset_envelope(mag);
    if (env.empty()) return env;
    const float mean = std::accumulate(env.begin(), env.end(), 0.0f) / (float) env.size();
    for (auto& v : env) v -= mean;
    return env;
}

inline TempoEstimate estimate_tempo(const juce::AudioBuffer<float>& audio, double sr)
{
    TempoEstimate out;
    auto mono = to_mono(audio);
    if ((int) mono.size() < kFftSize * 4) return out;
    if (rms_dbfs(mono) < -60.0) return out;                       // R-22

    const auto env = tempo_envelope(mono, kTempoLogGamma, sr, kTempoMaxHz);
    const int F = (int) env.size();
    if (F < 16) return out;

    const double fps    = sr / (double) kHop;
    const int    minLag = std::max(2, (int) std::floor(fps * 60.0 / 210.0));
    const int    maxLag = (int) std::ceil(fps * 60.0 / 50.0);
    const int    acfLen = std::min(F - 1, maxLag * 8 + 2);

    // Normalised ACF: unbiased (divide by overlap) and divided by r[0].
    std::vector<double> r((size_t) acfLen + 1, 0.0);
    for (int lag = 0; lag <= acfLen; ++lag) {
        double s = 0.0;
        for (int i = 0; i + lag < F; ++i)
            s += (double) env[(size_t) i] * (double) env[(size_t) (i + lag)];
        r[(size_t) lag] = s / (double) (F - lag);
    }
    const double r0 = r[0];
    if (r0 <= 1e-12) return out;
    for (auto& v : r) v /= r0;

    // Local maxima in the search range.
    std::vector<int> peaks;
    for (int lag = minLag; lag <= maxLag && lag + 1 <= acfLen; ++lag)
        if (r[(size_t) lag] > 0.0 && r[(size_t) lag] >= r[(size_t) (lag - 1)]
            && r[(size_t) lag] >= r[(size_t) (lag + 1)])
            peaks.push_back(lag);
    if (peaks.empty()) return out;

    double rmax = 0.0;
    for (int p : peaks) rmax = std::max(rmax, r[(size_t) p]);
    int lag = peaks.back();
    for (int p : peaks)                                            // fastest first
        if (r[(size_t) p] >= 0.75 * rmax) { lag = p; break; }

    const double rho = r[(size_t) lag];
    out.confidence = std::clamp((rho - 0.1) / 0.5, 0.0, 1.0);
    if (out.confidence <= 0.0) return out;                         // no periodicity

    // Refine: the peak near k·lag, largest k that still correlates.
    double period = parabolic_peak(r, lag);
    for (int k : { 2, 4, 8 }) {
        const int centre = (int) std::lround(period * k);
        if (centre + 3 > acfLen) break;
        int best = centre;
        for (int j = centre - 2; j <= centre + 2; ++j)
            if (r[(size_t) j] > r[(size_t) best]) best = j;
        if (r[(size_t) best] < 0.5 * rho) break;
        period = parabolic_peak(r, best) / (double) k;
    }

    out.bpm = 60.0 * fps / period;

    // The other octave (35-02, AN-02): half tempo if it is in range, else
    // double tempo; its ACF height relative to the chosen period's.
    auto r_at = [&](double l) {
        if (l < 1.0 || l + 1.0 > (double) acfLen) return -1.0;
        const int i = (int) std::floor(l);
        const double f = l - i;
        return r[(size_t) i] * (1.0 - f) + r[(size_t) (i + 1)] * f;
    };
    const double minBpm = 60.0 * fps / (double) maxLag, maxBpm = 60.0 * fps / (double) minLag;
    if (out.bpm / 2.0 >= minBpm && r_at(period * 2.0) >= 0.0) {
        out.alt_bpm   = out.bpm / 2.0;
        out.alt_score = std::clamp(r_at(period * 2.0) / rho, 0.0, 1.0);
    } else if (out.bpm * 2.0 <= maxBpm) {
        out.alt_bpm   = out.bpm * 2.0;
        out.alt_score = std::clamp(std::max(r_at(period / 2.0), 0.0) / rho, 0.0, 1.0);
    }
    return out;
}

/** Tempo for the engines: never 0. Falls back to 120 BPM when the tempo is
 *  unknown (silence, no periodicity). File analysis uses estimate_tempo and
 *  reports "unknown" instead. */
inline double detect_bpm(const juce::AudioBuffer<float>& audio, double sr)
{
    const auto t = estimate_tempo(audio, sr);
    return t.confidence > 0.0 && t.bpm > 0.0 ? t.bpm : 120.0;
}

// Beat tracking (35-02, AN-07): dynamic programming over the onset envelope
// (Ellis 2007, own code). Each frame's score is its onset strength plus the
// best earlier beat's score minus tightness · log²(interval / period), so the
// beats follow a drifting tempo instead of a fixed grid (R-21 kept the grid
// drift-free; this one also follows the music). Each beat is then moved to the
// envelope peak within ±50 ms, with sub-frame refinement.
inline constexpr double kBeatTightness = 100.0;

inline std::vector<double>
track_beats(const juce::AudioBuffer<float>& audio, double sr, double bpm)
{
    auto mono = to_mono(audio);
    const int N = (int) mono.size();
    if (N < kFftSize * 4 || bpm <= 0.0) return {0.0};

    const auto env = tempo_envelope(mono, 0.0f);                  // linear: stable onset timing
    const int F = (int) env.size();
    if (F < 8) return {0.0};

    // Unit-variance envelope: the transition cost is on the same scale.
    double var = 0.0;
    for (float v : env) var += (double) v * v;
    const double sd = std::sqrt(var / F);
    if (sd <= 1e-12) return {0.0};
    std::vector<double> local((size_t) F);
    for (int i = 0; i < F; ++i) local[(size_t) i] = env[(size_t) i] / sd;

    const double fps = sr / (double) kHop;
    const double tau = 60.0 / bpm * fps;                           // frames per beat
    const int lo = std::max(1, (int) std::round(tau / 2.0));
    const int hi = std::max(lo + 1, (int) std::round(tau * 2.0));

    std::vector<double> score((size_t) F);
    std::vector<int>    back((size_t) F, -1);
    for (int t = 0; t < F; ++t) {
        double best = -1e300;
        int    arg  = -1;
        for (int d = lo; d <= hi && t - d >= 0; ++d) {
            const double lr = std::log((double) d / tau);
            const double c  = score[(size_t) (t - d)] - kBeatTightness * lr * lr;
            if (c > best) { best = c; arg = t - d; }
        }
        score[(size_t) t] = local[(size_t) t] + (arg >= 0 ? std::max(best, 0.0) : 0.0);
        back[(size_t) t]  = arg >= 0 && best > 0.0 ? arg : -1;
    }

    // Last beat: best score within the final beat period.
    int last = F - 1;
    for (int t = std::max(0, F - (int) std::ceil(tau)); t < F; ++t)
        if (score[(size_t) t] > score[(size_t) last]) last = t;
    std::vector<int> frames;
    for (int t = last; t >= 0; t = back[(size_t) t]) frames.push_back(t);
    std::reverse(frames.begin(), frames.end());

    // Drop weak beats at either end (silence before or after the music).
    double med = 0.0;
    {
        std::vector<double> v;
        for (int f : frames) v.push_back(local[(size_t) f]);
        if (!v.empty()) {
            std::nth_element(v.begin(), v.begin() + (long) v.size() / 2, v.end());
            med = v[v.size() / 2];
        }
    }
    const double floor_ = 0.1 * std::max(med, 0.0);
    while (frames.size() > 1 && local[(size_t) frames.front()] < floor_) frames.erase(frames.begin());
    while (frames.size() > 1 && local[(size_t) frames.back()] < floor_) frames.pop_back();

    // The linear flux of frame f peaks for an onset near the window centre,
    // i.e. at sample f·hop + fftSize/2 (measured: ≤ 8 ms over 60 s, R-21).
    const double offsetSec = (double) (kFftSize / 2) / sr;
    std::vector<double> envd(env.begin(), env.end());
    const int snap = std::max(1, (int) std::round(0.05 * fps));
    std::vector<double> beats;
    for (int c : frames) {
        const int a = std::max(1, c - snap), b = std::min(F - 2, c + snap);
        int bi = c;
        for (int j = a; j <= b; ++j)
            if (envd[(size_t) j] > envd[(size_t) bi]) bi = j;
        const bool isPeak = bi > 0 && bi < F - 1 && envd[(size_t) bi] > 0.0
                         && envd[(size_t) bi] >= envd[(size_t) (bi - 1)]
                         && envd[(size_t) bi] >= envd[(size_t) (bi + 1)];
        const double frame = isPeak ? parabolic_peak(envd, bi) : (double) c;
        const double t = std::max(0.0, frame * (double) kHop / sr + offsetSec);
        if (beats.empty() || t > beats.back() + 0.25 * tau / fps) beats.push_back(t);
    }
    if (beats.empty()) beats.push_back(0.0);
    return beats;
}

/** Beats for the engines: the tracker at the detected tempo (120 BPM when unknown). */
inline std::vector<double>
detect_beats(const juce::AudioBuffer<float>& audio, double sr)
{
    return track_beats(audio, sr, detect_bpm(audio, sr));
}

inline std::vector<double>
detect_onsets(const juce::AudioBuffer<float>& audio, double sr,
              double min_gap_ms = 80.0, double threshold = 0.3)
{
    auto mono = to_mono(audio);
    if ((int) mono.size() < kFftSize * 2) return {0.0};

    auto mag = stft_magnitudes(mono, kFftSize, kHop);
    auto env = onset_envelope(mag);
    if (env.size() < 4) return {0.0};

    const double framesPerSec = sr / (double) kHop;
    const int    minGapFrames = std::max(1, (int) std::round(min_gap_ms / 1000.0 * framesPerSec));

    std::vector<double> onsets;
    int  lastIdx = -1000000;
    const int F = (int) env.size();
    for (int i = 1; i < F - 1; ++i) {
        // Local maximum + above threshold (envelope already normalized to [0,1])
        if (env[(size_t) i] >= (float) threshold
            && env[(size_t) i] > env[(size_t) (i - 1)]
            && env[(size_t) i] > env[(size_t) (i + 1)]
            && (i - lastIdx) >= minGapFrames)
        {
            onsets.push_back((double) i * (double) kHop / sr);
            lastIdx = i;
        }
    }
    if (onsets.empty()) onsets.push_back(0.0);
    return onsets;
}

inline std::vector<double>
detect_bars(const juce::AudioBuffer<float>& audio, double sr,
            int beats_per_bar = 4)
{
    auto beats = detect_beats(audio, sr);
    std::vector<double> bars;
    const size_t step = (size_t) std::max(1, beats_per_bar);   // guard: 0 loops forever (R-06)
    for (size_t i = 0; i < beats.size(); i += step)
        bars.push_back(beats[i]);
    return bars;
}

// ───────────────────────────────────────────────────────────────────────────
// Public API — tonal
// ───────────────────────────────────────────────────────────────────────────

// Chroma for key detection (R-34): a 16384-point FFT (hop 4096) resolves
// semitones down to ≈55 Hz; only 55–2000 Hz contributes. Returns an L1-
// normalised 12-bin vector, all zeros for silence.
inline std::array<float, 12>
chroma_vector(const juce::AudioBuffer<float>& audio, double sr)
{
    constexpr int kChromaFft = 16384, kChromaHop = 4096;
    auto mono = to_mono(audio);
    std::array<float, 12> chroma{};
    if ((int) mono.size() < kChromaFft) return chroma;

    auto mag = stft_magnitudes(mono, kChromaFft, kChromaHop);
    if (mag.empty()) return chroma;

    const int bins = (int) mag[0].size();
    std::vector<int> binToPc((size_t) bins, -1);
    for (int b = 1; b < bins; ++b) {
        const double freq = (double) b * sr / (double) kChromaFft;
        if (freq < 55.0 || freq > 2000.0) continue;
        const double midi = 69.0 + 12.0 * std::log2(freq / 440.0);
        binToPc[(size_t) b] = ((int) std::lround(midi) % 12 + 12) % 12;
    }

    for (const auto& frame : mag)
        for (int b = 1; b < bins; ++b)
            if (const int pc = binToPc[(size_t) b]; pc >= 0)
                chroma[(size_t) pc] += frame[(size_t) b] * frame[(size_t) b];   // energy

    float sum = 0.0f;
    for (float v : chroma) sum += v;
    if (sum > 1e-9f)
        for (auto& v : chroma) v /= sum;
    return chroma;
}

struct KeyEstimate {
    std::string key;           // "C", "Am", ... ; empty = unknown
    double      confidence = 0.0;   // 0..1
    double      tuning_cents = 0.0; // deviation of the pitch grid from A = 440 Hz
};

/** Krumhansl-Schmuckler key estimate with an energy gate (silence → no key)
 *  and a confidence: the margin between the best key and the best different
 *  key, scaled to 0..1. */
inline KeyEstimate estimate_key(const juce::AudioBuffer<float>& audio, double sr)
{
    KeyEstimate out;
    if (rms_dbfs(to_mono(audio)) < -60.0) return out;

    const auto chroma = chroma_vector(audio, sr);
    float total = 0.0f;
    for (float v : chroma) total += v;
    if (total <= 0.0f) return out;

    auto correlate = [](const std::array<float, 12>& a, const std::array<float, 12>& b) {
        float ma = 0.0f, mb = 0.0f;
        for (size_t i = 0; i < 12; ++i) { ma += a[i]; mb += b[i]; }
        ma /= 12.0f; mb /= 12.0f;
        float num = 0.0f, da = 0.0f, db = 0.0f;
        for (size_t i = 0; i < 12; ++i) {
            const float x = a[i] - ma, y = b[i] - mb;
            num += x * y; da += x * x; db += y * y;
        }
        const float den = std::sqrt(da * db);
        return den > 1e-9f ? num / den : -1.0f;
    };

    float best = -2.0f, second = -2.0f;
    std::string bestKey;
    for (int root = 0; root < 12; ++root) {
        std::array<float, 12> maj{}, min{};
        for (int i = 0; i < 12; ++i) {
            maj[(size_t) ((i + root) % 12)] = kMajorProfile[(size_t) i];
            min[(size_t) ((i + root) % 12)] = kMinorProfile[(size_t) i];
        }
        const std::pair<float, std::string> cands[2] = {
            { correlate(chroma, maj), kNoteNames[(size_t) root] },
            { correlate(chroma, min), std::string(kNoteNames[(size_t) root]) + "m" } };
        for (const auto& [c, name] : cands) {
            if (c > best) { second = best; best = c; bestKey = name; }
            else if (c > second) { second = c; }
        }
    }
    if (best <= 0.0f) return out;
    out.key        = bestKey;
    out.confidence = std::clamp((double) (best - second) / 0.2, 0.0, 1.0);
    if (out.confidence <= 0.0) out.confidence = 0.01;              // a tie is still a key
    return out;
}

/** Key name for the engines and the UI ("" when unknown). */
inline std::string
detect_key(const juce::AudioBuffer<float>& audio, double sr)
{
    return estimate_key(audio, sr).key;
}

/** Root pitch class (0..11) and mode of a key name such as "C", "F#m",
 *  "Bb", "A#m". Accepts sharp and flat spellings. Returns false if unknown. */
inline bool parse_key(const std::string& k, int& root, bool& minor)
{
    if (k.empty()) return false;
    std::string s = k;
    minor = false;
    if (s.size() > 1 && s.back() == 'm') { minor = true; s.pop_back(); }
    static const std::array<int, 7> natural = { 9, 11, 0, 2, 4, 5, 7 };   // A..G
    const char l = (char) std::toupper((unsigned char) s[0]);
    if (l < 'A' || l > 'G') return false;
    int pc = natural[(size_t) (l - 'A')];
    for (size_t i = 1; i < s.size(); ++i) {
        if (s[i] == '#') ++pc;
        else if (s[i] == 'b') --pc;
        else return false;
    }
    root = ((pc % 12) + 12) % 12;
    return true;
}

/** Shortest signed semitone shift (−5..+6) that takes `key_from` to `key_to`,
 *  mode-aware (R-34):
 *   - relative keys (Am ↔ C) share their notes: 0;
 *   - parallel keys (C ↔ Cm) keep the written root: 0;
 *   - otherwise a minor key is replaced by its relative major (root + 3)
 *     and the roots are compared.
 *  Unknown keys give 0. */
inline int semitone_delta(const std::string& key_from, const std::string& key_to)
{
    int rf = 0, rt = 0;
    bool mf = false, mt = false;
    if (!parse_key(key_from, rf, mf) || !parse_key(key_to, rt, mt)) return 0;
    if (mf != mt) {
        if (rf == rt) return 0;                                   // parallel
        if (mf) rf = (rf + 3) % 12;                               // to relative major
        if (mt) rt = (rt + 3) % 12;
    }
    int raw = ((rt - rf) % 12 + 12) % 12;
    if (raw > 6) raw -= 12;
    return raw;
}

// ───────────────────────────────────────────────────────────────────────────
// Public API — loudness / gating
// ───────────────────────────────────────────────────────────────────────────

inline std::vector<uint8_t>
detect_energy_gates(const juce::AudioBuffer<float>& audio, double sr,
                    double threshold_db = -20.0, double hold_ms = 50.0)
{
    auto mono = to_mono(audio);
    const int N = (int) mono.size();
    std::vector<uint8_t> mask((size_t) N, 0u);
    if (N == 0) return mask;

    const int hop = 512;
    const int nBlocks = std::max(1, N / hop);
    const int holdBlocks = std::max(1, (int) std::round(hold_ms / 1000.0 * sr / (double) hop));

    std::vector<uint8_t> frameMask((size_t) nBlocks, 0u);
    for (int f = 0; f < nBlocks; ++f) {
        const int start = f * hop;
        const int end   = std::min(start + hop, N);
        float sumSq = 0.0f;
        for (int i = start; i < end; ++i) sumSq += mono[(size_t) i] * mono[(size_t) i];
        const float rms   = std::sqrt(sumSq / (float) std::max(1, end - start));
        const float rmsDb = 20.0f * std::log10(rms + 1e-9f);
        frameMask[(size_t) f] = (rmsDb >= (float) threshold_db) ? 1u : 0u;
    }

    // Apply hold: set holdBlocks following each true block to true
    std::vector<uint8_t> held = frameMask;
    for (int f = 0; f < nBlocks; ++f) {
        if (frameMask[(size_t) f]) {
            const int upto = std::min(nBlocks, f + holdBlocks);
            for (int g = f; g < upto; ++g) held[(size_t) g] = 1u;
        }
    }

    // Upsample to sample-level mask
    for (int i = 0; i < N; ++i) {
        const int f = std::min(nBlocks - 1, i / hop);
        mask[(size_t) i] = held[(size_t) f];
    }
    return mask;
}

// Compute EBU R128 integrated loudness in LUFS.
// Returns NaN if signal too short or all-zero.
inline double integrated_loudness(const juce::AudioBuffer<float>& audio, double sr)
{
    const int ch = std::min(audio.getNumChannels(), 2);
    const int N  = audio.getNumSamples();
    if (ch == 0 || N == 0) return std::nan("");

    const int windowSamples = (int) std::round(0.400 * sr);
    if (N < windowSamples) return std::nan("");

    // K-weighting filters (one per channel)
    std::vector<Biquad> pre, rlb;
    pre.reserve((size_t) ch);
    rlb.reserve((size_t) ch);
    const auto kw = k_weighting(sr);
    for (int c = 0; c < ch; ++c) { pre.emplace_back(kw.pre); rlb.emplace_back(kw.rlb); }

    // Apply K-weighting in place to a working copy
    std::vector<std::vector<float>> w((size_t) ch, std::vector<float>((size_t) N, 0.0f));
    for (int c = 0; c < ch; ++c) {
        const float* p = audio.getReadPointer(c);
        for (int i = 0; i < N; ++i) {
            const float x = pre[(size_t) c].process(p[i]);
            w[(size_t) c][(size_t) i] = rlb[(size_t) c].process(x);
        }
    }

    // 400ms windows, 75% overlap (hop = 100ms)
    const int hop = (int) std::round(0.100 * sr);
    const int nWindows = 1 + (N - windowSamples) / hop;

    // Channel weights: mono/stereo = 1.0; surround channels would have ITU
    // weights, but we only support stereo.
    // Block mean-square power, summed over channels (G = 1 for L/R).
    std::vector<double> blockPower;
    blockPower.reserve((size_t) std::max(nWindows, 0));
    for (int b = 0; b < nWindows; ++b) {
        const int start = b * hop;
        double z = 0.0;
        for (int c = 0; c < ch; ++c) {
            double sumSq = 0.0;
            for (int i = 0; i < windowSamples; ++i) {
                const double x = (double) w[(size_t) c][(size_t) (start + i)];
                sumSq += x * x;
            }
            z += sumSq / (double) windowSamples;
        }
        blockPower.push_back(z);
    }

    // Gating averages POWER, never dB values (R-23).
    auto loudnessOf = [](double z) { return -0.691 + 10.0 * std::log10(z); };
    auto meanPower  = [&](double threshold_lufs) {
        double s = 0.0; int n = 0;
        for (double z : blockPower)
            if (z > 0.0 && loudnessOf(z) > threshold_lufs) { s += z; ++n; }
        return n > 0 ? s / (double) n : 0.0;
    };

    const double absPower = meanPower(-70.0);                     // absolute gate
    if (absPower <= 0.0) return std::nan("");
    const double relThreshold = loudnessOf(absPower) - 10.0;      // relative gate
    const double gated = meanPower(std::max(-70.0, relThreshold));
    return gated > 0.0 ? loudnessOf(gated) : loudnessOf(absPower);
}

inline void
normalize_lufs(juce::AudioBuffer<float>& audio, double sr,
               double target_lufs = -14.0)
{
    const int N = audio.getNumSamples();
    if (N == 0) return;

    auto peakNorm = [&](float dbTarget) {
        float peak = 0.0f;
        for (int c = 0; c < audio.getNumChannels(); ++c) {
            const float* p = audio.getReadPointer(c);
            for (int i = 0; i < N; ++i) {
                const float a = std::abs(p[i]);
                if (a > peak) peak = a;
            }
        }
        if (peak < 1e-9f) return;
        const float gain = std::pow(10.0f, dbTarget / 20.0f) / peak;
        audio.applyGain(gain);
    };

    const double measured = integrated_loudness(audio, sr);
    if (!std::isfinite(measured)) {
        peakNorm(-1.0f);
        return;
    }

    const double gainDb = target_lufs - measured;
    const double gain   = std::pow(10.0, gainDb / 20.0);
    audio.applyGain((float) gain);

    // Safety: pull back if peak > -0.5 dBFS after gain
    float peak = 0.0f;
    for (int c = 0; c < audio.getNumChannels(); ++c) {
        const float* p = audio.getReadPointer(c);
        for (int i = 0; i < N; ++i) {
            const float a = std::abs(p[i]);
            if (a > peak) peak = a;
        }
    }
    const float peakLimit = std::pow(10.0f, -0.5f / 20.0f);
    if (peak > peakLimit && peak > 1e-9f)
        audio.applyGain(peakLimit / peak);
}

// ───────────────────────────────────────────────────────────────────────────
// Public API — structural analysis (Phase 31-01)
// ───────────────────────────────────────────────────────────────────────────

// RMS energy per bar window, normalized to [0, 1].
inline std::vector<float>
energy_per_bar(const juce::AudioBuffer<float>& audio, double sr,
               const std::vector<double>& bar_times)
{
    const int N = audio.getNumSamples();
    const int ch = audio.getNumChannels();
    std::vector<float> result;
    result.reserve(bar_times.size());
    if (bar_times.empty() || N == 0 || ch == 0) return result;

    auto mono = to_mono(audio);

    for (size_t i = 0; i < bar_times.size(); ++i) {
        const int start = std::min(N - 1, (int) std::round(bar_times[i] * sr));
        const int end   = (i + 1 < bar_times.size())
            ? std::min(N, (int) std::round(bar_times[i + 1] * sr))
            : N;
        const int len = std::max(1, end - start);

        float sumSq = 0.0f;
        for (int s = start; s < end; ++s)
            sumSq += mono[(size_t) s] * mono[(size_t) s];
        result.push_back(std::sqrt(sumSq / (float) len));
    }

    // Normalize to [0, 1]
    const float maxv = *std::max_element(result.begin(), result.end());
    if (maxv > 1e-9f)
        for (auto& v : result) v /= maxv;
    return result;
}

// Local energy maxima separated by at least min_sep_bars.
inline std::vector<int>
energy_peaks(const std::vector<float>& energy, int min_sep_bars = 4)
{
    std::vector<int> peaks;
    const int N = (int) energy.size();
    if (N < 3) return peaks;

    int last = -1000;
    for (int i = 1; i < N - 1; ++i) {
        if (energy[(size_t) i] > energy[(size_t) (i - 1)]
            && energy[(size_t) i] > energy[(size_t) (i + 1)]
            && (i - last) >= min_sep_bars)
        {
            peaks.push_back(i);
            last = i;
        }
    }
    return peaks;
}

// Phrase positions: every phrase_bars bars starting at bar 0.
inline std::vector<double>
phrase_times(const std::vector<double>& bar_times, int phrase_bars = 4)
{
    std::vector<double> phrases;
    if (bar_times.empty() || phrase_bars < 1) return phrases;
    for (size_t i = 0; i < bar_times.size(); i += (size_t) phrase_bars)
        phrases.push_back(bar_times[i]);
    return phrases;
}

// Spectral centroid (brightness) per bar, normalized to [0, 1].
// Center of mass of the FFT spectrum, averaged across frames in each bar.
inline std::vector<float>
spectral_centroid_per_bar(const juce::AudioBuffer<float>& audio, double sr,
                           const std::vector<double>& bar_times)
{
    std::vector<float> result;
    result.reserve(bar_times.size());
    if (bar_times.empty() || audio.getNumSamples() == 0) return result;

    auto mono = to_mono(audio);
    const int N = (int) mono.size();
    const int bins = kFftSize / 2 + 1;

    for (size_t i = 0; i < bar_times.size(); ++i) {
        const int start = std::min(N - 1, (int) std::round(bar_times[i] * sr));
        const int end   = (i + 1 < bar_times.size())
            ? std::min(N, (int) std::round(bar_times[i + 1] * sr))
            : N;

        if (end - start < kFftSize) { result.push_back(0.0f); continue; }

        // Slice mono samples for this bar
        std::vector<float> slice(mono.begin() + start, mono.begin() + end);
        auto mag = stft_magnitudes(slice, kFftSize, kHop);

        if (mag.empty()) { result.push_back(0.0f); continue; }

        float centroid_sum = 0.0f;
        int   frame_count  = 0;
        for (const auto& frame : mag) {
            float num = 0.0f, den = 0.0f;
            for (int b = 1; b < bins; ++b) {
                const float freq = (float) b * (float) sr / (float) kFftSize;
                num += freq * frame[(size_t) b];
                den += frame[(size_t) b];
            }
            if (den > 1e-9f) { centroid_sum += num / den; ++frame_count; }
        }
        result.push_back(frame_count > 0 ? centroid_sum / (float) frame_count : 0.0f);
    }

    // Normalize to [0, 1]
    const float maxv = result.empty() ? 0.0f : *std::max_element(result.begin(), result.end());
    if (maxv > 1e-9f)
        for (auto& v : result) v /= maxv;
    return result;
}

// Vocal presence heuristic per bar: ratio of 1–4 kHz band energy to total energy.
// Higher value = more likely to contain vocals.
inline std::vector<float>
vocal_presence_per_bar(const juce::AudioBuffer<float>& audio, double sr,
                        const std::vector<double>& bar_times)
{
    std::vector<float> result;
    result.reserve(bar_times.size());
    if (bar_times.empty() || audio.getNumSamples() == 0) return result;

    // Bandpass around 1000–4000 Hz: HPF at 1kHz then LPF at 4kHz
    auto apply_iir = [](const std::vector<float>& in,
                        juce::ReferenceCountedObjectPtr<juce::dsp::IIR::Coefficients<float>> coefs)
    {
        std::vector<float> out = in;
        juce::dsp::IIR::Filter<float> filt;
        filt.coefficients = coefs;
        filt.reset();
        for (auto& s : out) s = filt.processSample(s);
        return out;
    };

    auto mono = to_mono(audio);
    const auto hpf_coefs = juce::dsp::IIR::Coefficients<float>::makeHighPass(sr, 1000.0f, 0.7f);
    const auto lpf_coefs = juce::dsp::IIR::Coefficients<float>::makeLowPass (sr, 4000.0f, 0.7f);
    auto band = apply_iir(apply_iir(mono, hpf_coefs), lpf_coefs);

    const int N = (int) mono.size();
    for (size_t i = 0; i < bar_times.size(); ++i) {
        const int start = std::min(N - 1, (int) std::round(bar_times[i] * sr));
        const int end   = (i + 1 < bar_times.size())
            ? std::min(N, (int) std::round(bar_times[i + 1] * sr))
            : N;
        const int len = std::max(1, end - start);

        if (len < 512) { result.push_back(0.5f); continue; }

        float full_sq = 0.0f, band_sq = 0.0f;
        for (int s = start; s < end; ++s) {
            full_sq += mono[(size_t) s] * mono[(size_t) s];
            band_sq += band[(size_t) s] * band[(size_t) s];
        }
        const float ratio = full_sq > 1e-12f
            ? std::sqrt(band_sq / full_sq)
            : 0.0f;
        result.push_back(juce::jlimit(0.0f, 1.0f, ratio));
    }

    // Normalize relative to max (keeps proportions, maps to [0,1])
    const float maxv = result.empty() ? 0.0f : *std::max_element(result.begin(), result.end());
    if (maxv > 1e-9f)
        for (auto& v : result) v /= maxv;
    return result;
}

// Section boundaries via simplified novelty function.
// Detects structural transitions as peaks in |Δenergy| + |Δbrightness|.
inline std::vector<int>
section_boundaries(const std::vector<float>& energy,
                   const std::vector<float>& brightness,
                   int min_sep_bars = 4)
{
    const int N = (int) std::min(energy.size(), brightness.size());
    if (N < 3) return {};

    // Novelty = frame-to-frame change in energy + brightness
    std::vector<float> novelty((size_t) N, 0.0f);
    for (int i = 1; i < N; ++i) {
        novelty[(size_t) i] = std::abs(energy[(size_t) i]     - energy[(size_t) (i - 1)])
                            + std::abs(brightness[(size_t) i] - brightness[(size_t) (i - 1)]);
    }

    // 3-point moving average to reduce jitter
    std::vector<float> smooth = novelty;
    for (int i = 1; i < N - 1; ++i)
        smooth[(size_t) i] = (novelty[(size_t) (i - 1)] + novelty[(size_t) i]
                              + novelty[(size_t) (i + 1)]) / 3.0f;

    // Threshold: only peaks above mean * 1.2
    float mean = 0.0f;
    for (float v : smooth) mean += v;
    mean /= (float) N;
    const float threshold = mean * 1.2f;

    // Peak pick with minimum separation
    std::vector<int> bounds;
    int last = -1000;
    for (int i = 1; i < N - 1; ++i) {
        if (smooth[(size_t) i] > threshold
            && smooth[(size_t) i] > smooth[(size_t) (i - 1)]
            && smooth[(size_t) i] > smooth[(size_t) (i + 1)]
            && (i - last) >= min_sep_bars)
        {
            bounds.push_back(i);
            last = i;
        }
    }
    return bounds;
}

// auto_detect_cues — derive named CuePoints from section_boundaries + energy_peaks.
// Naming heuristic:
//   first boundary  → "intro_end"
//   last boundary   → "outro_start"
//   boundary bar with highest mean energy in ±2 bar window → "drop"
//   remaining       → "section_2", "section_3", ...
inline std::vector<CuePoint>
auto_detect_cues(const SongStructure& s)
{
    std::vector<CuePoint> cues;
    const auto& bounds = s.section_boundaries;
    if (bounds.empty() || s.bar_times.empty()) return cues;

    // Find which boundary bar has the highest nearby energy → "drop"
    int drop_idx = bounds[0];
    float best = 0.0f;
    for (int b : bounds) {
        float e = 0.0f;
        int count = 0;
        for (int d = -2; d <= 2; ++d) {
            int idx = b + d;
            if (idx >= 0 && idx < (int) s.energy_per_bar.size()) {
                e += s.energy_per_bar[(size_t) idx];
                ++count;
            }
        }
        if (count > 0 && (e / count) > best) {
            best = e / count;
            drop_idx = b;
        }
    }

    int section_counter = 2;
    for (size_t i = 0; i < bounds.size(); ++i) {
        int b = bounds[i];
        double pos = (b < (int) s.bar_times.size()) ? s.bar_times[(size_t) b] : -1.0;
        if (pos < 0.0) continue;

        CuePoint cp;
        cp.position_sec = pos;
        cp.source       = "auto";
        cp.color_rgb    = 0xFF888888u; // grey for auto cues

        if (i == 0)
            cp.name = "intro_end";
        else if (i == bounds.size() - 1)
            cp.name = "outro_start";
        else if (b == drop_idx)
            cp.name = "drop";
        else
            cp.name = "section_" + std::to_string(section_counter++);

        cues.push_back(std::move(cp));
    }
    return cues;
}

// analyze_structure (all SongStructure fields) lives in NativeRhythm.h,
// included at the end of this file.

} // namespace autoremix::dsp::analysis

// Harmony (35-03), then rhythm (35-02) and analyze_structure, which builds on both.
#include "dsp/NativeHarmony.h"
#include "dsp/NativeRhythm.h"
