#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// NativeStructuredRemixEngine — Phase 31-04
//
// Skeleton of the structure-aware remix engine. Uses analyze_structure() to
// map StructureConfig arrangement slots to concrete bar regions, then extracts
// and assembles them into an output buffer.
//
// Stubs (implemented in later phases):
//   - Scratch          → Phase 34
//   - Build-up/riser   → Phase 35
//   - Per-section effects chains → Phase 35
//   - Per-stem layer application → Phase 35 (simplified gain only for now)
//
// Fallback: if structure.enabled == false, delegates to chopped_and_screwed().
// ─────────────────────────────────────────────────────────────────────────────

#include <algorithm>
#include <cmath>
#include <string>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

#include "NativeAnalysis.h"
#include "NativeTrackAnalysis.h"
#include "NativePresetTypes.h"
#include "NativeRemixEngines.h"     // chopped_and_screwed, mix_stems_equal, TimePitchStretcher
#include "NativeSampleLibrary.h"
#include "NativeSampleEngine.h"
#include "NativeWavWriter.h"       // wav::Marker
#include "TimePitchStretcher.h"

namespace autoremix::dsp::engines {

namespace detail_structured {

// Resolve an anchor string to a bar index within the SongStructure.
inline int
resolve_anchor(const std::string& anchor,
               const analysis::SongStructure& s,
               int /*slot_idx*/)
{
    if (s.num_bars <= 0) return 0;

    if (anchor == "first")       return 0;
    if (anchor == "second")      return std::max(0, s.num_bars / 4);
    if (anchor == "last")        return std::max(0, s.num_bars - 1);
    if (anchor == "energy_peak") {
        if (!s.energy_peaks.empty())
            return std::min(s.energy_peaks[0], s.num_bars - 1);
        return s.num_bars / 2;
    }
    if (anchor.substr(0, 4) == "bar:") {
        try { return std::min(std::stoi(anchor.substr(4)), s.num_bars - 1); }
        catch (...) {}
    }
    return 0;
}

// Extract a bar range [start_bar, start_bar + length_bars) from src.
inline juce::AudioBuffer<float>
extract_bars(const juce::AudioBuffer<float>& src, double sr,
             const analysis::SongStructure& s,
             int start_bar, int length_bars,
             int* src_start_sample = nullptr, int* end_bar_out = nullptr)
{
    const int N  = src.getNumSamples();
    const int ch = src.getNumChannels();
    if (N == 0 || ch == 0 || s.bar_times.empty()) return src;

    start_bar  = std::max(0, std::min(start_bar,  s.num_bars - 1));
    length_bars = std::max(1, length_bars);
    const int end_bar = std::min(start_bar + length_bars, s.num_bars);

    const int samp_start = (int) std::round(s.bar_times[(size_t) start_bar] * sr);
    const int samp_end   = (end_bar < s.num_bars)
        ? (int) std::round(s.bar_times[(size_t) end_bar] * sr)
        : N;

    if (src_start_sample) *src_start_sample = samp_start;
    if (end_bar_out)      *end_bar_out      = end_bar;

    const int len = std::max(0, std::min(samp_end, N) - samp_start);
    if (len <= 0) return juce::AudioBuffer<float>(ch, 0);

    juce::AudioBuffer<float> out(ch, len);
    for (int c = 0; c < ch; ++c)
        out.copyFrom(c, 0, src, c, samp_start, len);
    return out;
}

// Apply simplified section layer gain to a mixed buffer.
// Full per-stem application deferred to Phase 35.
inline void
apply_section_layer(juce::AudioBuffer<float>& buf,
                    const presets::SectionLayer& layer)
{
    const float gain = (layer.vocals + layer.drums + layer.bass + layer.other) * 0.25f;
    if (std::abs(gain - 1.0f) > 1e-3f)
        buf.applyGain(gain);
}

// Append src to dst (concatenate along time axis).
inline void
append_buffer(juce::AudioBuffer<float>& dst,
              const juce::AudioBuffer<float>& src)
{
    if (src.getNumSamples() == 0) return;
    const int oldLen = dst.getNumSamples();
    const int addLen = src.getNumSamples();
    const int ch     = std::min(dst.getNumChannels(), src.getNumChannels());

    dst.setSize(dst.getNumChannels(), oldLen + addLen, true, true, false);
    for (int c = 0; c < ch; ++c)
        dst.copyFrom(c, oldLen, src, c, 0, addLen);
}

} // namespace detail_structured

/** Source bars of one arrangement slot. */
struct SlotPlan {
    int         start_bar   = 0;
    int         length_bars = 0;
    std::string anchor;          // what the slot's anchor resolved as (log)
};

/** Source bars of each slot (plan 36-03): label, N-th label and cue anchors on
 *  the analysis' sections and cues, with fallbacks; length 0 = the section's
 *  length, or up to the next cue with chop_at_cues. */
inline std::vector<SlotPlan>
plan_arrangement(const presets::StructureConfig& cfg, const analysis::SongStructure& song,
                 const std::vector<analysis::Section>& sections = {},
                 const std::vector<analysis::CuePoint>& user_cues = {})
{
    std::vector<SlotPlan> plan;
    std::vector<analysis::CuePoint> all_cues = song.cue_points;
    all_cues.insert(all_cues.end(), user_cues.begin(), user_cues.end());
    for (const auto& slot : cfg.arrangement) {
        SlotPlan sp;
        const int auto_len = std::max(4, song.num_bars / (int) cfg.arrangement.size());
        const int want_len = slot.length_bars > 0 ? slot.length_bars : auto_len;
        const auto hit = analysis::resolve_section_anchor(slot.source_anchor, sections, song.bar_times,
                                                          user_cues, song.cue_points);
        sp.anchor = slot.source_anchor;
        if (!hit.known_form) {
            sp.start_bar   = detail_structured::resolve_anchor(slot.source_anchor, song, 0);
            sp.length_bars = want_len;
        } else if (hit.bar >= 0) {
            sp.start_bar   = hit.bar;
            sp.length_bars = slot.length_bars > 0 ? slot.length_bars
                           : hit.length_bars > 0 ? hit.length_bars : auto_len;
        } else {
            // Not found: the older heuristics (34-04 AC-2 for cues).
            const auto& a = slot.source_anchor;
            const auto label = a.substr(0, a.find(':'));
            const int peak = detail_structured::resolve_anchor("energy_peak", song, 0);
            if (label == "verse")       sp.start_bar = detail_structured::resolve_anchor("second", song, 0);
            else if (label == "intro")  sp.start_bar = 0;
            else if (label == "outro")  sp.start_bar = std::max(0, song.num_bars - want_len);
            else if (label == "build" || label == "breakdown") sp.start_bar = std::max(0, peak - 1 - want_len);
            else                        sp.start_bar = peak;   // drop, cue:NAME
            sp.length_bars = want_len;
            sp.anchor += " (not found, fallback)";
            juce::Logger::writeToLog("[StructuredRemix] anchor not found, fallback: " + juce::String(a)
                                     + " -> bar " + juce::String(sp.start_bar));
        }
        if (cfg.chop_at_cues && slot.length_bars <= 0) {
            const int next = analysis::next_cue_bar(song.bar_times, all_cues, sp.start_bar);
            if (next > sp.start_bar) sp.length_bars = next - sp.start_bar;
        }
        plan.push_back(sp);
    }
    return plan;
}

// ─────────────────────────────────────────────────────────────────────────────
// structured_remix() — main entry point
// ─────────────────────────────────────────────────────────────────────────────

inline juce::AudioBuffer<float>
structured_remix(const separators::NativeStems& stems, double sr,
                 const RemixParams& p,
                 const presets::NativeRemixPreset& preset,
                 juce::AudioFormatManager& fmt,
                 const analysis::TrackAnalysis* track = nullptr,
                 const std::vector<analysis::CuePoint>& user_cues = {},
                 std::vector<wav::Marker>* markers = nullptr)
{
    if (markers) markers->clear();

    // Fallback when structure is disabled or arrangement is empty
    if (!preset.structure.enabled || preset.structure.arrangement.empty())
        return chopped_and_screwed(stems, sr, p);

    // 1. Mix stems → mono/stereo buffer for analysis
    auto mix = detail::mix_stems_equal(stems);
    if (mix.getNumSamples() == 0)
        return chopped_and_screwed(stems, sr, p);

    // 2. Structural analysis: the cached analysis of the source when given
    //    (36-03: bars, labelled sections, cues), else the structure pass.
    const auto song = track ? track->structure : analysis::analyze_structure(mix, sr);
    static const std::vector<analysis::Section> kNoSections;
    const auto& sections = track ? track->sections : kNoSections;
    juce::Logger::writeToLog(
        "[StructuredRemix] bpm=" + juce::String(song.bpm, 1)
        + " bars=" + juce::String(song.num_bars)
        + " sections=" + juce::String((int) song.section_boundaries.size()));

    if (song.num_bars == 0)
        return chopped_and_screwed(stems, sr, p);

    // 3. Assemble arrangement
    samples::ArrangementMap arrangement;   // source → output times (R-27)

    const auto plan = plan_arrangement(preset.structure, song, sections, user_cues);
    // The slots of `src` in plan order; markers and the source → output map
    // are filled when given (the mix pass).
    auto assemble = [&](const juce::AudioBuffer<float>& src, std::vector<wav::Marker>* mk,
                        samples::ArrangementMap* am) {
        juce::AudioBuffer<float> out(src.getNumChannels(), 0);
        for (size_t si = 0; si < plan.size(); ++si) {
            const auto& slot = preset.structure.arrangement[si];
            const int start_bar   = plan[si].start_bar;
            const int length_bars = plan[si].length_bars;

            int src_start = 0, end_bar = 0;
            auto section = detail_structured::extract_bars(src, sr, song,
                                                           start_bar, length_bars,
                                                           &src_start, &end_bar);
            if (section.getNumSamples() == 0) continue;

            detail_structured::apply_section_layer(section, slot.layer);

            // One marker per placed slot (EX-03), named after its anchor.
            if (mk) {
                std::string name = slot.source_anchor;
                if (name.rfind("cue:", 0) == 0) name = name.substr(4);
                mk->push_back({ name, (long long) out.getNumSamples() });
            }

            // Loop slot.loop_count times
            const int loops = std::max(1, slot.loop_count);
            for (int lp = 0; lp < loops; ++lp) {
                detail_structured::append_buffer(out, section);
                if (am)
                    am->append(song, std::clamp(start_bar, 0, song.num_bars - 1), end_bar,
                               src_start / sr, section.getNumSamples() / sr);
            }
        }
        return out;
    };
    auto output = assemble(mix, markers, &arrangement);

    if (output.getNumSamples() == 0) {
        if (markers) markers->clear();
        return chopped_and_screwed(stems, sr, p);
    }

    // 3b. Apply samples from user library
    juce::AudioBuffer<float> samples_part;
    if (!preset.structure.samples.empty()) {
        samples::SampleLibrary lib;
        lib.scan(samples::SampleLibrary::user_sample_dir(), fmt);
        juce::Logger::writeToLog("[SampleEngine] library size: "
            + juce::String((int)lib.size()));

        const double bpm = song.bpm > 0.0 ? song.bpm
                                           : (double)p.tempo_factor * 120.0;

        std::vector<samples::SamplePlacement> placements;
        for (const auto& spec : preset.structure.samples) {
            samples::SampleEntry explicit_entry;
            const samples::SampleEntry* entry = nullptr;

            if (!spec.path_or_auto.empty()) {
                samples::SampleLibrary single;
                single.add(juce::File(juce::String(spec.path_or_auto)), fmt,
                           spec.category);
                if (!single.entries().empty()) {
                    explicit_entry = single.entries().front();
                    entry = &explicit_entry;
                }
            } else {
                entry = lib.find_nearest_bpm(bpm, spec.category);
            }

            if (!entry) {
                juce::Logger::writeToLog("[SampleEngine] no sample for: "
                    + juce::String(spec.category));
                continue;
            }

            // Placements live on the output timeline, not the source (R-27).
            const double pos = samples::resolve_output_placement(
                spec.placement, song, arrangement, *entry, &sections, &user_cues);
            juce::Logger::writeToLog("[SampleEngine] " + juce::String(spec.placement)
                + " -> " + juce::String(pos, 2) + " s of "
                + juce::String(arrangement.out_duration, 2) + " s");
            if (pos < 0.0 || pos >= arrangement.out_duration) {
                juce::Logger::writeToLog("[SampleEngine] placement outside the output, skipped: "
                    + juce::String(spec.placement));
                continue;
            }

            samples::SamplePlacement pl;
            pl.entry        = *entry;
            pl.position_sec = pos;
            pl.gain         = spec.gain;
            pl.fade_ms      = spec.fade_ms;
            placements.push_back(std::move(pl));
        }

        juce::Logger::writeToLog("[SampleEngine] applying "
            + juce::String((int)placements.size()) + " samples");
        // Into their own buffer first: the global stretch below takes it as
        // one more part (37-02). Adding it to the output is the same float sum.
        samples_part.setSize(output.getNumChannels(), output.getNumSamples());
        samples_part.clear();
        samples::apply_samples(samples_part, sr, bpm, song, placements, fmt);
        for (int c = 0; c < output.getNumChannels(); ++c)
            output.addFrom(c, 0, samples_part, c, 0, output.getNumSamples());
    }

    // 4. Global time-stretch + pitch-shift
    if (std::abs(p.tempo_factor - 1.0f) > 1e-3f
        || std::abs(p.pitch_shift_semi) > 1e-3f)
    {
        // Each stem's slots stretched alone, then the samples (37-02): a stem
        // render then adds up to the mix.
        std::vector<juce::AudioBuffer<float>> parts;
        for (const auto& part : detail::stem_parts_equal(stems))
            parts.push_back(assemble(part, nullptr, nullptr));
        if (samples_part.getNumSamples() > 0) parts.push_back(std::move(samples_part));
        const double pre_len = (double) std::max(1, output.getNumSamples());
        output = detail::stretch_parts_sum(parts, sr, 1.0 / (double) p.tempo_factor, (double) p.pitch_shift_semi);
        if (markers)   // the stretch moves the slot starts with it
            for (auto& m : *markers)
                m.sample = std::llround((double) m.sample * output.getNumSamples() / pre_len);
    }

    // 5. Light reverb
    if (p.reverb_mix > 0.0f)
        output = detail::apply_reverb(output, sr, p.reverb_mix, 0.55f,
                                       0.5f, 1.0f - p.reverb_mix);

    // 6. LUFS normalize
    analysis::normalize_lufs(output, sr, -14.0);

    return output;
}

} // namespace autoremix::dsp::engines
