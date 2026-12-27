// Stem export bundle (plan 37-02, EX-01): the render tape makes solo stem
// renders take the mix render's decisions, additive generators go to an "fx"
// render, and the bundle writer lays the files out for a DAW.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include "dsp/NativeEffectChainEngine.h"
#include "dsp/NativeRemixEngines.h"
#include "dsp/NativeRenderTape.h"
#include "dsp/NativeStemBundle.h"
#include "dsp/NativeWavWriter.h"
#include "SignalFactory.h"

#include <cmath>
#include <functional>
#include <string>
#include <vector>

using namespace autoremix::test;
namespace eng   = autoremix::dsp::engines;
namespace sep   = autoremix::dsp::separators;
namespace tape  = autoremix::dsp::tape;
namespace stems = autoremix::dsp::stems;
namespace wav   = autoremix::dsp::wav;

namespace {

constexpr double kSr  = 44100.0;
constexpr double kBpm = 120.0;

sep::NativeStems test_stems(double seconds)
{
    sep::NativeStems s;
    s.vocals = sine(440.0, seconds, kSr, 0.3f);
    s.drums  = drum_pattern(kBpm, seconds, kSr);
    s.bass   = sine(55.0, seconds, kSr, 0.4f);
    s.other  = pink_noise(seconds, kSr, 7u);
    s.other.applyGain(0.2f);
    return s;
}

/** The stems with all but `keep` (0..3) silenced; -1 silences all. */
sep::NativeStems solo(const sep::NativeStems& in, int keep)
{
    sep::NativeStems s;
    s.vocals.makeCopyOf(in.vocals);
    s.drums.makeCopyOf(in.drums);
    s.bass.makeCopyOf(in.bass);
    s.other.makeCopyOf(in.other);
    juce::AudioBuffer<float>* parts[4] = { &s.vocals, &s.drums, &s.bass, &s.other };
    for (int i = 0; i < 4; ++i)
        if (i != keep) parts[i]->clear();
    return s;
}

using Render = std::function<juce::AudioBuffer<float>(const sep::NativeStems&)>;

struct SoloRun {
    juce::AudioBuffer<float> mix, sum, fx;
    int mismatch = 0;
};

/** Mix render recorded, then four stem replays (additive off) and the fx
 *  replay (all silent, additive on); sum = stems + fx. */
SoloRun run_solo(const sep::NativeStems& in, const Render& render)
{
    SoloRun r;
    tape::RenderTape t;
    { tape::Scope s(t); r.mix = render(in); }
    r.sum.setSize(r.mix.getNumChannels(), r.mix.getNumSamples());
    r.sum.clear();
    auto add = [&](const juce::AudioBuffer<float>& b) {
        const int n = std::min(b.getNumSamples(), r.sum.getNumSamples());
        for (int c = 0; c < std::min(b.getNumChannels(), r.sum.getNumChannels()); ++c)
            r.sum.addFrom(c, 0, b, c, 0, n);
    };
    for (int k = 0; k < 4; ++k) {
        t.replay(false);
        juce::AudioBuffer<float> b;
        { tape::Scope s(t); b = render(solo(in, k)); }
        r.mismatch += t.mismatch;
        add(b);
    }
    t.replay(true);
    { tape::Scope s(t); r.fx = render(solo(in, -1)); }
    r.mismatch += t.mismatch;
    add(r.fx);
    return r;
}

/** Residual of `a` against reference `ref`, in dB relative to ref's RMS. */
double residual_db(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& ref)
{
    double e = 0.0, p = 0.0;
    const int n = std::min(a.getNumSamples(), ref.getNumSamples());
    for (int c = 0; c < std::min(a.getNumChannels(), ref.getNumChannels()); ++c)
        for (int i = 0; i < n; ++i) {
            const double d = (double) a.getSample(c, i) - ref.getSample(c, i);
            e += d * d;
            p += (double) ref.getSample(c, i) * ref.getSample(c, i);
        }
    if (p <= 0.0) return 0.0;
    return 10.0 * std::log10(std::max(e, 1e-30) / p);
}

double energy(const juce::AudioBuffer<float>& b)
{
    double e = 0.0;
    for (int c = 0; c < b.getNumChannels(); ++c)
        for (int i = 0; i < b.getNumSamples(); ++i) e += (double) b.getSample(c, i) * b.getSample(c, i);
    return e;
}

eng::EffectStep step(const char* op, std::vector<std::string> on)
{
    eng::EffectStep s;
    s.op = op;
    s.stems = std::move(on);
    return s;
}

std::vector<eng::EffectStep> linear_chain()
{
    std::vector<eng::EffectStep> c;
    c.push_back(step("chop_beats", { "all" }));
    c.push_back(step("gate_energy", { "all" }));
    auto rv = step("reverb", { "vocals" });
    rv.params.mix = 0.3;
    c.push_back(rv);
    c.push_back(step("delay_dotted", { "drums" }));
    c.push_back(step("eq_highpass", { "bass" }));
    return c;
}

juce::File bundle_dir(const juce::String& name)
{
    auto d = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("autoremix_tests")
                 .getChildFile("stem_bundle").getChildFile(name);
    d.deleteRecursively();
    d.createDirectory();
    return d;
}

} // namespace

TEST_CASE("EX-01: replayed solo renders of a linear chain sum to the mix", "[EX-01][stems]")
{
    const auto in = test_stems(8.0);
    const auto chain = linear_chain();
    const auto r = run_solo(in, [&](const sep::NativeStems& s) {
        return eng::process_effect_chain(s, chain, eng::StemMix{}, kSr);
    });
    CHECK(r.mismatch == 0);
    const double res = residual_db(r.sum, r.mix);
    INFO("residual " << res << " dB");
    CHECK(res <= -80.0);
    // The fx render of a chain without generators is silent.
    CHECK(energy(r.fx) < 1e-12);
}

TEST_CASE("EX-01: additive generators render only in the fx pass", "[EX-01][stems]")
{
    const auto in = test_stems(6.0);
    std::vector<eng::EffectStep> chain;
    auto v = step("vinyl_sim", { "all" });
    v.params.crackle_amount = 0.2;
    chain.push_back(v);
    const Render render = [&](const sep::NativeStems& s) {
        return eng::process_effect_chain(s, chain, eng::StemMix{}, kSr);
    };
    const auto r = run_solo(in, render);
    CHECK(r.mismatch == 0);
    CHECK(energy(r.fx) > 1e-6);   // the crackle lives in the fx render
    const double res = residual_db(r.sum, r.mix);
    INFO("residual " << res << " dB");
    CHECK(res <= -80.0);

    // A silent replay with additive off is exactly silent.
    tape::RenderTape t;
    { tape::Scope s(t); (void) render(in); }
    t.replay(false);
    juce::AudioBuffer<float> quiet;
    { tape::Scope s(t); quiet = render(solo(in, -1)); }
    CHECK(energy(quiet) == 0.0);
}

TEST_CASE("EX-01: C&S and DnB stem renders stay close to the mix", "[EX-01][stems]")
{
    const auto in = test_stems(10.0);
    SECTION("chopped and screwed") {
        eng::RemixParams p;
        p.tempo_factor = 0.8f;
        p.pitch_shift_semi = -3.0f;
        p.reverb_mix = 0.2f;
        p.chop_interval_ms = 500.0f;
        const auto r = run_solo(in, [&](const sep::NativeStems& s) { return eng::chopped_and_screwed(s, kSr, p); });
        CHECK(r.mismatch == 0);
        const double res = residual_db(r.sum, r.mix);
        INFO("C&S residual " << res << " dB");
        CHECK(res <= -30.0);
    }
    SECTION("drum and bass") {
        eng::RemixParams p;
        p.drums_tempo_factor = 1.4f;
        const auto r = run_solo(in, [&](const sep::NativeStems& s) { return eng::drum_and_bass(s, kSr, p); });
        CHECK(r.mismatch == 0);
        const double res = residual_db(r.sum, r.mix);
        INFO("DnB residual " << res << " dB");
        CHECK(res <= -30.0);
    }
}

TEST_CASE("EX-01: a recording tape leaves the render bit-identical", "[EX-01][stems]")
{
    const auto in = test_stems(6.0);
    const auto chain = linear_chain();
    const auto plain = eng::process_effect_chain(in, chain, eng::StemMix{}, kSr);
    tape::RenderTape t;
    juce::AudioBuffer<float> recorded;
    { tape::Scope s(t); recorded = eng::process_effect_chain(in, chain, eng::StemMix{}, kSr); }
    CHECK(audio_hash(plain) == audio_hash(recorded));
    CHECK_FALSE(t.entries.empty());
    // No scope: nothing is recorded or replayed afterwards.
    CHECK(tape::current() == nullptr);
}

TEST_CASE("EX-01: the bundle writer pads, names and formats every file", "[EX-01][stems]")
{
    const auto dir = bundle_dir("layout");
    std::vector<stems::NamedBuffer> files;
    files.push_back({ "mix",    sine(220.0, 3.0, kSr, 0.3f) });
    files.push_back({ "vocals", sine(440.0, 2.0, kSr, 0.3f) });
    files.push_back({ "drums",  drum_pattern(kBpm, 2.5, kSr) });
    wav::WavOptions wo;
    wo.format = wav::Format::pcm16;
    wo.tempo_bpm = 120.0;
    wo.key = "Am";
    wo.markers = { { "drop", 44100 } };

    const auto r = stems::write_bundle(dir, "My Song remix", std::move(files), kSr, wo);
    INFO(r.error);
    REQUIRE(r.ok);
    CHECK(r.folder == dir.getChildFile("My Song remix stems"));
    REQUIRE(r.files.size() == 3);
    CHECK(r.files[0].getFileName() == "My Song remix - mix.wav");
    CHECK(r.files[1].getFileName() == "My Song remix - vocals.wav");

    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    for (const auto& f : r.files) {
        std::unique_ptr<juce::AudioFormatReader> rd(fmt.createReaderFor(f));
        REQUIRE(rd != nullptr);
        CHECK(rd->lengthInSamples == (juce::int64) (3.0 * kSr));
        CHECK(rd->bitsPerSample == 16);
        CHECK(rd->sampleRate == kSr);
        CHECK(rd->metadataValues.getValue(juce::WavAudioFormat::bwavTimeReference, "x") == "0");
        CHECK(rd->metadataValues.getValue("NumCuePoints", "0") == "1");
    }
    // No temp folder left behind.
    CHECK(dir.findChildFiles(juce::File::findDirectories, false).size() == 1);

    SECTION("a taken name gets (2) and nothing is overwritten") {
        std::vector<stems::NamedBuffer> again;
        again.push_back({ "mix", sine(220.0, 1.0, kSr, 0.3f) });
        const auto r2 = stems::write_bundle(dir, "My Song remix", std::move(again), kSr, wo);
        REQUIRE(r2.ok);
        CHECK(r2.folder == dir.getChildFile("My Song remix stems (2)"));
        CHECK(r.files[0].existsAsFile());
        std::unique_ptr<juce::AudioFormatReader> rd(fmt.createReaderFor(r.files[0]));
        REQUIRE(rd != nullptr);
        CHECK(rd->lengthInSamples == (juce::int64) (3.0 * kSr));
    }
}

TEST_CASE("EX-01: a failed bundle write leaves no folder", "[EX-01][stems]")
{
    const auto dir = bundle_dir("fail");
    // The destination is a file, so no folder can be made inside it.
    const auto blocker = dir.getChildFile("not_a_folder");
    REQUIRE(blocker.replaceWithText("x"));
    std::vector<stems::NamedBuffer> files;
    files.push_back({ "mix", sine(220.0, 1.0, kSr, 0.3f) });
    const auto r = stems::write_bundle(blocker, "Song", std::move(files), kSr, wav::WavOptions{});
    CHECK_FALSE(r.ok);
    CHECK_FALSE(r.error.empty());
    CHECK(dir.findChildFiles(juce::File::findDirectories, false).isEmpty());
}
