// Analysis correctness (REVIEW R-20..R-23, R-34, R-35; plan 34.5-04).
//
// Every signal is generated in code (tests/support/SignalFactory.h). Cases
// that fail on the code before the fix were recorded red first
// (notes/34.5-04-red.md).

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "dsp/NativeAnalysis.h"
#include "SignalFactory.h"

#include <algorithm>
#include <cmath>

using namespace autoremix::test;
namespace an = autoremix::dsp::analysis;

namespace {

/** Mono mix of a stereo test signal (the analysis entry points accept any
 *  channel count; tests feed both to keep the downmix path covered). */
bool octave_error(double got, double truth)
{
    return std::abs(got - truth * 0.5) < 2.0 || std::abs(got - truth * 2.0) < 2.0;
}

} // namespace

// ── Tempo ───────────────────────────────────────────────────────────────────

TEST_CASE("R-20/R-21: tempo of click tracks is within 0.5 BPM with no octave error",
          "[!shouldfail][analysis][tempo][R-20][R-21]")
{
    const double sr  = GENERATE(44100.0, 48000.0);
    const double bpm = GENERATE(70.0, 90.0, 120.0, 125.0, 128.0, 140.0, 174.0);
    const auto sig = click_track(bpm, 30.0, sr);
    const double got = an::detect_bpm(sig, sr);
    INFO("sr=" << sr << " truth=" << bpm << " got=" << got);
    CHECK_FALSE(octave_error(got, bpm));
    CHECK(std::abs(got - bpm) <= 0.5);
}

TEST_CASE("R-20/R-21: tempo of a drum pattern is within 0.5 BPM with no octave error",
          "[!shouldfail][analysis][tempo][R-20][R-21]")
{
    const double sr  = GENERATE(44100.0, 48000.0);
    const double bpm = GENERATE(70.0, 90.0, 120.0, 125.0, 128.0, 140.0, 174.0);
    const auto sig = drum_pattern(bpm, 30.0, sr);
    const double got = an::detect_bpm(sig, sr);
    INFO("sr=" << sr << " truth=" << bpm << " got=" << got);
    CHECK_FALSE(octave_error(got, bpm));
    CHECK(std::abs(got - bpm) <= 0.5);
}

TEST_CASE("R-22: silence has no tempo", "[!shouldfail][analysis][tempo][R-22]")
{
    const double sr = 44100.0;
    const auto sig = silence(10.0, sr);
    const double got = an::detect_bpm(sig, sr);
    INFO("got=" << got);
    CHECK(got != 200.0);
}

TEST_CASE("R-22: near-silent noise has no tempo", "[analysis][tempo][R-22]")
{
    const double sr = 44100.0;
    const auto sig = pink_noise(10.0, sr, 7u, 0.00003f);        // ≈ −90 dBFS
    const double got = an::detect_bpm(sig, sr);
    INFO("got=" << got);
    CHECK(got != 200.0);
}

// ── Beat grid ───────────────────────────────────────────────────────────────

TEST_CASE("R-21: the beat grid does not drift over 60 s", "[!shouldfail][analysis][beats][R-21]")
{
    const double sr = 44100.0, bpm = 120.0;
    const auto sig = click_track(bpm, 60.0, sr);
    const auto beats = an::detect_beats(sig, sr);
    REQUIRE(beats.size() >= 110);
    double worst = 0.0;
    for (double b : beats) {
        const double n = std::round(b * bpm / 60.0);
        const double truth = (double) click_position((int64_t) n, bpm, sr) / sr;
        worst = std::max(worst, std::abs(b - truth));
    }
    INFO("beats=" << beats.size() << " last=" << beats.back() << " worst error (s)=" << worst);
    CHECK(worst <= 0.012);
    CHECK(beats.back() >= 59.0);
}

// ── Loudness (EBU Tech 3341 minimum requirements, cases 1-5) ────────────────

namespace {

struct LoudnessCase { const char* name; std::vector<SineSegment> segs; double expected; };

std::vector<LoudnessCase> ebu3341_cases()
{
    return {
        { "case 1", { { -23.0, 20.0 } }, -23.0 },
        { "case 2", { { -33.0, 20.0 } }, -33.0 },
        { "case 3", { { -36.0, 10.0 }, { -23.0, 60.0 }, { -36.0, 10.0 } }, -23.0 },
        { "case 4", { { -72.0, 10.0 }, { -36.0, 10.0 }, { -23.0, 60.0 },
                      { -36.0, 10.0 }, { -72.0, 10.0 } }, -23.0 },
        { "case 5", { { -26.0, 20.0 }, { -20.0, 20.1 }, { -26.0, 20.0 } }, -23.0 },
    };
}

} // namespace

TEST_CASE("R-23/R-35: integrated loudness matches EBU Tech 3341 at 44.1/48/96 kHz",
          "[!shouldfail][analysis][loudness][R-23][R-35]")
{
    const double sr = GENERATE(44100.0, 48000.0, 96000.0);
    for (const auto& c : ebu3341_cases()) {
        const auto sig = sine_segments(c.segs, sr);
        const double got = an::integrated_loudness(sig, sr);
        INFO(c.name << " sr=" << sr << " expected=" << c.expected << " got=" << got);
        CHECK(std::abs(got - c.expected) <= 0.1);
    }
}

TEST_CASE("R-35: loudness does not depend on the sample rate", "[!shouldfail][analysis][loudness][R-35]")
{
    const auto a = sine_segments({ { -20.0, 10.0 } }, 44100.0);
    const auto b = sine_segments({ { -20.0, 10.0 } }, 48000.0);
    const double la = an::integrated_loudness(a, 44100.0);
    const double lb = an::integrated_loudness(b, 48000.0);
    INFO("44.1k=" << la << " 48k=" << lb);
    CHECK(std::abs(la - lb) <= 0.1);
}

TEST_CASE("R-23: normalize_lufs lands on its target", "[analysis][loudness][R-23]")
{
    const double sr = 48000.0;
    auto sig = sine_segments({ { -36.0, 10.0 }, { -23.0, 20.0 }, { -36.0, 10.0 } }, sr);
    sig.applyGain(0.5f);
    an::normalize_lufs(sig, sr, -14.0);
    const double got = an::integrated_loudness(sig, sr);
    INFO("got=" << got);
    CHECK(std::abs(got - -14.0) <= 0.2);
}

// ── Key ─────────────────────────────────────────────────────────────────────

TEST_CASE("R-34: relative keys need no shift", "[!shouldfail][analysis][key][R-34]")
{
    CHECK(an::semitone_delta("Am", "C") == 0);
    CHECK(an::semitone_delta("C", "Am") == 0);
    CHECK(an::semitone_delta("F#m", "A") == 0);
}

TEST_CASE("R-34: parallel keys use the root", "[!shouldfail][analysis][key][R-34]")
{
    CHECK(an::semitone_delta("C", "Cm") == 0);
    CHECK(an::semitone_delta("C", "D") == 2);
    CHECK(an::semitone_delta("C", "A#") == -2);
}

TEST_CASE("R-34: a low triad is recognised", "[!shouldfail][analysis][key][R-34]")
{
    const double sr = 44100.0;
    // C3-E3-G3 and A2-C3-E3: fundamentals below 370 Hz.
    const auto cmaj = triad({ 48, 52, 55 }, 8.0, sr);
    const auto amin = triad({ 45, 48, 52 }, 8.0, sr);
    const auto kc = an::detect_key(cmaj, sr);
    const auto ka = an::detect_key(amin, sr);
    INFO("C triad -> " << kc << ", Am triad -> " << ka);
    CHECK(kc == "C");
    CHECK(ka == "Am");
}

TEST_CASE("R-34: silence has no key", "[!shouldfail][analysis][key][R-34]")
{
    const double sr = 44100.0;
    const auto k = an::detect_key(silence(5.0, sr), sr);
    INFO("got=" << k);
    CHECK(k.empty());
}
