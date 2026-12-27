#pragma once
// Overlay arrangements (plan 36-03). Included by NativeMashupEngine.h after
// MashupParams, MashupResult and mashup_detail; do not include it on its own.
//
// B is aligned onto A's timeline with the phrase lock (NativeArrangements.h)
// and the output keeps A's length. Arrangements:
//   none (phrase_lock on)     all stems of both, as the overlay
//   drum_swap                 A's vocals, bass, other; drums from B over A's
//                             main sections (phrase edges, one-beat
//                             equal-power swap), from A elsewhere
//   vocal_over_instrumental   A's vocals (ridden) over B's drums + bass + other
//                             with a dynamic 1–4 kHz carve-out
//   half_time                 all stems; B's tempo ratio forced to 2 or ½
// Both analyses are required.

#include "dsp/NativeArrangements.h"

namespace autoremix::dsp::engines {

inline MashupResult mashup_arranged(const separators::NativeStems& a, const separators::NativeStems& b,
                                    double sr, const MashupParams& p)
{
    namespace arr = arrangements;
    MashupResult result;
    if (!p.analysis_a || !p.analysis_b || sr <= 0.0) return result;
    const auto& ta = *p.analysis_a;
    const auto& tb = *p.analysis_b;
    const std::string kind = p.arrangement.empty() ? "none" : p.arrangement;

    double forced = 0.0;
    if (kind == "half_time") {
        forced = arr::half_time_ratio(ta.tempo_bpm, tb.tempo_bpm);
        if (forced <= 0.0) {
            result.note = "Tempos too far apart for half-time";
            return result;
        }
    }
    const auto t = mashup_detail::targets(p, ta, tb, forced);
    const auto lock = arr::phrase_lock(ta, tb, t.stretch_a, t.stretch_b, p.cues_a, p.cues_b);
    const long long off = std::llround(lock.offset_sec * sr);
    const auto crop = mashup_detail::overlay_crop(p, ta, t.stretch_a, sr);   // EX-06 preview

    auto use_a = [&](const std::string& stem) {
        return kind != "vocal_over_instrumental" || stem == "vocals";
    };
    auto use_b = [&](const std::string& stem) {
        if (kind == "drum_swap") return stem == "drums";
        if (kind == "vocal_over_instrumental") return stem != "vocals";
        return true;
    };

    // Aligned stems.
    struct Stem { std::string name; juce::AudioBuffer<float> buf; };
    std::vector<Stem> sa, sb;
    int channels = 1, total = 0;
    for (const char* name_c : kMashupStemNames) {
        const std::string name = name_c;
        const auto& src_a = mashup_detail::get_stem(a, name);
        const float gain_a = mashup_detail::lookup_gain(p.stem_gains_a, name);
        if (use_a(name) && gain_a > 0.0f && src_a.getNumSamples() > 0) {
            auto x = mashup_detail::align_in(src_a, sr, t.stretch_a, t.delta_a + mashup_detail::master_semis(p), crop, 0);
            x.applyGain(gain_a);
            channels = std::max(channels, x.getNumChannels());
            total = std::max(total, x.getNumSamples());
            sa.push_back({ name, std::move(x) });
        }
        const auto& src_b = mashup_detail::get_stem(b, name);
        const float gain_b = mashup_detail::lookup_gain(p.stem_gains_b, name);
        if (use_b(name) && gain_b > 0.0f && src_b.getNumSamples() > 0) {
            auto x = mashup_detail::prepare_b(src_b, sr, p, t, gain_b, crop, off);
            channels = std::max(channels, x.getNumChannels());
            sb.push_back({ name, std::move(x) });
        }
    }
    if (total <= 0) total = (int) std::llround(ta.duration_sec * t.stretch_a * sr);   // A's timeline
    if (total <= 0 || (sa.empty() && sb.empty())) return result;

    // Drum swap: x = 0 → A's drums, 1 → B's, one-beat equal-power edges.
    std::vector<float> swap;
    if (kind == "drum_swap") {
        swap.assign((size_t) total, 0.0f);
        const auto& A = ta.structure.bar_times;
        const double bar = A.size() > 1 ? (A.back() - A.front()) / (double) (A.size() - 1) : 2.0;
        const int beat = std::max(1, (int) std::llround(bar / std::max(1, ta.beats_per_bar) * t.stretch_a * sr));
        auto at = [&](int bar_idx) {
            const double s = bar_idx < (int) A.size() ? A[(size_t) bar_idx] : ta.duration_sec;
            return (long long) std::llround(s * t.stretch_a * sr);
        };
        for (const auto& [s0, e0] : arr::drum_swap_spans(ta)) {
            const long long i0 = at(s0), i1 = at(e0);
            for (long long i = std::max<long long>(0, i0 - beat / 2); i < std::min<long long>(total, i1 + beat / 2); ++i) {
                const double up = std::clamp((double) (i - (i0 - beat / 2)) / beat, 0.0, 1.0);
                const double dn = e0 < (int) A.size() ? std::clamp((double) ((i1 + beat / 2) - i) / beat, 0.0, 1.0) : 1.0;
                swap[(size_t) i] = std::max(swap[(size_t) i], (float) std::min(up, dn));
            }
        }
    }
    auto apply_swap_gain = [&](juce::AudioBuffer<float>& x, bool incoming) {
        for (int c = 0; c < x.getNumChannels(); ++c) {
            float* y = x.getWritePointer(c);
            for (int i = 0; i < x.getNumSamples(); ++i) {
                const double v = 0.5 * transitions::kPi * swap[(size_t) i];
                y[i] *= (float) (incoming ? std::sin(v) : std::cos(v));
            }
        }
    };

    juce::AudioBuffer<float> mixed(channels, total);
    mixed.clear();
    juce::AudioBuffer<float> vocal(channels, total), inst(channels, total);
    vocal.clear();
    inst.clear();
    for (auto& s : sa) {
        auto x = mashup_detail::place(s.buf, channels, total, 0);
        if (kind == "drum_swap" && s.name == "drums") apply_swap_gain(x, false);
        auto& dst = kind == "vocal_over_instrumental" ? vocal : mixed;
        for (int c = 0; c < channels; ++c) dst.addFrom(c, 0, x, c, 0, total);
    }
    for (auto& s : sb) {
        auto x = mashup_detail::place(s.buf, channels, total, off);
        if (kind == "drum_swap") apply_swap_gain(x, true);
        auto& dst = kind == "vocal_over_instrumental" ? inst : mixed;
        for (int c = 0; c < channels; ++c) dst.addFrom(c, 0, x, c, 0, total);
    }
    if (kind == "vocal_over_instrumental") {
        arr::vocal_carve(inst, vocal, sr);
        arr::vocal_ride(vocal, inst, sr);
        for (int c = 0; c < channels; ++c) {
            mixed.addFrom(c, 0, vocal, c, 0, total);
            mixed.addFrom(c, 0, inst, c, 0, total);
        }
    }

    mashup_detail::crop_output(mixed, crop);
    result.preview_start_sec = crop.on ? (double) crop.from / sr : 0.0;
    mashup_detail::finish(mixed, sr, p);

    const int final_len = mixed.getNumSamples();
    result.buffer           = std::move(mixed);
    result.target_bpm       = t.target_bpm;
    result.target_key       = t.target_key;
    result.length_sec       = (double) final_len / sr;
    result.source_bpm_a     = t.bpm_a;
    result.source_bpm_b     = t.bpm_b;
    result.source_key_a     = t.key_a;
    result.source_key_b     = t.key_b;
    result.stretch_factor_a = t.stretch_a;
    result.stretch_factor_b = t.stretch_b;
    result.semitone_shift_a = t.delta_a;
    result.semitone_shift_b = t.delta_b;
    result.tempo_ratio_b    = t.ratio_b;
    result.gain_db_b        = t.gain_db_b;
    result.b_offset_sec     = (double) off / sr;
    result.note             = "Phrase lock: " + lock.anchor;
    mashup_detail::track_markers(result.markers, &ta, p.cues_a, t.stretch_a, sr, 0);   // A's timeline (EX-03)
    mashup_detail::finish_markers(result.markers, crop, final_len);
    return result;
}

} // namespace autoremix::dsp::engines
