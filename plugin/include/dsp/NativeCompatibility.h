#pragma once
// Compatibility of two analysed tracks (plan 36-01). Pure functions on
// TrackAnalysis, no audio: run them anywhere off the audio thread.
//
//   best_key_shift        SG-01  shift of B within ±3 semitones that best fits A's key
//   tempo_ratio           TS-02  B's tempo × {½, ¾, 1, 4⁄3, 2} with the least stretch
//   compatibility         SG-02  0..1 score, five terms, one plain reason each
//                                (harmony: chroma match at the SG-01 shift, less its cost)
//   suggest_roles         SG-03  which track gives the vocal
//   main_section_gain_db  EN-01  gain for B so the main sections match in loudness
//
// "Main sections": the sections labelled drop; if none, the top-energy third of
// the sections; if there are no sections, the whole track. Weights are set by
// hand (Phase 39 may tune them). Unknown inputs give a neutral term (0.5).

#include "dsp/NativeAnalysis.h"
#include "dsp/NativeTrackAnalysis.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

namespace autoremix::dsp::compat {

using analysis::TrackAnalysis;

struct KeyShift {
    int         semitones = 0;     // shift for B
    double      score     = 0.0;   // relation − cost of the shift
    std::string relation;          // same | fifth | relative | parallel | other | unknown
    bool        known     = false;
    std::string reason;
};

struct TempoRatio {
    double      ratio         = 1.0;   // B's beats counted × ratio
    double      effective_bpm = 0.0;   // bpm_B · ratio
    double      stretch       = 0.0;   // |ln(bpm_A / effective_bpm)|
    bool        known         = false;
    std::string reason;
};

struct Term {
    std::string name;           // harmony | rhythm | spectral_clash | vocal_fit | energy
    double      value  = 0.5;   // 0..1
    double      weight = 0.0;
    std::string reason;
};

struct Roles {
    bool        a_vocal       = true;   // A gives the vocal, B the instrumental
    double      confidence    = 0.0;    // margin between the two directions, 0..1
    double      score_a_vocal = 0.0, score_b_vocal = 0.0;
    bool        known         = false;
    std::string reason;
};

struct Compatibility {
    double            score = 0.0;
    std::vector<Term> terms;
    KeyShift          key;
    TempoRatio        tempo;
    Roles             roles;
    double            gain_db = 0.0;   // for B
    std::string       gain_reason;
};

inline constexpr int    kMaxKeyShift   = 3;
inline constexpr double kShiftCost     = 0.08;   // per semitone
inline constexpr double kRatioMargin   = 0.05;   // a ratio other than 1 must save this much stretch (ln)
inline constexpr double kMaxStretch    = 0.25;   // rhythm term reaches 0 here
inline constexpr double kMaxGainDb     = 12.0;
inline constexpr double kWeightHarmony = 0.30, kWeightRhythm = 0.20, kWeightClash = 0.15,
                        kWeightVocal = 0.20, kWeightEnergy = 0.15;

namespace detail {

inline const double kNaN = std::numeric_limits<double>::quiet_NaN();

inline std::string fmt(const char* f, double v)
{
    char buf[64];
    std::snprintf(buf, sizeof buf, f, v);
    return buf;
}

inline std::string pct(double frac) { return fmt("%.0f %%", 100.0 * frac); }

/** "C major", "A minor"; "" when unknown. */
inline std::string key_name(const std::string& key)
{
    int root = 0;
    bool minor = false;
    if (!analysis::parse_key(key, root, minor)) return {};
    return std::string(analysis::kNoteNames[(size_t) root]) + (minor ? " minor" : " major");
}

inline std::string shifted_key(const std::string& key, int s)
{
    int root = 0;
    bool minor = false;
    if (!analysis::parse_key(key, root, minor)) return {};
    return std::string(analysis::kNoteNames[(size_t) (((root + s) % 12 + 12) % 12)]) + (minor ? "m" : "");
}

/** Relation of key b to key a and its value. */
inline std::pair<const char*, double> relation(const std::string& a, const std::string& b)
{
    int ra = 0, rb = 0;
    bool ma = false, mb = false;
    if (!analysis::parse_key(a, ra, ma) || !analysis::parse_key(b, rb, mb)) return { "unknown", 0.0 };
    const auto wa = analysis::wheel_of(a), wb = analysis::wheel_of(b);
    const int d = std::abs(wa.number - wb.number), steps = std::min(d, 12 - d);
    if (ma == mb && ra == rb)    return { "same", 1.0 };
    if (ma == mb && steps == 1)  return { "fifth", 0.5 };
    if (ma != mb && steps == 0)  return { "relative", 0.3 };
    if (ma != mb && ra == rb)    return { "parallel", 0.2 };
    return { "other", 0.0 };
}

inline std::string semis(int s)
{
    const int n = std::abs(s);
    return std::string(s > 0 ? "up " : "down ") + std::to_string(n) + (n == 1 ? " semitone" : " semitones");
}

/** Bars of the analysis (bar_times, else the curves). */
inline int bar_count(const TrackAnalysis& a)
{
    if (!a.structure.bar_times.empty()) return (int) a.structure.bar_times.size();
    return (int) std::max(a.curves.energy_db.size(), a.curves.energy.size());
}

inline double mean_at(const std::vector<float>& v, const std::vector<int>& bars)
{
    double s = 0.0;
    int n = 0;
    for (int b : bars)
        if (b >= 0 && b < (int) v.size() && std::isfinite(v[(size_t) b])) { s += v[(size_t) b]; ++n; }
    return n > 0 ? s / n : kNaN;
}

inline double median_at(const std::vector<float>& v, const std::vector<int>& bars)
{
    std::vector<double> x;
    for (int b : bars)
        if (b >= 0 && b < (int) v.size() && std::isfinite(v[(size_t) b])) x.push_back(v[(size_t) b]);
    if (x.empty()) return kNaN;
    std::sort(x.begin(), x.end());
    const size_t m = x.size() / 2;
    return x.size() % 2 ? x[m] : 0.5 * (x[m - 1] + x[m]);
}

/** The chroma the key was read from: stems when refined, else the mix. */
inline const std::vector<float>& chroma_of(const TrackAnalysis& a)
{
    return a.stem_chroma.size() == 12 ? a.stem_chroma : a.chroma;
}

/** Pearson correlation of A's chroma with B's moved up by s semitones. */
inline double chroma_corr(const std::vector<float>& a, const std::vector<float>& b, int s)
{
    double ma = 0.0, mb = 0.0;
    for (size_t i = 0; i < 12; ++i) { ma += a[i]; mb += b[i]; }
    ma /= 12.0; mb /= 12.0;
    double num = 0.0, da = 0.0, db = 0.0;
    for (size_t i = 0; i < 12; ++i) {
        const double x = a[i] - ma;
        const double y = b[(size_t) (((int) i - s) % 12 + 12) % 12] - mb;   // B moved up by s
        num += x * y; da += x * x; db += y * y;
    }
    const double den = std::sqrt(da * db);
    return den > 1e-12 ? num / den : kNaN;
}

inline Term neutral(const char* name, double weight, const std::string& what)
{
    return { name, 0.5, weight, what + " not measured." };
}

} // namespace detail

/** Bars of the main sections (see the file comment); empty when the analysis has no bars. */
inline std::vector<int> main_bars(const TrackAnalysis& a)
{
    const int n = detail::bar_count(a);
    std::vector<int> out;
    if (n <= 0) return out;
    auto add = [&](const analysis::Section& s) {
        for (int b = std::max(0, s.start_bar); b < std::min(n, s.end_bar); ++b) out.push_back(b);
    };
    for (const auto& s : a.sections)
        if (s.label == "drop") add(s);
    if (!out.empty()) return out;
    if (!a.sections.empty()) {
        const auto& e = !a.curves.energy.empty() ? a.curves.energy : a.curves.energy_db;
        std::vector<std::pair<double, size_t>> by_energy;
        for (size_t i = 0; i < a.sections.size(); ++i) {
            std::vector<int> bars;
            for (int b = a.sections[i].start_bar; b < a.sections[i].end_bar; ++b) bars.push_back(b);
            const double m = detail::mean_at(e, bars);
            by_energy.push_back({ std::isfinite(m) ? m : -1e9, i });
        }
        std::stable_sort(by_energy.begin(), by_energy.end(),
                         [](const auto& x, const auto& y) { return x.first > y.first; });
        const size_t keep = (a.sections.size() + 2) / 3;
        for (size_t k = 0; k < keep; ++k) add(a.sections[by_energy[k].second]);
        std::sort(out.begin(), out.end());
        if (!out.empty()) return out;
    }
    for (int b = 0; b < n; ++b) out.push_back(b);
    return out;
}

/** SG-01 score of moving B by s semitones: relation of the moved key to A's key
 *  (same 1, a fifth 0.5, relative 0.3, parallel 0.2, other 0) − 0.08 per semitone. */
inline double key_shift_score(const std::string& key_a, const std::string& key_b, int s)
{
    return detail::relation(key_a, detail::shifted_key(key_b, s)).second - kShiftCost * std::abs(s);
}

inline KeyShift best_key_shift(const std::string& key_a, const std::string& key_b)
{
    using namespace detail;
    KeyShift k;
    const auto na = key_name(key_a), nb = key_name(key_b);
    if (na.empty() || nb.empty()) {
        k.relation = "unknown";
        k.reason = "No shift: key unknown for " + std::string(na.empty() && nb.empty() ? "both tracks"
                                                             : na.empty() ? "A" : "B") + ".";
        return k;
    }
    k.known = true;
    k.score = key_shift_score(key_a, key_b, 0);
    for (int s : { -1, 1, -2, 2, -3, 3 })
        if (const double v = key_shift_score(key_a, key_b, s); v > k.score) { k.score = v; k.semitones = s; }
    k.relation = relation(key_a, shifted_key(key_b, k.semitones)).first;
    const auto nt = key_name(shifted_key(key_b, k.semitones));
    const std::string& rel = k.relation;
    if (k.semitones == 0) {
        if (rel == "same")          k.reason = "Both tracks are in " + na + ": no shift needed.";
        else if (rel == "fifth")    k.reason = "Keys " + na + " and " + nb + " are a fifth apart: they fit without a shift.";
        else if (rel == "relative") k.reason = "Keys " + na + " and " + nb + " are relative: no shift needed.";
        else if (rel == "parallel") k.reason = "Keys " + na + " and " + nb + " share a root: no shift needed, the mode differs.";
        else k.reason = "Keys " + na + " and " + nb + " clash and no shift within 3 semitones helps.";
    } else {
        const std::string what = rel == "same" ? "the same key as A"
                               : rel == "fifth" ? "a fifth from " + na
                               : rel == "relative" ? "the relative of " + na
                               : "the parallel of " + na;
        k.reason = "Keys " + na + " and " + nb + ": shifting B " + semis(k.semitones) + " gives " + nt + ", " + what + ".";
    }
    return k;
}

inline TempoRatio tempo_ratio(double bpm_a, double bpm_b)
{
    using namespace detail;
    TempoRatio t;
    if (!(bpm_a > 0.0) || !(bpm_b > 0.0)) {
        t.effective_bpm = bpm_b > 0.0 ? bpm_b : 0.0;
        t.reason = "Tempo unknown: B is not stretched.";
        return t;
    }
    t.known = true;
    auto stretch = [&](double r) { return std::abs(std::log(bpm_a / (bpm_b * r))); };
    const double s1 = stretch(1.0);
    double best_r = 1.0, best_s = std::numeric_limits<double>::infinity();
    for (double r : { 0.5, 0.75, 4.0 / 3.0, 2.0 })
        if (const double s = stretch(r); s < best_s) { best_s = s; best_r = r; }
    if (best_s <= s1 - kRatioMargin) { t.ratio = best_r; t.stretch = best_s; }
    else                             { t.ratio = 1.0; t.stretch = s1; }
    t.effective_bpm = bpm_b * t.ratio;
    const std::string st = fmt("%.1f %%", 100.0 * (std::exp(t.stretch) - 1.0));
    const std::string a = fmt("%.0f BPM", bpm_a), b = fmt("%.0f BPM", bpm_b), e = fmt("%.0f", t.effective_bpm);
    if (t.ratio == 1.0)      t.reason = "Tempos " + a + " and " + b + ": B is stretched by " + st + ".";
    else if (t.ratio == 2.0) t.reason = "B at " + b + " counts as " + e + " in double time: stretch " + st + ".";
    else if (t.ratio == 0.5) t.reason = "B at " + b + " counts as " + e + " in half time: stretch " + st + ".";
    else t.reason = "B at " + b + ", " + (t.ratio > 1.0 ? "4 beats against 3" : "3 beats against 4")
                  + ", counts as " + e + ": stretch " + st + ".";
    return t;
}

inline Roles suggest_roles(const TrackAnalysis& a, const TrackAnalysis& b)
{
    using namespace detail;
    Roles r;
    const double va = mean_at(a.structure.vocal_presence_per_bar, main_bars(a));
    const double vb = mean_at(b.structure.vocal_presence_per_bar, main_bars(b));
    if (!std::isfinite(va) || !std::isfinite(vb)) {
        r.reason = "Vocal presence not measured: A's vocal over B by default.";
        return r;
    }
    r.known = true;
    r.score_a_vocal = std::clamp(va * (1.0 - vb), 0.0, 1.0);
    r.score_b_vocal = std::clamp(vb * (1.0 - va), 0.0, 1.0);
    r.a_vocal = r.score_a_vocal >= r.score_b_vocal;
    r.confidence = std::abs(r.score_a_vocal - r.score_b_vocal);
    r.reason = "A sings in " + pct(va) + " of its main bars, B in " + pct(vb) + ": "
             + (r.a_vocal ? "A's vocal over B's instrumental" : "B's vocal over A's instrumental")
             + fmt(" (confidence %.2f).", r.confidence);
    return r;
}

inline double main_section_gain_db(const TrackAnalysis& a, const TrackAnalysis& b)
{
    const double la = detail::median_at(a.curves.energy_db, main_bars(a));
    const double lb = detail::median_at(b.curves.energy_db, main_bars(b));
    if (!std::isfinite(la) || !std::isfinite(lb)) return 0.0;
    return std::clamp(la - lb, -kMaxGainDb, kMaxGainDb);
}

inline Compatibility compatibility(const TrackAnalysis& a, const TrackAnalysis& b)
{
    using namespace detail;
    Compatibility c;
    c.key   = best_key_shift(a.key, b.key);
    c.tempo = tempo_ratio(a.tempo_bpm, b.tempo_bpm);
    c.roles = suggest_roles(a, b);
    const auto ma = main_bars(a), mb = main_bars(b);

    // Harmony: chroma match at the SG-01 shift (the shift the auto key shift
    // applies); with a key unknown, the best match over the same shifts.
    {
        const auto& ca = chroma_of(a);
        const auto& cb = chroma_of(b);
        double best = kNaN;
        int best_s = 0;
        if (ca.size() == 12 && cb.size() == 12)
            for (int s : { 0, -1, 1, -2, 2, -3, 3 })
                if (const double v = chroma_corr(ca, cb, s); std::isfinite(v) && !(v <= best)) { best = v; best_s = s; }
        if (!std::isfinite(best)) {
            auto t = neutral("harmony", kWeightHarmony, "Harmony");
            if (c.key.known) t.reason = "Harmony not measured (no chroma). " + c.key.reason;
            c.terms.push_back(t);
        } else if (!c.key.known) {
            const double v = std::clamp(best, 0.0, 1.0);
            c.terms.push_back({ "harmony", v, kWeightHarmony,
                                "Pitch content matches " + pct(v)
                                + (best_s == 0 ? std::string(" as is.") : " with B " + semis(best_s) + ".")
                                + " " + c.key.reason });
        } else {
            const double at = chroma_corr(ca, cb, c.key.semitones);
            const double m = std::clamp(std::isfinite(at) ? at : 0.0, 0.0, 1.0);
            const double v = std::max(0.0, m - kShiftCost * std::abs(c.key.semitones));   // shifting costs quality
            std::string r = c.key.reason + " Pitch content matches " + pct(m)
                          + (c.key.semitones == 0 ? std::string(" as is.")
                                                  : " after the shift, less a little for the pitch shift itself.");
            if (best_s != c.key.semitones && best - m >= 0.1)
                r += " The pitch content alone would match " + pct(std::clamp(best, 0.0, 1.0)) + " with B "
                   + (best_s == 0 ? std::string("not shifted") : semis(best_s)) + ": the key estimates may be off.";
            c.terms.push_back({ "harmony", v, kWeightHarmony, r });
        }
    }

    // Rhythm: stretch cost × onsets per beat alike (each track at its own tempo).
    if (!c.tempo.known) {
        c.terms.push_back(neutral("rhythm", kWeightRhythm, "Rhythm (tempo unknown)"));
    } else {
        const double frac = std::exp(c.tempo.stretch) - 1.0;
        const double cost = std::clamp(1.0 - frac / kMaxStretch, 0.0, 1.0);
        const double da = mean_at(a.curves.onset_density, ma);
        const double db = mean_at(b.curves.onset_density, mb) * (a.tempo_bpm / b.tempo_bpm);
        double alike = 1.0;
        std::string dens = " Onset density not measured.";
        if (std::isfinite(da) && std::isfinite(db)) {
            const double hi = std::max(da, db);
            alike = hi > 0.01 ? std::min(da, db) / hi : 1.0;
            dens = " Onsets per beat " + pct(alike) + " alike.";
        }
        c.terms.push_back({ "rhythm", cost * alike, kWeightRhythm, c.tempo.reason + dens });
    }

    // Spectral clash: two bass-heavy main sections compete.
    {
        const double la = mean_at(a.curves.low, ma), lb = mean_at(b.curves.low, mb);
        if (!std::isfinite(la) || !std::isfinite(lb)) {
            c.terms.push_back(neutral("spectral_clash", kWeightClash, "Low-end balance"));
        } else {
            const double v = std::clamp(1.0 - std::min(la, lb), 0.0, 1.0);
            c.terms.push_back({ "spectral_clash", v, kWeightClash,
                                "Low band " + pct(la) + " and " + pct(lb) + " of the main sections"
                                + (v < 0.6 ? ": both are bass-heavy, keep one bass line." : ": the low ends do not compete.") });
        }
    }

    // Vocal fit: the better direction of SG-03.
    if (!c.roles.known) {
        c.terms.push_back(neutral("vocal_fit", kWeightVocal, "Vocal presence"));
    } else {
        c.terms.push_back({ "vocal_fit", std::max(c.roles.score_a_vocal, c.roles.score_b_vocal), kWeightVocal,
                            c.roles.reason });
    }

    // Energy: main sections alike in drive (0..1 energy score).
    {
        const double ea = mean_at(a.curves.energy, ma), eb = mean_at(b.curves.energy, mb);
        if (!std::isfinite(ea) || !std::isfinite(eb)) {
            c.terms.push_back(neutral("energy", kWeightEnergy, "Energy"));
        } else {
            const double v = std::clamp(1.0 - std::abs(ea - eb), 0.0, 1.0);
            c.terms.push_back({ "energy", v, kWeightEnergy,
                                fmt("Main sections' energy %.2f", ea) + fmt(" and %.2f", eb)
                                + (v >= 0.8 ? ": similar drive." : ": one track pushes harder.") });
        }
    }

    for (const auto& t : c.terms) c.score += t.weight * t.value;

    c.gain_db = main_section_gain_db(a, b);
    const double la = median_at(a.curves.energy_db, ma), lb = median_at(b.curves.energy_db, mb);
    c.gain_reason = std::isfinite(la) && std::isfinite(lb)
        ? fmt("Main sections at %.1f", la) + fmt(" and %.1f dB: ", lb) + fmt("B gets %+.1f dB.", c.gain_db)
        : "Loudness not measured: no gain for B.";
    return c;
}

} // namespace autoremix::dsp::compat
