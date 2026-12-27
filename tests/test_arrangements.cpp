// Arrangements and structure anchors (plan 36-03): phrase lock (former 34-04),
// drum swap by phrase (AR-01), vocal over instrumental with a carve-out
// (AR-02), half-time pairing (AR-03), breakdown-to-drop handoff (AR-04),
// section-label / cue anchors and chop_at_cues for the structured remix, and
// the quieter-first-chorus label rule.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include "dsp/NativeAnalysis.h"
#include "dsp/NativeArrangements.h"
#include "dsp/NativeMashupEngine.h"
#include "dsp/NativePresetLoaders.h"
#include "dsp/NativeSampleEngine.h"
#include "dsp/NativeStructuredRemixEngine.h"
#include "dsp/NativeTrackAnalysis.h"
#include "SignalFactory.h"

#include <cmath>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

using namespace autoremix::test;
namespace an  = autoremix::dsp::analysis;
namespace ar  = autoremix::dsp::arrangements;
namespace eng = autoremix::dsp::engines;
namespace sep = autoremix::dsp::separators;

namespace {

constexpr double kSr = 44100.0;

using Sections = std::vector<std::tuple<std::string, int, int>>;

/** Analysis with an exact 4/4 grid from t = `t0` at `bpm` and the given sections. */
an::TrackAnalysis grid(double bpm, int bars, const Sections& sections = {}, double t0 = 0.0)
{
    an::TrackAnalysis a;
    const double bar = 240.0 / bpm;
    a.duration_sec = t0 + bar * bars;
    a.sample_rate = kSr;
    a.tempo_bpm = bpm;
    a.tempo_confidence = 0.9;
    a.key = "C";
    a.structure.bpm = bpm;
    a.structure.num_bars = bars;
    a.structure.duration_seconds = a.duration_sec;
    for (int i = 0; i < bars; ++i) a.structure.bar_times.push_back(t0 + bar * i);
    for (int i = 0; i < 4 * bars; ++i) a.structure.beat_times.push_back(t0 + bar * i / 4.0);
    a.curves.energy_db.assign((size_t) bars, -10.0f);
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

double band_db(const juce::AudioBuffer<float>& b, double hz, double t0, double t1)
{
    return 10.0 * std::log10(tone_power(b, kSr, hz, t0, t1) + 1e-30);
}

bool finite(const juce::AudioBuffer<float>& b)
{
    for (int c = 0; c < b.getNumChannels(); ++c)
        for (int i = 0; i < b.getNumSamples(); ++i)
            if (!std::isfinite(b.getSample(c, i))) return false;
    return true;
}

/** Short tone bursts of `hz` on every beat (a pitched "drum"). */
juce::AudioBuffer<float> tone_clicks(double hz, double bpm, double seconds, double t0 = 0.0)
{
    juce::AudioBuffer<float> b(2, (int) (seconds * kSr));
    b.clear();
    const double beat = 60.0 / bpm;
    for (double t = t0; t < seconds; t += beat) {
        const int at = (int) std::llround(t * kSr);
        for (int i = 0; i < (int) (0.08 * kSr) && at + i < b.getNumSamples(); ++i) {
            const float v = 0.6f * std::exp(-i / (0.02f * (float) kSr))
                          * (float) std::sin(6.283185307179586 * hz * i / kSr);
            b.setSample(0, at + i, v);
            b.setSample(1, at + i, v);
        }
    }
    return b;
}

juce::AudioBuffer<float> gated(juce::AudioBuffer<float> b, double on0, double on1)
{
    for (int c = 0; c < b.getNumChannels(); ++c)
        for (int i = 0; i < b.getNumSamples(); ++i) {
            const double t = i / kSr;
            if (t < on0 || t >= on1) b.setSample(c, i, 0.0f);
        }
    return b;
}

const std::unordered_map<std::string, float> kMute = { { "vocals", 0.f }, { "drums", 0.f }, { "bass", 0.f }, { "other", 0.f } };
std::unordered_map<std::string, float> only(const std::string& stem)
{
    auto m = kMute;
    m[stem] = 1.0f;
    return m;
}

an::CuePoint cue(const std::string& name, double t, const std::string& source = "user")
{
    an::CuePoint c;
    c.name = name;
    c.position_sec = t;
    c.source = source;
    return c;
}

/** Detector offset on an unstretched drum pattern (≈ −25 ms, see 36-02). */
double onset_bias(double bpm)
{
    const double beat = 60.0 / bpm;
    const auto ref = drum_pattern(bpm, 20.0, kSr);
    const auto on = an::detect_onsets(ref, kSr);
    double bias = 0.0;
    for (double t : on) bias += t - std::round(t / (beat / 2.0)) * beat / 2.0;
    return on.empty() ? 0.0 : bias / (double) on.size();
}

} // namespace

// ── AC-1: phrase lock ───────────────────────────────────────────────────────

TEST_CASE("34-04: phrase lock anchors on a shared user cue then main sections then bar 0", "[arrangements][phrase-lock]")
{
    const auto ta = grid(124.0, 48, { { "verse", 0, 16 }, { "drop", 16, 32 }, { "outro", 32, 48 } }, 0.25);
    const auto tb = grid(128.0, 40, { { "intro", 0, 8 }, { "drop", 8, 24 }, { "outro", 24, 40 } }, 0.10);
    const double sa = 1.0, sb = 128.0 / 124.0;
    const auto& A = ta.structure.bar_times;
    const auto& B = tb.structure.bar_times;

    auto l = ar::phrase_lock(ta, tb, sa, sb);
    CHECK(std::abs(l.offset_sec - (A[16] * sa - B[8] * sb)) < 1e-9);
    CHECK(l.anchor == "main sections");

    l = ar::phrase_lock(ta, tb, sa, sb, { cue("Hook", A[20]) }, { cue("hook", B[4]) });
    CHECK(std::abs(l.offset_sec - (A[20] * sa - B[4] * sb)) < 1e-9);
    CHECK(l.anchor == "cue hook");

    // Auto cues never anchor the lock.
    l = ar::phrase_lock(ta, tb, sa, sb, { cue("drop", A[16], "auto") }, { cue("drop", B[2], "auto") });
    CHECK(l.anchor == "main sections");

    // No sections, no energy curve: bar 0 on bar 0.
    auto ta0 = grid(124.0, 48, {}, 0.25), tb0 = grid(128.0, 40, {}, 0.10);
    ta0.curves.energy.clear();
    tb0.curves.energy.clear();
    ta0.curves.energy_db.clear();
    tb0.curves.energy_db.clear();
    l = ar::phrase_lock(ta0, tb0, sa, sb);
    CHECK(std::abs(l.offset_sec - (A[0] * sa - B[0] * sb)) < 1e-9);
}

TEST_CASE("34-04: overlay with phrase lock puts B's beats on A's grid", "[arrangements][phrase-lock]")
{
    const auto ta = grid(124.0, 24, { { "verse", 0, 8 }, { "drop", 8, 24 } }, 0.25);
    const auto tb = grid(128.0, 24, { { "intro", 0, 4 }, { "drop", 4, 24 } });
    sep::NativeStems a, b;
    a.other = sine(440.0, ta.duration_sec, kSr, 0.3f);
    b.drums = drum_pattern(128.0, tb.duration_sec, kSr);
    eng::MashupParams mp;
    mp.analysis_a = &ta;
    mp.analysis_b = &tb;
    mp.phrase_lock = true;
    mp.stem_gains_a = only("other");
    mp.stem_gains_b = only("drums");
    const auto r = eng::mashup(a, b, kSr, mp);
    REQUIRE(r.buffer.getNumSamples() > 0);
    const double sb = 128.0 / 124.0;
    CHECK(std::abs(r.b_offset_sec - (ta.structure.bar_times[8] - tb.structure.bar_times[4] * sb)) <= 1.0 / kSr);
    CHECK(std::abs(r.buffer.getNumSamples() / kSr - ta.duration_sec) <= 0.05);   // A's length

    const double beat = 60.0 / 124.0, bias = onset_bias(124.0);
    const auto onsets = an::detect_onsets(r.buffer, kSr);
    int checked = 0;
    for (double t : onsets) {
        if (t < r.b_offset_sec + 1.0) continue;
        const double rel = t - bias - 0.25;
        const double err = std::abs(rel - std::round(rel / (beat / 2.0)) * beat / 2.0);
        UNSCOPED_INFO("onset " << t << " s, " << err * 1000.0 << " ms off A's grid");
        CHECK(err <= 0.010);
        ++checked;
    }
    CHECK(checked >= 8);
}

// ── AC-2: drum swap (AR-01) ─────────────────────────────────────────────────

TEST_CASE("AR-01: drum swap spans are A's main sections on phrase edges", "[arrangements][AR-01]")
{
    const auto ta = grid(120.0, 48, { { "verse", 0, 15 }, { "drop", 15, 33 }, { "verse", 33, 48 } });
    const auto spans = ar::drum_swap_spans(ta);
    REQUIRE(spans.size() == 1);
    CHECK(spans[0].first == 16);
    CHECK(spans[0].second == 32);
}

TEST_CASE("AR-01: B's drums play under A's drop and A's elsewhere", "[arrangements][AR-01]")
{
    const auto ta = grid(120.0, 48, { { "verse", 0, 16 }, { "drop", 16, 32 }, { "verse", 32, 48 } });
    const auto tb = grid(120.0, 48, { { "verse", 0, 16 }, { "drop", 16, 48 } });
    sep::NativeStems a, b;
    a.drums = tone_clicks(1000.0, 120.0, ta.duration_sec);
    a.other = sine(440.0, ta.duration_sec, kSr, 0.2f);
    b.drums = tone_clicks(3000.0, 120.0, tb.duration_sec);
    b.other = sine(660.0, tb.duration_sec, kSr, 0.2f);
    eng::MashupParams mp;
    mp.analysis_a = &ta;
    mp.analysis_b = &tb;
    mp.arrangement = "drum_swap";
    const auto r = eng::mashup(a, b, kSr, mp);
    REQUIRE(r.buffer.getNumSamples() > 0);
    CHECK(finite(r.buffer));
    const double bar = 2.0;
    // Inside the drop (bars 17–31): B's drums, not A's.
    CHECK(band_db(r.buffer, 3000.0, 17 * bar, 31 * bar) >= band_db(r.buffer, 1000.0, 17 * bar, 31 * bar) + 20.0);
    // Outside (bars 1–15 and 33–47): A's drums, not B's.
    CHECK(band_db(r.buffer, 1000.0, 1 * bar, 15 * bar) >= band_db(r.buffer, 3000.0, 1 * bar, 15 * bar) + 20.0);
    CHECK(band_db(r.buffer, 1000.0, 33 * bar, 47 * bar) >= band_db(r.buffer, 3000.0, 33 * bar, 47 * bar) + 20.0);
    // B's other stems stay out; A's other stays in.
    CHECK(band_db(r.buffer, 660.0, 0.0, 48 * bar) <= band_db(r.buffer, 440.0, 0.0, 48 * bar) - 30.0);
    // No click at the switches: no step above the larger of A's and B's own
    // (B's 3 kHz bursts step further per sample than A's 1 kHz ones).
    const double own = std::max(max_step(r.buffer, 0, 1, (int) (14 * bar * kSr)),
                                max_step(r.buffer, 0, (int) (18 * bar * kSr), (int) (30 * bar * kSr)));
    for (double sw : { 16 * bar, 32 * bar })
        CHECK(max_step(r.buffer, 0, (int) ((sw - 1.0) * kSr), (int) ((sw + 1.0) * kSr)) <= own + 0.05);
}

// ── AC-3: vocal over instrumental (AR-02) ───────────────────────────────────

TEST_CASE("AR-02: the carve-out dips the instrumental's mids only while the vocal sings", "[arrangements][AR-02]")
{
    const auto inst0 = sine_chord({ 100.0, 2000.0 }, 8.0, kSr, 0.3f);
    const auto vocal = gated(sine(1500.0, 8.0, kSr, 0.3f), 2.0, 4.0);
    auto inst = inst0;
    ar::vocal_carve(inst, vocal, kSr);
    const double sung = band_db(inst0, 2000.0, 2.5, 3.8) - band_db(inst, 2000.0, 2.5, 3.8);
    const double quiet = band_db(inst0, 2000.0, 5.5, 7.5) - band_db(inst, 2000.0, 5.5, 7.5);
    INFO("dip while sung " << sung << " dB, while silent " << quiet << " dB");
    CHECK(sung >= 3.0);
    CHECK(sung <= 6.5);
    CHECK(std::abs(quiet) <= 0.5);
    CHECK(std::abs(band_db(inst0, 100.0, 2.5, 3.8) - band_db(inst, 100.0, 2.5, 3.8)) <= 0.5);
    CHECK(std::abs(band_db(inst0, 100.0, 5.5, 7.5) - band_db(inst, 100.0, 5.5, 7.5)) <= 0.5);
}

TEST_CASE("AR-02: vocal riding lifts a buried vocal by at most 6 dB", "[arrangements][AR-02]")
{
    const auto inst = sine_chord({ 100.0, 2000.0 }, 6.0, kSr, 0.5f);
    const auto vocal0 = sine(1500.0, 6.0, kSr, 0.125f);   // 12 dB under the 2 kHz tone
    auto vocal = vocal0;
    ar::vocal_ride(vocal, inst, kSr);
    const double lift = band_db(vocal, 1500.0, 3.0, 5.5) - band_db(vocal0, 1500.0, 3.0, 5.5);
    INFO("lift " << lift << " dB");
    CHECK(lift >= 4.0);
    CHECK(lift <= 6.1);
    CHECK(finite(vocal));
}

TEST_CASE("AR-02: vocal over instrumental keeps A's vocal and B's band", "[arrangements][AR-02]")
{
    const auto ta = grid(120.0, 16, { { "verse", 0, 16 } });
    const auto tb = grid(120.0, 16, { { "drop", 0, 16 } });
    sep::NativeStems a, b;
    a.vocals = sine(1500.0, ta.duration_sec, kSr, 0.2f);
    a.drums = tone_clicks(1000.0, 120.0, ta.duration_sec);
    b.drums = tone_clicks(3000.0, 120.0, tb.duration_sec);
    b.vocals = sine(900.0, tb.duration_sec, kSr, 0.2f);
    b.other = sine(660.0, tb.duration_sec, kSr, 0.2f);
    eng::MashupParams mp;
    mp.analysis_a = &ta;
    mp.analysis_b = &tb;
    mp.arrangement = "vocal_over_instrumental";
    const auto r = eng::mashup(a, b, kSr, mp);
    REQUIRE(r.buffer.getNumSamples() > 0);
    const double t1 = 30.0;
    const double ref = band_db(r.buffer, 1500.0, 2.0, t1);
    CHECK(band_db(r.buffer, 660.0, 2.0, t1) >= ref - 20.0);     // B's other in
    CHECK(band_db(r.buffer, 900.0, 2.0, t1) <= ref - 30.0);     // B's vocal out
    CHECK(band_db(r.buffer, 1000.0, 2.0, t1) <= band_db(r.buffer, 3000.0, 2.0, t1) - 20.0);   // A's drums out
}

// ── AC-4: half-time (AR-03) ─────────────────────────────────────────────────

TEST_CASE("AR-03: half-time ratio picks 2 or 1/2 within 25 percent", "[arrangements][AR-03]")
{
    CHECK(ar::half_time_ratio(128.0, 66.0) == 2.0);
    CHECK(ar::half_time_ratio(128.0, 250.0) == 0.5);
    CHECK(ar::half_time_ratio(128.0, 96.0) == 0.0);
    CHECK(ar::half_time_ratio(0.0, 66.0) == 0.0);
}

TEST_CASE("AR-03: a half-time B spans two of A's bars per bar", "[arrangements][AR-03]")
{
    const auto ta = grid(128.0, 32, { { "verse", 0, 8 }, { "drop", 8, 32 } }, 0.2);
    const auto tb = grid(66.0, 16, { { "intro", 0, 4 }, { "drop", 4, 16 } });
    sep::NativeStems a, b;
    a.other = sine(440.0, ta.duration_sec, kSr, 0.3f);
    b.drums = drum_pattern(66.0, tb.duration_sec, kSr);
    eng::MashupParams mp;
    mp.analysis_a = &ta;
    mp.analysis_b = &tb;
    mp.arrangement = "half_time";
    const auto r = eng::mashup(a, b, kSr, mp);
    REQUIRE(r.buffer.getNumSamples() > 0);
    CHECK(r.tempo_ratio_b == 2.0);
    CHECK(std::abs(r.stretch_factor_b - 1.0) <= 0.04);
    // B's bar k on A's bar 2k (B's main bar 4 on A's main bar 8).
    const auto& A = ta.structure.bar_times;
    const auto& B = tb.structure.bar_times;
    for (int k = 0; k < 12 && 2 * k < (int) A.size(); ++k) {
        const double tb_out = r.b_offset_sec + B[(size_t) k] * r.stretch_factor_b;
        const double near = A[(size_t) std::min<size_t>(A.size() - 1, (size_t) std::llround((tb_out - 0.2) / (240.0 / 128.0)))];
        UNSCOPED_INFO("B bar " << k << " at " << tb_out << " s");
        CHECK(std::abs(tb_out - near) <= 0.010);
        const int a_bar = (int) std::llround((tb_out - 0.2) / (240.0 / 128.0));
        CHECK((a_bar - 8) == 2 * (k - 4));
    }
}

TEST_CASE("AR-03: tempos too far apart give no half-time render", "[arrangements][AR-03]")
{
    const auto ta = grid(128.0, 16, { { "drop", 0, 16 } });
    const auto tb = grid(96.0, 16, { { "drop", 0, 16 } });
    sep::NativeStems a, b;
    a.other = sine(440.0, ta.duration_sec, kSr, 0.3f);
    b.other = sine(660.0, tb.duration_sec, kSr, 0.3f);
    eng::MashupParams mp;
    mp.analysis_a = &ta;
    mp.analysis_b = &tb;
    mp.arrangement = "half_time";
    const auto r = eng::mashup(a, b, kSr, mp);
    CHECK(r.buffer.getNumSamples() == 0);
    CHECK(r.note == "Tempos too far apart for half-time");
}

// ── AC-5: breakdown to drop (AR-04) ─────────────────────────────────────────

TEST_CASE("AR-04: the handoff window is A's last build before a drop", "[arrangements][AR-04]")
{
    const auto ta = grid(124.0, 64, { { "intro", 0, 8 }, { "drop", 8, 24 }, { "breakdown", 24, 32 },
                                      { "build", 32, 40 }, { "drop", 40, 56 }, { "outro", 56, 64 } });
    const auto tb = grid(128.0, 32, { { "intro", 0, 8 }, { "build", 8, 16 }, { "drop", 16, 32 } });
    auto h = ar::breakdown_to_drop(ta, tb);
    CHECK(h.a_start_bar == 32);
    CHECK(h.a_end_bar == 40);
    CHECK(h.bars == 8);
    CHECK(h.b_drop_bar == 16);

    // A 6-bar build snaps down to 4 bars, still ending on the drop.
    const auto ta6 = grid(124.0, 64, { { "intro", 0, 8 }, { "drop", 8, 24 }, { "breakdown", 24, 34 },
                                       { "build", 34, 40 }, { "drop", 40, 56 }, { "outro", 56, 64 } });
    h = ar::breakdown_to_drop(ta6, tb);
    CHECK(h.a_start_bar == 36);
    CHECK(h.a_end_bar == 40);
    CHECK(h.bars == 4);

    // No build: the breakdown before the drop.
    const auto tbd = grid(124.0, 64, { { "intro", 0, 8 }, { "drop", 8, 24 }, { "breakdown", 24, 40 },
                                       { "drop", 40, 56 }, { "outro", 56, 64 } });
    h = ar::breakdown_to_drop(tbd, tb);
    CHECK(h.a_end_bar == 40);
    CHECK(h.bars == 8);

    // No breakdown or build in A: no window.
    const auto tnone = grid(124.0, 32, { { "intro", 0, 8 }, { "drop", 8, 24 }, { "outro", 24, 32 } });
    h = ar::breakdown_to_drop(tnone, tb);
    CHECK(h.bars == 0);
    CHECK(h.note == "No breakdown in A");

    // B without a drop enters on its first main bar, with a note.
    const auto tb_nodrop = grid(128.0, 32, { { "intro", 0, 8 }, { "verse", 8, 32 } });
    h = ar::breakdown_to_drop(ta, tb_nodrop);
    CHECK(h.bars == 8);
    CHECK(h.b_drop_bar >= 0);
    CHECK_FALSE(h.note.empty());
}

TEST_CASE("AR-04: B lands on its drop at the end of A's build", "[arrangements][AR-04]")
{
    const auto ta = grid(124.0, 48, { { "intro", 0, 8 }, { "drop", 8, 16 }, { "breakdown", 16, 24 },
                                      { "build", 24, 32 }, { "drop", 32, 40 }, { "outro", 40, 48 } });
    const auto tb = grid(128.0, 32, { { "intro", 0, 8 }, { "build", 8, 16 }, { "drop", 16, 32 } });
    sep::NativeStems a, b;
    a.other = sine(440.0, ta.duration_sec, kSr, 0.3f);
    b.other = sine(660.0, tb.duration_sec, kSr, 0.3f);
    eng::MashupParams mp;
    mp.analysis_a = &ta;
    mp.analysis_b = &tb;
    mp.arrangement = "breakdown_to_drop";
    const auto r = eng::mashup(a, b, kSr, mp);
    REQUIRE(r.buffer.getNumSamples() > 0);
    CHECK(finite(r.buffer));
    const auto& A = ta.structure.bar_times;
    const auto& B = tb.structure.bar_times;
    const double sb = 128.0 / 124.0, bar = 240.0 / 124.0;
    const double we = A[32];
    CHECK(std::abs(r.transition_start_sec - A[24]) <= 1.0 / kSr);
    CHECK(r.transition_bars == 8);
    CHECK(std::abs(r.b_offset_sec + B[16] * sb - we) <= 0.010);
    const double expect = we + (tb.duration_sec - B[16]) * sb;
    INFO("length " << r.buffer.getNumSamples() / kSr << " s, expected " << expect);
    CHECK(std::abs(r.buffer.getNumSamples() / kSr - expect) <= bar);
    // Before the window end only A; from 2 bars after it only B.
    CHECK(band_db(r.buffer, 660.0, 1.0, we - 0.5) <= band_db(r.buffer, 440.0, 1.0, we - 0.5) - 30.0);
    CHECK(band_db(r.buffer, 440.0, we + 2 * bar, we + 8 * bar) <= band_db(r.buffer, 660.0, we + 2 * bar, we + 8 * bar) - 30.0);
    // The riser builds through the window.
    CHECK(band_db(r.buffer, 6000.0, we - bar / 2, we) >= band_db(r.buffer, 6000.0, A[24], A[25]) + 6.0);
}

TEST_CASE("AR-04: arrangements need both analyses", "[arrangements]")
{
    sep::NativeStems a, b;
    a.other = sine(440.0, 10.0, kSr, 0.3f);
    b.other = sine(660.0, 10.0, kSr, 0.3f);
    for (const auto* arr : { "drum_swap", "vocal_over_instrumental", "half_time", "breakdown_to_drop" }) {
        eng::MashupParams mp;
        mp.arrangement = arr;
        const auto r = eng::mashup(a, b, kSr, mp);
        INFO(arr);
        CHECK(r.buffer.getNumSamples() == 0);
        CHECK(r.note == "Analyse both tracks first");
    }
}

// ── AC-6: structure anchors (former 34-04) ──────────────────────────────────

namespace {

an::TrackAnalysis anchored()
{
    auto t = grid(120.0, 72, { { "intro", 0, 8 }, { "verse", 8, 24 }, { "drop", 24, 40 },
                               { "breakdown", 40, 48 }, { "drop", 48, 64 }, { "outro", 64, 72 } });
    t.structure.energy_peaks = { 50 };
    t.structure.cue_points = an::section_cues(t.sections, t.structure.bar_times);
    return t;
}

} // namespace

TEST_CASE("34-04: label, nth label and cue anchors resolve on the sections", "[arrangements][anchors]")
{
    const auto t = anchored();
    const auto& bars = t.structure.bar_times;
    const std::vector<an::CuePoint> user = { cue("Hook", bars[30]) };
    const auto& autos = t.structure.cue_points;

    auto h = an::resolve_section_anchor("drop", t.sections, bars, user, autos);
    CHECK(h.known_form);
    CHECK(h.bar == 24);
    CHECK(h.length_bars == 16);
    h = an::resolve_section_anchor("drop:2", t.sections, bars, user, autos);
    CHECK(h.bar == 48);
    CHECK(h.length_bars == 16);
    h = an::resolve_section_anchor("drop:3", t.sections, bars, user, autos);
    CHECK(h.known_form);
    CHECK(h.bar == -1);
    h = an::resolve_section_anchor("breakdown", t.sections, bars, user, autos);
    CHECK(h.bar == 40);
    CHECK(h.length_bars == 8);
    h = an::resolve_section_anchor("cue:hook", t.sections, bars, user, autos);
    CHECK(h.bar == 30);
    CHECK(h.length_bars == 0);
    h = an::resolve_section_anchor("cue:Drop 2", t.sections, bars, user, autos);
    CHECK(h.bar == 48);
    h = an::resolve_section_anchor("cue:missing", t.sections, bars, user, autos);
    CHECK(h.known_form);
    CHECK(h.bar == -1);
    CHECK_FALSE(an::resolve_section_anchor("energy_peak", t.sections, bars, user, autos).known_form);
    CHECK_FALSE(an::resolve_section_anchor("bar:3", t.sections, bars, user, autos).known_form);

    std::vector<an::CuePoint> all = autos;
    all.insert(all.end(), user.begin(), user.end());
    CHECK(an::next_cue_bar(bars, all, 24) == 30);
    CHECK(an::next_cue_bar(bars, all, 30) == 40);
    CHECK(an::next_cue_bar(bars, all, 64) == -1);
}

TEST_CASE("34-04: arrangement slots follow labels and cues with fallbacks", "[arrangements][anchors]")
{
    const auto t = anchored();
    const std::vector<an::CuePoint> user = { cue("hook", t.structure.bar_times[30]) };
    autoremix::dsp::presets::StructureConfig cfg;
    cfg.enabled = true;
    auto slot = [](const std::string& anchor, int len) {
        autoremix::dsp::presets::ArrangementSlot s;
        s.source_anchor = anchor;
        s.length_bars = len;
        return s;
    };
    cfg.arrangement = { slot("drop", 0), slot("drop:2", 8), slot("cue:hook", 4), slot("cue:missing", 4),
                        slot("outro", 0), slot("first", 4), slot("bar:10", 4) };
    auto plan = eng::plan_arrangement(cfg, t.structure, t.sections, user);
    REQUIRE(plan.size() == 7);
    CHECK(plan[0].start_bar == 24);  CHECK(plan[0].length_bars == 16);
    CHECK(plan[1].start_bar == 48);  CHECK(plan[1].length_bars == 8);
    CHECK(plan[2].start_bar == 30);  CHECK(plan[2].length_bars == 4);
    CHECK(plan[3].start_bar == 50);  // cue not found: energy peak
    CHECK(plan[4].start_bar == 64);  CHECK(plan[4].length_bars == 8);
    CHECK(plan[5].start_bar == 0);
    CHECK(plan[6].start_bar == 10);

    // Without sections the labels fall back.
    cfg.arrangement = { slot("drop", 8), slot("verse", 8), slot("intro", 4), slot("outro", 4), slot("breakdown", 4) };
    plan = eng::plan_arrangement(cfg, t.structure, {}, {});
    REQUIRE(plan.size() == 5);
    CHECK(plan[0].start_bar == 50);              // energy peak
    CHECK(plan[1].start_bar == 72 / 4);          // "second"
    CHECK(plan[2].start_bar == 0);
    CHECK(plan[3].start_bar == 72 - 4);          // last 4 bars
    CHECK(plan[4].start_bar == 50 - 1 - 4);      // before the drop

    // chop_at_cues: a length-0 slot ends at the next cue.
    cfg.chop_at_cues = true;
    cfg.arrangement = { slot("drop", 0) };
    plan = eng::plan_arrangement(cfg, t.structure, t.sections, user);
    REQUIRE(plan.size() == 1);
    CHECK(plan[0].start_bar == 24);
    CHECK(plan[0].length_bars == 6);             // the "hook" cue at bar 30
}

TEST_CASE("34-04: sample placements use cues and the labelled drop", "[arrangements][anchors]")
{
    const auto t = anchored();
    const auto& bars = t.structure.bar_times;
    const std::vector<an::CuePoint> user = { cue("hook", bars[30]) };
    autoremix::dsp::samples::SampleEntry e;
    e.duration_sec = 1.0;
    namespace sm = autoremix::dsp::samples;
    CHECK(sm::resolve_placement("cue:hook", t.structure, e, &t.sections, &user) == bars[30]);
    CHECK(sm::resolve_placement("drop", t.structure, e, &t.sections, &user) == bars[24]);
    CHECK(sm::resolve_placement("pre_drop", t.structure, e, &t.sections, &user) == bars[22]);
    // Without sections: the energy peak as before.
    CHECK(sm::resolve_placement("drop", t.structure, e) == bars[50]);
    CHECK(sm::resolve_placement("cue:missing", t.structure, e, &t.sections, &user) == bars[50]);
}

TEST_CASE("34-04: chop_at_cues loads and defaults to false", "[arrangements][anchors]")
{
    namespace pre = autoremix::dsp::presets;
    nlohmann::json j = { { "id", "t" }, { "name", "t" }, { "engine", "structured_remix" },
                         { "structure", { { "enabled", true } } } };
    CHECK_FALSE(pre::parse_remix_preset(j).structure.chop_at_cues);
    j["structure"]["chop_at_cues"] = true;
    CHECK(pre::parse_remix_preset(j).structure.chop_at_cues);
}

// ── AC-7: quieter first chorus ──────────────────────────────────────────────

TEST_CASE("AN-12: a quieter first chorus is labelled by its group's later drop", "[arrangements][AN-12]")
{
    CHECK(an::kAnalysisVersion == 6);
    const int N = 64;
    // A (0–16) B (16–32) A (32–48) B' (48–64): the first B quieter than B'.
    an::LabelInputs in;
    for (int b = 0; b < N; ++b) {
        const int s = b / 16;
        in.energy.push_back(s == 3 ? 0.95f : s == 1 ? 0.6f : 0.4f);
        in.percussive.push_back(s % 2 ? 0.5f : 0.3f);
        in.low.push_back(s % 2 ? 0.4f : 0.3f);
        in.onset_density.push_back(2.0f);
    }
    an::Segmentation seg;
    seg.starts = { 0, 16, 32, 48 };
    seg.confidence = { 1, 1, 1, 1 };
    seg.group = { 0, 1, 0, 1 };
    const auto secs = an::label_sections(seg, N, in);
    REQUIRE(secs.size() == 4);
    CHECK(secs[3].label == "drop");
    CHECK(secs[1].label == "drop");
    CHECK(secs[1].label_confidence == 0.25f);
    CHECK(secs[0].label != "drop");
    CHECK(secs[2].label != "drop");

    // The first section is never relabelled, even in a drop's group.
    seg.starts = { 0, 16, 32, 48 };
    seg.group = { 1, 0, 0, 1 };
    std::vector<float> e2;
    for (int b = 0; b < N; ++b) e2.push_back(b < 16 ? 0.6f : b >= 48 ? 0.95f : 0.4f);
    in.energy = e2;
    const auto secs2 = an::label_sections(seg, N, in);
    CHECK(secs2[3].label == "drop");
    CHECK(secs2[0].label != "drop");
}
