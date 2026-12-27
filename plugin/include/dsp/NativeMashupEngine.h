#pragma once
// Phase 25-01 — Native port of sidecar/server/remix/mashup.py.
//
// Pairwise mashup: take two NativeStems (already separated, same sample
// rate), tempo-match and key-match both tracks to the targets (default: A's
// tempo and key, so A is left as is; plan 36-01 adds an opt-in auto tempo
// ratio, key shift and gain match for B),
// apply per-stem gains, sum, optional master pitch + reverb, normalize LUFS.
// Returns a single mixed buffer + diagnostic metadata.

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include "TimePitchStretcher.h"
#include "NativeAnalysis.h"
#include "NativeTrackAnalysis.h"
#include "NativeCompatibility.h"
#include "NativeAlgorithmicSeparator.h"
#include "NativeRemixEngines.h"   // engines::detail::apply_iir_filter, apply_reverb
#include "NativeWavWriter.h"     // wav::Marker

namespace autoremix::dsp::engines {

inline constexpr double kMashupStretchMin = 0.5;
inline constexpr double kMashupStretchMax = 2.0;

inline const std::array<const char*, 4> kMashupStemNames = {
    "vocals", "drums", "bass", "other"
};

struct MashupParams {
    std::unordered_map<std::string, float> stem_gains_a;
    std::unordered_map<std::string, float> stem_gains_b;
    bool        has_target_bpm           = false;
    float       target_bpm               = 0.0f;
    std::string target_key;                                  // empty = anchor to A
    float       bpm_modifier             = 1.0f;
    float       master_pitch_offset_semi = 0.0f;
    float       master_reverb_mix        = 0.0f;
    float       master_reverb_room       = 0.5f;
    float       highpass_b_hz            = 0.0f;
    // Plan 36-01, opt-in until the Phase 38 UI. A user target (BPM or key) wins.
    bool        auto_tempo_ratio         = false;   // B at the tempo ratio with the least stretch
    bool        auto_key_shift           = false;   // B by the best shift within ±3 semitones
    bool        auto_gain_match          = false;   // B's main sections to A's loudness
    // Cached analyses of the tracks (optional): tempo and key are taken from
    // them instead of being estimated again from the stems.
    const analysis::TrackAnalysis* analysis_a = nullptr;
    const analysis::TrackAnalysis* analysis_b = nullptr;
    // Plan 36-02: "overlay" (A and B together, as before) or "transition"
    // (B takes over from A on phrase-aligned bars; needs both analyses).
    std::string mode            = "overlay";
    std::string transition_type = "crossfade";   // crossfade | bass_swap | echo_out | vocal_echo_out | filter_sweep
    int         transition_bars = 0;             // 0 = from the sections
    std::string crossfade_curve = "equal_power"; // linear | equal_power | s_curve | cut
    bool        add_riser       = false;
    // Plan 36-03: arrangement templates on top of the mode (both analyses
    // needed): none | drum_swap | vocal_over_instrumental | half_time (overlay)
    // | breakdown_to_drop (transition). phrase_lock puts B's downbeats on A's
    // in the overlay (always on for the overlay arrangements).
    std::string arrangement = "none";
    bool        phrase_lock = false;
    std::vector<analysis::CuePoint> cues_a, cues_b;   // user cues (phrase lock anchors)
    // Plan 36-04 (EX-06): render only the window ±preview_bars of A's bars.
    bool        preview      = false;
    int         preview_bars = 8;
};

struct MashupResult {
    juce::AudioBuffer<float> buffer;
    double      target_bpm        = 0.0;
    std::string target_key;
    double      length_sec        = 0.0;
    double      source_bpm_a      = 0.0;
    double      source_bpm_b      = 0.0;
    std::string source_key_a;
    std::string source_key_b;
    double      stretch_factor_a  = 1.0;   // RubberBand time ratio (output/input)
    double      stretch_factor_b  = 1.0;
    int         semitone_shift_a  = 0;
    int         semitone_shift_b  = 0;
    double      tempo_ratio_b     = 1.0;   // B's beats counted × ratio (auto tempo ratio)
    double      gain_db_b         = 0.0;   // auto gain match
    // Transition mode: window start in the output, its length in A's bars,
    // and where B's start sits in the output.
    double      transition_start_sec = 0.0;
    int         transition_bars      = 0;
    double      b_offset_sec         = 0.0;
    std::string note;                      // arrangement fallbacks / why nothing was rendered
    double      preview_start_sec = 0.0;   // preview: its start in the full render's timeline
    // Plan 37-01 (EX-03): markers on the returned buffer's timeline (sections,
    // user cues, transition points), sorted.
    std::vector<wav::Marker> markers;
};

namespace mashup_detail {

inline juce::AudioBuffer<float>
sum_stems(const separators::NativeStems& s)
{
    const std::array<const juce::AudioBuffer<float>*, 4> arr = {
        &s.vocals, &s.drums, &s.bass, &s.other
    };
    const std::array<float, 4> w = { 1.0f, 1.0f, 1.0f, 1.0f };
    return mix_weighted(arr, w);
}

inline const juce::AudioBuffer<float>&
get_stem(const separators::NativeStems& s, const std::string& name)
{
    if (name == "vocals") return s.vocals;
    if (name == "drums")  return s.drums;
    if (name == "bass")   return s.bass;
    return s.other;
}

inline float
lookup_gain(const std::unordered_map<std::string, float>& m,
            const std::string& name, float fallback = 1.0f)
{
    auto it = m.find(name);
    return (it != m.end()) ? it->second : fallback;
}

/** The master pitch offset, applied in each stem's stretch pass (37-02): the
 *  stems of a stem render then add up to the mix. */
inline double master_semis(const MashupParams& p)
{
    return std::abs(p.master_pitch_offset_semi) > 1e-3f ? (double) p.master_pitch_offset_semi : 0.0;
}

/** One RubberBand pass for tempo + pitch together; a copy when neither changes.
 *  The output is exactly round(n · ratio) samples, and a silent stem is not
 *  stretched (zeros of that length): a stem render (37-02) then lines up with
 *  the mix sample for sample. */
inline juce::AudioBuffer<float>
align(const juce::AudioBuffer<float>& src, double sr, double ratio, double semis)
{
    juce::AudioBuffer<float> out;
    if (src.getNumSamples() == 0 || (std::abs(ratio - 1.0) <= 1e-3 && std::abs(semis) <= 1e-3)) {
        out.makeCopyOf(src);
        return out;
    }
    const int len = std::max(1, (int) std::llround(src.getNumSamples() * ratio));
    if (src.getMagnitude(0, src.getNumSamples()) == 0.0f) {
        out.setSize(src.getNumChannels(), len);
        out.clear();
        return out;
    }
    TimePitchStretcher s((int) sr, src.getNumChannels());
    s.setTimeRatio(ratio);
    if (std::abs(semis) > 1e-3) s.setPitchSemitones(semis);
    auto st = s.process(src);
    if (st.getNumSamples() == len) return st;
    out.setSize(src.getNumChannels(), len);
    out.clear();
    for (int c = 0; c < out.getNumChannels(); ++c)
        out.copyFrom(c, 0, st, std::min(c, st.getNumChannels() - 1), 0, std::min(len, st.getNumSamples()));
    return out;
}

/** Preview span on the output timeline (EX-06, plan 36-04), in samples. */
struct Crop {
    bool      on = false;
    long long from = 0, to = 0;
    long long margin = 0;   // extra source rendered each side, so the stretcher settles
};

/** align() of `src` placed at output sample `at`, rendering only the part that
 *  lands in the crop (± margin); the rest stays silent. Same length as align(). */
inline juce::AudioBuffer<float>
align_in(const juce::AudioBuffer<float>& src, double sr, double ratio, double semis, const Crop& crop, long long at)
{
    if (!crop.on || src.getNumSamples() == 0) return align(src, sr, ratio, semis);
    const bool copy = std::abs(ratio - 1.0) <= 1e-3 && std::abs(semis) <= 1e-3;
    const double r = copy ? 1.0 : ratio;
    const int n = src.getNumSamples();
    const int len = copy ? n : (int) std::llround(n * r);
    const long long s0 = std::clamp<long long>((long long) std::floor((double) (crop.from - crop.margin - at) / r), 0, n);
    const long long s1 = std::clamp<long long>((long long) std::ceil((double) (crop.to + crop.margin - at) / r), 0, n);
    juce::AudioBuffer<float> out(src.getNumChannels(), std::max(1, len));
    out.clear();
    if (s1 <= s0) return out;
    juce::AudioBuffer<float> seg(src.getNumChannels(), (int) (s1 - s0));
    for (int c = 0; c < src.getNumChannels(); ++c) seg.copyFrom(c, 0, src, c, (int) s0, (int) (s1 - s0));
    const auto al = align(seg, sr, ratio, semis);
    const int dst = (int) std::llround((double) s0 * r);
    for (int c = 0; c < out.getNumChannels(); ++c) {
        const int m = std::min(al.getNumSamples(), out.getNumSamples() - dst);
        if (m > 0) out.copyFrom(c, dst, al, std::min(c, al.getNumChannels() - 1), 0, m);
    }
    return out;
}

/** Keeps [crop.from, crop.to) of `mixed` (clamped); no-op when the crop is off. */
inline void crop_output(juce::AudioBuffer<float>& mixed, const Crop& crop)
{
    if (!crop.on) return;
    const int from = (int) std::clamp<long long>(crop.from, 0, mixed.getNumSamples());
    const int to   = (int) std::clamp<long long>(crop.to, from, mixed.getNumSamples());
    juce::AudioBuffer<float> out(mixed.getNumChannels(), std::max(1, to - from));
    out.clear();
    for (int c = 0; c < mixed.getNumChannels(); ++c)
        if (to > from) out.copyFrom(c, 0, mixed, c, from, to - from);
    mixed = std::move(out);
}

/** Section starts and user cues of one track as markers (EX-03): track time t
 *  lands at output sample offset + t · stretch · sr. Only track times in
 *  [from_sec, to_sec) are kept; `prefix` goes before each name ("B ").  */
inline void track_markers(std::vector<wav::Marker>& out, const analysis::TrackAnalysis* ta,
                          const std::vector<analysis::CuePoint>& cues, double stretch, double sr,
                          long long offset, double from_sec = 0.0, double to_sec = 1e12,
                          const std::string& prefix = {})
{
    auto add = [&](const std::string& name, double t) {
        if (name.empty() || t < from_sec || t >= to_sec) return;
        out.push_back({ prefix + name, offset + std::llround(t * stretch * sr) });
    };
    if (ta) {
        const auto& bt = ta->structure.bar_times;
        for (const auto& s : ta->sections)
            if (s.start_bar >= 0 && s.start_bar < (int) bt.size()) add(s.label, bt[(size_t) s.start_bar]);
    }
    for (const auto& c : cues) add(c.name, c.position_sec);
}

/** Markers on the final buffer: shifted by a preview crop, the ones outside
 *  [0, length) dropped, sorted by position. */
inline void finish_markers(std::vector<wav::Marker>& m, const Crop& crop, int length)
{
    const long long shift = crop.on ? crop.from : 0;
    std::vector<wav::Marker> kept;
    for (auto mk : m) {
        mk.sample -= shift;
        if (mk.sample >= 0 && mk.sample < length) kept.push_back(std::move(mk));
    }
    std::stable_sort(kept.begin(), kept.end(),
                     [](const wav::Marker& a, const wav::Marker& b) { return a.sample < b.sample; });
    m = std::move(kept);
}

/** Overlay-style preview: 2 × preview_bars of A's output bars from preview_bars
 *  before A's first main bar. */
inline Crop overlay_crop(const MashupParams& p, const analysis::TrackAnalysis& ta, double stretch_a, double sr)
{
    Crop c;
    if (!p.preview) return c;
    const auto& A = ta.structure.bar_times;
    const double bar = A.size() > 1 ? (A.back() - A.front()) / (double) (A.size() - 1)
                                    : (ta.tempo_bpm > 0.0 ? 240.0 / ta.tempo_bpm : 2.0);
    const auto mb = compat::main_bars(ta);
    const int first = mb.empty() ? 0 : mb.front();
    const int start_bar = std::max(0, first - p.preview_bars);
    const double t0 = start_bar < (int) A.size() ? A[(size_t) start_bar] : 0.0;
    c.on = true;
    c.from = std::llround(t0 * stretch_a * sr);
    c.to = c.from + std::llround(2.0 * p.preview_bars * bar * stretch_a * sr);
    c.margin = std::llround(bar * stretch_a * sr);
    return c;
}

/** Transition-style preview: the window [ws, we) ± preview_bars output bars. */
inline Crop window_crop(const MashupParams& p, int ws, int we, double bar_out)
{
    Crop c;
    if (!p.preview) return c;
    c.on = true;
    c.from = std::max<long long>(0, ws - std::llround(p.preview_bars * bar_out));
    c.to = we + std::llround(p.preview_bars * bar_out);
    c.margin = std::llround(bar_out);
    return c;
}

/** Tempo, key and gain targets from two analyses, by the overlay's rules (36-01);
 *  a forced ratio for B (half-time, 36-03) replaces the auto ratio. */
struct Targets {
    double      bpm_a = 0.0, bpm_b = 0.0, target_bpm = 0.0;
    std::string key_a, key_b, target_key;
    double      ratio_b = 1.0, stretch_a = 1.0, stretch_b = 1.0;
    int         delta_a = 0, delta_b = 0;
    double      gain_db_b = 0.0;
    float       gain_lin_b = 1.0f;
};

inline Targets targets(const MashupParams& p, const analysis::TrackAnalysis& ta,
                       const analysis::TrackAnalysis& tb, double forced_ratio_b = 0.0)
{
    Targets t;
    t.bpm_a = ta.tempo_bpm;
    t.bpm_b = tb.tempo_bpm;
    t.key_a = ta.key;
    t.key_b = tb.key;
    t.target_bpm = (p.has_target_bpm ? (double) p.target_bpm : t.bpm_a) * (double) p.bpm_modifier;
    t.target_key = p.target_key.empty() ? t.key_a : p.target_key;
    auto ratio_for = [&](double bpm) {
        if (bpm <= 0.0 || t.target_bpm <= 0.0) return 1.0;
        return std::clamp(bpm / t.target_bpm, kMashupStretchMin, kMashupStretchMax);
    };
    t.ratio_b = forced_ratio_b > 0.0 ? forced_ratio_b
              : p.auto_tempo_ratio && !p.has_target_bpm ? compat::tempo_ratio(t.bpm_a, t.bpm_b).ratio : 1.0;
    t.stretch_a = ratio_for(t.bpm_a);
    t.stretch_b = ratio_for(t.bpm_b * t.ratio_b);
    t.delta_a = analysis::semitone_delta(t.key_a, t.target_key);
    t.delta_b = p.auto_key_shift && p.target_key.empty()
              ? compat::best_key_shift(t.key_a, t.key_b).semitones
              : analysis::semitone_delta(t.key_b, t.target_key);
    t.gain_db_b = p.auto_gain_match ? compat::main_section_gain_db(ta, tb) : 0.0;
    t.gain_lin_b = (float) std::pow(10.0, t.gain_db_b / 20.0);
    return t;
}

/** Reverb and −14 LUFS, as every mashup render ends. The master pitch is in
 *  each stem's stretch pass (master_semis), not on the mix (37-02). */
inline void finish(juce::AudioBuffer<float>& mixed, double sr, const MashupParams& p)
{
    if (p.master_reverb_mix > 0.0f)
        mixed = engines::detail::apply_reverb(mixed, sr, p.master_reverb_mix, p.master_reverb_room, 0.5f, 1.0f);
    analysis::normalize_lufs(mixed, sr, -14.0);
}

/** One stem of B as the renders prepare it: optional HPF, stretch + shift, gains. */
inline juce::AudioBuffer<float> prepare_b(const juce::AudioBuffer<float>& src, double sr, const MashupParams& p,
                                          const Targets& t, float gain, const Crop& crop = {}, long long at = 0)
{
    juce::AudioBuffer<float> bb;
    bb.makeCopyOf(src);
    if (p.highpass_b_hz > 0.0f)
        bb = engines::detail::apply_iir_filter(
            bb, juce::dsp::IIR::Coefficients<float>::makeHighPass(sr, (float) p.highpass_b_hz));
    bb = align_in(bb, sr, t.stretch_b, t.delta_b + master_semis(p), crop, at);
    bb.applyGain(gain * t.gain_lin_b);
    return bb;
}

/** `src` copied onto a `total`-sample timeline at `at` (negative: its head is dropped). */
inline juce::AudioBuffer<float> place(const juce::AudioBuffer<float>& src, int channels, int total, long long at,
                                      long long limit = LLONG_MAX)
{
    juce::AudioBuffer<float> out(channels, std::max(0, total));
    out.clear();
    const int sc = src.getNumChannels();
    if (sc == 0) return out;
    const long long end = std::min<long long>(total, limit);
    for (int c = 0; c < channels; ++c) {
        const float* x = src.getReadPointer(sc == 1 ? 0 : std::min(c, sc - 1));
        float* y = out.getWritePointer(c);
        const long long i0 = std::max<long long>(0, at);
        for (long long i = i0; i < end && i - at < src.getNumSamples(); ++i) y[i] = x[i - at];
    }
    return out;
}

} // namespace mashup_detail

} // namespace autoremix::dsp::engines

#include "NativeArrangements.h"
#include "NativeTransitionRender.h"
#include "NativeArrangementRender.h"

namespace autoremix::dsp::engines {

inline MashupResult
mashup(const separators::NativeStems& a,
       const separators::NativeStems& b,
       double sr,
       const MashupParams& p)
{
    const bool arranged = !p.arrangement.empty() && p.arrangement != "none";
    if (arranged && (!p.analysis_a || !p.analysis_b)) {
        MashupResult none;
        none.note = "Analyse both tracks first";
        return none;
    }
    if (p.arrangement == "breakdown_to_drop") return mashup_breakdown_to_drop(a, b, sr, p);
    if (p.mode == "transition") return mashup_transition(a, b, sr, p);
    if (arranged || (p.phrase_lock && p.analysis_a && p.analysis_b)) return mashup_arranged(a, b, sr, p);

    MashupResult result;

    // 1. Analyze each track via summed mix
    auto mix_a = mashup_detail::sum_stems(a);
    auto mix_b = mashup_detail::sum_stems(b);
    if (mix_a.getNumSamples() == 0 || mix_b.getNumSamples() == 0)
        return result;

    // Unknown tempo = 0, unknown key = "" (34.5-04 estimators). A track
    // whose tempo or key is unknown is not stretched or shifted.
    // A cached analysis gives the tempo and key the UI shows (36-01).
    const double bpm_a = p.analysis_a ? p.analysis_a->tempo_bpm : analysis::estimate_tempo(mix_a, sr).bpm;
    const double bpm_b = p.analysis_b ? p.analysis_b->tempo_bpm : analysis::estimate_tempo(mix_b, sr).bpm;
    const std::string key_a = p.analysis_a ? p.analysis_a->key : analysis::estimate_key(mix_a, sr).key;
    const std::string key_b = p.analysis_b ? p.analysis_b->key : analysis::estimate_key(mix_b, sr).key;

    // 2. Targets
    double target_bpm = p.has_target_bpm ? (double) p.target_bpm : bpm_a;
    target_bpm *= (double) p.bpm_modifier;
    const std::string target_key = p.target_key.empty() ? key_a : p.target_key;

    // 3. Stretch ratios (R-08). RubberBand's time ratio is output/input
    //    duration, so moving a track from `bpm` to `target` needs bpm/target:
    //    100 → 120 BPM gives 0.833 (shorter = faster).
    auto ratio_for = [target_bpm](double bpm) {
        if (bpm <= 0.0 || target_bpm <= 0.0) return 1.0;
        return std::clamp(bpm / target_bpm, kMashupStretchMin, kMashupStretchMax);
    };
    // Auto tempo ratio (TS-02): B's beats counted × ratio, so a half-time B
    // is not stretched to double speed. A user target tempo turns it off.
    const double ratio_b = p.auto_tempo_ratio && !p.has_target_bpm
                         ? compat::tempo_ratio(bpm_a, bpm_b).ratio : 1.0;
    const double stretch_a = ratio_for(bpm_a);
    const double stretch_b = ratio_for(bpm_b * ratio_b);

    // Key shift for both tracks (R-09); 0 when either key is unknown. Auto
    // key shift (SG-01) moves B only, within ±3 semitones; a user target key
    // turns it off.
    const int delta_a = analysis::semitone_delta(key_a, target_key);
    const int delta_b = p.auto_key_shift && p.target_key.empty()
                      ? compat::best_key_shift(key_a, key_b).semitones
                      : analysis::semitone_delta(key_b, target_key);

    // Auto gain match (EN-01): B's main sections to A's loudness.
    const double gain_db_b = p.auto_gain_match && p.analysis_a && p.analysis_b
                           ? compat::main_section_gain_db(*p.analysis_a, *p.analysis_b) : 0.0;
    const float  gain_lin_b = (float) std::pow(10.0, gain_db_b / 20.0);

    // One RubberBand pass for tempo + pitch together; a preview renders only
    // its span (both tracks start at 0 here).
    const auto crop = p.analysis_a ? mashup_detail::overlay_crop(p, *p.analysis_a, stretch_a, sr)
                                   : mashup_detail::Crop {};
    auto align = [sr, &crop](const juce::AudioBuffer<float>& src, double ratio, double semis) {
        return mashup_detail::align_in(src, sr, ratio, semis, crop, 0);
    };

    // 4. Process each stem
    std::vector<juce::AudioBuffer<float>> all_processed;
    all_processed.reserve(8);

    for (const char* nameCstr : kMashupStemNames) {
        const std::string name = nameCstr;

        // ── Track A: stretch + key shift toward the targets
        {
            const auto& src = mashup_detail::get_stem(a, name);
            const float gain_a = mashup_detail::lookup_gain(p.stem_gains_a, name);
            if (gain_a > 0.0f && src.getNumSamples() > 0) {
                auto ba = align(src, stretch_a, delta_a + mashup_detail::master_semis(p));
                ba.applyGain(gain_a);
                all_processed.push_back(std::move(ba));
            }
        }

        // ── Track B: optional HPF → stretch + key shift
        {
            const auto& src = mashup_detail::get_stem(b, name);
            const float gain_b = mashup_detail::lookup_gain(p.stem_gains_b, name);
            if (gain_b > 0.0f && src.getNumSamples() > 0) {
                juce::AudioBuffer<float> bb;
                bb.makeCopyOf(src);
                if (p.highpass_b_hz > 0.0f) {
                    bb = engines::detail::apply_iir_filter(
                        bb,
                        juce::dsp::IIR::Coefficients<float>::makeHighPass(
                            sr, (float) p.highpass_b_hz));
                }
                bb = align(bb, stretch_b, delta_b + mashup_detail::master_semis(p));
                bb.applyGain(gain_b * gain_lin_b);
                all_processed.push_back(std::move(bb));
            }
        }
    }

    if (all_processed.empty()) return result;

    // 5. Sum to min length, max channel count
    int minN  = all_processed.front().getNumSamples();
    int maxCh = all_processed.front().getNumChannels();
    for (auto& buf : all_processed) {
        if (buf.getNumSamples() > 0)
            minN = std::min(minN, buf.getNumSamples());
        maxCh = std::max(maxCh, buf.getNumChannels());
    }
    if (minN <= 0) return result;

    juce::AudioBuffer<float> mixed(maxCh, minN);
    mixed.clear();
    for (auto& buf : all_processed) {
        const int bCh = buf.getNumChannels();
        if (bCh == 0) continue;
        for (int c = 0; c < maxCh; ++c) {
            const int srcC = (bCh == 1) ? 0 : std::min(c, bCh - 1);
            const float* pSrc = buf.getReadPointer(srcC);
            float*       qDst = mixed.getWritePointer(c);
            for (int i = 0; i < minN; ++i)
                qDst[i] += pSrc[i];
        }
    }

    mashup_detail::crop_output(mixed, crop);
    result.preview_start_sec = crop.on ? (double) crop.from / sr : 0.0;

    // 6. Master pitch offset: in each stem's stretch pass above (37-02).

    // 7. Master reverb
    if (p.master_reverb_mix > 0.0f) {
        mixed = engines::detail::apply_reverb(
            mixed, sr,
            p.master_reverb_mix,
            p.master_reverb_room,
            /*damping*/  0.5f,
            /*dryLevel*/ 1.0f);
    }

    // 8. LUFS normalize
    analysis::normalize_lufs(mixed, sr, -14.0);

    // 9. Populate result
    const int final_len = mixed.getNumSamples();
    result.buffer            = std::move(mixed);
    result.target_bpm        = target_bpm;
    result.target_key        = target_key;
    result.length_sec        = (double) final_len / sr;
    result.source_bpm_a      = bpm_a;
    result.source_bpm_b      = bpm_b;
    result.source_key_a      = key_a;
    result.source_key_b      = key_b;
    result.stretch_factor_a  = stretch_a;
    result.stretch_factor_b  = stretch_b;
    result.semitone_shift_a  = delta_a;
    result.semitone_shift_b  = delta_b;
    result.tempo_ratio_b     = ratio_b;
    result.gain_db_b         = gain_db_b;
    // A's timeline (EX-03): its sections and user cues.
    mashup_detail::track_markers(result.markers, p.analysis_a, p.cues_a, stretch_a, sr, 0);
    mashup_detail::finish_markers(result.markers, crop, final_len);
    return result;
}

} // namespace autoremix::dsp::engines
