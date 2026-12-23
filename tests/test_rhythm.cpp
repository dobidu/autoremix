// Rhythm analysis (plan 35-02): beats that follow drift (AN-07), downbeat
// (AN-03), meter flag (AN-09), phrase grid (AN-04), tempo octave (AN-02).

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "dsp/NativeAnalysis.h"
#include "dsp/NativeTrackAnalysis.h"
#include "SignalFactory.h"

#include <algorithm>
#include <cmath>

using namespace autoremix::test;
namespace an = autoremix::dsp::analysis;

namespace {

double nearest_error(const std::vector<double>& xs, double t)
{
    double best = 1e9;
    for (double x : xs) best = std::min(best, std::abs(x - t));
    return best;
}

struct Match { double worst = 0.0; double hit_rate = 0.0; int detected = 0; int truth = 0; };

/** Every true beat (except the first and last `skip`) against its nearest detected beat. */
Match match_beats(const std::vector<double>& detected, const std::vector<double>& truth,
                  double tol = 0.020, size_t skip = 1)
{
    Match m;
    m.detected = (int) detected.size();
    m.truth    = (int) truth.size();
    int hits = 0, n = 0;
    for (size_t i = skip; i + skip < truth.size(); ++i) {
        const double e = nearest_error(detected, truth[i]);
        m.worst = std::max(m.worst, e);
        hits += e <= tol;
        ++n;
    }
    m.hit_rate = n > 0 ? (double) hits / n : 0.0;
    return m;
}

/** Index in `beats` of the beat nearest to `t`. */
int beat_index(const std::vector<double>& beats, double t)
{
    int best = 0;
    for (int i = 0; i < (int) beats.size(); ++i)
        if (std::abs(beats[(size_t) i] - t) < std::abs(beats[(size_t) best] - t)) best = i;
    return best;
}

/** The downbeat phase is right when beats[phase] is a true downbeat. */
bool phase_is_right(const std::vector<double>& beats, int phase, const BeatSignal& s)
{
    if (phase < 0 || phase >= (int) beats.size()) return false;
    return nearest_error(s.downbeats, beats[(size_t) phase]) <= 0.030;
}

} // namespace

// ── AN-07: beats follow drift ───────────────────────────────────────────────

TEST_CASE("AN-07: beats follow a tempo that drifts", "[rhythm][AN-07]")
{
    const double sr = 44100.0;
    const auto [bpm0, bpm1] = GENERATE(std::pair { 120.0, 126.0 }, std::pair { 126.0, 118.0 });
    CAPTURE(bpm0, bpm1);
    const auto sig   = tempo_ramp(bpm0, bpm1, 60.0, sr);
    const auto beats = an::detect_beats(sig.mix, sr);
    const auto m     = match_beats(beats, sig.beats);
    INFO("detected " << m.detected << " true " << m.truth << " worst " << m.worst);
    CHECK(m.worst <= 0.020);
    CHECK(std::abs(m.detected - m.truth) <= 2);
}

TEST_CASE("AN-07: beats on steady drums at 70-174 BPM", "[rhythm][AN-07]")
{
    const double sr  = GENERATE(44100.0, 48000.0);
    const double bpm = GENERATE(70.0, 92.0, 120.0, 140.0, 174.0);
    CAPTURE(sr, bpm);
    const double seconds = 30.0;
    const auto sig = drum_pattern(bpm, seconds, sr);
    std::vector<double> truth;
    const double eighth = 30.0 / bpm * sr;
    for (int64_t k = 0;; ++k) {
        const double at = std::llround((double) (2 * k) * eighth) / sr;
        if (at >= seconds - 0.1) break;
        truth.push_back(at);
    }
    const auto m = match_beats(an::detect_beats(sig, sr), truth);
    INFO("detected " << m.detected << " true " << m.truth << " hit rate " << m.hit_rate);
    CHECK(m.hit_rate >= 0.95);
    CHECK(std::abs(m.detected - m.truth) <= 1);
}

// ── AN-03: downbeat ─────────────────────────────────────────────────────────

TEST_CASE("AN-03: bar 1 is the downbeat, not the first beat", "[rhythm][AN-03]")
{
    const double sr  = 44100.0;
    const double bpm = GENERATE(100.0, 120.0, 128.0);
    const int pickup = GENERATE(0, 1, 2, 3);
    CAPTURE(bpm, pickup);
    BarSpec spec;
    spec.bpm = bpm;
    spec.pickup_beats = pickup;
    const auto sig = bar_pattern(spec, sr);
    const auto r = an::analyze_rhythm(sig.mix, sr);
    REQUIRE(r.bars.size() >= 4);
    INFO("first bar " << r.bars[0] << " true " << sig.downbeats[0] << " confidence " << r.downbeat.confidence);
    CHECK(std::abs(r.bars[0] - sig.downbeats[0]) <= 0.030);
    for (double b : r.bars) CHECK(nearest_error(sig.downbeats, b) <= 0.030);
    CHECK(r.downbeat.confidence > 0.5);
}

TEST_CASE("AN-03: four-on-the-floor alone gives no confident downbeat", "[rhythm][AN-03]")
{
    const double sr = 44100.0;
    BarSpec spec;
    spec.bass_on_one  = false;
    spec.chord_on_one = false;
    const auto sig = bar_pattern(spec, sr);
    const auto r = an::analyze_rhythm(sig.mix, sr);
    CHECK(r.downbeat.confidence < 0.3);
}

TEST_CASE("AN-03: the drums and bass stems find a downbeat the mix hides", "[rhythm][AN-03][stage2]")
{
    const double sr = 44100.0;
    BarSpec spec;
    spec.pickup_beats = 2;
    spec.chord_on_one = false;
    spec.pads_mid_bar = true;                      // loud harmonic changes on beat 3
    const auto sig = bar_pattern(spec, sr);
    const auto beats = an::detect_beats(sig.mix, sr);
    REQUIRE(beats.size() > 8);

    const auto mix = an::estimate_downbeat(sig.mix, sr, beats, 4);
    INFO("mix phase " << mix.phase << " confidence " << mix.confidence);
    CHECK_FALSE((phase_is_right(beats, mix.phase, sig) && mix.confidence > 0.5));

    const auto st = an::estimate_downbeat_stems(sig.drums, sig.bass, sr, beats, 4);
    INFO("stems phase " << st.phase << " confidence " << st.confidence);
    CHECK(phase_is_right(beats, st.phase, sig));
    CHECK(st.confidence > 0.5);
}

// ── AN-09: meter ────────────────────────────────────────────────────────────

TEST_CASE("AN-09: a waltz has 3 beats per bar", "[rhythm][AN-09]")
{
    const double sr  = 44100.0;
    const double bpm = GENERATE(90.0, 120.0, 160.0);
    CAPTURE(bpm);
    BarSpec spec;
    spec.bpm = bpm;
    spec.beats_per_bar   = 3;
    spec.kick_every_beat = false;
    spec.chord_on_one    = false;
    const auto sig = bar_pattern(spec, sr);
    const auto r = an::analyze_rhythm(sig.mix, sr);
    INFO("meter " << r.meter.beats_per_bar << " confidence " << r.meter.confidence);
    CHECK(r.meter.beats_per_bar == 3);
    CHECK(r.meter.confidence >= 0.5);
    REQUIRE(r.bars.size() >= 3);
    const double bar_len = 3.0 * 60.0 / bpm;
    for (size_t i = 1; i < r.bars.size(); ++i)
        CHECK(std::abs((r.bars[i] - r.bars[i - 1]) - bar_len) <= 0.030);
    CHECK(std::abs(r.bars[0] - sig.downbeats[0]) <= 0.030);
}

TEST_CASE("AN-09: 4/4 material stays 4/4", "[rhythm][AN-09]")
{
    const double sr = 44100.0;
    BarSpec spec;
    CHECK(an::analyze_rhythm(bar_pattern(spec, sr).mix, sr).meter.beats_per_bar == 4);
    CHECK(an::analyze_rhythm(drum_pattern(120.0, 30.0, sr), sr).meter.beats_per_bar == 4);
    CHECK(an::analyze_rhythm(tempo_ramp(120.0, 126.0, 30.0, sr).mix, sr).meter.beats_per_bar == 4);
    spec.bass_on_one = spec.chord_on_one = false;              // no accents at all: default 4
    CHECK(an::analyze_rhythm(bar_pattern(spec, sr).mix, sr).meter.beats_per_bar == 4);
}

// ── AN-04: phrase grid ──────────────────────────────────────────────────────

TEST_CASE("AN-04: phrases start on bar 1 and every 4 bars", "[rhythm][AN-04]")
{
    const double sr = 44100.0;
    BarSpec spec;
    spec.pickup_beats = 3;
    spec.seconds = 40.0;
    const auto r = an::analyze_rhythm(bar_pattern(spec, sr).mix, sr);
    REQUIRE(r.phrases.size() >= 3);
    for (size_t i = 0; i < r.phrases.size(); ++i)
        CHECK(r.phrases[i] == r.bars[i * 4]);
}

// ── AN-02: tempo octave ─────────────────────────────────────────────────────

TEST_CASE("AN-02: the tempo estimate names the other octave", "[rhythm][AN-02]")
{
    const double sr  = 44100.0;
    const double bpm = GENERATE(70.0, 120.0, 174.0);
    CAPTURE(bpm);
    const auto t = an::estimate_tempo(drum_pattern(bpm, 30.0, sr), sr);
    REQUIRE(std::abs(t.bpm - bpm) <= 0.5);
    const bool half   = std::abs(t.alt_bpm - bpm / 2.0) <= 0.01 * bpm;
    const bool double_ = std::abs(t.alt_bpm - bpm * 2.0) <= 0.02 * bpm;
    INFO("alt " << t.alt_bpm << " score " << t.alt_score);
    CHECK((half || double_));
    CHECK(t.alt_score > 0.0);
    CHECK(t.alt_score <= 1.0);
}

// ── Model, stage 2, JSON ────────────────────────────────────────────────────

TEST_CASE("AN-03: the track analysis carries meter and downbeat; stage 2 records the stems' bar 1", "[rhythm][analysis-model][stage2]")
{
    const double sr = 44100.0;
    BarSpec spec;
    spec.pickup_beats = 2;
    spec.chord_on_one = false;
    spec.pads_mid_bar = true;
    const auto sig = bar_pattern(spec, sr);
    auto a = an::analyze_mix(sig.mix, sr);
    CHECK(a.stage == 1);
    CHECK(a.beats_per_bar == 4);
    CHECK(a.stem_downbeat_sec < 0.0);
    const auto bars_before = a.structure.bar_times;

    an::refine_with_stems(a, sig.drums, sig.bass, sr);
    CHECK(a.stage == 2);
    CHECK(std::abs(a.stem_downbeat_sec - sig.downbeats[0]) <= 0.030);
    CHECK(a.stem_downbeat_confidence > 0.5);
    CHECK(a.structure.bar_times == bars_before);        // recorded only (listening check, 35-02)
}

TEST_CASE("AN-03: rhythm fields survive JSON; older analyses are recomputed", "[rhythm][analysis-model]")
{
    const double sr = 44100.0;
    BarSpec spec;
    spec.beats_per_bar = 3;
    spec.kick_every_beat = false;
    auto a = an::analyze_mix(bar_pattern(spec, sr).mix, sr);
    a.stage = 2;
    a.stem_downbeat_sec = 1.25;
    a.stem_downbeat_confidence = 0.75;
    const auto b = an::from_json(nlohmann::json::parse(an::to_json(a).dump()));
    REQUIRE(b.has_value());
    CHECK(b->stage == 2);
    CHECK(b->beats_per_bar == a.beats_per_bar);
    CHECK(b->meter_confidence == a.meter_confidence);
    CHECK(b->downbeat_confidence == a.downbeat_confidence);
    CHECK(b->tempo_alt_bpm == a.tempo_alt_bpm);
    CHECK(b->tempo_alt_score == a.tempo_alt_score);
    CHECK(b->stem_downbeat_sec == a.stem_downbeat_sec);
    CHECK(b->stem_downbeat_confidence == a.stem_downbeat_confidence);

    CHECK(an::kAnalysisVersion >= 2);
    auto v1 = an::to_json(a);
    v1["analysis_version"] = 1;
    CHECK_FALSE(an::from_json(v1).has_value());
}
