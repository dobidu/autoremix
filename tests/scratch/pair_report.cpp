// Compatibility check on real music (plan 36-01). Not a test.
//   pair_report <out_dir> <list.tsv>
//       list.tsv: one pair per line, "A<TAB>B" (paths). Each file gets a stage-1
//       analysis (cached as JSON in <out_dir>), then the pair's score, the five
//       terms with their reasons, the key shift, tempo ratio, roles and gain.

#include "dsp/NativeCompatibility.h"
#include "dsp/NativeResample.h"
#include "dsp/NativeTrackAnalysis.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <string>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

namespace an = autoremix::dsp::analysis;
namespace cp = autoremix::dsp::compat;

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

/** Stage-1 analysis of `path`, from <out_dir>/<hash>.json when present. */
std::optional<an::TrackAnalysis> analysis_of(juce::AudioFormatManager& fmt, const juce::File& out_dir,
                                             const std::string& path)
{
    const auto cache = out_dir.getChildFile(juce::String::toHexString(juce::String(path).hashCode64()) + ".json");
    if (cache.existsAsFile()) {
        auto j = nlohmann::json::parse(cache.loadFileAsString().toStdString(), nullptr, false);
        if (!j.is_discarded())
            if (auto a = an::from_json(j)) return a;
    }
    const auto buf = load(fmt, juce::File(juce::String(path)));
    if (buf.getNumSamples() == 0) return std::nullopt;
    const auto t0 = std::chrono::steady_clock::now();
    auto a = an::analyze_mix(buf, kSr);
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  analysed %s: %.1f s of audio in %.2f s\n",
                juce::File(juce::String(path)).getFileName().toRawUTF8(), buf.getNumSamples() / kSr, sec);
    cache.replaceWithText(juce::String(an::to_json(a).dump()));
    return a;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 3) {
        std::fprintf(stderr, "usage: pair_report <out_dir> <list.tsv>\n");
        return 2;
    }
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const juce::File out_dir(juce::File::getCurrentWorkingDirectory().getChildFile(argv[1]));
    out_dir.createDirectory();

    std::ifstream in(argv[2]);
    std::string line;
    int pairs = 0, bad = 0;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        const auto tab = line.find('\t');
        if (tab == std::string::npos) continue;
        const std::string pa = line.substr(0, tab), pb = line.substr(tab + 1);
        const auto a = analysis_of(fmt, out_dir, pa);
        const auto b = analysis_of(fmt, out_dir, pb);
        const auto na = juce::File(juce::String(pa)).getFileNameWithoutExtension();
        const auto nb = juce::File(juce::String(pb)).getFileNameWithoutExtension();
        std::printf("\n%s  x  %s\n", na.toRawUTF8(), nb.toRawUTF8());
        if (!a || !b) { std::printf("  unreadable\n"); ++bad; continue; }
        ++pairs;
        std::printf("  A: %.1f BPM, %s, %zu sections | B: %.1f BPM, %s, %zu sections\n", a->tempo_bpm,
                    a->key.c_str(), a->sections.size(), b->tempo_bpm, b->key.c_str(), b->sections.size());
        const auto c = cp::compatibility(*a, *b);
        bool finite = std::isfinite(c.score) && std::isfinite(c.gain_db);
        std::printf("  score %.3f\n", c.score);
        for (const auto& t : c.terms) {
            finite = finite && std::isfinite(t.value);
            std::printf("    %-15s %.2f  (w %.2f)  %s\n", t.name.c_str(), t.value, t.weight, t.reason.c_str());
        }
        std::printf("  key shift %+d (%s)  tempo ratio %.3f -> %.1f BPM, stretch %.1f %%\n", c.key.semitones,
                    c.key.relation.c_str(), c.tempo.ratio, c.tempo.effective_bpm,
                    100.0 * (std::exp(c.tempo.stretch) - 1.0));
        std::printf("  roles: %s (confidence %.2f)\n", c.roles.a_vocal ? "A vocal over B" : "B vocal over A",
                    c.roles.confidence);
        std::printf("  gain for B %+.1f dB: %s\n", c.gain_db, c.gain_reason.c_str());
        if (!finite) { std::printf("  NOT FINITE\n"); ++bad; }
    }
    std::printf("\n%d pairs, %d problems\n", pairs, bad);
    return bad == 0 ? 0 : 1;
}
