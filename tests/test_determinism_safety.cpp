// Determinism + safety (REVIEW R-25, R-27, R-28, R-40, R-44; plan 34.5-06).
//
// Every signal is generated in code (tests/support/SignalFactory.h). Cases
// that fail on the code before the fix were recorded red first
// (notes/34.5-06-red.md).

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include "dsp/NativeRandom.h"
#include "dsp/NativeStemMix.h"
#include "dsp/NativeEffectOps.h"
#include "dsp/NativeEffectChainEngine.h"
#include "dsp/NativeRemixEngines.h"
#include "dsp/NativeMashupEngine.h"
#include "dsp/NativeStructuredRemixEngine.h"
#include "dsp/NativeSampleLibrary.h"
#include "SignalFactory.h"
#include "TestFiles.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <array>
#include <cmath>
#include <thread>
#include <vector>

using namespace autoremix::test;
namespace ops  = autoremix::dsp::ops;
namespace eng  = autoremix::dsp::engines;
namespace sep  = autoremix::dsp::separators;
namespace smp  = autoremix::dsp::samples;
namespace pre  = autoremix::dsp::presets;
namespace rnd  = autoremix::dsp::ar_rand;

namespace {

constexpr double kSr = 44100.0;

sep::NativeStems stems_from(const juce::AudioBuffer<float>& mix)
{
    sep::NativeStems s;
    s.vocals.makeCopyOf(mix);
    s.drums.makeCopyOf(mix);
    s.bass.makeCopyOf(mix);
    s.other.makeCopyOf(mix);
    return s;
}

eng::EffectStep step(const std::string& op, ops::OpParams p)
{
    eng::EffectStep s;
    s.op     = op;
    s.stems  = { "all" };
    s.params = std::move(p);
    return s;
}

std::vector<eng::EffectStep> random_chain()
{
    ops::OpParams vinyl;
    vinyl.crackle_amount = 0.3;
    ops::OpParams cut;
    cut.mode       = "shuffle";
    cut.n_segments = 8;
    return { step("vinyl_sim", vinyl), step("structural_cut", cut) };
}

bool all_finite(const juce::AudioBuffer<float>& b)
{
    for (int c = 0; c < b.getNumChannels(); ++c)
        for (int i = 0; i < b.getNumSamples(); ++i)
            if (!std::isfinite(b.getSample(c, i))) return false;
    return true;
}

} // namespace

// ── AC-1: same render, same bytes (R-25, R-44) ──────────────────────────────

TEST_CASE("Random ops render the same bytes every time", "[determinism][R-25][R-44]")
{
    const auto in    = pink_noise(4.0, kSr, 7u, 0.3f);
    const auto stems = stems_from(in);
    const auto chain = random_chain();

    const auto a = eng::process_effect_chain(stems, chain, {}, kSr);
    const auto b = eng::process_effect_chain(stems, chain, {}, kSr);
    REQUIRE(a.getNumSamples() > 0);
    CHECK(audio_hash(a) == audio_hash(b));

    // Two renders at once: same bytes, and (under TSan) no race.
    juce::AudioBuffer<float> c, d;
    std::thread t1([&] { c = eng::process_effect_chain(stems, chain, {}, kSr); });
    std::thread t2([&] { d = eng::process_effect_chain(stems, chain, {}, kSr); });
    t1.join();
    t2.join();
    CHECK(audio_hash(c) == audio_hash(a));
    CHECK(audio_hash(d) == audio_hash(a));
}

TEST_CASE("Crackle depends on the input, not on how many renders ran before",
          "[determinism][R-25]")
{
    ops::OpParams p;
    p.crackle_amount = 0.5;
    p.wow_depth      = 0.0;
    auto quiet = silence(2.0, kSr);
    auto other = silence(2.0, kSr);
    other.setSample(0, other.getNumSamples() - 1, 1.0e-6f);

    const auto x1 = ops::vinyl_sim(quiet, kSr, p);
    const auto x2 = ops::vinyl_sim(quiet, kSr, p);
    const auto y  = ops::vinyl_sim(other, kSr, p);
    CHECK(audio_hash(x1) == audio_hash(x2));

    // The inputs differ only in their last sample; the crackle bursts before
    // it must still differ, because the seed comes from the content.
    int differ = 0;
    for (int i = 0; i < (int) kSr; ++i)
        if (std::abs(x1.getSample(0, i) - y.getSample(0, i)) > 0.01f) ++differ;
    CHECK(differ > 0);
}

TEST_CASE("In-house RNG and shuffle match the cross-platform golden values",
          "[determinism][R-44]")
{
    rnd::Rng r(1);
    CHECK(r.next_u64() == 0xb3f2af6d0fc710c5ull);
    CHECK(r.next_u64() == 0x853b559647364ceaull);

    rnd::Rng s(1);
    std::vector<int> v{ 0, 1, 2, 3, 4, 5, 6, 7 };
    rnd::shuffle(v, s);
    CHECK(v == std::vector<int>{ 4, 7, 0, 2, 1, 6, 3, 5 });

    rnd::Rng u(42);
    CHECK(u.uniform01() == 0.08386297105988216);
    for (int i = 0; i < 1000; ++i) {
        const double x = u.uniform(-1.0, 1.0);
        REQUIRE(x >= -1.0);
        REQUIRE(x < 1.0);
    }
}

// ── AC-2: smooth wow, no read-ahead (R-25) ──────────────────────────────────

TEST_CASE("vinyl_sim wow is smooth and still audible", "[wow][R-25]")
{
    const auto in = sine(1000.0, 3.0, kSr, 0.5f);
    ops::OpParams p;
    p.crackle_amount = 0.0;
    p.wow_depth      = 0.003;
    p.wow_rate       = 0.5;
    ops::OpParams flat = p;
    flat.wow_depth = 0.0;

    const auto out = ops::vinyl_sim(in, kSr, p);
    const auto ref = ops::vinyl_sim(in, kSr, flat);
    const int i0 = (int) (0.2 * kSr), i1 = out.getNumSamples();
    const double step_out = max_step(out, 0, i0, i1);
    const double step_ref = max_step(ref, 0, i0, i1);
    INFO("max step " << step_out << " vs clean " << step_ref);
    CHECK(step_out <= 1.15 * step_ref);

    double lo = 1e9, hi = 0.0;
    for (double t = 0.5; t + 0.25 <= 2.75; t += 0.25) {
        const double f = tone_hz(out, kSr, t, t + 0.25);
        lo = std::min(lo, f);
        hi = std::max(hi, f);
    }
    INFO("tone range " << lo << " .. " << hi << " Hz");
    CHECK(cents(hi, lo) >= 5.0);
}

TEST_CASE("Deep wow never reads ahead of the write head", "[wow][R-25]")
{
    const auto in = sine(100.0, 6.0, kSr, 0.5f);
    ops::OpParams p;
    p.crackle_amount = 0.0;
    p.wow_depth      = 0.05;     // loader maximum
    p.wow_rate       = 0.1;
    ops::OpParams flat = p;
    flat.wow_depth = 0.0;

    const auto out = ops::vinyl_sim(in, kSr, p);
    const auto ref = ops::vinyl_sim(in, kSr, flat);
    const int i0 = (int) (0.2 * kSr);
    const double step_out = max_step(out, 0, i0, out.getNumSamples());
    const double step_ref = max_step(ref, 0, i0, ref.getNumSamples());
    INFO("max step " << step_out << " vs clean " << step_ref);
    CHECK(step_out <= 1.15 * step_ref);
}

TEST_CASE("delay_tape wow is smooth", "[wow][R-25]")
{
    const auto in = sine(1000.0, 3.0, kSr, 0.4f);
    ops::OpParams p;
    p.feedback  = 0.0;
    p.delay_ms  = 250.0;
    p.wow_depth = 0.003;
    ops::OpParams flat = p;
    flat.wow_depth = 0.0;

    const auto out = ops::delay_tape(in, kSr, p);
    const auto ref = ops::delay_tape(in, kSr, flat);
    const int i0 = (int) (0.5 * kSr);
    const double step_out = max_step(out, 0, i0, out.getNumSamples());
    const double step_ref = max_step(ref, 0, i0, ref.getNumSamples());
    INFO("max step " << step_out << " vs clean " << step_ref);
    CHECK(step_out <= 1.15 * step_ref);
}

// ── AC-3: samples follow the output arrangement (R-27) ──────────────────────

TEST_CASE("Sample placements land on the rearranged output", "[placement][R-27]")
{
    // 24 bars at 120 BPM (2 s per bar). Bars 0-15 rise slowly, bar 18 is the
    // loudest, so the source energy peak (the "drop") is bar 18 = 36 s.
    const double bpm = 120.0, bar_sec = 2.0;
    auto mix = click_track(bpm, 24 * bar_sec, kSr);
    const std::array<float, 8> tail{ 0.6f, 0.8f, 1.0f, 0.8f, 0.6f, 0.5f, 0.4f, 0.3f };
    for (int bar = 0; bar < 24; ++bar) {
        const float g = bar < 16 ? 0.10f + 0.01f * (float) bar : tail[(size_t) (bar - 16)];
        const int s0 = (int) (bar * bar_sec * kSr);
        mix.applyGain(s0, std::min((int) (bar_sec * kSr), mix.getNumSamples() - s0), g);
    }
    const auto stems = stems_from(mix);

    const auto dir   = scratch_dir("placement");
    const auto riser = dir.getChildFile("riser.wav");
    REQUIRE(write_wav(riser, sine(3000.0, 2.0, kSr, 0.5f), kSr));

    pre::NativeRemixPreset preset;
    preset.structure.enabled = true;
    pre::ArrangementSlot drop;
    drop.source_anchor = "energy_peak";
    drop.length_bars   = 4;
    pre::ArrangementSlot intro;
    intro.source_anchor = "first";
    intro.length_bars   = 4;
    preset.structure.arrangement = { drop, intro };

    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();

    SECTION("a drop riser lands in the drop slot")
    {
        pre::StructureConfig::SampleSpec spec;
        spec.path_or_auto = riser.getFullPathName().toStdString();
        spec.placement    = "drop";
        spec.category     = "riser";
        preset.structure.samples = { spec };

        const auto out = eng::structured_remix(stems, kSr, eng::RemixParams{}, preset, fmt);
        REQUIRE(out.getNumSamples() > (int) (12.0 * kSr));
        const double with    = tone_power(out, kSr, 3000.0, 0.1, 1.9);
        const double without = tone_power(out, kSr, 3000.0, 4.1, 5.9);
        const double later   = tone_power(out, kSr, 3000.0, 8.1, 9.9);
        INFO("3 kHz power: drop slot " << with << ", same slot later " << without
             << ", next slot " << later);
        CHECK(with > 10.0 * without);
        CHECK(with > 10.0 * later);
    }

    SECTION("an end riser lands at the output end")
    {
        pre::StructureConfig::SampleSpec spec;
        spec.path_or_auto = riser.getFullPathName().toStdString();
        spec.placement    = "end";
        spec.category     = "riser";
        preset.structure.samples = { spec };

        const auto out = eng::structured_remix(stems, kSr, eng::RemixParams{}, preset, fmt);
        const double len = out.getNumSamples() / kSr;
        REQUIRE(len > 4.0);
        const double with    = tone_power(out, kSr, 3000.0, len - 1.9, len - 0.1);
        const double without = tone_power(out, kSr, 3000.0, len - 3.9, len - 2.1);
        INFO("3 kHz power: last 2 s " << with << ", before " << without);
        CHECK(with > 10.0 * without);
    }
}

TEST_CASE("Arrangement map: output bars, source anchors and fallbacks", "[placement][R-27]")
{
    // Source: 12 bars of 2 s. Output: source bars 8-11 (16-24 s), then 0-3 twice.
    autoremix::dsp::analysis::SongStructure song;
    for (int b = 0; b < 12; ++b) song.bar_times.push_back(2.0 * b);
    song.num_bars         = 12;
    song.duration_seconds = 24.0;
    song.energy_peaks     = { 9 };

    smp::ArrangementMap map;
    map.append(song, 8, 12, 16.0, 8.0);
    map.append(song, 0, 4, 0.0, 8.0);
    map.append(song, 0, 4, 0.0, 8.0);
    REQUIRE(map.out_duration == 24.0);
    REQUIRE(map.out_bar_times.size() == 12);

    smp::SampleEntry e;
    e.duration_sec = 2.0;
    e.end_sec      = 2.0;
    CHECK(smp::resolve_output_placement("bar:0", song, map, e) == 0.0);
    CHECK(smp::resolve_output_placement("bar:5", song, map, e) == 10.0);
    CHECK(smp::resolve_output_placement("bar:12", song, map, e) < 0.0);
    CHECK(smp::resolve_output_placement("phrase:2", song, map, e) == 16.0);
    CHECK(smp::resolve_output_placement("end", song, map, e) == 22.0);
    CHECK(smp::resolve_output_placement("drop", song, map, e) == 2.0);   // bar 9 = 18 s → 2 s

    // 1 s first appears in the second copy (output 8 s). 12 s is in no copy:
    // the 16-24 s and 0-8 s ranges are both 4 s away, and the earlier copy
    // wins (output 0 s). 13 s is nearer 16 s, 10 s is nearer 8 s.
    CHECK(smp::map_to_output(map, 1.0) == 9.0);
    CHECK(smp::map_to_output(map, 12.0) == 0.0);
    CHECK(smp::map_to_output(map, 13.0) == 0.0);
    CHECK(smp::map_to_output(map, 10.0) == 8.0);
}

// ── AC-4: empty stems are safe (R-28) ───────────────────────────────────────

TEST_CASE("Mixers skip a stem that has channels but no samples", "[emptystem][R-28]")
{
    sep::NativeStems s = stems_from(pink_noise(1.0, kSr, 3u));
    s.vocals.setSize(2, 0);
    const int n = (int) kSr;

    CHECK(eng::detail::mix_stems_equal(s).getNumSamples() == n);
    CHECK(eng::mashup_detail::sum_stems(s).getNumSamples() == n);

    std::array<const juce::AudioBuffer<float>*, 4> raw{ &s.vocals, &s.drums, &s.bass, &s.other };
    CHECK(eng::detail::sum_buffers(raw).getNumSamples() == n);

    ops::OpParams gain;
    gain.db = 3.0;
    eng::EffectStep st = step("bass_boost", gain);
    CHECK(eng::process_effect_chain(s, { st }, {}, kSr).getNumSamples() == n);

    const std::array<float, 4> w{ 1.0f, 1.0f, 1.0f, 1.0f };
    CHECK(autoremix::dsp::mix_weighted(raw, w).getNumSamples() == n);

    const auto dnb = eng::drum_and_bass(s, kSr, eng::RemixParams{});
    CHECK(dnb.getNumSamples() > 0);
}

TEST_CASE("Mixers return nothing when every stem is empty", "[emptystem][R-28]")
{
    sep::NativeStems s;
    for (auto* b : { &s.vocals, &s.drums, &s.bass, &s.other }) b->setSize(2, 0);

    CHECK(eng::detail::mix_stems_equal(s).getNumSamples() == 0);
    CHECK(eng::mashup_detail::sum_stems(s).getNumSamples() == 0);
    std::array<const juce::AudioBuffer<float>*, 4> raw{ &s.vocals, &s.drums, &s.bass, &s.other };
    CHECK(eng::detail::sum_buffers(raw).getNumSamples() == 0);
    const std::array<float, 4> w{ 1.0f, 1.0f, 1.0f, 1.0f };
    CHECK(autoremix::dsp::mix_weighted(raw, w).getNumSamples() == 0);
}

// ── AC-5: ops honour sr and defaults (R-40) ─────────────────────────────────

TEST_CASE("delay_reverse sizes its window from the sample rate", "[ops][R-40]")
{
    const double sr = 48000.0;
    juce::AudioBuffer<float> in(1, (int) sr);
    in.clear();
    in.setSample(0, 0, 1.0f);
    ops::OpParams p;
    p.delay_ms = 100.0;
    p.feedback = 0.0;
    const auto out = ops::delay_reverse(in, sr, p);
    int peak = -1;
    for (int i = 0; i < out.getNumSamples(); ++i)
        if (out.getSample(0, i) > 0.5f) { peak = i; break; }
    CHECK(peak == 4799);
}

TEST_CASE("eq_highpass has a safe default and clamps its cutoff", "[ops][R-40]")
{
    CHECK(ops::OpParams{}.cutoff_hz == 20.0);

    const auto tone = sine(1000.0, 2.0, kSr, 0.5f);
    for (double cutoff : { 0.0, 20.0, 30000.0 }) {
        ops::OpParams p;
        p.cutoff_hz = cutoff;
        const auto out = ops::eq_highpass(tone, kSr, p);
        INFO("cutoff " << cutoff);
        REQUIRE(all_finite(out));
        if (cutoff < 100.0)
            CHECK(std::abs(rms_db(out, kSr, 0.5, 2.0) - rms_db(tone, kSr, 0.5, 2.0)) < 0.1);
    }

    juce::AudioBuffer<float> dc(2, (int) (2.0 * kSr));
    for (int c = 0; c < 2; ++c)
        juce::FloatVectorOperations::fill(dc.getWritePointer(c), 0.5f, dc.getNumSamples());
    ops::OpParams p;
    p.cutoff_hz = 0.0;
    const auto out = ops::eq_highpass(dc, kSr, p);
    REQUIRE(all_finite(out));
    double mean = 0.0;
    const int i0 = (int) (1.5 * kSr);
    for (int i = i0; i < out.getNumSamples(); ++i) mean += out.getSample(0, i);
    mean /= (double) (out.getNumSamples() - i0);
    INFO("DC left " << mean);
    CHECK(std::abs(mean) < 0.01);
}

// ── AC-6: auto sample picking is reproducible (R-44) ────────────────────────

TEST_CASE("Sample library order and ties do not depend on the filesystem",
          "[library][R-44]")
{
    const auto dir = scratch_dir("library");
    const auto loop = click_track(120.0, 4.0, kSr);
    // Created in reverse alphabetical order on purpose.
    for (const char* name : { "z_loop.wav", "m_loop.wav", "b_loop.wav", "a_loop.wav" })
        REQUIRE(write_wav(dir.getChildFile(name), loop, kSr));
    // Too short to analyse: no BPM.
    REQUIRE(write_wav(dir.getChildFile("short_riser.wav"), sine(3000.0, 0.005, kSr), kSr));

    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    smp::SampleLibrary lib;
    lib.scan(dir, fmt);
    REQUIRE(lib.size() == 5);

    for (size_t i = 1; i < lib.entries().size(); ++i)
        CHECK(lib.entries()[i - 1].path < lib.entries()[i].path);

    const auto* best = lib.find_nearest_bpm(120.0, "loop");
    REQUIRE(best != nullptr);
    CHECK(best->path.endsWith("a_loop.wav"));

    const auto* riser = lib.find_nearest_bpm(120.0, "riser");
    REQUIRE(riser != nullptr);
    CHECK(riser->path.endsWith("short_riser.wav"));
}
