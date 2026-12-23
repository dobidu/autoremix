// Song structure (plan 35-04): section boundaries from self-similarity (AN-10),
// section labels and repetition groups (AN-12), tempo gate for beatless audio.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include "dsp/NativeAnalysis.h"
#include "dsp/NativeTrackAnalysis.h"
#include "SignalFactory.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <string>

using namespace autoremix::test;
namespace an = autoremix::dsp::analysis;

namespace {

std::string join(const std::vector<std::string>& v)
{
    std::ostringstream o;
    for (const auto& s : v) o << s << " ";
    return o.str();
}

std::vector<double> boundary_times(const an::SongStructure& s)
{
    std::vector<double> t;
    for (int b : s.section_boundaries)
        if (b > 0 && b < (int) s.bar_times.size()) t.push_back(s.bar_times[(size_t) b]);
    return t;
}

std::string describe(const std::vector<double>& xs)
{
    std::ostringstream o;
    o.precision(4);
    for (double x : xs) o << x << " ";
    return o.str();
}

/** Every true section start after the first is within ±1 bar of a detected one;
 *  returns the number of detected starts with no true start within ±1 bar. */
int check_boundaries(const SongForm& f, const an::SongStructure& s)
{
    const auto det = boundary_times(s);
    INFO("true " << describe(f.section_starts) << "| detected " << describe(det));
    for (size_t i = 1; i < f.section_starts.size(); ++i) {
        double best = 1e9;
        for (double d : det) best = std::min(best, std::abs(d - f.section_starts[i]));
        CHECK(best <= f.bar_sec * 1.05);
    }
    int extra = 0;
    for (double d : det) {
        double best = 1e9;
        for (size_t i = 1; i < f.section_starts.size(); ++i) best = std::min(best, std::abs(d - f.section_starts[i]));
        extra += best > f.bar_sec * 1.05;
    }
    return extra;
}

} // namespace

TEST_CASE("AN-10: section boundaries of a song form", "[structure][AN-10]")
{
    const double sr = 44100.0;
    for (double bpm : { 100.0, 120.0, 140.0 }) {
        const auto f = song_form(standard_form(), bpm, sr);
        const auto s = an::analyze_structure(f.mix, sr);
        INFO(bpm << " BPM");
        CHECK(check_boundaries(f, s) <= 1);
        for (int b : s.section_boundaries) {                      // on the 4-bar phrase grid
            INFO("boundary bar " << b);
            CHECK(b % 4 == 0);
        }
        CHECK(s.section_confidence.size() == s.section_boundaries.size());
    }
}

TEST_CASE("AN-10: a key change with the same energy is a boundary", "[structure][AN-10]")
{
    const double sr = 44100.0;
    const auto f = song_form({ { "intro", 4 }, { "verse", 8 }, { "verse", 8, 5 }, { "outro", 4 } }, 120.0, sr);
    const auto s = an::analyze_structure(f.mix, sr);
    const auto det = boundary_times(s);
    INFO("detected " << describe(det) << " want " << f.section_starts[2]);
    double best = 1e9;
    for (double d : det) best = std::min(best, std::abs(d - f.section_starts[2]));
    CHECK(best <= f.bar_sec * 1.05);
}

TEST_CASE("AN-10: a one-bar drum fill is not a section", "[structure][AN-10]")
{
    const double sr = 44100.0;
    SectionSpec verse { "verse", 16 };
    verse.fill_bar = 7;
    const auto f = song_form({ { "intro", 4 }, verse, { "outro", 4 } }, 120.0, sr);
    const auto s = an::analyze_structure(f.mix, sr);
    const double fill = f.section_starts[1] + 7 * f.bar_sec;
    for (double d : boundary_times(s)) {
        INFO("boundary at " << d << ", fill at " << fill);
        CHECK(std::abs(d - fill) > 2.5 * f.bar_sec);
    }
}

TEST_CASE("AN-12: section labels and groups of a song form", "[structure][AN-12]")
{
    const double sr = 44100.0;
    const auto f = song_form(standard_form(), 120.0, sr);
    auto a = an::analyze_mix(f.mix, sr);
    std::vector<std::string> got;
    for (const auto& s : a.sections) got.push_back(s.label);
    INFO("labels " << join(got) << "| want " << join(f.labels));
    CHECK(got == f.labels);
    if (got == f.labels) {
        CHECK(a.sections[3].group == a.sections[5].group);        // both drops
        CHECK(a.sections[4].group != a.sections[3].group);        // breakdown
        for (const auto& s : a.sections) {
            CHECK(s.end_bar > s.start_bar);
            CHECK(s.label_confidence > 0.0f);
        }
    }

    // Auto cues: one per section, at its start, named from the label.
    REQUIRE(a.structure.cue_points.size() == a.sections.size());
    for (size_t i = 0; i < a.sections.size(); ++i) {
        const auto& c = a.structure.cue_points[i];
        CHECK(c.source == "auto");
        CHECK(c.name.rfind(a.sections[i].label, 0) == 0);
        CHECK(c.position_sec == a.structure.bar_times[(size_t) a.sections[i].start_bar]);
    }

    an::refine_with_stems(a, f.vocals, f.drums, f.bass, f.other, sr);
    std::vector<std::string> got2;
    for (const auto& s : a.stem_sections) got2.push_back(s.label);
    INFO("stage 2 labels " << join(got2));
    CHECK(got2 == f.labels);
}

TEST_CASE("AN-12: sections survive JSON; v3 analyses are recomputed", "[structure][analysis-model]")
{
    CHECK(an::kAnalysisVersion == 4);
    const double sr = 44100.0;
    const auto f = song_form({ { "intro", 4 }, { "verse", 8 }, { "drop", 8 }, { "outro", 4 } }, 120.0, sr);
    auto a = an::analyze_mix(f.mix, sr);
    an::refine_with_stems(a, f.vocals, f.drums, f.bass, f.other, sr);
    REQUIRE_FALSE(a.sections.empty());
    const auto b = an::from_json(nlohmann::json::parse(an::to_json(a).dump()));
    REQUIRE(b.has_value());
    REQUIRE(b->sections.size() == a.sections.size());
    REQUIRE(b->stem_sections.size() == a.stem_sections.size());
    for (size_t i = 0; i < a.sections.size(); ++i) {
        CHECK(b->sections[i].start_bar == a.sections[i].start_bar);
        CHECK(b->sections[i].end_bar == a.sections[i].end_bar);
        CHECK(b->sections[i].label == a.sections[i].label);
        CHECK(b->sections[i].group == a.sections[i].group);
        CHECK(b->sections[i].boundary_confidence == a.sections[i].boundary_confidence);
        CHECK(b->sections[i].label_confidence == a.sections[i].label_confidence);
    }
    CHECK(b->structure.section_confidence == a.structure.section_confidence);
    CHECK(b->structure.section_group == a.structure.section_group);
}

TEST_CASE("Tempo: beatless audio is not a confident tempo", "[structure][tempo]")
{
    const double sr = 44100.0;
    const auto triads = triad({ 57, 60, 64 }, 20.0, sr);
    const auto tone = sine(440.0, 20.0, sr);
    const auto pads = beatless_pads(30.0, sr);
    for (const auto* b : { &triads, &tone, &pads }) {
        const auto t = an::estimate_tempo(*b, sr);
        INFO("bpm " << t.bpm << " conf " << t.confidence);
        CHECK(t.confidence <= 0.2);
    }
    const auto drums = drum_pattern(120.0, 20.0, sr);
    CHECK(an::estimate_tempo(drums, sr).confidence > 0.5);
}
