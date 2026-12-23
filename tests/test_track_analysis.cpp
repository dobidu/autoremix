// TrackAnalysis model and analysis cache (plan 35-01, decision D9).

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include "dsp/NativeTrackAnalysis.h"
#include "session/AnalysisCache.h"
#include "SignalFactory.h"

#include <cmath>

using namespace autoremix::test;
namespace an = autoremix::dsp::analysis;
namespace S  = autoremix::session;

namespace {

juce::AudioBuffer<float> mono_of(const juce::AudioBuffer<float>& b)
{
    juce::AudioBuffer<float> m(1, b.getNumSamples());
    m.clear();
    for (int c = 0; c < b.getNumChannels(); ++c)
        m.addFrom(0, 0, b, c, 0, b.getNumSamples(), 1.0f / (float) b.getNumChannels());
    return m;
}

void check_same_structure(const an::SongStructure& a, const an::SongStructure& b, bool same_cues = true)
{
    CHECK(a.bpm == b.bpm);
    CHECK(a.key == b.key);
    CHECK(a.beat_times == b.beat_times);
    CHECK(a.bar_times == b.bar_times);
    CHECK(a.phrase_times == b.phrase_times);
    CHECK(a.energy_per_bar == b.energy_per_bar);
    CHECK(a.energy_peaks == b.energy_peaks);
    CHECK(a.brightness_per_bar == b.brightness_per_bar);
    CHECK(a.vocal_presence_per_bar == b.vocal_presence_per_bar);
    CHECK(a.section_boundaries == b.section_boundaries);
    CHECK(a.duration_seconds == b.duration_seconds);
    CHECK(a.num_bars == b.num_bars);
    CHECK(a.section_confidence == b.section_confidence);
    CHECK(a.section_group == b.section_group);
    if (!same_cues) return;
    REQUIRE(a.cue_points.size() == b.cue_points.size());
    for (size_t i = 0; i < a.cue_points.size(); ++i) {
        CHECK(a.cue_points[i].name == b.cue_points[i].name);
        CHECK(a.cue_points[i].position_sec == b.cue_points[i].position_sec);
        CHECK(a.cue_points[i].color_rgb == b.cue_points[i].color_rgb);
        CHECK(a.cue_points[i].source == b.cue_points[i].source);
    }
}

bool same_or_both_nan(double a, double b) { return (std::isnan(a) && std::isnan(b)) || a == b; }

juce::File fresh_root(const char* name)
{
    auto d = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("autoremix_tests_analysis").getChildFile(name);
    d.deleteRecursively(false);
    d.createDirectory();
    return d;
}

} // namespace

TEST_CASE("AN-01: analyze_mix fills one model with confidences", "[analysis-model][AN-01]")
{
    const double sr = 44100.0;
    const auto mix = drum_pattern(124.0, 30.0, sr);
    const auto a = an::analyze_mix(mix, sr);

    CHECK(a.stage == 1);
    CHECK(a.analysis_version == an::kAnalysisVersion);
    CHECK(std::abs(a.duration_sec - 30.0) < 1e-6);
    CHECK(a.sample_rate == sr);
    CHECK(std::abs(a.tempo_bpm - 124.0) <= 0.5);
    CHECK(a.tempo_confidence > 0.0);
    CHECK(a.tempo_confidence <= 1.0);
    CHECK(a.key_confidence >= 0.0);
    CHECK(a.key_confidence <= 1.0);
    CHECK(std::isfinite(a.loudness.integrated_lufs));
    CHECK(std::isfinite(a.loudness.short_term_max));
    CHECK(std::isfinite(a.loudness.true_peak_dbtp));
    CHECK(a.loudness.true_peak_dbtp >= a.loudness.sample_peak_dbfs);
    CHECK_FALSE(a.structure.beat_times.empty());
    CHECK_FALSE(a.structure.bar_times.empty());

    // FileAnalysis carries the same values the old analyze_file produced.
    const auto fa = an::to_file_analysis(a);
    CHECK(fa.loaded);
    CHECK(fa.bpm == (float) an::estimate_tempo(mono_of(mix), sr).bpm);
    CHECK(fa.key == an::estimate_key(mono_of(mix), sr).key);
    CHECK(fa.lufs == (float) an::integrated_loudness(mix, sr));
    CHECK(std::abs(fa.duration_sec - 30.0f) < 1e-3f);
}

TEST_CASE("AN-01: the SongStructure view equals analyze_structure", "[analysis-model][AN-01]")
{
    const double sr = 48000.0;
    const auto mix = drum_pattern(100.0, 40.0, sr);
    const auto a = an::analyze_mix(mix, sr);
    // Auto cues differ by design: analyze_mix names them from the section labels (35-04).
    check_same_structure(an::to_song_structure(a), an::analyze_structure(mono_of(mix), sr), false);
    CHECK(a.structure.cue_points.size() == a.sections.size());
}

TEST_CASE("AN-01: an empty buffer gives an invalid analysis", "[analysis-model][AN-01]")
{
    const auto a = an::analyze_mix(juce::AudioBuffer<float>(2, 0), 44100.0);
    CHECK_FALSE(a.valid());
    CHECK_FALSE(an::to_file_analysis(a).loaded);
}

TEST_CASE("AN-01: TrackAnalysis survives a JSON round trip exactly", "[analysis-model][AN-01]")
{
    const double sr = 44100.0;
    auto a = an::analyze_mix(drum_pattern(128.0, 20.0, sr), sr);
    a.loudness.lra_lu = std::nan("");                       // NaN must come back as NaN
    a.structure.cue_points.push_back({ "user cue", 1.25, 0xFF112233u, "user" });

    const auto text = an::to_json(a).dump();
    const auto b = an::from_json(nlohmann::json::parse(text));
    REQUIRE(b.has_value());
    CHECK(b->stage == a.stage);
    CHECK(b->duration_sec == a.duration_sec);
    CHECK(b->sample_rate == a.sample_rate);
    CHECK(b->tempo_bpm == a.tempo_bpm);
    CHECK(b->tempo_confidence == a.tempo_confidence);
    CHECK(b->key == a.key);
    CHECK(b->key_confidence == a.key_confidence);
    CHECK(same_or_both_nan(b->loudness.integrated_lufs, a.loudness.integrated_lufs));
    CHECK(same_or_both_nan(b->loudness.short_term_max, a.loudness.short_term_max));
    CHECK(std::isnan(b->loudness.lra_lu));
    CHECK(same_or_both_nan(b->loudness.true_peak_dbtp, a.loudness.true_peak_dbtp));
    CHECK(same_or_both_nan(b->loudness.sample_peak_dbfs, a.loudness.sample_peak_dbfs));
    check_same_structure(b->structure, a.structure);

    // Another version, or not a TrackAnalysis at all: nothing.
    auto other = an::to_json(a);
    other["analysis_version"] = an::kAnalysisVersion + 1;
    CHECK_FALSE(an::from_json(other).has_value());
    CHECK_FALSE(an::from_json(nlohmann::json::parse(R"({"stage": 1})")).has_value());
    CHECK_FALSE(an::from_json(nlohmann::json::array()).has_value());
}

TEST_CASE("AN-01: the analysis cache stores by content hash and rejects bad entries", "[analysis-model][AN-01][cache]")
{
    const auto root = fresh_root("cache");
    S::AnalysisCache cache(root);
    const std::string hash(64, 'a');

    CHECK_FALSE(cache.lookup(hash).has_value());             // miss

    const double sr = 44100.0;
    const auto a = an::analyze_mix(drum_pattern(120.0, 15.0, sr), sr);
    REQUIRE(cache.store(hash, a).wasOk());
    CHECK(cache.file_for(hash).existsAsFile());
    CHECK(cache.file_for(hash).getParentDirectory().getFileName() == juce::String(hash));
    const auto hit = cache.lookup(hash);
    REQUIRE(hit.has_value());
    CHECK(hit->tempo_bpm == a.tempo_bpm);
    CHECK(hit->structure.bar_times == a.structure.bar_times);

    SECTION("corrupt JSON is a miss and is overwritten by the next store") {
        cache.file_for(hash).replaceWithText("{ not json");
        CHECK_FALSE(cache.lookup(hash).has_value());
        REQUIRE(cache.store(hash, a).wasOk());
        CHECK(cache.lookup(hash).has_value());
    }
    SECTION("another analysis version is a miss") {
        auto j = an::to_json(a);
        j["analysis_version"] = an::kAnalysisVersion + 1;
        cache.file_for(hash).replaceWithText(juce::String(j.dump()));
        CHECK_FALSE(cache.lookup(hash).has_value());
    }
    SECTION("nothing is stored without a hash or for an invalid analysis") {
        CHECK(cache.store("", a).failed());
        CHECK(cache.store(std::string(64, 'b'), an::TrackAnalysis {}).failed());
        CHECK_FALSE(cache.file_for(std::string(64, 'b')).exists());
    }
    root.deleteRecursively(false);
}
