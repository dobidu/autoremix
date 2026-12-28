// Sample rate + mashup alignment (REVIEW R-08, R-09, R-10, R-11, R-26;
// plan 34.5-05).
//
// Every signal is generated in code (tests/support/SignalFactory.h). Cases
// that fail on the code before the fix were recorded red first
// (notes/34.5-05-red.md).

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "dsp/NativeResample.h"
#include "dsp/NativeAnalysis.h"
#include "dsp/NativeMashupEngine.h"
#include "dsp/NativeSampleEngine.h"
#include "SignalFactory.h"
#include "TestFiles.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <memory>

using namespace autoremix::test;
namespace an  = autoremix::dsp::analysis;
namespace eng = autoremix::dsp::engines;
namespace sep = autoremix::dsp::separators;

namespace {

std::unordered_map<std::string, float> only(const std::string& stem)
{
    std::unordered_map<std::string, float> g{
        { "vocals", 0.0f }, { "drums", 0.0f }, { "bass", 0.0f }, { "other", 0.0f } };
    if (!stem.empty()) g[stem] = 1.0f;
    return g;
}

const std::unordered_map<std::string, float> kMute = only("");

int expected_len(int n, double from, double to)
{
    return (int) std::llround((double) n * to / from);
}

} // namespace

// ── AC-1: resampler ─────────────────────────────────────────────────────────

TEST_CASE("Resample: length, pitch, level and phase are preserved",
          "[resample][R-10]")
{
    const auto [from, to] = GENERATE(std::pair{ 48000.0, 44100.0 }, std::pair{ 44100.0, 48000.0 },
                                     std::pair{ 96000.0, 44100.0 }, std::pair{ 44100.0, 96000.0 });
    const double hz = 1000.0;
    const auto in  = sine(hz, 2.0, from);
    const auto out = autoremix::dsp::resample(in, from, to);
    INFO(from << " -> " << to);

    const int want = expected_len(in.getNumSamples(), from, to);
    CHECK(std::abs(out.getNumSamples() - want) <= 1);
    CHECK(out.getNumChannels() == in.getNumChannels());

    REQUIRE(out.getNumSamples() > (int) to);
    const double f = tone_hz(out, to, 0.25, 1.75);
    INFO("pitch " << f << " Hz");
    CHECK(std::abs(cents(f, hz)) < 1.0);
    CHECK(std::abs(rms_db(out, to, 0.25, 1.75) - rms_db(in, from, 0.25, 1.75)) < 0.1);

    // Phase: compare with the ideal sine at the new rate (no latency offset).
    const auto ideal = sine(hz, 2.0, to);
    double err = 0.0, ref = 0.0;
    const int i0 = (int) (0.25 * to), i1 = (int) (1.75 * to);
    for (int i = i0; i < i1; ++i) {
        const double d = (double) out.getSample(0, i) - ideal.getSample(0, i);
        err += d * d;
        ref += (double) ideal.getSample(0, i) * ideal.getSample(0, i);
    }
    const double err_db = 10.0 * std::log10(err / ref + 1e-30);
    INFO("error vs ideal " << err_db << " dB");
    CHECK(err_db < -40.0);   // a 1-sample offset at 1 kHz is about -17 dB
}

TEST_CASE("Resample: content above the new Nyquist does not alias",
          "[resample][R-10]")
{
    const auto in  = sine(23000.0, 2.0, 48000.0);
    const auto out = autoremix::dsp::resample(in, 48000.0, 44100.0);
    const double drop = rms_db(in, 48000.0, 0.25, 1.75) - rms_db(out, 44100.0, 0.25, 1.75);
    INFO("attenuation " << drop << " dB");
    CHECK(drop >= 40.0);
}

TEST_CASE("Resample: equal rates return an identical copy", "[resample]")
{
    const auto in  = sine(440.0, 0.5, 44100.0);
    const auto out = autoremix::dsp::resample(in, 44100.0, 44100.0);
    REQUIRE(out.getNumSamples() == in.getNumSamples());
    for (int ch = 0; ch < in.getNumChannels(); ++ch)
        for (int i = 0; i < in.getNumSamples(); ++i)
            REQUIRE(out.getSample(ch, i) == in.getSample(ch, i));
}

// ── AC-2: mashup tempo direction (R-08) ─────────────────────────────────────

TEST_CASE("R-08: mashup stretches B to A's tempo, not away from it", "[mashup][R-08]")
{
    const double sr = 44100.0;
    sep::NativeStems a, b;
    a.drums = drum_pattern(120.0, 20.0, sr);
    b.drums = drum_pattern(100.0, 24.0, sr);   // 24 s at 100 BPM = 20 s at 120 BPM

    eng::MashupParams p;
    p.stem_gains_a = kMute;
    p.stem_gains_b = only("drums");
    const auto rb = eng::mashup(a, b, sr, p);
    REQUIRE(rb.buffer.getNumSamples() > 0);
    const double bpm_b = an::estimate_tempo(rb.buffer, sr).bpm;
    INFO("B after mashup: " << bpm_b << " BPM, " << rb.buffer.getNumSamples() / sr << " s");
    CHECK(std::abs(bpm_b - 120.0) <= 1.0);

    eng::MashupParams all;
    const auto r = eng::mashup(a, b, sr, all);
    INFO("mix length " << r.buffer.getNumSamples() / sr << " s");
    CHECK(std::abs(r.buffer.getNumSamples() / sr - 20.0) <= 0.2);
}

TEST_CASE("R-08: a target tempo moves both tracks to it", "[mashup][R-08]")
{
    const double sr = 44100.0;
    sep::NativeStems a, b;
    a.drums = drum_pattern(120.0, 20.0, sr);
    b.drums = drum_pattern(100.0, 20.0, sr);

    eng::MashupParams p;
    p.has_target_bpm = true;
    p.target_bpm     = 140.0f;

    p.stem_gains_a = only("drums");
    p.stem_gains_b = kMute;
    const double got_a = an::estimate_tempo(eng::mashup(a, b, sr, p).buffer, sr).bpm;

    p.stem_gains_a = kMute;
    p.stem_gains_b = only("drums");
    const double got_b = an::estimate_tempo(eng::mashup(a, b, sr, p).buffer, sr).bpm;

    INFO("A -> " << got_a << " BPM, B -> " << got_b << " BPM");
    CHECK(std::abs(got_a - 140.0) <= 1.0);
    CHECK(std::abs(got_b - 140.0) <= 1.0);
}

// ── AC-3: target key shifts both tracks (R-09) ──────────────────────────────

TEST_CASE("R-09: a target key shifts A as well as B", "[mashup][R-09]")
{
    const double sr = 44100.0;
    sep::NativeStems a, b;
    a.other = triad({ 60, 64, 67 }, 8.0, sr);   // C major
    b.other = triad({ 55, 59, 62 }, 8.0, sr);   // G major

    eng::MashupParams p;
    p.target_key = "D";

    p.stem_gains_a = only("other");
    p.stem_gains_b = kMute;
    const auto ka = an::estimate_key(eng::mashup(a, b, sr, p).buffer, sr).key;

    p.stem_gains_a = kMute;
    p.stem_gains_b = only("other");
    const auto kb = an::estimate_key(eng::mashup(a, b, sr, p).buffer, sr).key;

    INFO("A -> " << ka << ", B -> " << kb);
    CHECK(ka == "D");
    CHECK(kb == "D");
}

TEST_CASE("R-09: with no target key A keeps its key and B follows it", "[mashup][R-09]")
{
    const double sr = 44100.0;
    sep::NativeStems a, b;
    a.other = triad({ 60, 64, 67 }, 8.0, sr);   // C major
    b.other = triad({ 55, 59, 62 }, 8.0, sr);   // G major

    eng::MashupParams p;
    p.stem_gains_a = only("other");
    p.stem_gains_b = kMute;
    const auto ka = an::estimate_key(eng::mashup(a, b, sr, p).buffer, sr).key;

    p.stem_gains_a = kMute;
    p.stem_gains_b = only("other");
    const auto kb = an::estimate_key(eng::mashup(a, b, sr, p).buffer, sr).key;

    INFO("A -> " << ka << ", B -> " << kb);
    CHECK(ka == "C");
    CHECK(kb == "C");
}

// ── AC-6: samples honour rate and category (R-26) ───────────────────────────

TEST_CASE("R-26: a 48 kHz one-shot is resampled to the render rate and not stretched",
          "[samples][R-26]")
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("r26a");
    const auto f   = dir.getChildFile("riser.wav");
    REQUIRE(write_wav(f, sine(1000.0, 2.0, 48000.0), 48000.0));

    autoremix::dsp::samples::SampleEntry e;
    e.path         = f.getFullPathName();
    e.category     = "riser";
    e.bpm          = 90.0;
    e.duration_sec = 2.0;

    const auto buf = autoremix::dsp::samples::load_and_stretch_sample(e, 44100.0, 120.0, fmt);
    INFO("length " << buf.getNumSamples() << " samples");
    CHECK(std::abs(buf.getNumSamples() - 88200) <= 882);
    const double hz = tone_hz(buf, 44100.0, 0.25, 1.75);
    INFO("tone " << hz << " Hz");
    CHECK(std::abs(cents(hz, 1000.0)) < 5.0);
}

TEST_CASE("R-26: a loop with a known BPM is stretched; an unknown BPM is not",
          "[samples][R-26]")
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("r26b");
    const auto f   = dir.getChildFile("loop.wav");
    REQUIRE(write_wav(f, drum_pattern(90.0, 2.0, 44100.0), 44100.0));

    autoremix::dsp::samples::SampleEntry e;
    e.path         = f.getFullPathName();
    e.category     = "loop";
    e.bpm          = 90.0;
    e.duration_sec = 2.0;
    const auto stretched = autoremix::dsp::samples::load_and_stretch_sample(e, 44100.0, 120.0, fmt);
    INFO("stretched length " << stretched.getNumSamples());
    CHECK(std::abs(stretched.getNumSamples() - 66150) <= 662);

    e.bpm = 0.0;
    const auto plain = autoremix::dsp::samples::load_and_stretch_sample(e, 44100.0, 120.0, fmt);
    CHECK(plain.getNumSamples() == 88200);
}

// ── Plan 37-03 (EX-04): resampler measured against ~100 dB ──────────────────

namespace {

struct Fit { double amp = 0.0; double residual_db = 0.0; };

/** Least-squares sine fit at `hz` over [from, to) s of channel 0: amplitude
 *  and residual (everything else: noise, images, distortion) relative to the
 *  fitted tone, in dB. */
Fit fit_tone(const juce::AudioBuffer<float>& b, double sr, double hz, double from, double to)
{
    constexpr double twoPi = 6.283185307179586;
    const int i0 = (int) (from * sr), i1 = std::min(b.getNumSamples(), (int) (to * sr));
    double cc = 0, ss = 0, cs = 0, yc = 0, ys = 0;
    for (int i = i0; i < i1; ++i) {
        const double ph = twoPi * hz * (double) i / sr, c = std::cos(ph), s = std::sin(ph);
        const double y = b.getSample(0, i);
        cc += c * c; ss += s * s; cs += c * s; yc += y * c; ys += y * s;
    }
    const double det = cc * ss - cs * cs;
    const double a = (yc * ss - ys * cs) / det, d = (ys * cc - yc * cs) / det;
    double res = 0, fit = 0;
    for (int i = i0; i < i1; ++i) {
        const double ph = twoPi * hz * (double) i / sr;
        const double v = a * std::cos(ph) + d * std::sin(ph);
        const double e = b.getSample(0, i) - v;
        res += e * e;
        fit += v * v;
    }
    return { std::sqrt(a * a + d * d), 10.0 * std::log10(res / (fit + 1e-30) + 1e-30) };
}

} // namespace

TEST_CASE("EX-04: in-band tones are converted with <= -100 dB error and <= 0.01 dB ripple",
          "[resample][EX-04]")
{
    const auto [from, to] = GENERATE(std::pair{ 44100.0, 48000.0 }, std::pair{ 48000.0, 44100.0 },
                                     std::pair{ 96000.0, 44100.0 }, std::pair{ 22050.0, 44100.0 });
    const double nyq = 0.5 * std::min(from, to);
    for (double frac : { 0.05, 0.3, 0.6, 0.9 }) {
        const double hz = frac * nyq;
        const auto in  = sine(hz, 2.0, from, 0.5f, 1);
        const auto out = autoremix::dsp::resample(in, from, to);
        const auto f   = fit_tone(out, to, hz, 0.25, 1.75);
        const double gain_db = 20.0 * std::log10(f.amp / 0.5);
        INFO(from << " -> " << to << " at " << hz << " Hz: residual " << f.residual_db
                  << " dB, gain " << gain_db << " dB");
        CHECK(f.residual_db <= -100.0);       // noise, images, distortion
        CHECK(std::abs(gain_db) <= 0.01);     // passband ripple
    }
}

TEST_CASE("EX-04: tones above the new Nyquist are attenuated >= 100 dB",
          "[resample][EX-04]")
{
    const auto [from, to] = GENERATE(std::pair{ 48000.0, 44100.0 }, std::pair{ 96000.0, 44100.0 });
    const double new_nyq = 0.5 * to, old_nyq = 0.5 * from;
    for (double hz : { 1.06 * new_nyq, 0.5 * (1.06 * new_nyq + old_nyq), 0.98 * old_nyq }) {
        const auto in  = sine(hz, 2.0, from, 0.5f, 1);
        const auto out = autoremix::dsp::resample(in, from, to);
        const double drop = rms_db(in, from, 0.25, 1.75) - rms_db(out, to, 0.25, 1.75);
        INFO(from << " -> " << to << " at " << hz << " Hz: attenuation " << drop << " dB");
        CHECK(drop >= 100.0);
    }
}
