// Stretch quality (plan 37-03, TS-01): final renders stretch with the R3
// (finer) engine inside a stretch::Scope; previews, the time_stretch /
// pitch_shift ops and the sample engine keep R2; with no scope everything is
// R2 and bit-identical to before.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include "dsp/NativeEffectOps.h"
#include "dsp/NativeMashupEngine.h"
#include "dsp/NativeRemixEngines.h"
#include "dsp/NativeSampleEngine.h"
#include "dsp/TimePitchStretcher.h"
#include "SignalFactory.h"
#include "TestFiles.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <array>
#include <cmath>
#include <vector>

using namespace autoremix::test;
namespace dsp     = autoremix::dsp;
namespace stretch = autoremix::dsp::stretch;
namespace ops     = autoremix::dsp::ops;
namespace eng     = autoremix::dsp::engines;

namespace {

constexpr double kSr = 44100.0;

bool identical(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples()) return false;
    for (int c = 0; c < a.getNumChannels(); ++c)
        for (int i = 0; i < a.getNumSamples(); ++i)
            if (a.getSample(c, i) != b.getSample(c, i)) return false;
    return true;
}

/** Least-squares fit of sines at `freqs` (cos + sin each) to channel 0 over
 *  [from, to) seconds; returns residual energy / fitted energy in dB. */
double residual_db(const juce::AudioBuffer<float>& buf, double sr, const std::vector<double>& freqs,
                   double from, double to)
{
    const int i0 = (int) (from * sr), i1 = std::min(buf.getNumSamples(), (int) (to * sr));
    const size_t m = freqs.size() * 2;
    std::vector<double> ata(m * m, 0.0), atb(m, 0.0), basis(m);
    constexpr double twoPi = 6.283185307179586;
    for (int i = i0; i < i1; ++i) {
        for (size_t k = 0; k < freqs.size(); ++k) {
            const double ph = twoPi * freqs[k] * (double) i / sr;
            basis[2 * k] = std::cos(ph);
            basis[2 * k + 1] = std::sin(ph);
        }
        const double y = buf.getSample(0, i);
        for (size_t r = 0; r < m; ++r) {
            atb[r] += basis[r] * y;
            for (size_t c = 0; c < m; ++c) ata[r * m + c] += basis[r] * basis[c];
        }
    }
    // Gaussian elimination with partial pivoting.
    std::vector<double> x = atb;
    for (size_t col = 0; col < m; ++col) {
        size_t piv = col;
        for (size_t r = col + 1; r < m; ++r)
            if (std::abs(ata[r * m + col]) > std::abs(ata[piv * m + col])) piv = r;
        for (size_t c = 0; c < m; ++c) std::swap(ata[col * m + c], ata[piv * m + c]);
        std::swap(x[col], x[piv]);
        for (size_t r = col + 1; r < m; ++r) {
            const double f = ata[r * m + col] / ata[col * m + col];
            for (size_t c = col; c < m; ++c) ata[r * m + c] -= f * ata[col * m + c];
            x[r] -= f * x[col];
        }
    }
    for (size_t r = m; r-- > 0;) {
        for (size_t c = r + 1; c < m; ++c) x[r] -= ata[r * m + c] * x[c];
        x[r] /= ata[r * m + r];
    }
    double res = 0.0, fit = 0.0;
    for (int i = i0; i < i1; ++i) {
        double v = 0.0;
        for (size_t k = 0; k < freqs.size(); ++k) {
            const double ph = twoPi * freqs[k] * (double) i / sr;
            v += x[2 * k] * std::cos(ph) + x[2 * k + 1] * std::sin(ph);
        }
        const double d = buf.getSample(0, i) - v;
        res += d * d;
        fit += v * v;
    }
    return 10.0 * std::log10(res / (fit + 1e-30) + 1e-30);
}

/** Best fit of the chord `freqs` scaled by the best s within +-60 cents: returns { residual dB, pitch error in cents }. */
std::pair<double, double> best_fit(const juce::AudioBuffer<float>& buf, double sr,
                                   const std::vector<double>& freqs, double from, double to)
{
    auto at = [&](double sc) {
        std::vector<double> f;
        for (double x : freqs) f.push_back(x * sc);
        return residual_db(buf, sr, f, from, to);
    };
    // Coarse grid (1 cent over +-60 cents; the residual has many local
    // minima), then golden-section search around the best grid point.
    double best_c = 0.0, best_r = 1e9;
    for (int c = -60; c <= 60; ++c)
        if (const double r = at(std::pow(2.0, c / 1200.0)); r < best_r) { best_r = r; best_c = c; }
    double lo = std::pow(2.0, (best_c - 1.0) / 1200.0), hi = std::pow(2.0, (best_c + 1.0) / 1200.0);
    const double g = 0.6180339887498949;
    double a = hi - g * (hi - lo), b = lo + g * (hi - lo), fa = at(a), fb = at(b);
    for (int it = 0; it < 40; ++it) {
        if (fa < fb) { hi = b; b = a; fb = fa; a = hi - g * (hi - lo); fa = at(a); }
        else         { lo = a; a = b; fa = fb; b = lo + g * (hi - lo); fb = at(b); }
    }
    const double sc = 0.5 * (lo + hi);
    return { at(sc), 1200.0 * std::log2(sc) };
}

} // namespace

// ── AC-1: engine choice ──────────────────────────────────────────────────────

TEST_CASE("TS-01: no scope builds R2, a best scope builds R3, scopes nest",
          "[TS-01][stretch]")
{
    CHECK(stretch::current() == stretch::Quality::fast);
    {
        dsp::TimePitchStretcher s((int) kSr, 2);
        CHECK(s.engine_version() == 2);
    }
    {
        stretch::Scope best(stretch::Quality::best);
        dsp::TimePitchStretcher s((int) kSr, 2);
        CHECK(s.engine_version() == 3);
        {
            stretch::Scope fast(stretch::Quality::fast);
            dsp::TimePitchStretcher f((int) kSr, 2);
            CHECK(f.engine_version() == 2);
        }
        CHECK(stretch::current() == stretch::Quality::best);
        dsp::TimePitchStretcher forced((int) kSr, 2, stretch::Quality::fast);
        CHECK(forced.engine_version() == 2);
    }
    CHECK(stretch::current() == stretch::Quality::fast);
}

TEST_CASE("TS-01: effect ops and the sample engine keep R2 inside a best scope",
          "[TS-01][stretch]")
{
    const auto in = sine(440.0, 1.0, kSr, 0.3f);
    stretch::Scope best(stretch::Quality::best);

    ops::OpParams ts; ts.factor = 0.8;
    ops::OpParams ps; ps.semitones = -2.0;
    stretch::counts().reset();
    (void) ops::time_stretch(in, kSr, ts);
    (void) ops::pitch_shift(in, kSr, ps);
    CHECK(stretch::counts().r2 == 2);
    CHECK(stretch::counts().r3 == 0);

    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto f = scratch_dir("ts01_samples").getChildFile("loop.wav");
    REQUIRE(write_wav(f, drum_pattern(90.0, 2.0, kSr), kSr));
    dsp::samples::SampleEntry e;
    e.path = f.getFullPathName();
    e.category = "loop";
    e.bpm = 90.0;
    e.duration_sec = 2.0;
    stretch::counts().reset();
    (void) dsp::samples::load_and_stretch_sample(e, kSr, 120.0, fmt);
    CHECK(stretch::counts().r2 == 1);
    CHECK(stretch::counts().r3 == 0);
}

TEST_CASE("TS-01: engine stretches use R3 in a best scope, are deterministic and keep their length",
          "[TS-01][stretch]")
{
    const auto a = sine_chord({ 220.0, 330.0 }, 3.0, kSr, 0.4f);
    const auto b = drum_pattern(120.0, 3.0, kSr);
    const std::array<juce::AudioBuffer<float>, 2> parts{ a, b };
    const double ratio = 1.25, semis = -3.0;
    const int len = (int) std::llround(a.getNumSamples() * ratio);

    stretch::Scope best(stretch::Quality::best);
    stretch::counts().reset();
    const auto x1 = eng::detail::stretch_parts_sum(parts, kSr, ratio, semis);
    const auto x2 = eng::detail::stretch_parts_sum(parts, kSr, ratio, semis);
    CHECK(stretch::counts().r3 == 4);
    CHECK(stretch::counts().r2 == 0);
    CHECK(x1.getNumSamples() == len);
    CHECK(identical(x1, x2));

    stretch::counts().reset();
    const auto y = eng::mashup_detail::align(a, kSr, ratio, semis);
    CHECK(stretch::counts().r3 == 1);
    CHECK(y.getNumSamples() == len);
}

// ── AC-3: R3 at least as clean as R2 ─────────────────────────────────────────

TEST_CASE("TS-01: R3 stretch + shift of a chord is at least as clean as R2",
          "[TS-01][stretch]")
{
    const std::vector<double> notes{ midi_hz(57), midi_hz(61), midi_hz(64) };   // A major
    const auto in = sine_chord(notes, 4.0, kSr, 0.3f);
    const double ratio = 1.25, semis = -3.0, shift = std::pow(2.0, semis / 12.0);
    std::vector<double> target;
    for (double f : notes) target.push_back(f * shift);

    auto run = [&](stretch::Quality q) {
        dsp::TimePitchStretcher s((int) kSr, 2, q);
        s.setTimeRatio(ratio);
        s.setPitchSemitones(semis);
        return s.process(in);
    };
    const auto r2 = run(stretch::Quality::fast);
    const auto r3 = run(stretch::Quality::best);
    const double from = 1.0, to = 3.5;
    const auto [res2, c2] = best_fit(r2, kSr, target, from, to);
    const auto [res3, c3] = best_fit(r3, kSr, target, from, to);
    INFO("R2 residual " << res2 << " dB at " << c2 << " cents; R3 residual " << res3 << " dB at " << c3 << " cents");
    CHECK(res3 <= res2 + 1.0);

    const auto single = sine(440.0, 4.0, kSr, 0.3f);
    dsp::TimePitchStretcher s((int) kSr, 2, stretch::Quality::best);
    s.setTimeRatio(ratio);
    s.setPitchSemitones(semis);
    const auto t = s.process(single);
    const auto [res1, c1] = best_fit(t, kSr, { 440.0 * shift }, from, to);
    INFO("R3 single tone: residual " << res1 << " dB, pitch " << c1 << " cents");
    CHECK(std::abs(c1) < 5.0);
    CHECK(std::abs(c3) < 5.0);
    CHECK(s.engine_version() == 3);
}
