// Job-level sample-rate handling (REVIEW R-10, R-11; plan 34.5-05).
// Lives in the plugin test target because NativeJobs.h pulls in the model
// downloader (juce::URL, which needs the curl-enabled JUCE build), which only
// the plugin's shared code links.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include "jobs/NativeJobs.h"
#include "SignalFactory.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <memory>

using namespace autoremix::test;
namespace an = autoremix::dsp::analysis;

namespace {

/** Fresh empty directory under the system temp dir for one test. */
juce::File scratch_dir(const juce::String& name)
{
    auto d = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("autoremix_tests")
                 .getChildFile(name);
    d.deleteRecursively();
    d.createDirectory();
    return d;
}

bool write_wav(const juce::File& f, const juce::AudioBuffer<float>& buf, double sr)
{
    f.deleteFile();
    auto os = f.createOutputStream();
    if (!os) return false;
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w(
        wav.createWriterFor(os.get(), sr, (unsigned) buf.getNumChannels(), 24, {}, 0));
    if (!w) return false;
    os.release();
    return w->writeFromAudioSampleBuffer(buf, 0, buf.getNumSamples());
}

std::pair<juce::AudioBuffer<float>, double> read_wav(juce::AudioFormatManager& fmt,
                                                     const juce::File& f)
{
    std::unique_ptr<juce::AudioFormatReader> r(fmt.createReaderFor(f));
    if (!r) return { {}, 0.0 };
    juce::AudioBuffer<float> b((int) r->numChannels, (int) r->lengthInSamples);
    r->read(&b, 0, (int) r->lengthInSamples, 0, true, true);
    return { std::move(b), r->sampleRate };
}

std::unordered_map<std::string, float> only(const std::string& stem)
{
    std::unordered_map<std::string, float> g{
        { "vocals", 0.0f }, { "drums", 0.0f }, { "bass", 0.0f }, { "other", 0.0f } };
    if (!stem.empty()) g[stem] = 1.0f;
    return g;
}

const std::unordered_map<std::string, float> kMute = only("");

} // namespace

// ── AC-4 (R-10): mixed sample rates in run_mashup (R-10) ───────────────────────────

TEST_CASE("R-10: a 48 kHz B mixed with a 44.1 kHz A keeps its pitch and tempo",
          "[mashup][R-10]")
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("r10");

    auto make = [&](const juce::String& tag, double sr) {
        autoremix::StemPaths sp;
        const auto drums = dir.getChildFile(tag + "_drums.wav");
        const auto other = dir.getChildFile(tag + "_other.wav");
        const auto quiet = dir.getChildFile(tag + "_silent.wav");
        REQUIRE(write_wav(drums, drum_pattern(120.0, 10.0, sr), sr));
        REQUIRE(write_wav(other, sine(440.0, 10.0, sr, 0.3f), sr));
        REQUIRE(write_wav(quiet, silence(10.0, sr), sr));
        sp.vocals = quiet.getFullPathName().toStdString();
        sp.drums  = drums.getFullPathName().toStdString();
        sp.bass   = quiet.getFullPathName().toStdString();
        sp.other  = other.getFullPathName().toStdString();
        return sp;
    };
    const auto sa = make("a", 44100.0);
    const auto sb = make("b", 48000.0);

    autoremix::MashupParams p;
    p.file_a = dir.getChildFile("a.wav").getFullPathName().toStdString();
    p.file_b = dir.getChildFile("b.wav").getFullPathName().toStdString();
    autoremix::jobs::CancelToken cancel;

    p.stem_gains_a = kMute;
    p.stem_gains_b = only("other");
    const auto r_tone = autoremix::jobs::run_mashup(fmt, sa, sb, p, cancel);
    REQUIRE(r_tone.success);
    const auto [tone, tone_sr] = read_wav(fmt, juce::File(juce::String(r_tone.output_path.string())));
    CHECK(tone_sr == 44100.0);
    const double f = tone_hz(tone, tone_sr, 1.0, 8.0);
    INFO("B tone " << f << " Hz (" << cents(f, 440.0) << " cents)");
    CHECK(std::abs(cents(f, 440.0)) < 5.0);

    p.stem_gains_b = only("drums");
    const auto r_drums = autoremix::jobs::run_mashup(fmt, sa, sb, p, cancel);
    REQUIRE(r_drums.success);
    const auto [drums, drums_sr] = read_wav(fmt, juce::File(juce::String(r_drums.output_path.string())));
    const double bpm = an::estimate_tempo(drums, drums_sr).bpm;
    INFO("B drums " << bpm << " BPM, " << drums.getNumSamples() / drums_sr << " s");
    CHECK(std::abs(bpm - 120.0) <= 1.0);
    CHECK(std::abs(drums.getNumSamples() / drums_sr - 10.0) <= 0.1);
}


// ── AC-5 (R-11): Demucs path accepts any rate ──────────────────────────────

TEST_CASE("R-11: a 48 kHz file goes through Demucs at 44.1 kHz and comes back at 48 kHz",
          "[separate][R-11]")
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("r11");
    const auto in  = dir.getChildFile("in48k.wav");
    const double sr = 48000.0;
    const auto src = sine(1000.0, 3.0, sr);
    REQUIRE(write_wav(in, src, sr));

    int seen_len = -1;
    // Fake model: everything goes to "vocals", the other stems are silent.
    autoremix::jobs::DemucsStep fake = [&seen_len](const juce::AudioBuffer<float>& a,
                                                   const autoremix::jobs::CancelToken&,
                                                   const autoremix::jobs::JobEvents&) {
        seen_len = a.getNumSamples();
        autoremix::dsp::separators::DemucsResult r;
        r.ok = true;
        r.stems.vocals.makeCopyOf(a);
        for (auto* b : { &r.stems.drums, &r.stems.bass, &r.stems.other }) {
            b->setSize(a.getNumChannels(), a.getNumSamples());
            b->clear();
        }
        return r;
    };

    juce::String last_status;
    autoremix::jobs::JobEvents ev;
    ev.status = [&last_status](const juce::String& s) { last_status = s; };
    autoremix::jobs::CancelToken cancel;
    const auto stems = autoremix::jobs::separate(
        fmt, in.getFullPathName().toStdString(),
        dir.getChildFile("stems").getFullPathName().toStdString(), "demucs", cancel, ev, fake);

    INFO("last status: " << last_status);
    REQUIRE(seen_len >= 0);
    CHECK(seen_len == (int) std::llround(src.getNumSamples() * 44100.0 / sr));
    REQUIRE(!stems.vocals.empty());

    for (const auto& p : { stems.vocals, stems.drums, stems.bass, stems.other }) {
        const auto [b, bsr] = read_wav(fmt, juce::File(juce::String(p.string())));
        CHECK(bsr == sr);
        CHECK(std::abs(b.getNumSamples() - src.getNumSamples()) <= 1);
    }
    const auto [v, vsr] = read_wav(fmt, juce::File(juce::String(stems.vocals.string())));
    const double f = tone_hz(v, vsr, 0.25, 2.75);
    INFO("vocals tone " << f << " Hz");
    CHECK(std::abs(cents(f, 1000.0)) < 1.0);
}
