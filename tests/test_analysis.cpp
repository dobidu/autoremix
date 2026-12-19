// Analysis correctness (REVIEW R-20..R-23, R-34, R-35; plan 34.5-04).
//
// Every signal is generated in code (tests/support/SignalFactory.h). Cases
// that fail on the code before the fix were recorded red first
// (notes/34.5-04-red.md).

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "dsp/NativeAnalysis.h"
#include "dsp/NativePresetLoaders.h"
#include "dsp/NativeRemixEngines.h"
#include "SignalFactory.h"

#include <algorithm>
#include <cmath>

using namespace autoremix::test;
namespace an = autoremix::dsp::analysis;

namespace {

/** True if `got` is half or double the true tempo. */
bool octave_error(double got, double truth)
{
    return std::abs(got - truth * 0.5) < 2.0 || std::abs(got - truth * 2.0) < 2.0;
}

} // namespace

// ── Tempo ───────────────────────────────────────────────────────────────────

TEST_CASE("R-20/R-21: tempo of click tracks is within 0.5 BPM with no octave error",
          "[analysis][tempo][R-20][R-21]")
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
          "[analysis][tempo][R-20][R-21]")
{
    const double sr  = GENERATE(44100.0, 48000.0);
    const double bpm = GENERATE(70.0, 90.0, 120.0, 125.0, 128.0, 140.0, 174.0);
    const auto sig = drum_pattern(bpm, 30.0, sr);
    const double got = an::detect_bpm(sig, sr);
    INFO("sr=" << sr << " truth=" << bpm << " got=" << got);
    CHECK_FALSE(octave_error(got, bpm));
    CHECK(std::abs(got - bpm) <= 0.5);
}

TEST_CASE("R-22: silence has no tempo", "[analysis][tempo][R-22]")
{
    const double sr = 44100.0;
    const auto sig = silence(10.0, sr);
    // The file analysis reports "unknown"; detect_bpm keeps a usable
    // fallback for the engines.
    const auto t = an::estimate_tempo(sig, sr);
    CHECK(t.bpm == 0.0);
    CHECK(t.confidence == 0.0);
    CHECK(an::detect_bpm(sig, sr) == 120.0);
}

TEST_CASE("R-22: near-silent noise has no tempo", "[analysis][tempo][R-22]")
{
    const double sr = 44100.0;
    const auto sig = pink_noise(10.0, sr, 7u, 0.00003f);        // ≈ −90 dBFS
    const auto t = an::estimate_tempo(sig, sr);
    CHECK(t.bpm == 0.0);
    CHECK(t.confidence == 0.0);
}

TEST_CASE("R-20: tempo estimates carry a confidence", "[analysis][tempo][R-20]")
{
    const double sr = 44100.0;
    const auto t = an::estimate_tempo(drum_pattern(128.0, 30.0, sr), sr);
    INFO("bpm=" << t.bpm << " confidence=" << t.confidence);
    CHECK(std::abs(t.bpm - 128.0) <= 0.5);
    CHECK(t.confidence >= 0.5);
}

// ── Beat grid ───────────────────────────────────────────────────────────────

TEST_CASE("R-21: the beat grid does not drift over 60 s", "[analysis][beats][R-21]")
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
          "[analysis][loudness][R-23][R-35]")
{
    const double sr = GENERATE(44100.0, 48000.0, 96000.0);
    for (const auto& c : ebu3341_cases()) {
        const auto sig = sine_segments(c.segs, sr);
        const double got = an::integrated_loudness(sig, sr);
        INFO(c.name << " sr=" << sr << " expected=" << c.expected << " got=" << got);
        CHECK(std::abs(got - c.expected) <= 0.1);
    }
}

TEST_CASE("R-35: loudness does not depend on the sample rate", "[analysis][loudness][R-35]")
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

TEST_CASE("R-34: relative keys need no shift", "[analysis][key][R-34]")
{
    CHECK(an::semitone_delta("Am", "C") == 0);
    CHECK(an::semitone_delta("C", "Am") == 0);
    CHECK(an::semitone_delta("F#m", "A") == 0);
}

TEST_CASE("R-34: parallel keys use the root", "[analysis][key][R-34]")
{
    CHECK(an::semitone_delta("C", "Cm") == 0);
    CHECK(an::semitone_delta("C", "D") == 2);
    CHECK(an::semitone_delta("C", "A#") == -2);
}

TEST_CASE("R-34: a low triad is recognised", "[analysis][key][R-34]")
{
    const double sr = 44100.0;
    // C3-E3-G3 and A2-C3-E3: fundamentals below 370 Hz.
    const auto cmaj = triad({ 48, 52, 55 }, 8.0, sr);
    const auto amin = triad({ 45, 48, 52 }, 8.0, sr);
    const auto kc = an::estimate_key(cmaj, sr);
    const auto ka = an::estimate_key(amin, sr);
    INFO("C triad -> " << kc.key << " (" << kc.confidence << "), Am triad -> "
                       << ka.key << " (" << ka.confidence << ")");
    CHECK(kc.key == "C");
    CHECK(ka.key == "Am");
    CHECK(kc.confidence > 0.0);
    CHECK(ka.confidence > 0.0);
}

TEST_CASE("R-34: silence has no key", "[analysis][key][R-34]")
{
    const double sr = 44100.0;
    const auto k = an::estimate_key(silence(5.0, sr), sr);
    CHECK(k.key.empty());
    CHECK(k.confidence == 0.0);
    CHECK(an::detect_key(silence(5.0, sr), sr).empty());
}

// ── Engines still render with the new analysis (callers of detect_bpm) ─────


namespace {

double rms_db(const juce::AudioBuffer<float>& b)
{
    double s = 0.0; int64_t n = 0;
    for (int c = 0; c < b.getNumChannels(); ++c)
        for (int i = 0; i < b.getNumSamples(); ++i) {
            const double v = b.getSample(c, i);
            if (!std::isfinite(v)) return 999.0;
            s += v * v; ++n;
        }
    return n > 0 && s > 0.0 ? 10.0 * std::log10(s / (double) n) : -300.0;
}

autoremix::dsp::separators::NativeStems test_stems(double sr)
{
    autoremix::dsp::separators::NativeStems st;
    st.drums  = drum_pattern(100.0, 8.0, sr);
    st.bass   = triad({ 33 }, 8.0, sr, 0.4f);
    st.other  = triad({ 57, 60, 64 }, 8.0, sr, 0.3f);
    st.vocals = triad({ 69 }, 8.0, sr, 0.2f);
    return st;
}

} // namespace

TEST_CASE("Engines render non-silent, finite audio with the new analysis",
          "[analysis][engines]")
{
    namespace en = autoremix::dsp::engines;
    const double sr = 44100.0;
    const auto st = test_stems(sr);

    en::RemixParams p;
    p.tempo_factor = 0.8f; p.pitch_shift_semi = -2.0f; p.reverb_mix = 0.2f;
    p.chop_interval_ms = 500.0f;
    CHECK(rms_db(en::chopped_and_screwed(st, sr, p)) > -60.0);
    CHECK(rms_db(en::chopped_and_screwed(st, sr, p)) < 10.0);
    CHECK(rms_db(en::slowed_reverb(st, sr, p)) > -60.0);
    CHECK(rms_db(en::slowed_reverb(st, sr, p)) < 10.0);
    CHECK(rms_db(en::drum_and_bass(st, sr, p)) > -60.0);
    CHECK(rms_db(en::drum_and_bass(st, sr, p)) < 10.0);

    int chains = 0;
    for (const auto& preset : autoremix::dsp::presets::load_remix_presets()) {
        if (preset.engine != "effect_chain" || preset.effects.empty()) continue;
        if (++chains > 3) break;
        const auto out = en::process_effect_chain(st, preset.effects, preset.stem_mix, sr);
        INFO("preset " << preset.id);
        CHECK(rms_db(out) > -60.0);
        CHECK(rms_db(out) < 10.0);
    }
    CHECK(chains > 0);
}
