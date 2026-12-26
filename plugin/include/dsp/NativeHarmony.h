#pragma once
// Harmony analysis (plan 35-03, AN-05/AN-11):
//   hpss                median-filter harmonic/percussive split of STFT magnitudes
//                       (Fitzgerald 2010), soft (Wiener, power 2) masks
//   estimate_tuning     deviation of the pitch grid from A = 440 Hz, in cents
//   estimate_key        key from the sustained (harmonic) spectrum, on the tuned
//                       pitch grid, against a choice of key profiles
//   wheel_of            position on the wheel of fifths (own numbering: C major = 1)
//   key_distance        steps on the wheel + 1 for a change of mode
//
// Included at the end of NativeAnalysis.h, before NativeRhythm.h (whose
// analyze_structure calls detect_key).

#include "dsp/NativeAnalysis.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace autoremix::dsp::analysis {

// ── Key profiles ────────────────────────────────────────────────────────────
// Index 0 = tonic, then chromatic scale degrees.
// Temperley (2007), Kostka-Payne corpus, as reprinted in Faraldo (2017),
// "Tonality Estimation in Electronic Dance Music", PhD thesis, Fig. 3.7.
inline constexpr std::array<float, 12> kTemperleyMajor = {
    0.748f, 0.060f, 0.488f, 0.082f, 0.670f, 0.460f, 0.096f, 0.715f, 0.104f, 0.366f, 0.057f, 0.400f };
inline constexpr std::array<float, 12> kTemperleyMinor = {
    0.712f, 0.084f, 0.474f, 0.618f, 0.049f, 0.460f, 0.105f, 0.747f, 0.404f, 0.067f, 0.133f, 0.330f };
// Profiles derived from a corpus of electronic dance music: Faraldo (2017),
// Fig. 6.5 (top, "EDMA"), values as printed (two decimals).
inline constexpr std::array<float, 12> kElectronicMajor = {
    1.00f, 0.29f, 0.50f, 0.40f, 0.60f, 0.56f, 0.32f, 0.80f, 0.32f, 0.45f, 0.42f, 0.39f };
inline constexpr std::array<float, 12> kElectronicMinor = {
    1.00f, 0.31f, 0.44f, 0.58f, 0.33f, 0.49f, 0.29f, 0.78f, 0.43f, 0.29f, 0.53f, 0.32f };

enum class KeyProfile { krumhansl, temperley, electronic };

struct KeyOptions {
    KeyProfile profile       = KeyProfile::krumhansl;
    bool       harmonic_only = true;    // drop what is not sustained (kicks, snares)
    int        median_frames = 17;      // length of that median across time (frames of 93 ms)
    bool       tuning        = true;    // shift the pitch grid by the measured tuning
    double     bass_weight   = 1.0;     // weight of bins below 250 Hz
};

struct KeyEstimate {
    std::string key;                // "C", "Am", ... ; empty = unknown
    double      confidence   = 0.0; // 0..1
    double      tuning_cents = 0.0; // deviation of the pitch grid from A = 440 Hz
    std::array<float, 12> chroma{};  // mean chroma the key was read from (C first, L1); zeros = none
};

// ── HPSS ────────────────────────────────────────────────────────────────────

namespace harmony_detail {

/** Centred running median of x[0..n) (stride `stride`) over `len` samples;
 *  windows are clipped at the ends. out[i] = upper median of the window, as
 *  nth_element at size/2 would give. A sorted window is kept: O(len) per step. */
inline void running_median(const float* x, int n, int stride, int len, float* out, int out_stride,
                           std::vector<float>& win)
{
    const int h = len / 2;
    win.clear();
    int lo = 0, hi = 0;                                    // window = [lo, hi)
    for (int i = 0; i < n; ++i) {
        const int want_hi = std::min(n, i + h + 1), want_lo = std::max(0, i - h);
        for (; hi < want_hi; ++hi) {
            const float v = x[(size_t) hi * (size_t) stride];
            win.insert(std::upper_bound(win.begin(), win.end(), v), v);
        }
        for (; lo < want_lo; ++lo) {
            const float v = x[(size_t) lo * (size_t) stride];
            win.erase(std::lower_bound(win.begin(), win.end(), v));
        }
        out[(size_t) i * (size_t) out_stride] = win[win.size() / 2];
    }
}

/** Sustained part of `mag` ([frames][bins]): per bin, the median over
 *  `time_len` frames centred on each frame. */
inline std::vector<std::vector<float>>
time_median(const std::vector<std::vector<float>>& mag, int time_len)
{
    const int F = (int) mag.size();
    if (F == 0) return {};
    const int B = (int) mag[0].size();
    std::vector<std::vector<float>> out((size_t) F, std::vector<float>((size_t) B, 0.0f));
    std::vector<float> col((size_t) F), med((size_t) F), win;
    win.reserve((size_t) time_len + 1);
    for (int b = 0; b < B; ++b) {
        for (int f = 0; f < F; ++f) col[(size_t) f] = mag[(size_t) f][(size_t) b];
        running_median(col.data(), F, 1, time_len, med.data(), 1, win);
        for (int f = 0; f < F; ++f) out[(size_t) f][(size_t) b] = med[(size_t) f];
    }
    return out;
}

/** Broadband part of `mag`: per frame, the median over `freq_len` bins. */
inline std::vector<std::vector<float>>
freq_median(const std::vector<std::vector<float>>& mag, int freq_len)
{
    const int F = (int) mag.size();
    if (F == 0) return {};
    const int B = (int) mag[0].size();
    std::vector<std::vector<float>> out((size_t) F, std::vector<float>((size_t) B, 0.0f));
    std::vector<float> win;
    win.reserve((size_t) freq_len + 1);
    for (int f = 0; f < F; ++f)
        running_median(mag[(size_t) f].data(), B, 1, freq_len, out[(size_t) f].data(), 1, win);
    return out;
}

} // namespace harmony_detail

struct Hpss { std::vector<std::vector<float>> harmonic, percussive; };

/** Harmonic / percussive split of STFT magnitudes with soft masks
 *  H²/(H²+P²) and P²/(H²+P²), where H is the median across time and P the
 *  median across frequency. harmonic + percussive = mag. */
inline Hpss hpss(const std::vector<std::vector<float>>& mag, int time_len = 17, int freq_len = 17)
{
    Hpss out;
    const auto H = harmony_detail::time_median(mag, time_len);
    const auto P = harmony_detail::freq_median(mag, freq_len);
    out.harmonic = mag;
    out.percussive = mag;
    for (size_t f = 0; f < mag.size(); ++f)
        for (size_t b = 0; b < mag[f].size(); ++b) {
            const float h2 = H[f][b] * H[f][b], p2 = P[f][b] * P[f][b];
            const float den = h2 + p2;
            const float mh = den > 1e-20f ? h2 / den : 0.5f;
            out.harmonic[f][b]   = mag[f][b] * mh;
            out.percussive[f][b] = mag[f][b] * (1.0f - mh);
        }
    return out;
}

// ── Key spectrum, tuning, chroma ─────────────────────────────────────────────

namespace harmony_detail {

inline constexpr int    kKeyFft   = 16384;   // 2.7 Hz bins at 44.1 kHz: semitones down to ≈55 Hz
inline constexpr int    kKeyHop   = 4096;
inline constexpr int    kKeyMedian = 17;     // frames (≈1.6 s at 44.1 kHz)
inline constexpr double kKeyLowHz = 55.0, kKeyHighHz = 2000.0;

/** Magnitudes of the key band (bins up to 2 kHz) of a mono signal, optionally
 *  only the sustained part (median across time: a kick or snare that fills
 *  less than half of the 1.6 s window is gone). Empty if too short. */
inline std::vector<std::vector<float>>
key_spectrum(const std::vector<float>& mono, double sr, bool harmonic_only, int median_frames = kKeyMedian)
{
    auto mag = stft_magnitudes(mono, kKeyFft, kKeyHop);
    if (mag.empty()) return mag;
    const int top = std::min((int) mag[0].size(), (int) std::ceil(kKeyHighHz * 1.1 * kKeyFft / sr) + 1);
    for (auto& f : mag) f.resize((size_t) top);
    if (harmonic_only && (int) mag.size() >= 3)
        mag = time_median(mag, std::min(median_frames, (int) mag.size() | 1));
    return mag;
}

/** Energy-weighted circular mean of the peaks' deviation from the 12-TET grid
 *  (A = 440 Hz), in cents within ±50. Peaks: local maxima above 5 % of their
 *  frame's maximum, 80–2000 Hz, parabolic interpolation on log magnitude. */
inline double tuning_of(const std::vector<std::vector<float>>& mag, double sr)
{
    constexpr double twoPi = 6.283185307179586476925286766559;
    double sx = 0.0, sy = 0.0;
    for (const auto& fr : mag) {
        const int B = (int) fr.size();
        float mx = 0.0f;
        for (float v : fr) mx = std::max(mx, v);
        if (mx <= 1e-9f) continue;
        for (int b = 2; b + 1 < B; ++b) {
            const float v = fr[(size_t) b];
            if (v < 0.05f * mx || v <= fr[(size_t) b - 1] || v < fr[(size_t) b + 1]) continue;
            const double a = std::log(fr[(size_t) b - 1] + 1e-12), m = std::log(v + 1e-12),
                         c = std::log(fr[(size_t) b + 1] + 1e-12);
            const double den = a - 2.0 * m + c;
            const double d = std::abs(den) > 1e-12 ? 0.5 * (a - c) / den : 0.0;
            const double hz = ((double) b + std::clamp(d, -0.5, 0.5)) * sr / (double) kKeyFft;
            if (hz < 80.0 || hz > kKeyHighHz) continue;
            const double cents = 1200.0 * std::log2(hz / 440.0);
            const double dev = cents - 100.0 * std::round(cents / 100.0);
            const double w = (double) v * v;
            sx += w * std::cos(twoPi * dev / 100.0);
            sy += w * std::sin(twoPi * dev / 100.0);
        }
    }
    if (std::hypot(sx, sy) <= 1e-30) return 0.0;
    return std::atan2(sy, sx) * 100.0 / twoPi;
}

/** 12-bin chroma (energy, L1-normalised) of key-band magnitudes on a pitch grid
 *  shifted by `tuning_cents`; bins below 250 Hz weighted by `bass_weight`. */
inline std::array<float, 12> chroma_of(const std::vector<std::vector<float>>& mag, double sr,
                                       double tuning_cents, double bass_weight)
{
    std::array<float, 12> chroma{};
    if (mag.empty()) return chroma;
    const int B = (int) mag[0].size();
    std::vector<int> pc_of((size_t) B, -1);
    std::vector<float> w((size_t) B, 1.0f);
    for (int b = 1; b < B; ++b) {
        const double hz = (double) b * sr / (double) kKeyFft;
        if (hz < kKeyLowHz || hz > kKeyHighHz) continue;
        const double midi = 69.0 + 12.0 * std::log2(hz / 440.0) - tuning_cents / 100.0;
        pc_of[(size_t) b] = ((int) std::lround(midi) % 12 + 12) % 12;
        if (hz < 250.0) w[(size_t) b] = (float) bass_weight;
    }
    for (const auto& fr : mag)
        for (int b = 1; b < B; ++b)
            if (const int pc = pc_of[(size_t) b]; pc >= 0)
                chroma[(size_t) pc] += w[(size_t) b] * fr[(size_t) b] * fr[(size_t) b];
    float sum = 0.0f;
    for (float v : chroma) sum += v;
    if (sum > 1e-12f)
        for (auto& v : chroma) v /= sum;
    return chroma;
}

inline float correlate(const std::array<float, 12>& a, const std::array<float, 12>& b)
{
    float ma = 0.0f, mb = 0.0f;
    for (size_t i = 0; i < 12; ++i) { ma += a[i]; mb += b[i]; }
    ma /= 12.0f; mb /= 12.0f;
    float num = 0.0f, da = 0.0f, db = 0.0f;
    for (size_t i = 0; i < 12; ++i) {
        const float x = a[i] - ma, y = b[i] - mb;
        num += x * y; da += x * x; db += y * y;
    }
    const float den = std::sqrt(da * db);
    return den > 1e-12f ? num / den : -1.0f;
}

} // namespace harmony_detail

/** Key from a 12-bin chroma: correlation with the rotated profiles; confidence
 *  = margin between the best key and the best other key, scaled to 0..1. */
inline KeyEstimate key_from_chroma(const std::array<float, 12>& chroma, KeyProfile profile)
{
    KeyEstimate out;
    float total = 0.0f;
    for (float v : chroma) total += v;
    if (total <= 0.0f) return out;
    const auto& maj = profile == KeyProfile::temperley ? kTemperleyMajor
                    : profile == KeyProfile::electronic ? kElectronicMajor : kMajorProfile;
    const auto& min = profile == KeyProfile::temperley ? kTemperleyMinor
                    : profile == KeyProfile::electronic ? kElectronicMinor : kMinorProfile;
    float best = -2.0f, second = -2.0f;
    std::string best_key;
    for (int root = 0; root < 12; ++root) {
        std::array<float, 12> pm{}, pn{};
        for (int i = 0; i < 12; ++i) {
            pm[(size_t) ((i + root) % 12)] = maj[(size_t) i];
            pn[(size_t) ((i + root) % 12)] = min[(size_t) i];
        }
        const std::pair<float, std::string> cands[2] = {
            { harmony_detail::correlate(chroma, pm), kNoteNames[(size_t) root] },
            { harmony_detail::correlate(chroma, pn), std::string(kNoteNames[(size_t) root]) + "m" } };
        for (const auto& [c, name] : cands) {
            if (c > best) { second = best; best = c; best_key = name; }
            else if (c > second) { second = c; }
        }
    }
    if (best <= 0.0f) return out;
    out.key        = best_key;
    out.confidence = std::clamp((double) (best - second) / 0.2, 0.0, 1.0);
    if (out.confidence <= 0.0) out.confidence = 0.01;              // a tie is still a key
    return out;
}

/** Tuning of `audio` in cents (±50) relative to A = 440 Hz; 0 when unknown. */
inline double estimate_tuning(const juce::AudioBuffer<float>& audio, double sr)
{
    const auto mag = harmony_detail::key_spectrum(to_mono(audio), sr, true);
    return harmony_detail::tuning_of(mag, sr);
}

/** Key with options (key_eval compares them). Silence (< −60 dBFS) → no key. */
inline KeyEstimate estimate_key(const juce::AudioBuffer<float>& audio, double sr, const KeyOptions& o)
{
    KeyEstimate out;
    const auto mono = to_mono(audio);
    if (rms_dbfs(mono) < -60.0) return out;
    const auto mag = harmony_detail::key_spectrum(mono, sr, o.harmonic_only, o.median_frames);
    if (mag.empty()) return out;
    const double tuning = o.tuning ? harmony_detail::tuning_of(mag, sr) : 0.0;
    const auto chroma = harmony_detail::chroma_of(mag, sr, tuning, o.bass_weight);
    out = key_from_chroma(chroma, o.profile);
    out.tuning_cents = tuning;
    out.chroma = chroma;
    return out;
}

/** The key estimate for a mix (35-03), chosen with tests/scratch/key_eval on
 *  158 tagged tracks (MIREX weighted score 0.513 → 0.606): electronic-music
 *  profile, tuned grid, a short (5-frame, ≈0.46 s) median across time. */
inline KeyOptions default_key_options()
{
    KeyOptions o;
    o.profile = KeyProfile::electronic;
    o.median_frames = 5;
    return o;
}

/** The key estimate for vocals + other + bass stems (no drums): the 17-frame
 *  median scored best there (25 tracks: 0.604 from the mix → 0.692). */
inline KeyOptions stem_key_options()
{
    KeyOptions o;
    o.profile = KeyProfile::electronic;
    return o;
}

inline KeyEstimate estimate_key(const juce::AudioBuffer<float>& audio, double sr)
{
    return estimate_key(audio, sr, default_key_options());
}

/** Key name for the engines and the UI ("" when unknown). */
inline std::string detect_key(const juce::AudioBuffer<float>& audio, double sr)
{
    return estimate_key(audio, sr).key;
}

// ── Wheel of fifths ─────────────────────────────────────────────────────────

struct WheelPos { int number = 0; bool minor = false; };   // number 1..12, 0 = unknown

/** Position on the wheel of fifths: the relative major's distance in fifths
 *  from C, plus 1 (C and Am = 1, G and Em = 2, F and Dm = 12). */
inline WheelPos wheel_of(const std::string& key)
{
    int root = 0;
    bool minor = false;
    if (!parse_key(key, root, minor)) return {};
    const int major_root = minor ? (root + 3) % 12 : root;
    return { (major_root * 7) % 12 + 1, minor };
}

/** Steps between two keys on the wheel (0..6) + 1 if their modes differ:
 *  same 0, relative 1, a fifth 1, parallel 4. −1 if either key is unknown. */
inline int key_distance(const std::string& a, const std::string& b)
{
    const auto wa = wheel_of(a), wb = wheel_of(b);
    if (wa.number == 0 || wb.number == 0) return -1;
    const int d = std::abs(wa.number - wb.number);
    return std::min(d, 12 - d) + (wa.minor != wb.minor ? 1 : 0);
}

} // namespace autoremix::dsp::analysis
