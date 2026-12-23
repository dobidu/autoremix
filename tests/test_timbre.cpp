// Timbre curves per bar (plan 35-03): spectral balance (AN-08), energy curve
// (EN-02), vocal presence from the vocal stem (AN-06), and the TrackAnalysis v3
// fields that carry them.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include "dsp/NativeAnalysis.h"
#include "dsp/NativeTrackAnalysis.h"
#include "SignalFactory.h"

#include <algorithm>
#include <cmath>

using namespace autoremix::test;
namespace an = autoremix::dsp::analysis;

TEST_CASE("AN-08: spectral balance names the band of each bar", "[timbre][AN-08]")
{
    const double sr = 44100.0, bar = 2.0;
    const std::vector<int> bands = { 0, 1, 2, 1, 0 };
    const auto audio = band_bars(bands, bar, sr);
    const auto bars = fixed_bars(bar, bar * (double) bands.size());
    const auto b = an::band_balance_per_bar(audio, sr, bars);
    REQUIRE(b.low.size() == bars.size());
    for (size_t i = 0; i < bars.size(); ++i) {
        const float share[3] = { b.low[i], b.mid[i], b.high[i] };
        INFO("bar " << i << ": " << share[0] << " / " << share[1] << " / " << share[2]);
        CHECK(share[bands[i]] >= 0.8f);
        CHECK(std::abs(share[0] + share[1] + share[2] - 1.0f) < 1e-3f);
    }
    CHECK(b.low_mean > 0.3);
    CHECK(b.high_mean > 0.1);
    CHECK(std::abs(b.low_mean + b.mid_mean + b.high_mean - 1.0) < 1e-3);
}

TEST_CASE("EN-02: energy in dB follows level steps", "[timbre][EN-02]")
{
    const double sr = 44100.0, bar = 2.0;
    const auto audio = sine_segments({ { -20.0, 8.0 }, { -10.0, 8.0 }, { -20.0, 8.0 } }, sr);
    const auto bars = fixed_bars(bar, 24.0);
    const auto e = an::energy_curve(audio, sr, bars);
    REQUIRE(e.db.size() == 12);
    REQUIRE(e.score.size() == 12);
    for (size_t i = 0; i < 12; ++i) {
        const double want = (i >= 4 && i < 8) ? 10.0 : 0.0;
        INFO("bar " << i << " " << e.db[i] << " dB");
        CHECK(std::abs((e.db[i] - e.db[0]) - want) <= 1.0);
    }
    CHECK(e.db[0] < -15.0f);                                   // absolute, not normalised
    CHECK(e.db[0] > -30.0f);
    CHECK(e.score[5] > e.score[1]);
    for (float s : e.score) { CHECK(s >= 0.0f); CHECK(s <= 1.0f); }
}

TEST_CASE("EN-02: onset density counts hits per second", "[timbre][EN-02]")
{
    const double sr = 44100.0, bar = 2.0;
    for (double bpm : { 120.0, 240.0 }) {
        const auto audio = click_track(bpm, 16.0, sr, 2, 64, false);
        const auto bars = fixed_bars(bar, 16.0);
        const auto e = an::energy_curve(audio, sr, bars);
        REQUIRE(e.onset_density.size() == bars.size());
        for (size_t i = 1; i + 1 < bars.size(); ++i) {
            INFO(bpm << " BPM bar " << i << ": " << e.onset_density[i]);
            CHECK(std::abs(e.onset_density[i] - bpm / 60.0) <= 0.1 * bpm / 60.0);
        }
    }
}

namespace {

struct VocalScene {
    juce::AudioBuffer<float> mix, vocals, drums, bass, other;
    std::vector<double> bars;
    std::vector<int> sung = { 4, 5, 6, 7, 12, 13, 14, 15 };
};

VocalScene vocal_scene(double sr)
{
    VocalScene v;
    BarSpec spec;
    spec.bpm = 120.0;
    spec.seconds = 32.0;
    spec.pickup_beats = 0;
    const auto band = bar_pattern(spec, sr);                     // first beat at 0.2 s
    const int n = band.mix.getNumSamples();
    auto voice = vocal_like_stem(v.sung, 16, 2.0, sr);
    v.vocals.setSize(2, n);
    v.vocals.clear();
    for (int c = 0; c < 2; ++c)                                   // shift onto the band's bars
        v.vocals.copyFrom(c, (int) (0.2 * sr), voice, c, 0, std::min(voice.getNumSamples(), n - (int) (0.2 * sr)));
    v.drums.makeCopyOf(band.drums);
    v.bass.makeCopyOf(band.bass);
    v.other.makeCopyOf(band.other);
    v.mix.makeCopyOf(band.mix);
    for (int c = 0; c < 2; ++c) v.mix.addFrom(c, 0, v.vocals, c, 0, n);
    for (int k = 0; k < 16; ++k) v.bars.push_back(0.2 + 2.0 * k);
    return v;
}

} // namespace

TEST_CASE("AN-06: vocal presence from the vocal stem", "[timbre][AN-06]")
{
    const double sr = 44100.0;
    const auto v = vocal_scene(sr);
    const auto p = an::vocal_presence_from_stem(v.vocals, v.mix, sr, v.bars);
    REQUIRE(p.size() == v.bars.size());
    for (size_t i = 0; i < p.size(); ++i) {
        const bool sung = std::find(v.sung.begin(), v.sung.end(), (int) i) != v.sung.end();
        INFO("bar " << i << (sung ? " sung " : " silent ") << p[i]);
        if (sung) CHECK(p[i] > 0.5f);
        else      CHECK(p[i] < 0.1f);
    }
}

TEST_CASE("AN-06/AN-05: stage 2 fills the stem key and the vocal curve", "[timbre][analysis-model][stage2]")
{
    const double sr = 44100.0;
    const auto v = vocal_scene(sr);
    auto a = an::analyze_mix(v.mix, sr);
    REQUIRE(a.valid());
    CHECK(a.vocal_source == "mix");
    CHECK(a.key_source == "mix");
    CHECK(a.mix_key == a.key);
    const auto stage1_vocals = a.structure.vocal_presence_per_bar;
    CHECK(a.curves.vocal_presence_mix == stage1_vocals);
    CHECK(a.curves.low.size() == a.structure.bar_times.size());
    CHECK(a.curves.percussive.size() == a.structure.bar_times.size());
    CHECK(a.curves.energy.size() == a.structure.bar_times.size());
    CHECK(a.key_wheel >= 1);

    an::refine_with_stems(a, v.vocals, v.drums, v.bass, v.other, sr);
    CHECK(a.stage == 2);
    CHECK(a.vocal_source == "stems");
    CHECK(a.curves.vocal_presence_mix == stage1_vocals);        // stage 1 kept
    CHECK(a.structure.vocal_presence_per_bar.size() == a.structure.bar_times.size());
    // Band chords Am F C G over bass A F C G: A minor or its relative, C major.
    INFO("stem key " << a.stem_key);
    CHECK(an::wheel_of(a.stem_key).number == an::wheel_of("C").number);
    CHECK(a.stem_key_confidence > 0.0);
    CHECK(a.key == a.stem_key);                                  // the stems' key replaces the mix's
    CHECK(a.key_source == "stems");
    CHECK(a.structure.key == a.key);
    CHECK(a.key_wheel == an::wheel_of(a.key).number);
    CHECK_FALSE(a.mix_key.empty());
}

TEST_CASE("AN-05: TrackAnalysis v3 round-trips the harmony and timbre fields", "[timbre][analysis-model]")
{
    CHECK(an::kAnalysisVersion == 3);
    const double sr = 44100.0;
    const auto v = vocal_scene(sr);
    auto a = an::analyze_mix(v.mix, sr);
    an::refine_with_stems(a, v.vocals, v.drums, v.bass, v.other, sr);
    a.tuning_cents = 12.5;
    const auto b = an::from_json(nlohmann::json::parse(an::to_json(a).dump()));
    REQUIRE(b.has_value());
    CHECK(b->tuning_cents == a.tuning_cents);
    CHECK(b->key_wheel == a.key_wheel);
    CHECK(b->key_minor == a.key_minor);
    CHECK(b->stem_key == a.stem_key);
    CHECK(b->stem_key_confidence == a.stem_key_confidence);
    CHECK(b->mix_key == a.mix_key);
    CHECK(b->mix_key_confidence == a.mix_key_confidence);
    CHECK(b->key_source == a.key_source);
    CHECK(b->vocal_source == a.vocal_source);
    CHECK(b->curves.low == a.curves.low);
    CHECK(b->curves.mid == a.curves.mid);
    CHECK(b->curves.high == a.curves.high);
    CHECK(b->curves.low_mean == a.curves.low_mean);
    CHECK(b->curves.percussive == a.curves.percussive);
    CHECK(b->curves.energy_db == a.curves.energy_db);
    CHECK(b->curves.onset_density == a.curves.onset_density);
    CHECK(b->curves.energy == a.curves.energy);
    CHECK(b->curves.vocal_presence_mix == a.curves.vocal_presence_mix);
    CHECK(b->structure.vocal_presence_per_bar == a.structure.vocal_presence_per_bar);
}
