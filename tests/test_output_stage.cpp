// Output stage and WAV writer (plan 37-01): true-peak ceiling and no hard
// clips (R-39), bit depth + TPDF dither (EX-02, R-41), markers (EX-03).

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include "dsp/NativeEffectChainEngine.h"
#include "dsp/NativeLoudness.h"
#include "dsp/NativeOutputStage.h"
#include "dsp/NativeWavWriter.h"
#include "SignalFactory.h"

#include <cmath>
#include <limits>
#include <string>
#include <vector>

using namespace autoremix::test;
namespace out = autoremix::dsp::output;
namespace wav = autoremix::dsp::wav;
namespace ld  = autoremix::dsp::loudness;

namespace {

constexpr double kSr = 44100.0;

juce::File temp_file(const juce::String& name)
{
    auto d = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("autoremix_tests")
                 .getChildFile("output_stage");
    d.createDirectory();
    auto f = d.getChildFile(name);
    f.deleteFile();
    return f;
}

double to_db(double lin) { return 20.0 * std::log10(std::max(lin, 1e-12)); }

/** fs/4 sine at 45°: samples sit at ±0.707 of the true peak. */
juce::AudioBuffer<float> intersample_sine(float sample_peak, int n)
{
    juce::AudioBuffer<float> b(2, n);
    const double a = sample_peak / std::sqrt(0.5);
    for (int i = 0; i < n; ++i) {
        const float v = (float) (a * std::sin(juce::MathConstants<double>::halfPi * i + juce::MathConstants<double>::pi / 4));
        b.setSample(0, i, v);
        b.setSample(1, i, v);
    }
    return b;
}

/** DFT power at bin k (coherent sine, no window). */
double bin_power(const std::vector<double>& x, int k)
{
    const double w = 2.0 * juce::MathConstants<double>::pi * k / (double) x.size();
    double re = 0.0, im = 0.0;
    for (size_t i = 0; i < x.size(); ++i) {
        re += x[i] * std::cos(w * (double) i);
        im -= x[i] * std::sin(w * (double) i);
    }
    return re * re + im * im;
}

std::unique_ptr<juce::AudioFormatReader> open(const juce::File& f)
{
    juce::WavAudioFormat w;
    return std::unique_ptr<juce::AudioFormatReader>(w.createReaderFor(f.createInputStream().release(), true));
}

} // namespace

// ── AC-1 ────────────────────────────────────────────────────────────────────

TEST_CASE("R-39: the output stage holds true peak at -1 dBTP", "[R-39][output]")
{
    auto hot = intersample_sine(0.99f, 44100);
    REQUIRE(to_db(ld::peaks(hot).second) > 2.0);
    const auto rep = out::finish_output(hot);
    const auto [sp, tp] = ld::peaks(hot);
    INFO("true peak " << to_db(tp) << " dBTP, gain " << rep.gain_db);
    CHECK(to_db(tp) <= -1.0 + 0.05);
    CHECK(to_db(tp) >= -1.0 - 0.3);
    CHECK(rep.gain_db < 0.0);

    auto quiet = sine(1000.0, 1.0, kSr, 0.3f);
    juce::AudioBuffer<float> ref;
    ref.makeCopyOf(quiet);
    const auto q = out::finish_output(quiet);
    CHECK(q.gain_db == 0.0);
    CHECK(audio_hash(quiet) == audio_hash(ref));
}

TEST_CASE("R-39: the output stage replaces non-finite samples", "[R-39][output]")
{
    auto b = sine(440.0, 0.5, kSr, 0.3f);
    b.setSample(0, 100, std::numeric_limits<float>::quiet_NaN());
    b.setSample(1, 200, std::numeric_limits<float>::infinity());
    const auto rep = out::finish_output(b);
    CHECK(rep.scrubbed == 2);
    bool finite = true;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < b.getNumSamples(); ++i) finite = finite && std::isfinite(b.getSample(c, i));
    CHECK(finite);
    CHECK(b.getSample(0, 100) == 0.0f);
}

TEST_CASE("R-39: delay and vinyl ops no longer clip at +-1", "[R-39][output]")
{
    namespace ed = autoremix::dsp::engines::detail;
    const auto hot = sine(220.0, 2.0, kSr, 2.0f);   // +6 dB
    for (const char* op : { "delay_pingpong", "delay_tape", "delay_reverse", "delay_dotted", "vinyl_sim" }) {
        autoremix::dsp::ops::OpParams p;
        p.delay_ms = 125.0;
        p.feedback = 0.3;
        const auto y = ed::dispatch_op(op, hot, kSr, p);
        INFO(op);
        REQUIRE(y.getNumSamples() > 0);
        CHECK(y.getMagnitude(0, 0, y.getNumSamples()) > 1.5f);
    }
}

// ── AC-2 ────────────────────────────────────────────────────────────────────

TEST_CASE("EX-02: 16-bit TPDF dither removes truncation harmonics", "[EX-02][output]")
{
    const int n = 65536, k = 1486;                       // bin-centred ~1 kHz
    std::vector<float> x((size_t) n);
    const double amp = std::pow(10.0, -80.0 / 20.0);
    for (int i = 0; i < n; ++i)
        x[(size_t) i] = (float) (amp * std::sin(2.0 * juce::MathConstants<double>::pi * k * i / n));

    auto run = [&](bool dither) {
        std::vector<int> q((size_t) n);
        wav::quantize(x.data(), q.data(), n, 16, 1234u, dither);
        std::vector<double> y((size_t) n);
        for (int i = 0; i < n; ++i) y[(size_t) i] = q[(size_t) i] / 2147483648.0;
        return y;
    };
    auto floor_of = [&](const std::vector<double>& y) {
        double s = 0.0;
        for (int b = 5000; b < 5200; ++b) s += bin_power(y, b);
        return s / 200.0;
    };

    const auto plain = run(false);
    const auto dith  = run(true);
    const double h3_plain = bin_power(plain, 3 * k), floor_plain = floor_of(plain);
    const double h3_dith  = bin_power(dith, 3 * k),  floor_dith  = floor_of(dith);
    INFO("plain H3/floor " << 10 * std::log10(h3_plain / std::max(floor_plain, 1e-30))
         << " dB; dithered " << 10 * std::log10(h3_dith / floor_dith) << " dB");
    CHECK(h3_plain > 10.0 * floor_plain);                 // truncation: H3 ≥ 10 dB over
    CHECK(h3_dith < std::pow(10.0, 0.8) * floor_dith);    // dithered: within the noise
    CHECK(bin_power(dith, k) > 100.0 * floor_dith);       // the tone itself survives

    // Error RMS: rounding Δ²/12 + TPDF Δ²/6 = Δ²/4 → Δ/2.
    const double lsb = 1.0 / 32768.0;
    double e2 = 0.0;
    for (int i = 0; i < n; ++i) e2 += std::pow(dith[(size_t) i] - x[(size_t) i], 2.0);
    const double rms = std::sqrt(e2 / n);
    INFO("noise " << to_db(rms) << " dB vs theory " << to_db(lsb / 2));
    CHECK(std::abs(to_db(rms) - to_db(lsb / 2.0)) < 1.5);

    // Deterministic.
    CHECK(run(true) == dith);
}

TEST_CASE("EX-02: formats on disk, deterministic bytes, 32-bit float bit-exact", "[EX-02][output]")
{
    auto b = pink_noise(1.0, kSr, 7u);
    b.applyGain(0.25f);
    struct Case { wav::Format f; int bits; bool fl; };
    for (const auto c : { Case{ wav::Format::pcm24, 24, false }, Case{ wav::Format::pcm16, 16, false },
                          Case{ wav::Format::float32, 32, true } }) {
        const auto f = temp_file(juce::String("fmt_") + wav::format_id(c.f) + ".wav");
        wav::WavOptions o;
        o.format = c.f;
        REQUIRE(wav::write(f, b, kSr, o));
        auto r = open(f);
        REQUIRE(r != nullptr);
        INFO(wav::format_id(c.f));
        CHECK((int) r->bitsPerSample == c.bits);
        CHECK(r->usesFloatingPointData == c.fl);
        CHECK((int) r->lengthInSamples == b.getNumSamples());
        if (c.fl) {
            juce::AudioBuffer<float> back(2, b.getNumSamples());
            r->read(&back, 0, b.getNumSamples(), 0, true, true);
            CHECK(audio_hash(back) == audio_hash(b));
        }
        r.reset();
        juce::MemoryBlock first;
        REQUIRE(f.loadFileAsData(first));
        REQUIRE(wav::write(f, b, kSr, o));
        juce::MemoryBlock second;
        REQUIRE(f.loadFileAsData(second));
        CHECK(first == second);
    }
    CHECK(wav::format_from_id("wav16") == wav::Format::pcm16);
    CHECK(wav::format_from_id("wav32f") == wav::Format::float32);
    CHECK(wav::format_from_id("wav24") == wav::Format::pcm24);
    CHECK(wav::format_from_id("bogus") == wav::Format::pcm24);
    CHECK(std::string(wav::format_label(wav::Format::pcm16)) == "WAV 16-bit");
    CHECK(std::string(wav::format_label(wav::Format::float32)) == "WAV 32-bit float");
}

// ── AC-3 ────────────────────────────────────────────────────────────────────

TEST_CASE("EX-03: cue points, labels, tempo and key read back from the WAV", "[EX-03][output]")
{
    const auto b = sine(440.0, 3.0, kSr, 0.3f);
    wav::WavOptions o;
    o.markers = { { "Intro", 0 }, { "Drop", 44100 }, { "Outro", 88200 } };
    o.tempo_bpm = 128.0;
    o.key = "Am";
    const auto f = temp_file("markers.wav");
    REQUIRE(wav::write(f, b, kSr, o));
    auto r = open(f);
    REQUIRE(r != nullptr);
    const auto& m = r->metadataValues;
    INFO(m.getDescription());
    CHECK(m.getValue("NumCuePoints", "") == "3");
    CHECK(m.getValue("Cue1Offset", "") == "44100");
    CHECK(m.getValue("Cue2Offset", "") == "88200");
    CHECK(m.getValue("NumCueLabels", "") == "3");
    juce::StringArray labels;
    for (int i = 0; i < 3; ++i) labels.add(m.getValue("CueLabel" + juce::String(i) + "Text", ""));
    CHECK(labels.contains("Intro"));
    CHECK(labels.contains("Drop"));
    CHECK(labels.contains("Outro"));
    CHECK(std::abs(m.getValue(juce::WavAudioFormat::acidTempo, "0").getDoubleValue() - 128.0) < 0.01);
    CHECK(m.getValue(juce::WavAudioFormat::acidRootNote, "") == "57");   // 48 + A
    const auto desc = m.getValue(juce::WavAudioFormat::bwavDescription, "");
    CHECK(desc.contains("128.0 BPM"));
    CHECK(desc.contains("A minor"));

    // Without markers / tempo / key: no cue chunk, no acid tempo.
    const auto g = temp_file("plain.wav");
    REQUIRE(wav::write(g, b, kSr, {}));
    auto r2 = open(g);
    REQUIRE(r2 != nullptr);
    CHECK(r2->metadataValues.getValue("NumCuePoints", "0") == "0");
}
