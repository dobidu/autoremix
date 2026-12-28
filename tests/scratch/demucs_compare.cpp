// fp32 vs reduced-precision Demucs models on real music (plan 37-04). Not a test.
//   demucs_compare [--write <dir>] <ref.onnx> <test.onnx>[,<test2.onnx>...] <audio file>...
// Takes 30 s from the middle of each file (resampled to 44.1 kHz), separates it
// with every model through the plugin's separator, and prints, per stem, the
// difference to the reference model's stem (difference energy relative to the
// reference stem, dB) and the separation times. Prints a one-line verdict per
// test model: worst stem and time ratio. --write saves every model's stems as
// 24-bit WAV: <dir>/<file> - <model> - <stem>.wav (for listening).

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include "dsp/NativeDemucsSeparator.h"
#include "dsp/NativeResample.h"

namespace sep = autoremix::dsp::separators;

namespace {

constexpr double kSr = 44100.0;

juce::AudioBuffer<float> middle_30s(juce::AudioFormatManager& fmt, const juce::File& f)
{
    juce::AudioBuffer<float> out;
    std::unique_ptr<juce::AudioFormatReader> r(fmt.createReaderFor(f));
    if (!r) return out;
    const double sr = r->sampleRate;
    const auto len = (juce::int64) (30.0 * sr);
    const auto start = std::max<juce::int64>(0, (r->lengthInSamples - len) / 2);
    juce::AudioBuffer<float> buf(2, (int) std::min(len, r->lengthInSamples));
    r->read(&buf, 0, buf.getNumSamples(), start, true, true);
    if (r->numChannels == 1) buf.copyFrom(1, 0, buf, 0, 0, buf.getNumSamples());
    return autoremix::dsp::resample(buf, sr, kSr);
}

double diff_db(const juce::AudioBuffer<float>& ref, const juce::AudioBuffer<float>& x)
{
    double e = 0.0, r = 0.0;
    const int n = std::min(ref.getNumSamples(), x.getNumSamples());
    for (int c = 0; c < std::min(ref.getNumChannels(), x.getNumChannels()); ++c)
        for (int i = 0; i < n; ++i) {
            const double d = (double) x.getSample(c, i) - ref.getSample(c, i);
            e += d * d;
            r += (double) ref.getSample(c, i) * ref.getSample(c, i);
        }
    if (ref.getNumSamples() != x.getNumSamples()) return 999.0;
    return 10.0 * std::log10(e / (r + 1e-30) + 1e-30);
}

struct Run { sep::DemucsResult res; double seconds = 0.0; };

Run separate(const juce::AudioBuffer<float>& in, const juce::File& model)
{
    const auto t0 = std::chrono::steady_clock::now();
    Run r{ sep::separate_demucs(in, kSr, model, {}), 0.0 };
    r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return r;
}

std::array<const juce::AudioBuffer<float>*, 4> stems_of(const sep::NativeStems& s)
{
    return { &s.vocals, &s.drums, &s.bass, &s.other };
}

} // namespace

void write_stem(const juce::File& f, const juce::AudioBuffer<float>& b)
{
    f.deleteFile();
    std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
    if (!os) return;
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.get(), kSr, (unsigned) b.getNumChannels(), 24, {}, 0));
    if (!w) return;
    os.release();
    w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
}

void write_all(const juce::File& dir, const juce::File& src,
               const juce::File& model, const sep::NativeStems& s)
{
    if (dir == juce::File()) return;
    static const char* names[] = { "vocals", "drums", "bass", "other" };
    const auto st = stems_of(s);
    for (int k = 0; k < 4; ++k)
        write_stem(dir.getChildFile(src.getFileNameWithoutExtension() + " - " + model.getFileNameWithoutExtension()
                                         + " - " + names[k] + ".wav"), *st[(size_t) k]);
}

int main(int argc, char** argv)
{
    juce::File write_dir;
    if (argc > 2 && std::string(argv[1]) == "--write") {
        write_dir = juce::File(juce::String::fromUTF8(argv[2]));
        write_dir.createDirectory();
        argv += 2;
        argc -= 2;
    }
    if (argc < 4) {
        std::fprintf(stderr, "usage: demucs_compare [--write <dir>] <ref.onnx> <test.onnx>[,<test2.onnx>...] <audio>...\n");
        return 2;
    }
    const juce::File ref_model{ juce::String::fromUTF8(argv[1]) };
    std::vector<juce::File> tests;
    for (const auto& t : juce::StringArray::fromTokens(juce::String::fromUTF8(argv[2]), ",", ""))
        tests.emplace_back(t);
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();

    static const char* names[] = { "vocals", "drums", "bass", "other" };
    std::vector<double> worst(tests.size(), -999.0), t_ref(tests.size(), 0.0), t_test(tests.size(), 0.0);
    int bad = 0;
    for (int a = 3; a < argc; ++a) {
        const juce::File f{ juce::String::fromUTF8(argv[a]) };
        const auto in = middle_30s(fmt, f);
        if (in.getNumSamples() == 0) { std::fprintf(stderr, "cannot read %s\n", argv[a]); ++bad; continue; }
        const auto ref = separate(in, ref_model);
        if (!ref.res.ok) { std::fprintf(stderr, "ref failed: %s\n", ref.res.error.toRawUTF8()); return 3; }
        write_all(write_dir, f, ref_model, ref.res.stems);
        std::printf("%s\n  %-28s %6.1f s\n", f.getFileName().toRawUTF8(),
                    ref_model.getFileName().toRawUTF8(), ref.seconds);
        for (size_t k = 0; k < tests.size(); ++k) {
            const auto t = separate(in, tests[k]);
            if (!t.res.ok) { std::printf("  %s FAILED: %s\n", tests[k].getFileName().toRawUTF8(), t.res.error.toRawUTF8()); ++bad; continue; }
            write_all(write_dir, f, tests[k], t.res.stems);
            const auto rs = stems_of(ref.res.stems), ts = stems_of(t.res.stems);
            std::string line;
            for (int s = 0; s < 4; ++s) {
                const double d = diff_db(*rs[(size_t) s], *ts[(size_t) s]);
                worst[k] = std::max(worst[k], d);
                char buf[64];
                std::snprintf(buf, sizeof buf, " %s %7.1f dB", names[s], d);
                line += buf;
            }
            t_ref[k] += ref.seconds;
            t_test[k] += t.seconds;
            std::printf("  %-28s %6.1f s%s\n", tests[k].getFileName().toRawUTF8(), t.seconds, line.c_str());
        }
        std::fflush(stdout);
    }
    for (size_t k = 0; k < tests.size(); ++k)
        std::printf("VERDICT %s: worst stem %.1f dB, time ratio %.2f\n", tests[k].getFileName().toRawUTF8(),
                    worst[k], t_ref[k] > 0.0 ? t_test[k] / t_ref[k] : 0.0);
    return bad == 0 ? 0 : 1;
}
