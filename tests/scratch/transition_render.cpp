// A→B transition renders on real music (plan 36-02). Not a test.
//   transition_render <out_dir> <A> <B> [<htdemucs.onnx>] [--auto] [--arr] [--suggest]
//       Analyses both files (stage 1; stage 2 with Demucs stems, cached in
//       <out_dir>/<name>_stems/; without a model the algorithmic split is used),
//       then writes one WAV per transition type, plus crossfade with a riser:
//       <out_dir>/<A>_to_<B>_<type>.wav. --auto switches on the 36-01 auto tempo
//       ratio, key shift and gain. Prints the window, stretch, shift and gain.
//       --arr (plan 36-03) writes the arrangements instead: overlay with phrase
//       lock, drum swap, vocal over instrumental (both directions), half-time
//       and breakdown-to-drop; an empty render with a note (tempos too far
//       apart, no breakdown) is reported, not counted as a problem.
//       --suggest (plan 36-04) prints every suggestion for the pair with its
//       reasons and renders the top three with their settings
//       (<A>_x_<B>_s<N>_<type>.wav) plus a preview of the first (_preview.wav).

#include "dsp/NativeAlgorithmicSeparator.h"
#include "dsp/NativeDemucsSeparator.h"
#include "dsp/NativeLoudness.h"
#include "dsp/NativeMashupEngine.h"
#include "dsp/NativeOutputStage.h"
#include "dsp/NativeWavWriter.h"
#include "dsp/NativeResample.h"
#include "dsp/NativeSuggestions.h"
#include "dsp/NativeTrackAnalysis.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <string>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

namespace an  = autoremix::dsp::analysis;
namespace eng = autoremix::dsp::engines;
namespace sep = autoremix::dsp::separators;

namespace {

constexpr double kSr = 44100.0;

juce::AudioBuffer<float> load(juce::AudioFormatManager& fmt, const juce::File& f)
{
    std::unique_ptr<juce::AudioFormatReader> r(fmt.createReaderFor(f));
    if (!r) return {};
    const int n = (int) r->lengthInSamples;
    juce::AudioBuffer<float> b(2, n);
    b.clear();
    r->read(&b, 0, n, 0, true, true);
    if (r->numChannels == 1) b.copyFrom(1, 0, b, 0, 0, n);
    if (std::abs(r->sampleRate - kSr) > 0.5) return autoremix::dsp::resample(b, r->sampleRate, kSr);
    return b;
}

bool write(const juce::File& f, const juce::AudioBuffer<float>& b)
{
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os(f.createOutputStream().release());
    auto w = os ? wav.createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(kSr)
                      .withNumChannels(b.getNumChannels()).withBitsPerSample(16)) : nullptr;
    return w && w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
}

/** A render as the plugin writes it (plan 37-01): output stage, 24-bit with
 *  dither and the markers; prints the true peak and the marker names. */
void write_render(const juce::File& f, eng::MashupResult r)
{
    autoremix::dsp::output::finish_output(r.buffer);
    autoremix::dsp::wav::WavOptions o;
    o.markers = r.markers;
    o.tempo_bpm = r.target_bpm;
    o.key = r.target_key;
    autoremix::dsp::wav::write(f, r.buffer, kSr, o);
    const double tp = autoremix::dsp::loudness::peaks(r.buffer).second;
    std::string names;
    for (const auto& m : r.markers)
        names += (names.empty() ? "" : ", ") + m.name + "@" + juce::String((double) m.sample / kSr, 1).toStdString();
    std::printf("      -> %.2f dBTP, %d markers: %s\n", 20.0 * std::log10(std::max(tp, 1e-9)),
                (int) r.markers.size(), names.c_str());
}

struct Track { sep::NativeStems stems; an::TrackAnalysis analysis; juce::String name; };

bool prepare(juce::AudioFormatManager& fmt, const juce::File& out_dir, const juce::File& file,
             const juce::String& model, Track& t)
{
    const auto audio = load(fmt, file);
    if (audio.getNumSamples() == 0) { std::fprintf(stderr, "unreadable: %s\n", file.getFullPathName().toRawUTF8()); return false; }
    t.name = file.getFileNameWithoutExtension();
    t.analysis = an::analyze_mix(audio, kSr);
    if (model.isEmpty()) {
        t.stems = sep::separate_algorithmic(audio, kSr);
        return true;
    }
    const auto dir = out_dir.getChildFile(t.name + "_stems");
    const char* names[4] = { "vocals", "drums", "bass", "other" };
    std::array<juce::AudioBuffer<float>, 4> st;
    for (int k = 0; k < 4; ++k) st[(size_t) k] = load(fmt, dir.getChildFile(juce::String(names[k]) + ".wav"));
    if (st[0].getNumSamples() == 0) {
        std::printf("  separating %s...\n", t.name.toRawUTF8());
        auto res = sep::separate_demucs(audio, kSr, juce::File(model), {});
        if (!res.ok) { std::fprintf(stderr, "separation failed\n"); return false; }
        st = { res.stems.vocals, res.stems.drums, res.stems.bass, res.stems.other };
        dir.createDirectory();
        for (int k = 0; k < 4; ++k) write(dir.getChildFile(juce::String(names[k]) + ".wav"), st[(size_t) k]);
    }
    an::refine_with_stems(t.analysis, st[0], st[1], st[2], st[3], kSr);
    t.stems.vocals = st[0]; t.stems.drums = st[1]; t.stems.bass = st[2]; t.stems.other = st[3];
    return true;
}

double peak(const juce::AudioBuffer<float>& b)
{
    double m = 0.0;
    for (int c = 0; c < b.getNumChannels(); ++c) m = std::max(m, (double) b.getMagnitude(c, 0, b.getNumSamples()));
    return m;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 4) {
        std::fprintf(stderr, "usage: transition_render <out_dir> <A> <B> [<htdemucs.onnx>] [--auto] [--arr] [--suggest]\n");
        return 2;
    }
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    const auto out_dir = cwd.getChildFile(juce::String::fromUTF8(argv[1]));
    out_dir.createDirectory();
    juce::String model;
    bool automatic = false, arrangements = false, suggestions = false;
    for (int i = 4; i < argc; ++i) {
        if (std::string(argv[i]) == "--auto") automatic = true;
        else if (std::string(argv[i]) == "--arr") arrangements = true;
        else if (std::string(argv[i]) == "--suggest") suggestions = true;
        else model = cwd.getChildFile(juce::String::fromUTF8(argv[i])).getFullPathName();
    }

    Track a, b;
    if (!prepare(fmt, out_dir, cwd.getChildFile(juce::String::fromUTF8(argv[2])), model, a)) return 1;
    if (!prepare(fmt, out_dir, cwd.getChildFile(juce::String::fromUTF8(argv[3])), model, b)) return 1;
    std::printf("A %s: %.1f BPM, %s, %zu bars, %zu sections\n", a.name.toRawUTF8(), a.analysis.tempo_bpm,
                a.analysis.key.c_str(), a.analysis.structure.bar_times.size(), a.analysis.sections.size());
    std::printf("B %s: %.1f BPM, %s, %zu bars, %zu sections\n", b.name.toRawUTF8(), b.analysis.tempo_bpm,
                b.analysis.key.c_str(), b.analysis.structure.bar_times.size(), b.analysis.sections.size());

    auto labels = [](const an::TrackAnalysis& t) {
        std::string out;
        for (const auto& s : t.sections) out += s.label + "@" + std::to_string(s.start_bar) + " ";
        return out;
    };
    std::printf("  A sections: %s\n  B sections: %s\n", labels(a.analysis).c_str(), labels(b.analysis).c_str());

    int bad = 0;
    if (suggestions) {
        namespace sg = autoremix::dsp::suggestions;
        const auto list = sg::suggest(a.analysis, b.analysis);
        for (size_t i = 0; i < list.size(); ++i) {
            const auto& s = list[i];
            std::printf("  %zu. %-24s score %.2f (fit %.2f)\n", i + 1, s.title.c_str(), s.score, s.fit);
            for (const auto& r : s.reasons) std::printf("       - %s\n", r.c_str());
        }
        static const char* stems[] = { "vocals", "drums", "bass", "other" };
        for (size_t i = 0; i < list.size() && i < 3; ++i) {
            const auto& st = list[i].settings;
            const Track& x = st.swap_ab ? b : a;
            const Track& y = st.swap_ab ? a : b;
            eng::MashupParams p;
            p.mode = st.mode;
            p.arrangement = st.arrangement;
            p.transition_type = st.transition_type;
            p.crossfade_curve = st.crossfade_curve;
            p.transition_bars = st.transition_bars;
            p.auto_tempo_ratio = st.auto_tempo;
            p.auto_key_shift = st.auto_key;
            p.auto_gain_match = st.auto_gain;
            p.phrase_lock = st.phrase_lock;
            p.add_riser = st.riser;
            for (size_t k = 0; k < 4; ++k) {
                p.stem_gains_a[stems[k]] = st.gains_a[k];
                p.stem_gains_b[stems[k]] = st.gains_b[k];
            }
            p.analysis_a = &x.analysis;
            p.analysis_b = &y.analysis;
            for (bool preview : { false, true }) {
                if (preview && i > 0) break;
                p.preview = preview;
                const auto r = eng::mashup(x.stems, y.stems, kSr, p);
                const juce::String tag = "s" + juce::String((int) i + 1) + "_" + juce::String(list[i].type)
                                       + (preview ? "_preview" : "");
                if (r.buffer.getNumSamples() == 0) {
                    std::printf("  %-34s empty: %s\n", tag.toRawUTF8(), r.note.empty() ? "(no note)" : r.note.c_str());
                    ++bad;
                    continue;
                }
                const double pk = peak(r.buffer);
                bad += std::isfinite(pk) ? 0 : 1;
                std::printf("  %-34s length %.1f s%s, peak %.2f %s\n", tag.toRawUTF8(), r.length_sec,
                            preview ? (" from " + std::to_string((int) r.preview_start_sec) + " s").c_str() : "",
                            pk, r.note.c_str());
                write_render(out_dir.getChildFile(a.name + "_x_" + b.name + "_" + tag + ".wav"), r);
            }
        }
        std::printf("%d problems\n", bad);
        return bad == 0 ? 0 : 1;
    }
    if (arrangements) {
        struct Arr { const char* name; bool swap; };
        for (const auto& v : { Arr{ "none", false }, Arr{ "drum_swap", false }, Arr{ "vocal_over_instrumental", false },
                               Arr{ "vocal_over_instrumental", true }, Arr{ "half_time", false },
                               Arr{ "breakdown_to_drop", false } }) {
            const Track& x = v.swap ? b : a;
            const Track& y = v.swap ? a : b;
            eng::MashupParams p;
            p.arrangement = v.name;
            p.phrase_lock = true;
            p.analysis_a = &x.analysis;
            p.analysis_b = &y.analysis;
            p.auto_tempo_ratio = p.auto_key_shift = p.auto_gain_match = automatic;
            const auto r = eng::mashup(x.stems, y.stems, kSr, p);
            const juce::String tag = juce::String(std::string(v.name) == "none" ? "phrase_lock" : v.name)
                                   + (v.swap ? "_BA" : "");
            if (r.buffer.getNumSamples() == 0) {
                std::printf("  %-26s empty: %s\n", tag.toRawUTF8(), r.note.empty() ? "(no note)" : r.note.c_str());
                if (r.note.empty()) ++bad;
                continue;
            }
            const double pk = peak(r.buffer);
            const bool ok = std::isfinite(pk);
            bad += ok ? 0 : 1;
            std::printf("  %-26s length %.1f s (A %.1f s), B offset %.2f s, stretch %.3f (ratio %.2f), shift %+d, window %d bars at %.1f s, peak %.2f, %s%s\n",
                        tag.toRawUTF8(), r.length_sec, x.analysis.duration_sec, r.b_offset_sec, r.stretch_factor_b,
                        r.tempo_ratio_b, r.semitone_shift_b, r.transition_bars, r.transition_start_sec, pk,
                        r.note.c_str(), ok ? "" : " NOT FINITE");
            write_render(out_dir.getChildFile(x.name + "_x_" + y.name + "_" + tag + ".wav"), r);
        }
        std::printf("%d problems\n", bad);
        return bad == 0 ? 0 : 1;
    }
    struct Variant { const char* type; bool riser; };
    for (const auto& v : { Variant{ "crossfade", false }, Variant{ "crossfade", true }, Variant{ "bass_swap", false },
                           Variant{ "echo_out", false }, Variant{ "vocal_echo_out", false }, Variant{ "filter_sweep", false } }) {
        eng::MashupParams p;
        p.mode = "transition";
        p.transition_type = v.type;
        p.add_riser = v.riser;
        p.analysis_a = &a.analysis;
        p.analysis_b = &b.analysis;
        p.auto_tempo_ratio = p.auto_key_shift = p.auto_gain_match = automatic;
        const auto r = eng::mashup(a.stems, b.stems, kSr, p);
        const juce::String tag = juce::String(v.type) + (v.riser ? "_riser" : "");
        if (r.buffer.getNumSamples() == 0) { std::printf("  %-18s EMPTY\n", tag.toRawUTF8()); ++bad; continue; }
        const double pk = peak(r.buffer);
        const bool ok = std::isfinite(pk);
        bad += ok ? 0 : 1;
        const auto f = out_dir.getChildFile(a.name + "_to_" + b.name + "_" + tag + ".wav");
        std::printf("  %-18s window %d bars at %s, length %.1f s, B stretch %.3f (ratio %.2f), shift %+d, gain %+.1f dB, peak %.2f%s\n",
                    tag.toRawUTF8(), r.transition_bars,
                    juce::String(r.transition_start_sec, 1).toRawUTF8(), r.length_sec, r.stretch_factor_b,
                    r.tempo_ratio_b, r.semitone_shift_b, r.gain_db_b, pk, ok ? "" : " NOT FINITE");
        write_render(f, r);
    }
    std::printf("%d problems\n", bad);
    return bad == 0 ? 0 : 1;
}
