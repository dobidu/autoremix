// Compatibility of two tracks (plan 36-01): key shift on the wheel (SG-01),
// tempo ratio (TS-02), the compatibility score and its reasons (SG-02),
// vocal / instrumental roles (SG-03), main-section gain (EN-01) and the
// mashup engine's opt-in auto mode.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include "dsp/NativeAnalysis.h"
#include "dsp/NativeCompatibility.h"
#include "dsp/NativeMashupEngine.h"
#include "dsp/NativeTrackAnalysis.h"
#include "SignalFactory.h"

#include <cmath>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

using namespace autoremix::test;
namespace an  = autoremix::dsp::analysis;
namespace cp  = autoremix::dsp::compat;
namespace eng = autoremix::dsp::engines;
namespace sep = autoremix::dsp::separators;

namespace {

const std::vector<std::string>& all_keys()
{
    static const std::vector<std::string> k = {
        "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B",
        "Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "Abm", "Am", "Bbm", "Bm" };
    return k;
}

/** Key of `key` moved by `s` semitones, in the same mode. */
std::string shifted(const std::string& key, int s)
{
    int root = 0;
    bool minor = false;
    an::parse_key(key, root, minor);
    return std::string(an::kNoteNames[(size_t) (((root + s) % 12 + 12) % 12)]) + (minor ? "m" : "");
}

/** A synthetic analysis with `bars` bars of 2 s, sections as given
 *  (label, start, end), flat curves. */
an::TrackAnalysis make_analysis(double bpm, const std::string& key, int bars,
                                const std::vector<std::tuple<std::string, int, int>>& sections = {})
{
    an::TrackAnalysis a;
    a.duration_sec = 2.0 * bars;
    a.sample_rate  = 44100.0;
    a.tempo_bpm = bpm;
    a.tempo_confidence = bpm > 0.0 ? 0.9 : 0.0;
    a.key = key;
    a.key_confidence = key.empty() ? 0.0 : 0.8;
    a.structure.num_bars = bars;
    for (int i = 0; i < bars; ++i) a.structure.bar_times.push_back(2.0 * i);
    a.structure.vocal_presence_per_bar.assign((size_t) bars, 0.0f);
    a.curves.low.assign((size_t) bars, 0.3f);
    a.curves.mid.assign((size_t) bars, 0.5f);
    a.curves.high.assign((size_t) bars, 0.2f);
    a.curves.percussive.assign((size_t) bars, 0.5f);
    a.curves.energy_db.assign((size_t) bars, -10.0f);
    a.curves.onset_density.assign((size_t) bars, 4.0f);
    a.curves.energy.assign((size_t) bars, 0.5f);
    for (const auto& [label, s, e] : sections) {
        an::Section sec;
        sec.label = label;
        sec.start_bar = s;
        sec.end_bar = e;
        a.sections.push_back(sec);
    }
    return a;
}

/** `times` copies of a buffer back to back. */
juce::AudioBuffer<float> tile(const juce::AudioBuffer<float>& b, int times)
{
    juce::AudioBuffer<float> out(b.getNumChannels(), b.getNumSamples() * times);
    for (int k = 0; k < times; ++k)
        for (int c = 0; c < b.getNumChannels(); ++c)
            out.copyFrom(c, k * b.getNumSamples(), b, c, 0, b.getNumSamples());
    return out;
}

/** Stage-1 analysis of a chord progression with drums, repeated to ≈ 40 s. */
an::TrackAnalysis progression_analysis(int root, double bpm)
{
    const double sr = 44100.0;
    const auto one = chord_progression(root, false, bpm, sr, 0.0, 0.0);
    const int times = std::max(2, (int) std::ceil(40.0 * sr / one.getNumSamples()));
    return an::analyze_mix(tile(one, times), sr);
}

const std::unordered_map<std::string, float> kMute  = { { "vocals", 0.f }, { "drums", 0.f }, { "bass", 0.f }, { "other", 0.f } };
std::unordered_map<std::string, float> only(const std::string& stem)
{
    auto m = kMute;
    m[stem] = 1.0f;
    return m;
}

} // namespace

// ── AC-1: key shift (SG-01) ─────────────────────────────────────────────────

TEST_CASE("SG-01: best key shift for every pair of keys", "[compat][SG-01]")
{
    for (const auto& ka : all_keys())
        for (const auto& kb : all_keys()) {
            const auto k = cp::best_key_shift(ka, kb);
            INFO(ka << " vs " << kb << ": shift " << k.semitones << " (" << k.relation << ")");
            CHECK(k.known);
            CHECK(k.semitones >= -3);
            CHECK(k.semitones <= 3);
            CHECK_FALSE(k.reason.empty());
            if (ka == kb || an::wheel_of(ka).number == an::wheel_of(kb).number) CHECK(k.semitones == 0);
            // Same relation reached with a bigger shift never scores higher.
            for (int s1 = -3; s1 <= 3; ++s1)
                for (int s2 = -3; s2 <= 3; ++s2)
                    if (std::abs(s1) < std::abs(s2)
                        && an::key_distance(ka, shifted(kb, s1)) == an::key_distance(ka, shifted(kb, s2))
                        && an::wheel_of(shifted(kb, s1)).minor == an::wheel_of(shifted(kb, s2)).minor)
                        CHECK(cp::key_shift_score(ka, kb, s1) > cp::key_shift_score(ka, kb, s2));
        }
    CHECK(cp::best_key_shift("C", "D").semitones == -2);
    CHECK(cp::best_key_shift("C", "D").relation == "same");
    CHECK(cp::best_key_shift("C", "G").semitones == 0);
    CHECK(cp::best_key_shift("C", "G").relation == "fifth");
    CHECK(cp::best_key_shift("C", "Am").relation == "relative");
}

TEST_CASE("SG-01: an unknown key gives no shift", "[compat][SG-01]")
{
    for (const auto& [ka, kb] : std::vector<std::pair<std::string, std::string>>{ { "", "C" }, { "Am", "" }, { "", "" } }) {
        const auto k = cp::best_key_shift(ka, kb);
        CHECK(k.semitones == 0);
        CHECK_FALSE(k.known);
        CHECK(k.reason.find("key unknown") != std::string::npos);
    }
}

// ── AC-2: tempo ratio (TS-02) ───────────────────────────────────────────────

TEST_CASE("TS-02: tempo ratio with the least stretch", "[compat][TS-02]")
{
    struct Case { double a, b, ratio, eff; };
    for (const auto& c : std::vector<Case>{ { 170, 85, 2.0, 170 }, { 85, 170, 0.5, 85 },
                                             { 120, 90, 4.0 / 3.0, 120 }, { 128, 126, 1.0, 126 } }) {
        const auto t = cp::tempo_ratio(c.a, c.b);
        INFO(c.a << " / " << c.b << ": ratio " << t.ratio << ", effective " << t.effective_bpm << ", stretch " << t.stretch);
        CHECK(t.known);
        CHECK(std::abs(t.ratio - c.ratio) < 1e-9);
        CHECK(std::abs(t.effective_bpm - c.eff) < 1e-6);
        CHECK(t.stretch <= 0.02);
        CHECK_FALSE(t.reason.empty());
    }
    const auto u = cp::tempo_ratio(140, 0);
    CHECK_FALSE(u.known);
    CHECK(u.ratio == 1.0);
    CHECK(u.stretch == 0.0);
    // A ratio other than 1 has to save at least 5 % of stretch: 103 × 4⁄3 is
    // closer to 120 than 103 is, but not by enough.
    CHECK(cp::tempo_ratio(120, 103).ratio == 1.0);
    CHECK(std::abs(cp::tempo_ratio(120, 100).ratio - 4.0 / 3.0) < 1e-9);
}

// ── AC-3: score and reasons (SG-02) ─────────────────────────────────────────

TEST_CASE("SG-02: same chords beat a fifth and a fifth beats a tritone", "[compat][SG-02]")
{
    const auto c120  = progression_analysis(0, 120.0);
    const auto c120b = progression_analysis(0, 120.0);
    const auto g120  = progression_analysis(7, 120.0);
    const auto fs120 = progression_analysis(6, 120.0);
    const double same = cp::compatibility(c120, c120b).score;
    const double fifth = cp::compatibility(c120, g120).score;
    const double tritone = cp::compatibility(c120, fs120).score;
    INFO("same " << same << ", fifth " << fifth << ", tritone " << tritone);
    CHECK(same > fifth);
    CHECK(fifth > tritone);

    const auto c170 = progression_analysis(0, 170.0);
    const auto c85  = progression_analysis(0, 85.0);
    // Score without the vocal-fit term: the stage-1 vocal heuristic reads the
    // two synthetic renderings differently (vocal fit is checked in SG-03).
    auto without_vocal = [](const cp::Compatibility& c) {
        double s = 0.0, w = 0.0;
        for (const auto& t : c.terms)
            if (t.name != "vocal_fit") { s += t.weight * t.value; w += t.weight; }
        return s / w;
    };
    const double same170 = without_vocal(cp::compatibility(c170, c170));
    const double half = without_vocal(cp::compatibility(c170, c85));
    INFO("170/170 " << same170 << ", 170/85 " << half);
    CHECK(same170 > 0.0);
    CHECK(std::abs(half - same170) <= 0.05);

    // JSON round trip keeps the chroma and the score.
    REQUIRE(c120.chroma.size() == 12);
    const auto ra = an::from_json(an::to_json(c120));
    const auto rb = an::from_json(an::to_json(g120));
    REQUIRE(ra.has_value());
    REQUIRE(rb.has_value());
    CHECK(ra->chroma == c120.chroma);
    CHECK(std::abs(cp::compatibility(*ra, *rb).score - fifth) < 1e-9);
    // Version 4 entries (no chroma) are computed again.
    CHECK(an::kAnalysisVersion == 5);
    auto v4 = an::to_json(c120);
    v4["analysis_version"] = 4;
    CHECK_FALSE(an::from_json(v4).has_value());
}

TEST_CASE("SG-02: every term has a reason and unknown inputs are neutral", "[compat][SG-02]")
{
    const auto a = make_analysis(124.0, "Am", 32, { { "intro", 0, 8 }, { "drop", 8, 24 }, { "outro", 24, 32 } });
    const auto c = cp::compatibility(a, a);
    REQUIRE(c.terms.size() == 5);
    double wsum = 0.0;
    for (const auto& t : c.terms) {
        INFO(t.name << " = " << t.value << ": " << t.reason);
        CHECK_FALSE(t.reason.empty());
        CHECK(std::isfinite(t.value));
        wsum += t.weight;
    }
    CHECK(std::abs(wsum - 1.0) < 1e-9);

    an::TrackAnalysis blank;
    blank.duration_sec = 100.0;
    const auto u = cp::compatibility(blank, blank);
    REQUIRE(u.terms.size() == 5);
    for (const auto& t : u.terms) {
        INFO(t.name << ": " << t.reason);
        CHECK(t.value == 0.5);
        CHECK(t.reason.find("not measured") != std::string::npos);
    }
    CHECK(std::isfinite(u.score));
    CHECK(u.gain_db == 0.0);
}

// ── AC-4: roles and gain (SG-03, EN-01) ─────────────────────────────────────

TEST_CASE("SG-03: the track that sings in its drops gives the vocal", "[compat][SG-03]")
{
    const std::vector<std::tuple<std::string, int, int>> form = { { "intro", 0, 8 }, { "drop", 8, 24 }, { "outro", 24, 32 } };
    auto a = make_analysis(124.0, "Am", 32, form);
    for (int i = 8; i < 24; ++i) a.structure.vocal_presence_per_bar[(size_t) i] = 1.0f;
    const auto b = make_analysis(124.0, "Am", 32, form);

    const auto r = cp::suggest_roles(a, b);
    INFO(r.reason);
    CHECK(r.a_vocal);
    CHECK(r.confidence > 0.5);
    const auto s = cp::suggest_roles(b, a);
    CHECK_FALSE(s.a_vocal);
    CHECK(s.confidence > 0.5);
}

TEST_CASE("EN-01: gain matches the main sections, not the whole song", "[compat][EN-01]")
{
    const std::vector<std::tuple<std::string, int, int>> form = { { "intro", 0, 8 }, { "drop", 8, 24 }, { "outro", 24, 32 } };
    const auto a = make_analysis(124.0, "Am", 32, form);
    auto b = make_analysis(124.0, "Am", 32, form);
    for (int i = 8; i < 24; ++i) b.curves.energy_db[(size_t) i] = -19.0f;

    const double g = cp::main_section_gain_db(a, b);
    CHECK(std::abs(g - 9.0) <= 0.5);
    // Whole-song level difference (mean power over every bar) is smaller.
    auto mean_db = [](const an::TrackAnalysis& t) {
        double p = 0.0;
        for (float d : t.curves.energy_db) p += std::pow(10.0, d / 10.0);
        return 10.0 * std::log10(p / (double) t.curves.energy_db.size());
    };
    CHECK(mean_db(a) - mean_db(b) < g - 1.0);
    CHECK(std::abs(cp::compatibility(a, b).gain_db - g) < 1e-9);
    // Clamped to ±12 dB.
    for (auto& d : b.curves.energy_db) d = -40.0f;
    CHECK(cp::main_section_gain_db(a, b) == 12.0);
}

// ── AC-5: engine opt-in ─────────────────────────────────────────────────────

namespace {

sep::NativeStems golden_a()
{
    const double sr = 44100.0;
    sep::NativeStems s;
    s.drums = drum_pattern(120.0, 6.0, sr);
    s.other = triad({ 60, 64, 67 }, 6.0, sr);
    return s;
}

sep::NativeStems golden_b()
{
    const double sr = 44100.0;
    sep::NativeStems s;
    s.drums = drum_pattern(120.0, 6.0, sr);
    s.other = triad({ 48, 52, 55 }, 6.0, sr);      // C major an octave down
    return s;
}

} // namespace

TEST_CASE("Mashup: with auto off and no analyses the render is unchanged", "[compat][mashup]")
{
    const double sr = 44100.0;
    eng::MashupParams p;
    const auto r = eng::mashup(golden_a(), golden_b(), sr, p);
    REQUIRE(r.buffer.getNumSamples() > 0);
    // No RubberBand pass on this pair: the hash does not depend on it.
    CHECK(std::abs(r.stretch_factor_b - 1.0) <= 1e-3);
    CHECK(r.semitone_shift_b == 0);
    INFO("hash " << audio_hash(r.buffer));
    CHECK(audio_hash(r.buffer) == 5455337401848881392ull);   // golden: the 35-04 engine
}

TEST_CASE("Mashup: auto tempo ratio plays a half-time B at its own speed", "[compat][mashup][TS-02]")
{
    const double sr = 44100.0;
    sep::NativeStems a, b;
    a.drums = drum_pattern(170.0, 6.0, sr);
    b.drums = drum_pattern(85.0, 6.0, sr);
    const auto ta = make_analysis(170.0, "C", 8), tb = make_analysis(85.0, "C", 8);

    eng::MashupParams p;
    p.stem_gains_a = kMute;
    p.stem_gains_b = only("drums");
    p.analysis_a = &ta;
    p.analysis_b = &tb;
    const auto off = eng::mashup(a, b, sr, p);
    CHECK(std::abs(off.stretch_factor_b - 0.5) < 1e-6);

    p.auto_tempo_ratio = true;
    const auto on = eng::mashup(a, b, sr, p);
    INFO("stretch " << on.stretch_factor_b << ", ratio " << on.tempo_ratio_b);
    CHECK(std::abs(on.stretch_factor_b - 1.0) <= 0.02);
    CHECK(on.tempo_ratio_b == 2.0);

    // A user target tempo wins.
    p.has_target_bpm = true;
    p.target_bpm = 170.0f;
    const auto user = eng::mashup(a, b, sr, p);
    CHECK(std::abs(user.stretch_factor_b - 0.5) < 1e-6);
    CHECK(user.tempo_ratio_b == 1.0);
}

TEST_CASE("Mashup: auto key shift moves B by the best shift", "[compat][mashup][SG-01]")
{
    const double sr = 44100.0;
    sep::NativeStems a, b;
    a.other = triad({ 60, 64, 67 }, 3.0, sr);       // C major
    b.other = triad({ 66, 70, 73 }, 3.0, sr);       // F# major
    const auto ta = make_analysis(0.0, "C", 2), tb = make_analysis(0.0, "F#", 2);

    eng::MashupParams p;
    p.stem_gains_a = kMute;
    p.stem_gains_b = only("other");
    p.analysis_a = &ta;
    p.analysis_b = &tb;
    const auto off = eng::mashup(a, b, sr, p);
    CHECK(std::abs(off.semitone_shift_b) == 6);

    p.auto_key_shift = true;
    const auto on = eng::mashup(a, b, sr, p);
    CHECK(on.semitone_shift_b == cp::best_key_shift("C", "F#").semitones);
    CHECK(std::abs(on.semitone_shift_b) == 1);

    // A user target key wins.
    p.target_key = "D";
    const auto user = eng::mashup(a, b, sr, p);
    CHECK(user.semitone_shift_b == an::semitone_delta("F#", "D"));
}

TEST_CASE("Mashup: auto gain match gives B the main-section gain", "[compat][mashup][EN-01]")
{
    const double sr = 44100.0;
    sep::NativeStems a, b;
    a.drums = drum_pattern(120.0, 4.0, sr);
    b.drums = drum_pattern(120.0, 4.0, sr);
    const std::vector<std::tuple<std::string, int, int>> form = { { "drop", 0, 8 } };
    const auto ta = make_analysis(120.0, "C", 8, form);
    auto tb = make_analysis(120.0, "C", 8, form);
    for (auto& d : tb.curves.energy_db) d = -16.0f;

    eng::MashupParams p;
    p.analysis_a = &ta;
    p.analysis_b = &tb;
    CHECK(eng::mashup(a, b, sr, p).gain_db_b == 0.0);
    p.auto_gain_match = true;
    const auto on = eng::mashup(a, b, sr, p);
    CHECK(std::abs(on.gain_db_b - 6.0) < 1e-6);
}
