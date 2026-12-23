// tests/scratch/key_eval.cpp — key accuracy on real music (plan 35-03). Not a test.
//
// Usage:
//   key_eval <list.tsv> [<htdemucs.onnx> <n_stems>]
//   key_eval --time <audio file>
//
// list.tsv: one "<audio path>\t<reference key>" per line. The reference is a
// key name ("Am", "F#") or wheel notation ("8A" = A minor, "8B" = C major; the
// number counts fifths), optionally base64-encoded JSON with a "key" field.
// References from tags are another program's estimates, not ground truth.
//
// For each file (first 120 s at 44.1 kHz) every estimator variant is scored
// with the MIREX weighted score (same 1, fifth 0.5, relative 0.3, parallel 0.2).
// With a model, the first <n_stems> files are also separated and the key of
// vocals + other + bass (stage 2) is scored against the same reference.
// --time: wall time of analyze_mix on the whole file.

#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>
#include <nlohmann/json.hpp>

#include "dsp/NativeTrackAnalysis.h"
#include "dsp/NativeDemucsSeparator.h"
#include "dsp/NativeResample.h"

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

/** Reference tag → key name ("" if not understood). */
std::string reference_key(std::string tag)
{
    while (!tag.empty() && (tag.back() == '\r' || tag.back() == ' ')) tag.pop_back();
    if (tag.size() > 8 && tag.find('{') == std::string::npos) {           // base64 JSON?
        juce::MemoryOutputStream out;
        if (juce::Base64::convertFromBase64(out, tag)) {
            const auto text = out.toString().toStdString();
            const auto j = nlohmann::json::parse(text, nullptr, false);
            if (j.is_object() && j.contains("key") && j["key"].is_string()) tag = j["key"].get<std::string>();
        }
    }
    if (tag.empty()) return {};
    const char last = (char) std::toupper((unsigned char) tag.back());
    if ((last == 'A' || last == 'B') && std::isdigit((unsigned char) tag[0])) {
        const int n = std::atoi(tag.c_str());
        if (n < 1 || n > 12) return {};
        const int major_root = ((7 * (n - 8)) % 12 + 12) % 12;
        if (last == 'B') return an::kNoteNames[(size_t) major_root];
        return std::string(an::kNoteNames[(size_t) ((major_root + 9) % 12)]) + "m";
    }
    int root = 0; bool minor = false;
    if (an::parse_key(tag, root, minor))
        return std::string(an::kNoteNames[(size_t) root]) + (minor ? "m" : "");
    return {};
}

double mirex(const std::string& est, const std::string& ref)
{
    int re = 0, rr = 0; bool me = false, mr = false;
    if (!an::parse_key(est, re, me) || !an::parse_key(ref, rr, mr)) return 0.0;
    if (re == rr && me == mr) return 1.0;
    if (me == mr && ((re - rr + 12) % 12 == 7 || (rr - re + 12) % 12 == 7)) return 0.5;
    if (me != mr && an::wheel_of(est).number == an::wheel_of(ref).number) return 0.3;
    if (me != mr && re == rr) return 0.2;
    return 0.0;
}

struct Variant { const char* name; an::KeyOptions o; };

std::vector<Variant> variants()
{
    using P = an::KeyProfile;
    auto v = [](P p, bool h, bool t, double b, int m = 17) {
        an::KeyOptions o; o.profile = p; o.harmonic_only = h; o.tuning = t; o.bass_weight = b; o.median_frames = m; return o; };
    return {
        { "today(K,mix)",   v(P::krumhansl, false, false, 1.0) },
        { "K",              v(P::krumhansl, true, true, 1.0) },
        { "T",              v(P::temperley, true, true, 1.0) },
        { "E",              v(P::electronic, true, true, 1.0) },
        { "K,no-hpss",      v(P::krumhansl, false, true, 1.0) },
        { "T,no-hpss",      v(P::temperley, false, true, 1.0) },
        { "E,no-hpss",      v(P::electronic, false, true, 1.0) },
        { "E,no-hpss,no-tune", v(P::electronic, false, false, 1.0) },
        { "E,no-hpss,bass2", v(P::electronic, false, true, 2.0) },
        { "E,no-hpss,bass.5", v(P::electronic, false, true, 0.5) },
        { "E,median5",      v(P::electronic, true, true, 1.0, 5) },
        { "E,median9",      v(P::electronic, true, true, 1.0, 9) },
    };
}

} // namespace

int main(int argc, char** argv)
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();

    if (argc == 3 && std::string(argv[1]) == "--time") {
        const auto audio = load(fmt, juce::File(juce::String::fromUTF8(argv[2])), 0.0);
        auto secs = [](auto&& fn) {
            const auto t0 = std::chrono::steady_clock::now();
            fn();
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        };
        an::TrackAnalysis a;
        const double total = secs([&] { a = an::analyze_mix(audio, kSr); });
        juce::AudioBuffer<float> mono(1, audio.getNumSamples());
        mono.copyFrom(0, 0, audio, 0, 0, audio.getNumSamples());
        mono.applyGain(0.5f);
        mono.addFrom(0, 0, audio, 1, 0, audio.getNumSamples(), 0.5f);
        const auto bars = a.structure.bar_times;
        const double key_now = secs([&] { an::estimate_key(mono, kSr); });
        const double key_old = secs([&] { an::estimate_key(mono, kSr, variants()[0].o); });
        const double curves = secs([&] {
            an::balance_and_percussive(mono, kSr, bars);
            an::energy_curve(audio, kSr, bars);
        });
        const double structure = secs([&] {                            // 35-04 sections
            const auto seg = an::segment(an::structure_features(an::to_mono(mono), kSr, bars), 0);
            an::label_sections(seg, (int) bars.size(), an::label_inputs_of(a));
        });
        const double before = total - key_now + key_old - curves - structure;   // the 35-02 analysis
        std::printf("%.1f s of audio: analyze_mix %.2f s; key %.2f s (35-02 key %.2f s); curves %.2f s; "
                    "structure %.2f s; 35-02 equivalent %.2f s; ratio %.2f; vs 35-03 %.2f (key %s, %d bars, %d sections)\n",
                    audio.getNumSamples() / kSr, total, key_now, key_old, curves, structure, before, total / before,
                    total / (total - structure), a.key.c_str(), (int) bars.size(), (int) a.sections.size());
        return 0;
    }
    if (argc < 2) { std::fprintf(stderr, "usage: key_eval <list.tsv> [<model.onnx> <n_stems>] | --time <file>\n"); return 2; }

    const std::string model = argc >= 4 ? argv[2] : "";
    const int n_stems = argc >= 4 ? std::atoi(argv[3]) : 0;
    const auto vs = variants();
    std::vector<double> total(vs.size(), 0.0);
    std::map<std::string, std::vector<double>> stem_total;   // variant → [stage1 on subset, stage2]
    int files = 0, stem_files = 0;

    std::ifstream in(argv[1]);
    std::string line;
    while (std::getline(in, line)) {
        const auto tab = line.find('\t');
        if (tab == std::string::npos) continue;
        const auto path = line.substr(0, tab);
        const auto ref = reference_key(line.substr(tab + 1));
        if (ref.empty()) { std::fprintf(stderr, "skip (no reference): %s\n", path.c_str()); continue; }
        const auto audio = load(fmt, juce::File(path), 120.0);
        if (audio.getNumSamples() < (int) (20 * kSr)) { std::fprintf(stderr, "skip (short/unreadable): %s\n", path.c_str()); continue; }
        ++files;
        std::printf("%-4s", ref.c_str());
        std::vector<std::string> est(vs.size());
        for (size_t i = 0; i < vs.size(); ++i) {
            est[i] = an::estimate_key(audio, kSr, vs[i].o).key;
            total[i] += mirex(est[i], ref);
            std::printf(" %-4s", est[i].c_str());
        }
        if (!model.empty() && stem_files < n_stems) {
            // Stems: vocals + other + bass, cached as <list dir>/stems/<line>.wav (the Demucs run is slow).
            const auto cache = juce::File(argv[1]).getParentDirectory().getChildFile("stems")
                                   .getChildFile(juce::String(files) + ".wav");
            juce::AudioBuffer<float> tonal;
            if (cache.existsAsFile()) tonal = load(fmt, cache, 0.0);
            if (tonal.getNumSamples() == 0) {
                auto res = autoremix::dsp::separators::separate_demucs(audio, kSr, juce::File(model), {});
                if (res.ok) {
                    const int n = res.stems.vocals.getNumSamples();
                    tonal.setSize(2, n);
                    for (int c = 0; c < 2; ++c) {
                        tonal.copyFrom(c, 0, res.stems.vocals, c, 0, n);
                        tonal.addFrom(c, 0, res.stems.other, c, 0, n);
                        tonal.addFrom(c, 0, res.stems.bass, c, 0, n);
                    }
                    cache.getParentDirectory().createDirectory();
                    juce::WavAudioFormat wav;
                    cache.deleteFile();
                    if (auto os = std::unique_ptr<juce::FileOutputStream>(cache.createOutputStream())) {
                        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.get(), kSr, 2, 32, {}, 0));
                        if (w) { os.release(); w->writeFromAudioSampleBuffer(tonal, 0, n); }
                    }
                }
            }
            if (tonal.getNumSamples() > 0) {
                ++stem_files;
                std::printf("  |");
                for (size_t i = 0; i < vs.size(); ++i) {
                    const auto k2 = an::estimate_key(tonal, kSr, vs[i].o).key;
                    auto& t = stem_total[vs[i].name];
                    t.resize(2, 0.0);
                    t[0] += mirex(est[i], ref);
                    t[1] += mirex(k2, ref);
                    if (i == 6) std::printf(" %-4s", k2.c_str());
                }
            }
        }
        std::printf("  %s\n", juce::File(path).getFileName().toRawUTF8());
        std::fflush(stdout);
    }

    std::printf("\n%d files. MIREX weighted score (mean):\n", files);
    for (size_t i = 0; i < vs.size(); ++i)
        std::printf("  %-14s %.3f\n", vs[i].name, files ? total[i] / files : 0.0);
    if (stem_files) {
        std::printf("\nStage 2 on %d files (stage 1 on the same files -> stems: vocals+other+bass):\n", stem_files);
        for (const auto& [name, t] : stem_total)
            std::printf("  %-14s %.3f -> %.3f\n", name.c_str(), t[0] / stem_files, t[1] / stem_files);
    }
    return 0;
}
