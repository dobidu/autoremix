// Transitions (plan 36-02): crossfade curves (TR-05), the transition window on
// phrase-aligned bars (TR-08), bass swap (TR-01), echo-out (TR-02), filter
// sweep (TR-03), riser / impact (TR-09) and the sequential A→B render (TR-07).

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include "dsp/NativeAnalysis.h"
#include "dsp/NativeMashupEngine.h"
#include "dsp/NativeTrackAnalysis.h"
#include "dsp/NativeTransitions.h"
#include "SignalFactory.h"

#include <cmath>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

using namespace autoremix::test;
namespace an  = autoremix::dsp::analysis;
namespace eng = autoremix::dsp::engines;
namespace sep = autoremix::dsp::separators;
namespace tr  = autoremix::dsp::transitions;

namespace {

constexpr double kSr = 44100.0;

using Sections = std::vector<std::tuple<std::string, int, int>>;

/** Analysis with an exact 4/4 grid from t = 0 at `bpm` and the given sections. */
an::TrackAnalysis grid(double bpm, int bars, const Sections& sections = {}, const std::string& key = "C")
{
    an::TrackAnalysis a;
    const double bar = 240.0 / bpm;
    a.duration_sec = bar * bars;
    a.sample_rate = kSr;
    a.tempo_bpm = bpm;
    a.tempo_confidence = 0.9;
    a.key = key;
    a.structure.num_bars = bars;
    for (int i = 0; i < bars; ++i) a.structure.bar_times.push_back(bar * i);
    for (int i = 0; i < 4 * bars; ++i) a.structure.beat_times.push_back(bar * i / 4.0);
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

double band_db(const juce::AudioBuffer<float>& b, double hz, int i0, int i1)
{
    return 10.0 * std::log10(tone_power(b, kSr, hz, i0 / kSr, i1 / kSr) + 1e-30);
}

double peak_in(const juce::AudioBuffer<float>& b, int i0, int i1)
{
    double m = 0.0;
    for (int i = std::max(0, i0); i < std::min(b.getNumSamples(), i1); ++i)
        m = std::max(m, (double) std::abs(b.getSample(0, i)));
    return m;
}

/** Share of the power above 2 kHz in [i0, i1) (one-pole split, mono). */
double high_share(const juce::AudioBuffer<float>& b, int i0, int i1)
{
    const double a = std::exp(-6.283185307179586 * 2000.0 / kSr);
    double lp = 0.0, ph = 0.0, pt = 0.0;
    for (int i = 0; i < i1 && i < b.getNumSamples(); ++i) {
        const double x = b.getSample(0, i);
        lp = (1.0 - a) * x + a * lp;
        if (i >= i0) { ph += (x - lp) * (x - lp); pt += x * x; }
    }
    return pt > 0.0 ? ph / pt : 0.0;
}

bool finite(const juce::AudioBuffer<float>& b)
{
    for (int c = 0; c < b.getNumChannels(); ++c)
        for (int i = 0; i < b.getNumSamples(); ++i)
            if (!std::isfinite(b.getSample(c, i))) return false;
    return true;
}

const std::unordered_map<std::string, float> kMute = { { "vocals", 0.f }, { "drums", 0.f }, { "bass", 0.f }, { "other", 0.f } };
std::unordered_map<std::string, float> only(const std::string& stem)
{
    auto m = kMute;
    m[stem] = 1.0f;
    return m;
}

} // namespace

// ── AC-1: curves (TR-05) ────────────────────────────────────────────────────

TEST_CASE("TR-05: crossfade curves start at A and end at B", "[transitions][TR-05]")
{
    for (const auto* name : { "linear", "equal_power", "s_curve", "cut" }) {
        const auto c = tr::curve_from(name);
        INFO(name);
        const double ramp = 0.001;
        const auto g0 = tr::curve_gains(c, 0.0, ramp), g1 = tr::curve_gains(c, 1.0, ramp);
        CHECK(g0.first == 1.0);
        CHECK(g0.second == 0.0);
        CHECK(g1.first == 0.0);
        CHECK(g1.second == 1.0);
        auto prev = g0;
        for (int i = 1; i <= 1000; ++i) {
            const auto g = tr::curve_gains(c, i / 1000.0, ramp);
            CHECK(g.first <= prev.first + 1e-12);
            CHECK(g.second >= prev.second - 1e-12);
            prev = g;
        }
    }
    CHECK(tr::curve_from("cut") == tr::Curve::cut);
    CHECK(tr::curve_from("linear") == tr::Curve::linear);
    CHECK(tr::curve_from("s_curve") == tr::Curve::s_curve);
    for (int i = 0; i <= 1000; ++i) {
        const auto g = tr::curve_gains(tr::Curve::equal_power, i / 1000.0);
        CHECK(std::abs(g.first * g.first + g.second * g.second - 1.0) < 1e-6);
    }
    const double ramp = 0.005 / 16.0;   // 5 ms in a 16 s window
    CHECK(tr::curve_gains(tr::Curve::cut, 0.5 - ramp, ramp).second == 0.0);
    CHECK(tr::curve_gains(tr::Curve::cut, 0.5 + ramp, ramp).second == 1.0);
}

// ── AC-2: window (TR-08) ────────────────────────────────────────────────────

TEST_CASE("TR-08: the window covers A's outro and B's intro on the bar grid", "[transitions][TR-08]")
{
    const auto b_intro = grid(128.0, 64, { { "intro", 0, 32 }, { "drop", 32, 64 } });
    const auto b_none  = grid(128.0, 64, { { "verse", 0, 64 } });

    const auto a_outro = grid(124.0, 64, { { "drop", 0, 48 }, { "outro", 48, 64 } });
    auto w = tr::transition_window(a_outro, b_intro);
    CHECK(w.a_start_bar == 48);
    CHECK(w.bars == 16);
    CHECK(w.a_start_sec == a_outro.structure.bar_times[48]);
    CHECK(std::abs(w.a_end_sec - a_outro.duration_sec) < 1e-9);
    CHECK(std::abs(w.b_end_sec - b_intro.structure.bar_times[16]) < 1e-9);

    const auto a_none = grid(124.0, 64, { { "drop", 0, 64 } });
    w = tr::transition_window(a_none, b_none);
    CHECK(w.a_start_bar == 48);
    CHECK(w.bars == 16);

    const auto a_short = grid(124.0, 64, { { "drop", 0, 52 }, { "outro", 52, 64 } });
    w = tr::transition_window(a_short, b_intro);
    CHECK(w.a_start_bar == 52);
    CHECK(w.bars == 8);
    CHECK(std::abs(w.a_end_sec - a_short.structure.bar_times[60]) < 1e-9);

    w = tr::transition_window(a_outro, b_intro, 32);
    CHECK(w.bars == 32);
    CHECK(w.a_start_bar == 32);
}

// ── AC-3: primitives (TR-01/02/03/09) ───────────────────────────────────────

TEST_CASE("TR-01: bass swap trades the bass lines on the downbeat", "[transitions][TR-01]")
{
    const int beat = (int) (0.5 * kSr), at = 4 * beat;
    auto out = sine(55.0, 4.0, kSr), in = sine(55.0, 4.0, kSr);
    tr::apply_swap(out, at, beat, false);
    tr::apply_swap(in, at, beat, true);
    const double before = band_db(out, 55.0, at - 2 * beat, at - beat);
    CHECK(band_db(out, 55.0, at + beat, at + 2 * beat) <= before - 20.0);
    const double after = band_db(in, 55.0, at + beat, at + 2 * beat);
    CHECK(band_db(in, 55.0, at - 2 * beat, at - beat) <= after - 20.0);
}

TEST_CASE("TR-02: echo-out stops the dry signal and repeats one beat apart", "[transitions][TR-02]")
{
    const int D = (int) (0.5 * kSr);
    juce::AudioBuffer<float> b(2, 8 * D);
    b.clear();
    const int click = D, gate = 2 * D;
    auto put = [&](int at) { for (int i = 0; i < 64; ++i) for (int c = 0; c < 2; ++c) b.setSample(c, at + i, 0.8f * std::exp(-i / 10.0f)); };
    put(click);
    put(gate + D / 3);          // after the gate: must not come through
    tr::echo_out(b, kSr, 0, gate, D);
    CHECK(peak_in(b, gate + D / 3, gate + D / 3 + 64) < 0.01);
    double prev = 1.0;
    for (int k = 1; k <= 4; ++k) {
        const double p = peak_in(b, click + k * D - 32, click + k * D + 96);
        INFO("repeat " << k << ": " << p);
        CHECK(p > 0.01);
        CHECK(p < prev);
        prev = p;
        CHECK(peak_in(b, click + k * D + D / 2 - 200, click + k * D + D / 2 + 200) < 0.2 * p);
    }
}

TEST_CASE("TR-03: filter sweep removes A's low end across the window", "[transitions][TR-03]")
{
    auto b = sine_chord({ 55.0, 5000.0 }, 8.0, kSr, 0.5f);
    const auto orig = b;
    const int start = (int) (2.0 * kSr), len = (int) (4.0 * kSr);
    tr::filter_sweep(b, kSr, start, len, true, 20.0, 2000.0);
    for (int i = 0; i < start; ++i) REQUIRE(b.getSample(0, i) == orig.getSample(0, i));
    const double lo0 = band_db(b, 55.0, start, start + len / 8);
    const double lo1 = band_db(b, 55.0, start + len - len / 8, start + len);
    INFO("55 Hz " << lo0 << " -> " << lo1 << " dB");
    CHECK(lo1 <= lo0 - 20.0);
    CHECK(band_db(b, 5000.0, start + len - len / 8, start + len) >= band_db(orig, 5000.0, start, start + len) - 3.0);
    CHECK(high_share(b, start + len - len / 8, start + len) > high_share(b, start, start + len / 8));
}

TEST_CASE("TR-09: the riser rises into the boundary and the impact lands on it", "[transitions][TR-09]")
{
    const int bar = (int) (2.0 * kSr), len = 4 * bar;
    const auto r = tr::riser_impact(len, bar, kSr, 7u);
    REQUIRE(r.getNumSamples() > len);
    CHECK(finite(r));
    CHECK(high_share(r, (int) (len - bar), len) > high_share(r, 0, bar));
    CHECK(rms_db(r, kSr, (len - bar) / kSr, len / kSr) > rms_db(r, kSr, 0.0, bar / kSr));
    int peak = 0;
    for (int i = len - bar; i < r.getNumSamples(); ++i)
        if (std::abs(r.getSample(0, i)) > std::abs(r.getSample(0, peak))) peak = i;
    INFO("peak at " << (peak - len) / kSr * 1000.0 << " ms from the boundary");
    CHECK(std::abs(peak - len) <= (int) (0.02 * kSr));
    CHECK(audio_hash(r) == audio_hash(tr::riser_impact(len, bar, kSr, 7u)));
    CHECK(audio_hash(r) != audio_hash(tr::riser_impact(len, bar, kSr, 8u)));
}

TEST_CASE("TR-05: a cut at the window has no click", "[transitions][TR-05]")
{
    auto b = sine(440.0, 4.0, kSr);
    const double own = max_step(b, 0, 1, b.getNumSamples());
    const int start = (int) kSr, len = (int) (2.0 * kSr);
    for (const auto c : { tr::Curve::cut, tr::Curve::linear, tr::Curve::equal_power, tr::Curve::s_curve })
        for (bool incoming : { false, true }) {
            auto x = b;
            tr::apply_curve(x, start, len, c, incoming, kSr);
            CHECK(max_step(x, 0, 1, x.getNumSamples()) <= own + 0.05);
            // Outside the window: outgoing 1 before / 0 after, incoming the reverse.
            CHECK(std::abs(x.getSample(0, start / 2)) == (incoming ? 0.0f : std::abs(b.getSample(0, start / 2))));
            CHECK(std::abs(x.getSample(0, start + len + 100)) == (incoming ? std::abs(b.getSample(0, start + len + 100)) : 0.0f));
        }
}

// ── AC-4: A→B render (TR-07) ────────────────────────────────────────────────

namespace {

struct Pair {
    sep::NativeStems a, b;
    an::TrackAnalysis ta, tb;
};

Pair make_pair(double bpm_a, double bpm_b)
{
    Pair p;
    p.ta = grid(bpm_a, 24, { { "drop", 0, 16 }, { "outro", 16, 24 } });
    p.tb = grid(bpm_b, 24, { { "intro", 0, 8 }, { "drop", 8, 24 } });
    p.a.drums = drum_pattern(bpm_a, p.ta.duration_sec, kSr);
    p.a.other = sine(440.0, p.ta.duration_sec, kSr, 0.3f);
    p.b.drums = drum_pattern(bpm_b, p.tb.duration_sec, kSr);
    p.b.other = sine(660.0, p.tb.duration_sec, kSr, 0.3f);
    return p;
}

eng::MashupParams transition_params(const Pair& p)
{
    eng::MashupParams mp;
    mp.mode = "transition";
    mp.analysis_a = &p.ta;
    mp.analysis_b = &p.tb;
    return mp;
}

} // namespace

TEST_CASE("TR-07: B takes over from A in the window", "[transitions][TR-07]")
{
    const auto p = make_pair(124.0, 128.0);
    auto mp = transition_params(p);
    mp.stem_gains_a = only("other");
    mp.stem_gains_b = only("other");
    const auto r = eng::mashup(p.a, p.b, kSr, mp);
    REQUIRE(r.buffer.getNumSamples() > 0);
    CHECK(r.transition_bars == 8);
    const double ws = p.ta.structure.bar_times[16];
    CHECK(std::abs(r.transition_start_sec - ws) <= 1.0 / kSr);   // whole samples
    const double expect = ws + p.tb.duration_sec * (128.0 / 124.0);
    INFO("length " << r.buffer.getNumSamples() / kSr << " s, expected " << expect);
    CHECK(std::abs(r.buffer.getNumSamples() / kSr - expect) <= 240.0 / 124.0);
    const double we = ws + 8 * 240.0 / 124.0;
    CHECK(band_db(r.buffer, 660.0, (int) (1.0 * kSr), (int) ((ws - 0.5) * kSr))
          <= band_db(r.buffer, 440.0, (int) (1.0 * kSr), (int) ((ws - 0.5) * kSr)) - 30.0);
    CHECK(band_db(r.buffer, 440.0, (int) ((we + 0.5) * kSr), (int) ((we + 8.0) * kSr))
          <= band_db(r.buffer, 660.0, (int) ((we + 0.5) * kSr), (int) ((we + 8.0) * kSr)) - 30.0);
}

TEST_CASE("TR-07: B's beats land on A's beats in the window", "[transitions][TR-07]")
{
    const auto p = make_pair(124.0, 128.0);
    auto mp = transition_params(p);
    mp.stem_gains_a = kMute;
    mp.stem_gains_b = only("drums");
    mp.crossfade_curve = "linear";
    const auto r = eng::mashup(p.a, p.b, kSr, mp);
    REQUIRE(r.buffer.getNumSamples() > 0);
    const double ws = r.transition_start_sec, beat = 60.0 / 124.0;
    // The onset detector's own offset on the unstretched pattern (≈ −25 ms).
    double bias = 0.0;
    {
        const auto ref = drum_pattern(124.0, 20.0, kSr);
        const auto on = an::detect_onsets(ref, kSr);
        for (double t : on) bias += t - std::round(t / (beat / 2.0)) * beat / 2.0;
        bias /= (double) on.size();
    }
    const auto onsets = an::detect_onsets(r.buffer, kSr);
    int checked = 0;
    for (double t : onsets) {
        if (t < ws + 4 * beat || t > ws + 30 * beat) continue;   // where B is loud enough to detect
        const double k = std::round((t - ws) / (beat / 2.0));    // hats on eighths
        const double err = std::abs(t - bias - (ws + k * beat / 2.0));
        INFO("onset " << t << " s, " << err * 1000.0 << " ms from A's grid (detector offset " << bias * 1000.0 << " ms)");
        CHECK(err <= 0.010);
        ++checked;
    }
    CHECK(checked >= 8);
}

TEST_CASE("TR-07: a half-time B is not stretched with the auto ratio", "[transitions][TR-07][TS-02]")
{
    const auto p = make_pair(128.0, 64.0);
    auto mp = transition_params(p);
    mp.auto_tempo_ratio = true;
    mp.stem_gains_a = only("other");
    mp.stem_gains_b = only("other");
    const auto r = eng::mashup(p.a, p.b, kSr, mp);
    REQUIRE(r.buffer.getNumSamples() > 0);
    CHECK(std::abs(r.stretch_factor_b - 1.0) <= 0.02);
    CHECK(r.tempo_ratio_b == 2.0);
}

TEST_CASE("TR-07: every transition type renders cleanly", "[transitions][TR-07]")
{
    const auto p = make_pair(124.0, 128.0);
    for (const auto* type : { "crossfade", "bass_swap", "echo_out", "vocal_echo_out", "filter_sweep" })
        for (bool riser : { false, true }) {
            auto mp = transition_params(p);
            mp.transition_type = type;
            mp.add_riser = riser;
            const auto r = eng::mashup(p.a, p.b, kSr, mp);
            INFO(type << (riser ? " + riser" : ""));
            REQUIRE(r.buffer.getNumSamples() > 0);
            CHECK(finite(r.buffer));
            CHECK(peak_in(r.buffer, 0, r.buffer.getNumSamples()) <= 1.0);
        }
}

// ── AC-5: modes ─────────────────────────────────────────────────────────────

TEST_CASE("TR-07: transition mode needs both analyses", "[transitions][TR-07]")
{
    const auto p = make_pair(124.0, 128.0);
    eng::MashupParams mp;
    mp.mode = "transition";
    CHECK(eng::mashup(p.a, p.b, kSr, mp).buffer.getNumSamples() == 0);
    mp.analysis_a = &p.ta;
    CHECK(eng::mashup(p.a, p.b, kSr, mp).buffer.getNumSamples() == 0);
}

