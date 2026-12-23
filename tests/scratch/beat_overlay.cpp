// tests/scratch/beat_overlay.cpp — listening check for the rhythm analysis
// (plan 35-02). Not a test: writes WAVs for a person to listen to.
//
// Usage:
//   beat_overlay <out_dir> <htdemucs.onnx | -> <audio file>...
//
// For each file (first 120 s, at 44.1 kHz):
//   <name>_stage1.wav  the track with a click on every beat, a high accent on bar 1
//   <name>_stage2.wav  the same with bar 1 as the Demucs drums and bass stems see it
//                      (skipped when the model is "-")
// and one line of numbers per file on stdout.

#include <algorithm>
#include <cstdio>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include "dsp/NativeTrackAnalysis.h"
#include "dsp/NativeDemucsSeparator.h"
#include "dsp/NativeResample.h"

namespace an = autoremix::dsp::analysis;

namespace {

constexpr double kSr = 44100.0;
constexpr double kSeconds = 120.0;

juce::AudioBuffer<float> load(juce::AudioFormatManager& fmt, const juce::File& f)
{
    std::unique_ptr<juce::AudioFormatReader> r(fmt.createReaderFor(f));
    if (!r) return {};
    const int n = (int) std::min<juce::int64>(r->lengthInSamples, (juce::int64) (kSeconds * r->sampleRate));
    juce::AudioBuffer<float> b(2, n);
    b.clear();
    r->read(&b, 0, n, 0, true, true);
    if (r->numChannels == 1) b.copyFrom(1, 0, b, 0, 0, n);
    if (std::abs(r->sampleRate - kSr) > 0.5) return autoremix::dsp::resample(b, r->sampleRate, kSr);
    return b;
}

void click(juce::AudioBuffer<float>& b, double t, double hz, float amp)
{
    const int at = (int) std::lround(t * kSr), len = (int) (0.030 * kSr);
    for (int i = 0; i < len && at + i < b.getNumSamples(); ++i) {
        const float v = amp * std::exp(-(float) i / (float) (0.008 * kSr))
                      * (float) std::sin(2.0 * juce::MathConstants<double>::pi * hz * i / kSr);
        for (int c = 0; c < b.getNumChannels(); ++c) b.addSample(c, at + i, v);
    }
}

bool write(const juce::File& f, const juce::AudioBuffer<float>& track, const an::SongStructure& s)
{
    juce::AudioBuffer<float> out(track);
    out.applyGain(0.5f);
    for (double t : s.beat_times) click(out, t, 1500.0, 0.25f);
    for (double t : s.bar_times)  click(out, t, 3000.0, 0.45f);
    f.deleteFile();
    std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
    if (!os) return false;
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.get(), kSr, 2, 16, {}, 0));
    if (!w) return false;
    os.release();
    return w->writeFromAudioSampleBuffer(out, 0, out.getNumSamples());
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <out_dir> <htdemucs.onnx | -> <audio>...\n", argv[0]);
        return 2;
    }
    const juce::File out_dir { juce::String(argv[1]) };
    out_dir.createDirectory();
    const juce::String model_arg(argv[2]);
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();

    std::printf("%-40s %7s %5s %7s %5s %5s %6s %6s %s\n", "file", "bpm", "conf", "alt", "meter", "mconf",
                "db1", "db2", "bar1 moved");
    for (int i = 3; i < argc; ++i) {
        const juce::File in { juce::String::fromUTF8(argv[i]) };
        const auto mix = load(fmt, in);
        if (mix.getNumSamples() == 0) { std::printf("%s: unreadable\n", argv[i]); continue; }
        auto a = an::analyze_mix(mix, kSr);
        const auto name = in.getFileNameWithoutExtension().substring(0, 40);
        write(out_dir.getChildFile(name + "_stage1.wav"), mix, a.structure);
        const double db1 = a.downbeat_confidence;
        const double bar1 = a.structure.bar_times.empty() ? -1.0 : a.structure.bar_times[0];

        double db2 = -1.0;
        bool moved = false;
        if (model_arg != "-") {
            auto res = autoremix::dsp::separators::separate_demucs(mix, kSr, juce::File(model_arg), {});
            if (res.ok) {
                an::refine_with_stems(a, res.stems.drums, res.stems.bass, kSr);
                db2 = a.stem_downbeat_confidence;
                moved = a.stem_downbeat_sec >= 0.0 && std::abs(a.stem_downbeat_sec - bar1) > 0.01;
                // Bars on the stems' bar 1, for listening (the analysis keeps the mix's).
                auto s2 = a.structure;
                if (a.stem_downbeat_sec >= 0.0) {
                    const auto& b = s2.beat_times;
                    const int phase = (int) (std::find(b.begin(), b.end(), a.stem_downbeat_sec) - b.begin());
                    s2.bar_times = an::bars_from(b, a.beats_per_bar, phase);
                }
                write(out_dir.getChildFile(name + "_stage2.wav"), mix, s2);
            } else {
                std::fprintf(stderr, "%s: demucs failed: %s\n", argv[i], res.error.toRawUTF8());
            }
        }
        std::printf("%-40s %7.2f %5.2f %7.2f %5d %5.2f %6.2f %6.2f %s\n", name.toRawUTF8(), a.tempo_bpm,
                    a.tempo_confidence, a.tempo_alt_bpm, a.beats_per_bar, a.meter_confidence, db1, db2,
                    moved ? "yes" : "no");
        std::fflush(stdout);
    }
    return 0;
}
