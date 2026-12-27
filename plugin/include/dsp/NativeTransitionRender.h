#pragma once
// Sequential A→B transition render (plan 36-02, TR-07). Included by
// NativeMashupEngine.h after MashupParams, MashupResult and mashup_detail; do
// not include it on its own.
//
// A plays from its start; on the transition window (TR-08: A's outro against
// B's intro, on the analyses' bar grids) B comes in with B's bar 0 on the
// window's first downbeat, and after the window B plays on alone. Tempo and key
// follow the overlay rules (A's tempo and key unless a target is set; the 36-01
// auto ratio, shift and gain when switched on); B keeps one stretch for its
// whole length. Each stem pair gets the transition (crossfade, bass swap,
// echo-out, vocal echo-out, filter sweep); an optional riser leads into the
// first downbeat after the window. Both analyses are required.

#include "dsp/NativeTransitions.h"

namespace autoremix::dsp::engines {

inline MashupResult mashup_transition(const separators::NativeStems& a, const separators::NativeStems& b,
                                      double sr, const MashupParams& p)
{
    namespace tr = transitions;
    MashupResult result;
    if (!p.analysis_a || !p.analysis_b || sr <= 0.0) return result;
    const auto& ta = *p.analysis_a;
    const auto& tb = *p.analysis_b;

    // Targets, stretch, shift and gain: as in the overlay.
    const double bpm_a = ta.tempo_bpm, bpm_b = tb.tempo_bpm;
    const std::string key_a = ta.key, key_b = tb.key;
    double target_bpm = p.has_target_bpm ? (double) p.target_bpm : bpm_a;
    target_bpm *= (double) p.bpm_modifier;
    const std::string target_key = p.target_key.empty() ? key_a : p.target_key;
    auto ratio_for = [target_bpm](double bpm) {
        if (bpm <= 0.0 || target_bpm <= 0.0) return 1.0;
        return std::clamp(bpm / target_bpm, kMashupStretchMin, kMashupStretchMax);
    };
    const double ratio_b = p.auto_tempo_ratio && !p.has_target_bpm
                         ? compat::tempo_ratio(bpm_a, bpm_b).ratio : 1.0;
    const double stretch_a = ratio_for(bpm_a);
    const double stretch_b = ratio_for(bpm_b * ratio_b);
    const int delta_a = analysis::semitone_delta(key_a, target_key);
    const int delta_b = p.auto_key_shift && p.target_key.empty()
                      ? compat::best_key_shift(key_a, key_b).semitones
                      : analysis::semitone_delta(key_b, target_key);
    const double gain_db_b = p.auto_gain_match ? compat::main_section_gain_db(ta, tb) : 0.0;
    const float  gain_lin_b = (float) std::pow(10.0, gain_db_b / 20.0);

    // Window, in output samples.
    const auto w = tr::transition_window(ta, tb, p.transition_bars);
    if (w.bars <= 0) return result;
    const auto& bars_a = ta.structure.bar_times;
    const int ws = (int) std::llround(w.a_start_sec * stretch_a * sr);
    const int we = (int) std::llround(w.a_end_sec * stretch_a * sr);
    const int mid_bar = w.a_start_bar + w.bars / 2;
    const int mid = mid_bar < (int) bars_a.size() ? (int) std::llround(bars_a[(size_t) mid_bar] * stretch_a * sr)
                                                  : (ws + we) / 2;
    const double bar_out = (double) (we - ws) / (double) w.bars;
    const int beat = std::max(1, (int) std::llround(bar_out / std::max(1, ta.beats_per_bar)));
    const double b0 = tb.structure.bar_times.empty() ? 0.0 : tb.structure.bar_times.front();
    const long long b_place = std::llround(w.a_start_sec * stretch_a * sr - b0 * stretch_b * sr);   // B's sample 0
    const int b_skip = b_place < 0 ? (int) -b_place : 0;
    const int b_off = b_place < 0 ? 0 : (int) b_place;

    const auto type = p.transition_type;
    const auto curve = tr::curve_from(p.crossfade_curve);
    const auto crop = mashup_detail::window_crop(p, ws, we, bar_out);   // EX-06 preview

    // Aligned stems: A up to the window end, B placed at its offset.
    struct StemPair { std::string name; juce::AudioBuffer<float> a, b; bool has_a = false, has_b = false; };
    std::vector<StemPair> stems;
    int total = 0, channels = 1;
    for (const char* name_c : kMashupStemNames) {
        StemPair sp;
        sp.name = name_c;
        const auto& src_a = mashup_detail::get_stem(a, sp.name);
        const float gain_a = mashup_detail::lookup_gain(p.stem_gains_a, sp.name);
        if (gain_a > 0.0f && src_a.getNumSamples() > 0) {
            sp.a = mashup_detail::align_in(src_a, sr, stretch_a, delta_a + mashup_detail::master_semis(p), crop, 0);
            sp.a.applyGain(gain_a);
            sp.has_a = true;
            channels = std::max(channels, sp.a.getNumChannels());
            total = std::max(total, std::min(we, sp.a.getNumSamples()));
        }
        const auto& src_b = mashup_detail::get_stem(b, sp.name);
        const float gain_b = mashup_detail::lookup_gain(p.stem_gains_b, sp.name);
        if (gain_b > 0.0f && src_b.getNumSamples() > 0) {
            juce::AudioBuffer<float> bb;
            bb.makeCopyOf(src_b);
            if (p.highpass_b_hz > 0.0f)
                bb = engines::detail::apply_iir_filter(
                    bb, juce::dsp::IIR::Coefficients<float>::makeHighPass(sr, (float) p.highpass_b_hz));
            sp.b = mashup_detail::align_in(bb, sr, stretch_b, delta_b + mashup_detail::master_semis(p), crop, b_place);
            sp.b.applyGain(gain_b * gain_lin_b);
            sp.has_b = true;
            channels = std::max(channels, sp.b.getNumChannels());
            total = std::max(total, b_off + std::max(0, sp.b.getNumSamples() - b_skip));
        }
        if (sp.has_a || sp.has_b) stems.push_back(std::move(sp));
    }
    if (stems.empty() || total <= 0) return result;

    // Full-length buffers on the output timeline.
    auto place = [&](const juce::AudioBuffer<float>& src, int at, int skip, int limit) {
        juce::AudioBuffer<float> out(channels, total);
        out.clear();
        const int sc = src.getNumChannels();
        for (int c = 0; c < channels; ++c) {
            const float* x = src.getReadPointer(sc == 1 ? 0 : std::min(c, sc - 1));
            float* y = out.getWritePointer(c);
            for (int i = 0; skip + i < src.getNumSamples() && at + i < std::min(total, limit); ++i) y[at + i] = x[skip + i];
        }
        return out;
    };
    auto cut_after = [&](juce::AudioBuffer<float>& buf, int at) {
        for (int c = 0; c < buf.getNumChannels(); ++c)
            for (int i = std::max(0, at); i < buf.getNumSamples(); ++i) buf.getWritePointer(c)[i] = 0.0f;
    };

    juce::AudioBuffer<float> mixed(channels, total);
    mixed.clear();
    const int len = std::max(1, we - ws);
    for (auto& sp : stems) {
        if (sp.has_a) {
            auto x = place(sp.a, 0, 0, we);
            const bool echo = type == "echo_out" || (type == "vocal_echo_out" && sp.name == "vocals");
            if (echo) {
                tr::echo_out(x, sr, ws, mid, beat);
                cut_after(x, we);
            } else if (type == "bass_swap" && sp.name == "bass") {
                tr::apply_swap(x, mid, beat, false);
            } else {
                if (type == "filter_sweep") tr::filter_sweep(x, sr, ws, len, true, 20.0, 2000.0);
                tr::apply_curve(x, ws, len, curve, false, sr);
            }
            for (int c = 0; c < channels; ++c) mixed.addFrom(c, 0, x, c, 0, total);
        }
        if (sp.has_b) {
            auto x = place(sp.b, b_off, b_skip, total);
            if (type == "bass_swap" && sp.name == "bass") {
                tr::apply_swap(x, mid, beat, true);
            } else {
                if (type == "filter_sweep") tr::filter_sweep(x, sr, ws, len, false, 200.0, 20000.0);
                tr::apply_curve(x, ws, len, curve, true, sr);
            }
            for (int c = 0; c < channels; ++c) mixed.addFrom(c, 0, x, c, 0, total);
        }
    }

    // Riser into the first downbeat after the window, 12 dB under the mix there.
    if (p.add_riser) {
        const int rbars = std::min(4, w.bars);
        const int rlen = std::min(we, (int) std::llround(bar_out * rbars));
        if (rlen > 0) {
            const int rs = we - rlen;
            const auto r = tr::riser_impact(rlen, (int) std::llround(bar_out), sr, 0x5eedu, channels);
            double pm = 0.0, pr = 0.0;
            for (int i = 0; i < rlen; ++i) {
                pm += (double) mixed.getSample(0, rs + i) * mixed.getSample(0, rs + i);
                pr += (double) r.getSample(0, i) * r.getSample(0, i);
            }
            // The level follows the mix; a render tape (37-02) replays it, and
            // the riser plays only where generators may (the fx stem).
            const float g = tape::decide<float>("riser_gain", [&] {
                return pr > 0.0 && pm > 0.0 ? (float) (std::sqrt(pm / pr) * std::pow(10.0, -12.0 / 20.0)) : 0.25f;
            });
            if (tape::additive())
                for (int c = 0; c < channels; ++c)
                    for (int i = 0; i < r.getNumSamples() && rs + i < total; ++i)
                        mixed.addSample(c, rs + i, g * r.getSample(c, i));
        }
    }

    mashup_detail::crop_output(mixed, crop);
    result.preview_start_sec = crop.on ? (double) crop.from / sr : 0.0;
    mashup_detail::finish(mixed, sr, p);

    const int final_len = mixed.getNumSamples();
    result.buffer               = std::move(mixed);
    result.target_bpm           = target_bpm;
    result.target_key           = target_key;
    result.length_sec           = (double) final_len / sr;
    result.source_bpm_a         = bpm_a;
    result.source_bpm_b         = bpm_b;
    result.source_key_a         = key_a;
    result.source_key_b         = key_b;
    result.stretch_factor_a     = stretch_a;
    result.stretch_factor_b     = stretch_b;
    result.semitone_shift_a     = delta_a;
    result.semitone_shift_b     = delta_b;
    result.tempo_ratio_b        = ratio_b;
    result.gain_db_b            = gain_db_b;
    result.transition_start_sec = (double) ws / sr;
    result.transition_bars      = w.bars;
    result.b_offset_sec         = (double) b_place / sr;
    // Markers (EX-03): A's sections before the window, the window, then B's
    // sections from the window's end ("B drop" when B has one).
    mashup_detail::track_markers(result.markers, &ta, p.cues_a, stretch_a, sr, 0, 0.0, w.a_start_sec);
    result.markers.push_back({ "Transition start", ws });
    result.markers.push_back({ "Transition end", we });
    mashup_detail::track_markers(result.markers, &tb, p.cues_b, stretch_b, sr, b_place,
                                 (double) (we - b_place) / (stretch_b * sr), 1e12, "B ");
    mashup_detail::finish_markers(result.markers, crop, final_len);
    return result;
}

/** AR-04 (plan 36-03): A's breakdown / build with a riser, A's low end out
 *  over the window's last 2 bars and an echo-out at its end, where B lands on
 *  its drop. Both analyses are required. */
inline MashupResult mashup_breakdown_to_drop(const separators::NativeStems& a, const separators::NativeStems& b,
                                             double sr, const MashupParams& p)
{
    namespace tr = transitions;
    MashupResult result;
    if (!p.analysis_a || !p.analysis_b || sr <= 0.0) return result;
    const auto& ta = *p.analysis_a;
    const auto& tb = *p.analysis_b;
    const auto h = arrangements::breakdown_to_drop(ta, tb);
    result.note = h.note;
    if (h.bars <= 0) return result;
    const auto t = mashup_detail::targets(p, ta, tb);

    const auto& A = ta.structure.bar_times;
    const auto& B = tb.structure.bar_times;
    auto a_at = [&](int bar) {
        const double s = bar < (int) A.size() ? A[(size_t) bar] : ta.duration_sec;
        return (int) std::llround(s * t.stretch_a * sr);
    };
    const int ws = a_at(h.a_start_bar), we = a_at(h.a_end_bar);
    const double bar_out = (double) (we - ws) / (double) h.bars;
    const int beat = std::max(1, (int) std::llround(bar_out / std::max(1, ta.beats_per_bar)));
    const double b_drop = h.b_drop_bar < (int) B.size() ? B[(size_t) h.b_drop_bar] : 0.0;
    const long long skip = std::llround(b_drop * t.stretch_b * sr);   // B's samples before its drop
    const long long b_place = (long long) we - skip;                   // where B's sample 0 would sit
    const auto crop = mashup_detail::window_crop(p, ws, we, bar_out);   // EX-06 preview

    std::vector<std::pair<std::string, juce::AudioBuffer<float>>> sa, sb;
    int channels = 1, b_len = 0;
    for (const char* name_c : kMashupStemNames) {
        const std::string name = name_c;
        const auto& src_a = mashup_detail::get_stem(a, name);
        const float gain_a = mashup_detail::lookup_gain(p.stem_gains_a, name);
        if (gain_a > 0.0f && src_a.getNumSamples() > 0) {
            auto x = mashup_detail::align_in(src_a, sr, t.stretch_a, t.delta_a + mashup_detail::master_semis(p), crop, 0);
            x.applyGain(gain_a);
            channels = std::max(channels, x.getNumChannels());
            sa.push_back({ name, std::move(x) });
        }
        const auto& src_b = mashup_detail::get_stem(b, name);
        const float gain_b = mashup_detail::lookup_gain(p.stem_gains_b, name);
        if (gain_b > 0.0f && src_b.getNumSamples() > 0) {
            auto x = mashup_detail::prepare_b(src_b, sr, p, t, gain_b, crop, b_place);
            channels = std::max(channels, x.getNumChannels());
            b_len = std::max(b_len, x.getNumSamples());
            sb.push_back({ name, std::move(x) });
        }
    }
    const int total = we + (int) std::max<long long>(0, (long long) b_len - skip);
    if (total <= 0 || (sa.empty() && sb.empty())) return result;

    juce::AudioBuffer<float> mixed(channels, total);
    mixed.clear();
    const int lo_len = std::min(we - ws, (int) std::llround(2.0 * bar_out));
    for (auto& [name, buf] : sa) {
        auto x = mashup_detail::place(buf, channels, total, 0, we);
        tr::filter_sweep(x, sr, we - lo_len, lo_len, true, 20.0, 1000.0);   // low end out
        tr::echo_out(x, sr, we - beat, we, beat);                          // tail into B's drop
        for (int c = 0; c < channels; ++c) mixed.addFrom(c, 0, x, c, 0, total);
    }
    const int ramp = std::max(1, (int) (0.005 * sr));
    for (auto& [name, buf] : sb) {
        auto x = mashup_detail::place(buf, channels, total, b_place);
        for (int c = 0; c < channels; ++c)
            for (int i = 0; i < ramp && we + i < total; ++i)
                x.getWritePointer(c)[we + i] *= (float) i / (float) ramp;   // no click on the entry
        for (int c = 0; c < channels; ++c) mixed.addFrom(c, 0, x, c, 0, total);
    }

    // Riser into B's drop (up to 4 bars), 12 dB under the mix there.
    const int rlen = std::min(we, (int) std::llround(bar_out * std::min(4, h.bars)));
    if (rlen > 0) {
        const int rs = we - rlen;
        const auto r = tr::riser_impact(rlen, (int) std::llround(bar_out), sr, 0x5eedu, channels);
        double pm = 0.0, pr = 0.0;
        for (int i = 0; i < rlen; ++i) {
            pm += (double) mixed.getSample(0, rs + i) * mixed.getSample(0, rs + i);
            pr += (double) r.getSample(0, i) * r.getSample(0, i);
        }
        // Level from the mix, replayed by a render tape; fx stem only (37-02).
        const float g = tape::decide<float>("riser_gain", [&] {
            return pr > 0.0 && pm > 0.0 ? (float) (std::sqrt(pm / pr) * std::pow(10.0, -12.0 / 20.0)) : 0.25f;
        });
        if (tape::additive())
            for (int c = 0; c < channels; ++c)
                for (int i = 0; i < r.getNumSamples() && rs + i < total; ++i)
                    mixed.addSample(c, rs + i, g * r.getSample(c, i));
    }

    mashup_detail::crop_output(mixed, crop);
    result.preview_start_sec = crop.on ? (double) crop.from / sr : 0.0;
    mashup_detail::finish(mixed, sr, p);

    const int final_len = mixed.getNumSamples();
    result.buffer               = std::move(mixed);
    result.target_bpm           = t.target_bpm;
    result.target_key           = t.target_key;
    result.length_sec           = (double) final_len / sr;
    result.source_bpm_a         = t.bpm_a;
    result.source_bpm_b         = t.bpm_b;
    result.source_key_a         = t.key_a;
    result.source_key_b         = t.key_b;
    result.stretch_factor_a     = t.stretch_a;
    result.stretch_factor_b     = t.stretch_b;
    result.semitone_shift_a     = t.delta_a;
    result.semitone_shift_b     = t.delta_b;
    result.tempo_ratio_b        = t.ratio_b;
    result.gain_db_b            = t.gain_db_b;
    result.transition_start_sec = (double) ws / sr;
    result.transition_bars      = h.bars;
    result.b_offset_sec         = (double) b_place / sr;
    // Markers (EX-03): A's sections before the window, the window, B's drop at
    // its end and B's later sections.
    mashup_detail::track_markers(result.markers, &ta, p.cues_a, t.stretch_a, sr, 0, 0.0,
                                 (double) ws / (t.stretch_a * sr));
    result.markers.push_back({ "Transition start", ws });
    result.markers.push_back({ "Transition end", we });
    mashup_detail::track_markers(result.markers, &tb, p.cues_b, t.stretch_b, sr, b_place, b_drop, 1e12, "B ");
    mashup_detail::finish_markers(result.markers, crop, final_len);
    return result;
}

} // namespace autoremix::dsp::engines
