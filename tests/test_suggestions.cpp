// Mashup suggestions (plan 36-04): the seven suggestion types, their ranking
// and reasons (SG-01..03 in use), and the transition-only preview (EX-06).

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include "dsp/NativeAnalysis.h"
#include "dsp/NativeMashupEngine.h"
#include "dsp/NativeSuggestions.h"
#include "dsp/NativeTrackAnalysis.h"
#include "SignalFactory.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <regex>
#include <string>
#include <tuple>
#include <vector>

using namespace autoremix::test;
namespace an  = autoremix::dsp::analysis;
namespace eng = autoremix::dsp::engines;
namespace sep = autoremix::dsp::separators;
namespace sg  = autoremix::dsp::suggestions;

namespace {

constexpr double kSr = 44100.0;

using Sections = std::vector<std::tuple<std::string, int, int>>;

struct Track {
    double      bpm   = 128.0;
    int         bars  = 64;
    Sections    sections;
    std::string key   = "C";
    float       vocal = 0.8f;    // vocal presence per bar
    float       low   = 0.3f;    // low-band share
    float       main_energy = 0.7f, rest_energy = 0.4f;
    float       main_db = -10.0f, rest_db = -16.0f;
};

int root_of(const std::string& key)
{
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const std::string r = key.substr(0, key.size() > 1 && key[1] == '#' ? 2 : 1);
    for (int i = 0; i < 12; ++i) if (r == names[i]) return i;
    return 0;
}

/** Analysis with an exact 4/4 grid, sections, per-bar curves and a major-key chroma. */
an::TrackAnalysis analysis_of(const Track& t)
{
    an::TrackAnalysis a;
    const double bar = 240.0 / t.bpm;
    a.duration_sec = bar * t.bars;
    a.sample_rate = kSr;
    a.tempo_bpm = t.bpm;
    a.tempo_confidence = 0.9;
    a.key = t.key;
    a.structure.bpm = t.bpm;
    a.structure.num_bars = t.bars;
    a.structure.duration_seconds = a.duration_sec;
    for (int i = 0; i < t.bars; ++i) a.structure.bar_times.push_back(bar * i);
    for (int i = 0; i < 4 * t.bars; ++i) a.structure.beat_times.push_back(bar * i / 4.0);
    const size_t n = (size_t) t.bars;
    a.curves.energy.assign(n, t.rest_energy);
    a.curves.energy_db.assign(n, t.rest_db);
    a.curves.low.assign(n, t.low);
    a.curves.onset_density.assign(n, 2.0f * (float) (t.bpm / 128.0));
    a.structure.vocal_presence_per_bar.assign(n, t.vocal);
    for (const auto& [label, s, e] : t.sections) {
        an::Section sec;
        sec.label = label;
        sec.start_bar = s;
        sec.end_bar = e;
        a.sections.push_back(sec);
        if (label == "drop")
            for (int b = s; b < e && b < t.bars; ++b) {
                a.curves.energy[(size_t) b] = t.main_energy;
                a.curves.energy_db[(size_t) b] = t.main_db;
            }
    }
    const int scale[] = { 0, 2, 4, 5, 7, 9, 11 };
    a.chroma.assign(12, 0.1f);
    for (int s : scale) a.chroma[(size_t) ((root_of(t.key) + s) % 12)] = 1.0f;
    return a;
}

Track club_a()
{
    Track t;
    t.sections = { { "intro", 0, 8 }, { "verse", 8, 16 }, { "drop", 16, 32 }, { "breakdown", 32, 40 },
                   { "build", 40, 48 }, { "drop", 48, 56 }, { "outro", 56, 64 } };
    return t;
}

Track club_b()
{
    Track t;
    t.bpm = 126.0;
    t.bars = 48;
    t.sections = { { "intro", 0, 8 }, { "build", 8, 16 }, { "drop", 16, 40 }, { "outro", 40, 48 } };
    t.vocal = 0.1f;
    return t;
}

const sg::Suggestion* find(const std::vector<sg::Suggestion>& list, const std::string& type)
{
    for (const auto& s : list) if (s.type == type) return &s;
    return nullptr;
}

std::string types_of(const std::vector<sg::Suggestion>& list)
{
    std::string out;
    for (const auto& s : list) out += s.type + " ";
    return out;
}

} // namespace

TEST_CASE("SG: each suggestion type appears for a pair built for it", "[suggest][SG]")
{
    auto b = club_b();
    b.key = "D";                                     // B needs a shift of −2
    const auto list = sg::suggest(analysis_of(club_a()), analysis_of(b));
    INFO(types_of(list));
    for (const char* type : { "harmonic_blend", "key_shifted", "vocal_over_instrumental", "drum_swap",
                              "energy_transition", "breakdown_to_drop" }) {
        INFO(type);
        const auto* s = find(list, type);
        REQUIRE(s != nullptr);
        CHECK_FALSE(s->title.empty());
        REQUIRE_FALSE(s->reasons.empty());
        CHECK_FALSE(s->reasons.front().empty());
        CHECK(s->score > 0.0);
        CHECK(s->score <= 1.0);
    }
    CHECK(find(list, "half_time") == nullptr);       // 128 against 126

    auto slow = club_b();
    slow.bpm = 64.0;
    const auto half = sg::suggest(analysis_of(club_a()), analysis_of(slow));
    INFO(types_of(half));
    const auto* h = find(half, "half_time");
    REQUIRE(h != nullptr);
    CHECK(h->settings.arrangement == "half_time");
}

TEST_CASE("SG: suggestions that do not fit the pair are left out", "[suggest][SG]")
{
    // Same key: no key shift to suggest.
    CHECK(find(sg::suggest(analysis_of(club_a()), analysis_of(club_b())), "key_shifted") == nullptr);

    // 128 against 96: neither half nor double time.
    auto b96 = club_b();
    b96.bpm = 96.0;
    CHECK(find(sg::suggest(analysis_of(club_a()), analysis_of(b96)), "half_time") == nullptr);

    // A without a breakdown or a build: no handoff.
    auto flat = club_a();
    flat.sections = { { "intro", 0, 8 }, { "drop", 8, 56 }, { "outro", 56, 64 } };
    CHECK(find(sg::suggest(analysis_of(flat), analysis_of(club_b())), "breakdown_to_drop") == nullptr);

    // A without labelled drops: no drum swap.
    auto none = club_a();
    none.sections.clear();
    CHECK(find(sg::suggest(analysis_of(none), analysis_of(club_b())), "drum_swap") == nullptr);
}

TEST_CASE("SG: the list is sorted, deterministic, and reasons are plain", "[suggest][SG]")
{
    auto b = club_b();
    b.key = "D";
    const auto ta = analysis_of(club_a()), tb = analysis_of(b);
    const auto one = sg::suggest(ta, tb), two = sg::suggest(ta, tb);
    REQUIRE(one.size() >= 5);
    REQUIRE(one.size() == two.size());
    for (size_t i = 0; i < one.size(); ++i) {
        CHECK(one[i].type == two[i].type);
        CHECK(one[i].score == two[i].score);
        if (i > 0) CHECK(one[i - 1].score >= one[i].score);
    }
    const std::regex wheel_code(R"(\b(1[0-2]|[1-9])[AB]\b)");
    for (const auto& s : one)
        for (const auto& r : s.reasons) {
            INFO(s.type << ": " << r);
            CHECK_FALSE(std::regex_search(r, wheel_code));
            CHECK(r.find("Camelot") == std::string::npos);
        }
}

TEST_CASE("SG: settings follow the suggestion type and the roles", "[suggest][SG][SG-03]")
{
    // B sings, A does not: the vocal suggestion swaps the tracks.
    auto a = club_a();
    a.vocal = 0.05f;
    auto b = club_b();
    b.vocal = 0.9f;
    b.main_db = -4.0f;                               // B's drop 6 dB louder than A's
    const auto list = sg::suggest(analysis_of(a), analysis_of(b));
    INFO(types_of(list));

    const auto* v = find(list, "vocal_over_instrumental");
    REQUIRE(v != nullptr);
    CHECK(v->settings.arrangement == "vocal_over_instrumental");
    CHECK(v->settings.swap_ab);

    const auto* d = find(list, "drum_swap");
    REQUIRE(d != nullptr);
    CHECK(d->settings.arrangement == "drum_swap");
    CHECK(d->settings.mode == "overlay");
    CHECK(d->settings.auto_tempo);
    CHECK(d->settings.auto_key);
    CHECK(d->settings.auto_gain);

    const auto* e = find(list, "energy_transition");
    REQUIRE(e != nullptr);
    CHECK(e->settings.mode == "transition");
    CHECK(e->settings.arrangement == "none");
    CHECK(e->settings.transition_type == "bass_swap");   // both have bass in their main sections
    CHECK(e->settings.riser);                            // B's main sections louder by > 3 dB

    const auto* k = find(list, "breakdown_to_drop");
    REQUIRE(k != nullptr);
    CHECK(k->settings.arrangement == "breakdown_to_drop");

    const auto* h = find(list, "harmonic_blend");
    REQUIRE(h != nullptr);
    CHECK(h->settings.arrangement == "none");
    CHECK(h->settings.mode == "overlay");
    // B gives the vocal: A's drums and bass under B's vocals and other.
    CHECK(h->settings.gains_a == std::array<float, 4> { 0.0f, 1.0f, 1.0f, 0.0f });
    CHECK(h->settings.gains_b == std::array<float, 4> { 1.0f, 0.0f, 0.0f, 1.0f });
}

// ── EX-06: transition-only preview ───────────────────────────────────────────

namespace {

struct Pair {
    sep::NativeStems a, b;
    an::TrackAnalysis ta, tb;
};

Pair long_pair()
{
    Track ta;
    ta.bpm = 124.0;
    ta.bars = 64;
    ta.sections = { { "drop", 0, 48 }, { "outro", 48, 64 } };
    Track tb;
    tb.bpm = 128.0;
    tb.bars = 64;
    tb.sections = { { "intro", 0, 8 }, { "drop", 8, 64 } };
    Pair p;
    p.ta = analysis_of(ta);
    p.tb = analysis_of(tb);
    p.a.drums = drum_pattern(124.0, p.ta.duration_sec, kSr);
    p.a.other = sine(440.0, p.ta.duration_sec, kSr, 0.3f);
    p.b.drums = drum_pattern(128.0, p.tb.duration_sec, kSr);
    p.b.other = sine(660.0, p.tb.duration_sec, kSr, 0.3f);
    return p;
}

/** Pearson correlation of channel 0 of x[xi, xi + n) and y[yi, yi + n). */
double corr(const juce::AudioBuffer<float>& x, int xi, const juce::AudioBuffer<float>& y, int yi, int n)
{
    double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
    int m = 0;
    for (int i = 0; i < n; ++i) {
        if (xi + i < 0 || yi + i < 0 || xi + i >= x.getNumSamples() || yi + i >= y.getNumSamples()) continue;
        const double a = x.getSample(0, xi + i), b = y.getSample(0, yi + i);
        sx += a; sy += b; sxx += a * a; syy += b * b; sxy += a * b; ++m;
    }
    if (m < 2) return 0.0;
    const double cov = sxy - sx * sy / m, vx = sxx - sx * sx / m, vy = syy - sy * sy / m;
    return vx > 0 && vy > 0 ? cov / std::sqrt(vx * vy) : 0.0;
}

template <typename F>
double seconds_of(F&& f)
{
    const auto t0 = std::chrono::steady_clock::now();
    f();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

} // namespace

TEST_CASE("EX-06: a transition preview renders the window and 8 bars each side, fast", "[suggest][EX-06]")
{
    const auto p = long_pair();
    eng::MashupParams mp;
    mp.mode = "transition";
    mp.analysis_a = &p.ta;
    mp.analysis_b = &p.tb;

    eng::MashupResult full, prev;
    const double t_full = seconds_of([&] { full = eng::mashup(p.a, p.b, kSr, mp); });
    mp.preview = true;
    const double t_prev = seconds_of([&] { prev = eng::mashup(p.a, p.b, kSr, mp); });
    REQUIRE(full.buffer.getNumSamples() > 0);
    REQUIRE(prev.buffer.getNumSamples() > 0);

    const double bar = 240.0 / 124.0;
    const double ws = full.transition_start_sec;
    const double expect_len = (full.transition_bars + 16) * bar;
    INFO("preview " << prev.buffer.getNumSamples() / kSr << " s, expected " << expect_len
         << " s; start " << prev.preview_start_sec << " s; times " << t_prev << " / " << t_full << " s");
    CHECK(std::abs(prev.buffer.getNumSamples() / kSr - expect_len) <= bar);
    CHECK(std::abs(prev.preview_start_sec - (ws - 8 * bar)) <= 0.01);
    CHECK(t_prev <= 0.4 * t_full);

    // Same audio as the full render over the preview's middle (1 bar trimmed each end).
    const int at = (int) std::llround(prev.preview_start_sec * kSr);
    const int trim = (int) std::llround(bar * kSr);
    const double c = corr(prev.buffer, trim, full.buffer, at + trim, prev.buffer.getNumSamples() - 2 * trim);
    INFO("correlation " << c);
    CHECK(c >= 0.98);
}

TEST_CASE("EX-06: an overlay preview is 16 bars from 8 bars before A's first main bar", "[suggest][EX-06]")
{
    Track ta;
    ta.bpm = 120.0;
    ta.bars = 48;
    ta.sections = { { "intro", 0, 16 }, { "drop", 16, 32 }, { "outro", 32, 48 } };
    Track tb = ta;
    Pair p;
    p.ta = analysis_of(ta);
    p.tb = analysis_of(tb);
    p.a.other = sine(440.0, p.ta.duration_sec, kSr, 0.3f);
    p.b.drums = drum_pattern(120.0, p.tb.duration_sec, kSr);

    eng::MashupParams mp;
    mp.analysis_a = &p.ta;
    mp.analysis_b = &p.tb;
    mp.preview = true;
    const auto r = eng::mashup(p.a, p.b, kSr, mp);
    REQUIRE(r.buffer.getNumSamples() > 0);
    const double bar = 2.0;
    INFO("preview " << r.buffer.getNumSamples() / kSr << " s from " << r.preview_start_sec << " s");
    CHECK(std::abs(r.buffer.getNumSamples() / kSr - 16 * bar) <= bar);
    CHECK(std::abs(r.preview_start_sec - 8 * bar) <= 0.01);
}
