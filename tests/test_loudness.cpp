// Loudness beyond integrated loudness (plan 35-01, AN-01): short-term
// loudness (EBU Tech 3341), loudness range (EBU Tech 3342) and true peak
// (ITU-R BS.1770-4 Annex 2).

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "dsp/NativeLoudness.h"
#include "SignalFactory.h"

#include <cmath>

using namespace autoremix::test;
namespace L = autoremix::dsp::loudness;

TEST_CASE("AN-01: short-term loudness of a steady sine matches EBU Tech 3341", "[loudness][AN-01]")
{
    const double sr = GENERATE(44100.0, 48000.0);
    CAPTURE(sr);
    // Stereo 1 kHz at -23 dBFS reads -23 LUFS, also in every 3 s window.
    const auto sig = sine_segments({ { -23.0, 20.0 } }, sr);
    CHECK(std::abs(L::short_term_max(sig, sr) - -23.0) <= 0.1);
    for (double st : L::short_term_series(sig, sr))
        CHECK(std::abs(st - -23.0) <= 0.1);

    // The maximum follows the loud part of a quiet / loud / quiet signal.
    const auto steps = sine_segments({ { -36.0, 10.0 }, { -20.0, 10.0 }, { -36.0, 10.0 } }, sr);
    CHECK(std::abs(L::short_term_max(steps, sr) - -20.0) <= 0.1);
}

TEST_CASE("AN-01: loudness range matches EBU Tech 3342 cases 1-4", "[loudness][AN-01]")
{
    struct Case { const char* name; std::vector<SineSegment> segs; double lra; };
    const std::vector<Case> cases = {
        { "case 1", { { -20.0, 20.0 }, { -30.0, 20.0 } }, 10.0 },
        { "case 2", { { -20.0, 20.0 }, { -15.0, 20.0 } }, 5.0 },
        { "case 3", { { -40.0, 20.0 }, { -20.0, 20.0 } }, 20.0 },
        { "case 4", { { -50.0, 20.0 }, { -35.0, 20.0 }, { -20.0, 20.0 },
                      { -35.0, 20.0 }, { -50.0, 20.0 } }, 15.0 },
    };
    const double sr = GENERATE(44100.0, 48000.0);
    for (const auto& c : cases) {
        CAPTURE(c.name, sr);
        const double got = L::loudness_range(sine_segments(c.segs, sr), sr);
        CHECK(std::abs(got - c.lra) <= 1.0);
    }
}

namespace {

/** A sine at fs/4 starting at 45 degrees: every sample is ±0.707 of the
 *  amplitude, the waveform between samples reaches the full amplitude.
 *  10 ms raised-cosine fades keep the edges band-limited. */
juce::AudioBuffer<float> quarter_rate_sine(double sr, double amp, double seconds = 1.0)
{
    const int n    = (int) std::llround(seconds * sr);
    const int fade = (int) (0.010 * sr);
    juce::AudioBuffer<float> b(2, n);
    for (int i = 0; i < n; ++i) {
        double g = 1.0;
        if (i < fade)          g = 0.5 - 0.5 * std::cos(juce::MathConstants<double>::pi * i / fade);
        else if (i >= n - fade) g = 0.5 - 0.5 * std::cos(juce::MathConstants<double>::pi * (n - 1 - i) / fade);
        const double v = amp * g * std::sin(juce::MathConstants<double>::halfPi * i
                                            + juce::MathConstants<double>::pi / 4.0);
        b.setSample(0, i, (float) v);
        b.setSample(1, i, (float) v);
    }
    return b;
}

} // namespace

TEST_CASE("AN-01: true peak finds the peak between samples", "[loudness][AN-01]")
{
    const double sr = GENERATE(44100.0, 48000.0);
    CAPTURE(sr);
    const auto sig = quarter_rate_sine(sr, 0.5);           // true peak -6.02 dB
    const auto l   = L::measure(sig, sr);
    CHECK(std::abs(l.sample_peak_dbfs - -9.03) <= 0.05);
    CHECK(std::abs(l.true_peak_dbtp - -6.02) <= 0.2);

    // A low tone has no inter-sample overs: true peak = sample peak.
    const auto low = sine(100.0, 1.0, sr, 0.5f);
    const auto ll  = L::measure(low, sr);
    CHECK(std::abs(ll.true_peak_dbtp - ll.sample_peak_dbfs) <= 0.05);
}

TEST_CASE("AN-01: silence has no loudness values", "[loudness][AN-01]")
{
    const auto l = L::measure(silence(5.0, 48000.0), 48000.0);
    CHECK(std::isnan(l.integrated_lufs));
    CHECK(std::isnan(l.short_term_max));
    CHECK(std::isnan(l.lra_lu));
    CHECK(std::isnan(l.true_peak_dbtp));
    CHECK(std::isnan(l.sample_peak_dbfs));
}
