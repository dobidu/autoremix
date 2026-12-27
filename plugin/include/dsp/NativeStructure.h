#pragma once
// Song structure (plan 35-04).
//   bar grid over the whole track: the tracked bars, extended at both ends
//     with the median bar length (the beat tracker drops beatless intros
//     and outros, which still are sections)
//   section boundaries (AN-10): per-bar chroma, MFCC and level, a 3-bar
//     median (a one-bar fill is not a section), z-scored, cosine
//     self-similarity, checkerboard novelty along the diagonal (Foote 2000)
//     with a Gaussian-tapered 4-bar half-width, peaks kept by prominence
//     and snapped to the 4-bar phrase grid (thresholds set on the synthetic
//     song forms and 8 library tracks, 35-04)
//   repetition groups: sections whose mean feature vectors are close
//   section labels (AN-12): rules over the 35-03 per-bar curves (stage 1)
//     or the stems' energy shares (stage 2)
// Own code; MSAF (MIT) and librosa (ISC) were read as references only.

#include "dsp/NativeAnalysis.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cctype>
#include <iterator>
#include <cmath>
#include <numeric>
#include <string>
#include <vector>

namespace autoremix::dsp::analysis {

namespace structure_detail {

inline constexpr int    kSegFft          = 4096;    // 10.8 Hz bins at 44.1 kHz: chroma from ≈ 65 Hz
inline constexpr int    kSegHop          = 2048;
inline constexpr int    kMel          = 40;
inline constexpr int    kMfcc         = 13;      // coefficients 1..13 (0 = level, kept apart)
inline constexpr int    kKernelHalf   = 4;       // bars on each side of a boundary
inline constexpr int    kMinSection   = 4;       // bars between boundaries
inline constexpr int    kEdgeBars     = 4;       // no boundary closer to either end
inline constexpr int    kPhrase       = 4;       // bars per phrase
inline constexpr double kPeakProminence = 0.35;  // novelty peak: prominence ≥ this × the largest novelty
inline constexpr float  kGroupCos     = 0.6f;    // same repetition group at or above (section means)
inline constexpr int    kLongSection  = 32;      // split sections longer than this (bars) ...
inline constexpr double kSplitProminence = 0.15; // ... at a peak of prominence ≥ this × the largest novelty
inline constexpr double kMinSectionSec = 6.0;   // and at least this long (a doubled tempo halves the bars)
inline constexpr int    kIntroMaxBars = 24;      // a longer first section is labelled by energy, not "intro"
inline constexpr int    kBuildMaxBars = 16;      // a longer section before a drop is not a "build"
inline constexpr float  kPresent      = 0.6f;    // × track mean: percussion / low end present
inline constexpr float  kBuildDensityRise = 1.0f, kBuildEnergyRise = 0.1f;
inline constexpr double kChromaLowHz  = 65.0, kChromaHighHz = 4000.0;

inline double median_of(std::vector<double> v)
{
    if (v.empty()) return 0.0;
    std::nth_element(v.begin(), v.begin() + (long) v.size() / 2, v.end());
    return v[v.size() / 2];
}

inline float mean_of(const std::vector<float>& v, int s, int e)
{
    s = std::max(0, s);
    e = std::min((int) v.size(), e);
    if (e <= s) return 0.0f;
    double t = 0.0;
    for (int i = s; i < e; ++i) t += v[(size_t) i];
    return (float) (t / (e - s));
}

inline double hz_to_mel(double hz) { return 2595.0 * std::log10(1.0 + hz / 700.0); }
inline double mel_to_hz(double m)  { return 700.0 * (std::pow(10.0, m / 2595.0) - 1.0); }

/** Triangular mel filters over `bins` FFT bins: [band][bin] weights. */
inline std::vector<std::vector<float>> mel_filters(int bins, double sr)
{
    const double lo = hz_to_mel(30.0), hi = hz_to_mel(std::min(16000.0, sr / 2.0));
    std::vector<double> edge_bin(kMel + 2);
    for (int i = 0; i < kMel + 2; ++i)
        edge_bin[(size_t) i] = mel_to_hz(lo + (hi - lo) * i / (kMel + 1)) * kSegFft / sr;
    std::vector<std::vector<float>> w((size_t) kMel, std::vector<float>((size_t) bins, 0.0f));
    for (int m = 0; m < kMel; ++m) {
        const double a = edge_bin[(size_t) m], c = edge_bin[(size_t) m + 1], b = edge_bin[(size_t) m + 2];
        for (int k = std::max(0, (int) std::floor(a)); k <= std::min(bins - 1, (int) std::ceil(b)); ++k) {
            const double x = (double) k;
            const double v = x <= c ? (x - a) / std::max(1e-9, c - a) : (b - x) / std::max(1e-9, b - c);
            if (v > 0.0) w[(size_t) m][(size_t) k] = (float) v;
        }
    }
    return w;
}

/** Bar i spans [bars[i], bars[i+1]) and the last bar runs to `end_sec`. */
inline int bar_of(const std::vector<double>& bars, double t)
{
    const auto it = std::upper_bound(bars.begin(), bars.end(), t);
    return (int) (it - bars.begin()) - 1;
}

} // namespace structure_detail

/** Bars over the whole track (see the file comment) and the index of the
 *  first tracked bar (bar 1 of the music). */
struct BarGrid {
    std::vector<double> bars;
    int first_tracked = 0;
};

inline BarGrid extend_bar_grid(const std::vector<double>& tracked, double duration_sec, double bpm,
                               int beats_per_bar)
{
    BarGrid g;
    double len = 0.0;
    if (tracked.size() >= 2) {
        std::vector<double> d;
        for (size_t i = 1; i < tracked.size(); ++i) d.push_back(tracked[i] - tracked[i - 1]);
        len = structure_detail::median_of(d);
    }
    if (len <= 0.2) len = 60.0 / (bpm > 0.0 ? bpm : 120.0) * std::max(1, beats_per_bar);
    const double first = tracked.empty() ? 0.0 : tracked.front();
    for (double t = first - len; t > -0.25 * len; t -= len) g.bars.push_back(std::max(0.0, t));
    std::reverse(g.bars.begin(), g.bars.end());
    if (!g.bars.empty() && g.bars.back() >= first - 1e-6) g.bars.pop_back();
    g.first_tracked = (int) g.bars.size();
    if (tracked.empty()) g.bars.push_back(0.0);
    else g.bars.insert(g.bars.end(), tracked.begin(), tracked.end());
    for (double t = g.bars.back() + len; t + 0.5 * len < duration_sec; t += len) g.bars.push_back(t);
    return g;
}

/** Phrase starts (seconds): every kPhrase bars, counted from the first tracked bar. */
inline std::vector<double> phrase_times_of(const BarGrid& g)
{
    std::vector<double> p;
    for (int k = 0; k < (int) g.bars.size(); ++k)
        if (((k - g.first_tracked) % structure_detail::kPhrase + structure_detail::kPhrase)
                % structure_detail::kPhrase == 0)
            p.push_back(g.bars[(size_t) k]);
    return p;
}

/** Per-bar feature vectors (unit length, or zero for silent bars). */
inline std::vector<std::vector<float>>
structure_features(const std::vector<float>& mono, double sr, const std::vector<double>& bars)
{
    using namespace structure_detail;
    const int B = (int) bars.size();
    if (B == 0) return {};
    const auto mag = stft_magnitudes(mono, kSegFft, kSegHop);
    const int bins = mag.empty() ? 0 : (int) mag[0].size();

    std::vector<int> pc((size_t) bins, -1);
    for (int k = 1; k < bins; ++k) {
        const double hz = (double) k * sr / kSegFft;
        if (hz < kChromaLowHz || hz > kChromaHighHz) continue;
        pc[(size_t) k] = ((int) std::lround(69.0 + 12.0 * std::log2(hz / 440.0)) % 12 + 12) % 12;
    }
    const auto mel = mel_filters(std::max(1, bins), sr);

    constexpr int D = 12 + kMfcc + 1;
    std::vector<std::vector<double>> acc((size_t) B, std::vector<double>(12 + kMel + 1, 0.0));
    std::vector<int> frames((size_t) B, 0);
    for (size_t f = 0; f < mag.size(); ++f) {
        const double t = ((double) f * kSegHop + kSegFft / 2) / sr;
        const int b = bar_of(bars, t);
        if (b < 0 || b >= B) continue;
        auto& a = acc[(size_t) b];
        double power = 0.0;
        for (int k = 1; k < bins; ++k) {
            const double p = (double) mag[f][(size_t) k] * mag[f][(size_t) k];
            power += p;
            if (pc[(size_t) k] >= 0) a[(size_t) pc[(size_t) k]] += p;
        }
        for (int m = 0; m < kMel; ++m) {
            double e = 0.0;
            const auto& w = mel[(size_t) m];
            for (int k = 0; k < bins; ++k)
                if (w[(size_t) k] > 0.0f) e += w[(size_t) k] * (double) mag[f][(size_t) k] * mag[f][(size_t) k];
            a[(size_t) (12 + m)] += e;
        }
        a[(size_t) (12 + kMel)] += power;
        ++frames[(size_t) b];
    }

    // Raw per-bar features: chroma (sqrt energy, unit L2), MFCC 1..13 of the mean mel power, level dB.
    std::vector<std::vector<double>> x((size_t) B, std::vector<double>((size_t) D, 0.0));
    for (int b = 0; b < B; ++b) {
        const auto& a = acc[(size_t) b];
        const int n = std::max(1, frames[(size_t) b]);
        double norm = 0.0;
        for (int i = 0; i < 12; ++i) norm += a[(size_t) i];
        for (int i = 0; i < 12; ++i)
            x[(size_t) b][(size_t) i] = norm > 1e-12 ? std::sqrt(a[(size_t) i] / norm) : 0.0;
        std::vector<double> logmel((size_t) kMel);
        for (int m = 0; m < kMel; ++m) logmel[(size_t) m] = std::log10(a[(size_t) (12 + m)] / n + 1e-10);
        for (int c = 1; c <= kMfcc; ++c) {
            double s = 0.0;
            for (int m = 0; m < kMel; ++m)
                s += logmel[(size_t) m] * std::cos(3.14159265358979323846 * c * (m + 0.5) / kMel);
            x[(size_t) b][(size_t) (11 + c)] = s;
        }
        x[(size_t) b][(size_t) (D - 1)] = 10.0 * std::log10(a[(size_t) (12 + kMel)] / n + 1e-12);
    }

    // 3-bar median per dimension.
    if (B >= 3) {
        auto y = x;
        for (int b = 1; b + 1 < B; ++b)
            for (int d = 0; d < D; ++d) {
                double v[3] = { x[(size_t) b - 1][(size_t) d], x[(size_t) b][(size_t) d], x[(size_t) b + 1][(size_t) d] };
                std::sort(v, v + 3);
                y[(size_t) b][(size_t) d] = v[1];
            }
        x = std::move(y);
    }

    // z-score per dimension, block weights (chroma 1, MFCC 1, level 0.7), unit length.
    for (int d = 0; d < D; ++d) {
        double m = 0.0, v = 0.0;
        for (int b = 0; b < B; ++b) m += x[(size_t) b][(size_t) d];
        m /= B;
        for (int b = 0; b < B; ++b) v += (x[(size_t) b][(size_t) d] - m) * (x[(size_t) b][(size_t) d] - m);
        const double sd = std::sqrt(v / B);
        const double w = d < 12 ? 1.0 / std::sqrt(12.0) : d < 12 + kMfcc ? 1.0 / std::sqrt((double) kMfcc) : 0.7;
        for (int b = 0; b < B; ++b)
            x[(size_t) b][(size_t) d] = sd > 1e-9 ? w * (x[(size_t) b][(size_t) d] - m) / sd : 0.0;
    }
    std::vector<std::vector<float>> out((size_t) B, std::vector<float>((size_t) D, 0.0f));
    for (int b = 0; b < B; ++b) {
        double n = 0.0;
        for (double v : x[(size_t) b]) n += v * v;
        n = std::sqrt(n);
        if (n > 1e-9)
            for (int d = 0; d < D; ++d) out[(size_t) b][(size_t) d] = (float) (x[(size_t) b][(size_t) d] / n);
    }
    return out;
}

/** Cosine self-similarity of unit vectors. */
inline std::vector<std::vector<float>> self_similarity(const std::vector<std::vector<float>>& f)
{
    const size_t B = f.size();
    std::vector<std::vector<float>> s(B, std::vector<float>(B, 0.0f));
    for (size_t i = 0; i < B; ++i)
        for (size_t j = i; j < B; ++j) {
            float d = 0.0f;
            for (size_t k = 0; k < f[i].size(); ++k) d += f[i][k] * f[j][k];
            s[i][j] = s[j][i] = d;
        }
    return s;
}

/** Checkerboard novelty at each bar b (a boundary between b−1 and b): mean
 *  similarity within the bars before and within the bars after, minus the
 *  mean similarity across, with Gaussian weights by distance from b. */
inline std::vector<float> checkerboard_novelty(const std::vector<std::vector<float>>& S,
                                               int half = structure_detail::kKernelHalf)
{
    const int B = (int) S.size();
    std::vector<float> n((size_t) B, 0.0f);
    auto g = [&](int d) { return std::exp(-0.5 * std::pow((d + 0.5) / half, 2.0)); };
    for (int b = 1; b < B; ++b) {
        const int p0 = std::max(0, b - half), q1 = std::min(B, b + half);
        double wpre = 0.0, spre = 0.0, wpost = 0.0, spost = 0.0, wx = 0.0, sx = 0.0;
        for (int i = p0; i < q1; ++i)
            for (int j = i + 1; j < q1; ++j) {
                const double w = g(i < b ? b - 1 - i : i - b) * g(j < b ? b - 1 - j : j - b);
                const double v = S[(size_t) i][(size_t) j];
                if (j < b)       { wpre += w;  spre += w * v; }
                else if (i >= b) { wpost += w; spost += w * v; }
                else             { wx += w;    sx += w * v; }
            }
        if (wx <= 0.0) continue;
        double within = 0.0;
        int parts = 0;
        if (wpre > 0.0)  { within += spre / wpre;   ++parts; }
        if (wpost > 0.0) { within += spost / wpost; ++parts; }
        if (parts == 0) continue;
        n[(size_t) b] = (float) (within / parts - sx / wx);
    }
    return n;
}

/** Section starts (bar indices, first = 0), a confidence per start (the
 *  first is 1) and a repetition group per section (0 = A, 1 = B, ...). */
struct Segmentation {
    std::vector<int>   starts;
    std::vector<float> confidence;
    std::vector<int>   group;
};

/** Peaks of the novelty: local maxima within ±2 bars whose prominence (height
 *  above the higher valley within 4 bars) is ≥ kPeakProminence × the largest novelty,
 *  strongest first, kMinSection apart and kEdgeBars from either end; then
 *  moved onto the phrase grid when one bar away from a phrase start.
 *  A section still longer than kLongSection bars is split at its strongest
 *  peak of prominence ≥ kSplitProminence × the largest, until none is left
 *  (35-04 listening check: missed changes sat in 37–54-bar sections).
 *  `min_section` (bars) is kMinSection or more (min_section_bars).
 *  Repetition groups: cosine of section mean vectors ≥ kGroupCos, greedy
 *  against each group's first section. */
inline Segmentation segment(const std::vector<std::vector<float>>& features, int first_tracked,
                            int min_section = structure_detail::kMinSection)
{
    using namespace structure_detail;
    Segmentation out;
    const int B = (int) features.size();
    std::vector<std::pair<int, float>> chosen;   // start bar, confidence
    const int edge = std::max(kEdgeBars, min_section);
    if (B >= 2 * edge + 1) {
        const auto S = self_similarity(features);
        const auto nov = checkerboard_novelty(S);
        double mx = 0.0;
        for (int b = 1; b < B; ++b) mx = std::max(mx, (double) nov[(size_t) b]);

        // Prominence: height above the higher of the two valleys within kKernelHalf bars.
        auto prominence = [&](int b) {
            float lo_l = nov[(size_t) b], lo_r = nov[(size_t) b];
            for (int d = 1; d <= kKernelHalf; ++d) {
                if (b - d >= 1) lo_l = std::min(lo_l, nov[(size_t) (b - d)]);
                if (b + d < B)  lo_r = std::min(lo_r, nov[(size_t) (b + d)]);
            }
            return (double) nov[(size_t) b] - std::max(lo_l, lo_r);
        };
        auto peaks = [&](double frac) {
            std::vector<int> cand;
            for (int b = edge; b <= B - edge && b < B; ++b) {
                bool peak = nov[(size_t) b] > 0.05f && prominence(b) >= frac * mx;
                for (int d = -2; d <= 2 && peak; ++d)
                    if (d != 0 && b + d >= 1 && b + d < B && nov[(size_t) (b + d)] > nov[(size_t) b]) peak = false;
                if (peak) cand.push_back(b);
            }
            std::sort(cand.begin(), cand.end(), [&](int a, int b) { return nov[(size_t) a] > nov[(size_t) b]; });
            return cand;
        };
        auto phrase_pos = [&](int b) { return ((b - first_tracked) % kPhrase + kPhrase) % kPhrase; };
        auto try_add = [&](int b) {
            int s = b;
            if (phrase_pos(b) == 1) s = b - 1;
            else if (phrase_pos(b) == kPhrase - 1) s = b + 1;
            if (s < edge || s > B - edge) s = b;
            for (const auto& c : chosen) if (std::abs(c.first - s) < min_section) return false;
            chosen.emplace_back(s, mx > 0.0 ? (float) std::clamp(nov[(size_t) b] / mx, 0.0, 1.0) : 0.0f);
            return true;
        };
        for (int b : peaks(kPeakProminence)) try_add(b);

        const auto weak = peaks(kSplitProminence);
        for (bool changed = true; changed;) {
            changed = false;
            std::sort(chosen.begin(), chosen.end());
            std::vector<int> edges { 0 };
            for (const auto& c : chosen) edges.push_back(c.first);
            edges.push_back(B);
            for (size_t k = 0; k + 1 < edges.size() && !changed; ++k) {
                if (edges[k + 1] - edges[k] <= kLongSection) continue;
                for (int b : weak)
                    if (b > edges[k] && b < edges[k + 1] && try_add(b)) { changed = true; break; }
            }
        }
        std::sort(chosen.begin(), chosen.end());
    }
    out.starts.push_back(0);
    out.confidence.push_back(1.0f);
    for (const auto& c : chosen) { out.starts.push_back(c.first); out.confidence.push_back(c.second); }

    auto make_groups = [&] {
        const int n = (int) out.starts.size();
        std::vector<std::vector<float>> mean((size_t) n);
        for (int i = 0; i < n; ++i) {
            const int s = out.starts[(size_t) i], e = i + 1 < n ? out.starts[(size_t) i + 1] : B;
            std::vector<float> v(features.empty() ? 0 : features[0].size(), 0.0f);
            for (int b = s; b < e && b < B; ++b)
                for (size_t k = 0; k < v.size(); ++k) v[k] += features[(size_t) b][k];
            float norm = 0.0f;
            for (float x : v) norm += x * x;
            norm = std::sqrt(norm);
            if (norm > 1e-9f) for (auto& x : v) x /= norm;
            mean[(size_t) i] = std::move(v);
        }
        std::vector<int> rep;
        out.group.clear();
        for (int i = 0; i < n; ++i) {
            int best = -1;
            float best_cos = kGroupCos;
            for (int g = 0; g < (int) rep.size(); ++g) {
                float c = 0.0f;
                for (size_t k = 0; k < mean[(size_t) i].size(); ++k) c += mean[(size_t) i][k] * mean[(size_t) rep[(size_t) g]][k];
                if (c >= best_cos) { best_cos = c; best = g; }
            }
            if (best < 0) { best = (int) rep.size(); rep.push_back(i); }
            out.group.push_back(best);
        }
    };
    make_groups();
    return out;
}

/** Shortest section in bars: kMinSection, or more when bars are shorter than
 *  kMinSectionSec / kMinSection (35-04 listening check: at a doubled tempo,
 *  4-bar sections were splits inside one part). */
inline int min_section_bars(const std::vector<double>& bars)
{
    using namespace structure_detail;
    std::vector<double> len;
    for (size_t k = 1; k < bars.size(); ++k) len.push_back(bars[k] - bars[k - 1]);
    const double bar = len.empty() ? 0.0 : median_of(len);
    if (bar <= 0.0) return kMinSection;
    return std::max(kMinSection, (int) std::ceil(kMinSectionSec / bar - 1e-9));
}

/** Segmentation of a mono mix on a bar grid. */
inline Segmentation segment_bars(const std::vector<float>& mono, double sr, const BarGrid& grid)
{
    return segment(structure_features(mono, sr, grid.bars), grid.first_tracked, min_section_bars(grid.bars));
}

/** Per-bar inputs for labelling. Stem shares are empty in stage 1. */
struct LabelInputs {
    std::vector<float> energy, percussive, low, onset_density;   // 35-03 curves
    std::vector<float> drums, bass, vocals;                      // stems' share of the stems' power
};

struct Section {
    int         start_bar = 0, end_bar = 0;   // [start, end)
    std::string label;                        // intro | verse | build | drop | breakdown | outro
    int         group = 0;                    // repetition group, 0 = A
    float       boundary_confidence = 0.0f;
    float       label_confidence    = 0.0f;
};

/** Labels, first matching rule (section means; "top" = within 0.15 of the
 *  loudest section's energy score):
 *    drop       top, energy ≥ 0.55, percussion and low end present (each ≥ 0.6 × its
 *               mean over the track)
 *    intro      first section, not a drop, at most kIntroMaxBars long
 *    outro      last section, not a drop
 *    build      just before a drop, at most kBuildMaxBars long, onset density up
 *               ≥ 1/s or energy score up ≥ 0.1 from its first half to its second
 *    breakdown  energy below the sections' median, percussion or low end not present
 *    verse      everything else
 *  Then a verse or breakdown (not the first section) whose group has a later
 *  drop becomes a drop at half its confidence (a quieter first chorus).
 *  Stage 2 (stem shares given): percussion = drums share, low end = bass share.
 *  Label confidence is the margin of the deciding rule, mapped to 0.1..1. */
inline std::vector<Section> label_sections(const Segmentation& seg, int num_bars, const LabelInputs& in,
                                           bool first_chorus_rule = true)
{
    using namespace structure_detail;
    const int n = (int) seg.starts.size();
    std::vector<Section> out((size_t) n);
    if (n == 0) return out;
    const bool stems = !in.drums.empty() && !in.bass.empty();
    const auto& perc = stems ? in.drums : in.percussive;
    const auto& low  = stems ? in.bass  : in.low;

    std::vector<float> E((size_t) n), P((size_t) n), L((size_t) n), rise((size_t) n);
    for (int i = 0; i < n; ++i) {
        auto& s = out[(size_t) i];
        s.start_bar = seg.starts[(size_t) i];
        s.end_bar   = i + 1 < n ? seg.starts[(size_t) i + 1] : num_bars;
        s.group     = i < (int) seg.group.size() ? seg.group[(size_t) i] : i;
        s.boundary_confidence = i < (int) seg.confidence.size() ? seg.confidence[(size_t) i] : 0.0f;
        const int a = s.start_bar, b = s.end_bar, mid = (a + b) / 2;
        E[(size_t) i] = mean_of(in.energy, a, b);
        P[(size_t) i] = mean_of(perc, a, b);
        L[(size_t) i] = mean_of(low, a, b);
        const float de = mean_of(in.energy, mid, b) - mean_of(in.energy, a, mid);
        const float dd = mean_of(in.onset_density, mid, b) - mean_of(in.onset_density, a, mid);
        // Rising: onset density up by ≥ 1 per second (a roll), or the energy score by ≥ 0.1.
        rise[(size_t) i] = std::max(dd / kBuildDensityRise, de / kBuildEnergyRise);
    }
    const float Emax = *std::max_element(E.begin(), E.end());
    const float Pbar = mean_of(perc, 0, num_bars), Lbar = mean_of(low, 0, num_bars);
    auto present = [&](int i) { return P[(size_t) i] >= kPresent * Pbar && L[(size_t) i] >= kPresent * Lbar; };
    std::vector<double> ev(E.begin(), E.end());
    const float Emed = (float) structure_detail::median_of(ev);
    const float top = Emax - 0.15f;
    auto conf = [](double margin) { return (float) std::clamp(0.5 + margin, 0.1, 1.0); };

    std::vector<bool> drop((size_t) n, false);
    for (int i = 0; i < n; ++i)
        drop[(size_t) i] = n > 1 && E[(size_t) i] >= top && E[(size_t) i] >= 0.55f
                        && present(i);
    for (int i = 0; i < n; ++i) {
        auto& s = out[(size_t) i];
        const float e = E[(size_t) i];
        if (drop[(size_t) i]) {
            s.label = "drop";
            s.label_confidence = conf((e - top) / 0.15);
        } else if (i == 0 && n > 1 && s.end_bar - s.start_bar <= kIntroMaxBars) {
            s.label = "intro";
            s.label_confidence = conf((top - e) / 0.3);
        } else if (i == n - 1 && n > 1) {
            s.label = "outro";
            s.label_confidence = conf((top - e) / 0.3);
        } else if (i + 1 < n && drop[(size_t) i + 1] && rise[(size_t) i] >= 1.0f
                   && s.end_bar - s.start_bar <= kBuildMaxBars) {
            s.label = "build";
            s.label_confidence = conf((rise[(size_t) i] - 1.0) / 2.0);
        } else if (e < Emed && !present(i)) {
            s.label = "breakdown";
            s.label_confidence = conf((Emed - e) / 0.3);
        } else {
            s.label = "verse";
            s.label_confidence = 0.5f;
        }
    }
    // A quieter first chorus (36-03): a verse or breakdown whose repetition
    // group has a later drop counts as a drop, at half its confidence. The
    // first section is never relabelled.
    for (int i = 1; first_chorus_rule && i < n; ++i) {
        auto& s = out[(size_t) i];
        if (s.label != "verse" && s.label != "breakdown") continue;
        for (int j = i + 1; j < n; ++j)
            if (drop[(size_t) j] && out[(size_t) j].group == s.group) {
                s.label = "drop";
                s.label_confidence *= 0.5f;
                break;
            }
    }
    return out;
}

// ── Structure anchors (plan 36-03, former 34-04) ────────────────────────────

/** Index of the bar start nearest to `t`; -1 without bars. */
inline int nearest_bar(const std::vector<double>& bar_times, double t)
{
    if (bar_times.empty()) return -1;
    const auto it = std::lower_bound(bar_times.begin(), bar_times.end(), t);
    if (it == bar_times.begin()) return 0;
    if (it == bar_times.end()) return (int) bar_times.size() - 1;
    const int i = (int) std::distance(bar_times.begin(), it);
    return (t - bar_times[(size_t) i - 1] <= bar_times[(size_t) i] - t) ? i - 1 : i;
}

/** A resolved anchor: the start bar and, for a section, its length. */
struct AnchorHit {
    int  bar         = -1;   // -1 = not found
    int  length_bars = 0;    // section length (label anchors), 0 otherwise
    bool known_form  = false; // "<label>", "<label>:N" or "cue:NAME"
};

/** "<label>" / "<label>:N" (N-th, 1-based; intro | verse | build | drop |
 *  breakdown | outro) → that section's start and length; "cue:NAME" → the bar
 *  at the cue (user cues first, then auto cues; case-insensitive). Any other
 *  anchor: known_form false. */
inline AnchorHit resolve_section_anchor(const std::string& anchor, const std::vector<Section>& secs,
                                        const std::vector<double>& bar_times,
                                        const std::vector<CuePoint>& user_cues,
                                        const std::vector<CuePoint>& auto_cues)
{
    auto lower = [](std::string x) {
        for (auto& ch : x) ch = (char) std::tolower((unsigned char) ch);
        return x;
    };
    AnchorHit h;
    if (anchor.rfind("cue:", 0) == 0) {
        h.known_form = true;
        const auto name = lower(anchor.substr(4));
        for (const auto* list : { &user_cues, &auto_cues })
            for (const auto& c : *list)
                if (lower(c.name) == name) {
                    h.bar = nearest_bar(bar_times, c.position_sec);
                    return h;
                }
        return h;
    }
    static const char* kLabels[] = { "intro", "verse", "build", "drop", "breakdown", "outro" };
    const auto colon = anchor.find(':');
    const auto label = lower(anchor.substr(0, colon));
    if (std::find_if(std::begin(kLabels), std::end(kLabels), [&](const char* l) { return label == l; })
        == std::end(kLabels))
        return h;
    h.known_form = true;
    int nth = 1;
    if (colon != std::string::npos) {
        try { nth = std::stoi(anchor.substr(colon + 1)); } catch (...) { return h; }
        if (nth < 1) return h;
    }
    for (const auto& s : secs)
        if (s.label == label && --nth == 0) {
            if (s.start_bar < 0 || s.start_bar >= (int) bar_times.size()) return h;
            h.bar = s.start_bar;
            h.length_bars = std::max(0, s.end_bar - s.start_bar);
            return h;
        }
    return h;
}

/** First bar after `after_bar` that holds a cue (user or auto); -1 = none. */
inline int next_cue_bar(const std::vector<double>& bar_times, const std::vector<CuePoint>& cues, int after_bar)
{
    int best = -1;
    for (const auto& c : cues) {
        const int b = nearest_bar(bar_times, c.position_sec);
        if (b > after_bar && (best < 0 || b < best)) best = b;
    }
    return best;
}

/** Group letter: 0 → "A". */
inline std::string group_name(int g) { return std::string(1, (char) ('A' + (g % 26))); }

/** Auto cues, one per section at its start: the label, numbered when the
 *  label occurs more than once ("drop 1", "drop 2"). */
inline std::vector<CuePoint> section_cues(const std::vector<Section>& secs, const std::vector<double>& bars)
{
    std::vector<CuePoint> cues;
    for (size_t i = 0; i < secs.size(); ++i) {
        const auto& s = secs[i];
        if (s.start_bar < 0 || s.start_bar >= (int) bars.size()) continue;
        int total = 0, nth = 0;
        for (size_t j = 0; j < secs.size(); ++j)
            if (secs[j].label == s.label) { ++total; if (j <= i) ++nth; }
        CuePoint c;
        c.name         = total > 1 ? s.label + " " + std::to_string(nth) : s.label;
        c.position_sec = bars[(size_t) s.start_bar];
        c.source       = "auto";
        c.color_rgb    = 0xFF888888u;
        cues.push_back(std::move(c));
    }
    return cues;
}

} // namespace autoremix::dsp::analysis
