// Section check on real music (plan 35-04). Not a test.
//   section_overlay --tempo <list.tsv>          tempo, confidence and onset skew per file
//   section_overlay --labels <list.tsv> [N]     stage-1 labels of the first N files (default 25)
//       with and without the quieter-first-chorus rule (36-03), and the sections it changes
//   section_overlay <out_dir> <file> [<htdemucs.onnx>]
//       analyses the file (stage 1; stage 2 with Demucs stems, cached in <out_dir>/<name>_stems/),
//       writes <out_dir>/<name>_sections.wav (track + a marker at each section start, pitched
//       by label) and prints the section table for both stages.

#include "dsp/NativeDemucsSeparator.h"
#include "dsp/NativeResample.h"
#include "dsp/NativeTrackAnalysis.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

namespace an = autoremix::dsp::analysis;

namespace {

constexpr double kSr = 44100.0;

juce::AudioBuffer<float> load(juce::AudioFormatManager& fmt, const juce::File& f, double seconds)
{
    std::unique_ptr<juce::AudioFormatReader> r(fmt.createReaderFor(f));
    if (!r) return {};
    juce::int64 len = r->lengthInSamples;
    if (seconds > 0.0) len = std::min<juce::int64>(len, (juce::int64) (seconds * r->sampleRate));
    const int n = (int) len;
    juce::AudioBuffer<float> b(2, n);
    b.clear();
    r->read(&b, 0, n, 0, true, true);
    if (r->numChannels == 1) b.copyFrom(1, 0, b, 0, 0, n);
    if (std::abs(r->sampleRate - kSr) > 0.5) return autoremix::dsp::resample(b, r->sampleRate, kSr);
    return b;
}

std::string mmss(double t)
{
    char buf[32];
    std::snprintf(buf, sizeof buf, "%d:%04.1f", (int) (t / 60.0), t - 60.0 * (int) (t / 60.0));
    return buf;
}

void print_sections(const char* stage, const an::TrackAnalysis& a, const std::vector<an::Section>& secs)
{
    std::printf("  %s\n", stage);
    const auto& bars = a.structure.bar_times;
    for (const auto& s : secs) {
        const double t = s.start_bar < (int) bars.size() ? bars[(size_t) s.start_bar] : 0.0;
        std::printf("    %-8s bar %3d-%3d  %-10s group %s  boundary %.2f  label %.2f\n", mmss(t).c_str(),
                    s.start_bar, s.end_bar, s.label.c_str(), an::group_name(s.group).c_str(),
                    s.boundary_confidence, s.label_confidence);
    }
}

double marker_hz(const std::string& label)
{
    static const std::map<std::string, double> hz = { { "intro", 523.25 }, { "verse", 659.25 },
        { "build", 783.99 }, { "drop", 1046.5 }, { "breakdown", 440.0 }, { "outro", 392.0 } };
    const auto it = hz.find(label);
    return it == hz.end() ? 880.0 : it->second;
}

} // namespace

int main(int argc, char** argv)
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();

    if (argc >= 3 && std::string(argv[1]) == "--tempo") {
        std::ifstream in(argv[2]);
        std::string line;
        while (std::getline(in, line)) {
            const auto path = line.substr(0, line.find('\t'));
            const auto audio = load(fmt, juce::File(path), 120.0);
            if (audio.getNumSamples() < (int) (20 * kSr)) continue;
            const auto t = an::estimate_tempo(audio, kSr);
            std::printf("%7.2f %5.2f %6.2f %5.2f  %s\n", t.bpm, t.confidence, t.onset_skew, t.onset_active,
                        juce::File(path).getFileName().toRawUTF8());
            std::fflush(stdout);
        }
        return 0;
    }
    if (argc >= 3 && std::string(argv[1]) == "--labels") {
        std::ifstream in(argv[2]);
        const int limit = argc >= 4 ? std::atoi(argv[3]) : 25;
        std::string line;
        int files = 0, sections = 0, changed = 0, tracks_changed = 0;
        while (files < limit && std::getline(in, line)) {
            const auto path = line.substr(0, line.find('\t'));
            const auto audio = load(fmt, juce::File(path), 1e9);
            if (audio.getNumSamples() < (int) (20 * kSr)) continue;
            const auto a = an::analyze_mix(audio, kSr);
            const auto before = an::label_sections(an::segmentation_of(a.structure), a.structure.num_bars,
                                                   an::label_inputs_of(a), false);
            std::string row_b, row_a, diff;
            int c = 0;
            for (size_t i = 0; i < a.sections.size() && i < before.size(); ++i) {
                row_b += before[i].label.substr(0, 2) + an::group_name(before[i].group) + " ";
                row_a += a.sections[i].label.substr(0, 2) + an::group_name(a.sections[i].group) + " ";
                if (before[i].label != a.sections[i].label) {
                    ++c;
                    diff += " " + std::to_string(a.sections[i].start_bar) + ":" + before[i].label + "->" + a.sections[i].label;
                }
            }
            ++files;
            sections += (int) a.sections.size();
            changed += c;
            tracks_changed += c > 0 ? 1 : 0;
            std::printf("%s\n  before %s\n  after  %s\n  changed %d%s\n", juce::File(path).getFileName().toRawUTF8(),
                        row_b.c_str(), row_a.c_str(), c, diff.c_str());
            std::fflush(stdout);
        }
        std::printf("%d files, %d sections, %d relabelled, %d files changed\n", files, sections, changed, tracks_changed);
        return 0;
    }
    if (argc < 3) {
        std::fprintf(stderr, "usage: section_overlay --tempo <list.tsv> | --labels <list.tsv> [N] | <out_dir> <file> [<htdemucs.onnx>]\n");
        return 2;
    }

    const juce::File out_dir(juce::String::fromUTF8(argv[1])), file(juce::String::fromUTF8(argv[2]));
    out_dir.createDirectory();
    const auto audio = load(fmt, file, 0.0);
    if (audio.getNumSamples() == 0) { std::fprintf(stderr, "unreadable: %s\n", argv[2]); return 1; }
    auto a = an::analyze_mix(audio, kSr);
    std::printf("%s\n  %.1f BPM (conf %.2f), key %s, %d bars\n", file.getFileName().toRawUTF8(), a.tempo_bpm,
                a.tempo_confidence, a.key.c_str(), (int) a.structure.bar_times.size());
    print_sections("stage 1 (mix)", a, a.sections);

    if (argc >= 4) {
        const auto dir = out_dir.getChildFile(file.getFileNameWithoutExtension() + "_stems");
        const char* names[4] = { "vocals", "drums", "bass", "other" };
        std::array<juce::AudioBuffer<float>, 4> st;
        for (int k = 0; k < 4; ++k) st[(size_t) k] = load(fmt, dir.getChildFile(juce::String(names[k]) + ".wav"), 0.0);
        if (st[0].getNumSamples() == 0) {
            auto res = autoremix::dsp::separators::separate_demucs(audio, kSr, juce::File(juce::String::fromUTF8(argv[3])), {});
            if (!res.ok) { std::fprintf(stderr, "separation failed\n"); return 1; }
            st = { res.stems.vocals, res.stems.drums, res.stems.bass, res.stems.other };
            dir.createDirectory();
            juce::WavAudioFormat wav;
            for (int k = 0; k < 4; ++k) {
                const auto f = dir.getChildFile(juce::String(names[k]) + ".wav");
                f.deleteFile();
                std::unique_ptr<juce::OutputStream> os(f.createOutputStream().release());
                if (auto w = os ? wav.createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(kSr)
                                      .withNumChannels(2).withBitsPerSample(16)) : nullptr)
                    w->writeFromAudioSampleBuffer(st[(size_t) k], 0, st[(size_t) k].getNumSamples());
            }
        }
        an::refine_with_stems(a, st[0], st[1], st[2], st[3], kSr);
        print_sections("stage 2 (stems)", a, a.stem_sections);
    }

    // Overlay: the track at -6 dB plus a 150 ms tone at each stage-1 section start.
    juce::AudioBuffer<float> out(audio);
    out.applyGain(0.5f);
    constexpr double twoPi = 6.283185307179586476925286766559;
    const auto& bars = a.structure.bar_times;
    for (const auto& s : a.sections) {
        if (s.start_bar >= (int) bars.size()) continue;
        const int at = (int) (bars[(size_t) s.start_bar] * kSr), len = (int) (0.15 * kSr);
        const double hz = marker_hz(s.label);
        for (int i = 0; i < len && at + i < out.getNumSamples(); ++i) {
            const float x = (float) (0.35 * std::sin(twoPi * hz * i / kSr) * std::exp(-i / (0.05 * kSr)));
            for (int c = 0; c < out.getNumChannels(); ++c) out.addSample(c, at + i, x);
        }
    }
    const auto dst = out_dir.getChildFile(file.getFileNameWithoutExtension() + "_sections.wav");
    dst.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os(dst.createOutputStream().release());
    std::unique_ptr<juce::AudioFormatWriter> w;
    if (os)
        w = wav.createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(kSr)
                                        .withNumChannels(out.getNumChannels()).withBitsPerSample(16));
    if (!w) { std::fprintf(stderr, "cannot write %s\n", dst.getFullPathName().toRawUTF8()); return 1; }
    w->writeFromAudioSampleBuffer(out, 0, out.getNumSamples());
    return 0;
}
