// Harmony analysis (plan 35-03): key from harmonic content with tuning (AN-05),
// wheel position and distance, HPSS percussive ratio (AN-11).

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include "dsp/NativeAnalysis.h"
#include "dsp/NativeTrackAnalysis.h"
#include "SignalFactory.h"

#include <cmath>
#include <set>
#include <string>

using namespace autoremix::test;
namespace an = autoremix::dsp::analysis;

namespace {

std::string key_name(int root, bool minor)
{
    return std::string(an::kNoteNames[(size_t) root]) + (minor ? "m" : "");
}

} // namespace

TEST_CASE("AN-05: the key of a progression under loud drums, in all 24 keys", "[harmony][AN-05]")
{
    const double sr = 44100.0;
    int right = 0;
    std::string wrong;
    for (int root = 0; root < 12; ++root)
        for (bool minor : { false, true }) {
            const auto audio = chord_progression(root, minor, 120.0, sr, 0.0, 6.0);
            const auto k = an::estimate_key(audio, sr);
            const auto want = key_name(root, minor);
            if (k.key == want) ++right;
            else wrong += want + "->" + k.key + " ";
        }
    INFO("wrong: " << wrong);
    CHECK(right >= 23);
}

TEST_CASE("AN-05: a detuned progression keeps its key and reports the tuning", "[harmony][AN-05]")
{
    const double sr = 44100.0;
    for (int root : { 2, 9 })
        for (bool minor : { false, true }) {
            const auto audio = chord_progression(root, minor, 110.0, sr, 35.0);
            const auto k = an::estimate_key(audio, sr);
            INFO(key_name(root, minor) << " -> " << k.key << ", tuning " << k.tuning_cents);
            CHECK(k.key == key_name(root, minor));
            CHECK(std::abs(k.tuning_cents - 35.0) <= 5.0);
            CHECK(std::abs(an::estimate_tuning(audio, sr) - 35.0) <= 5.0);
        }
    const auto in_tune = chord_progression(0, false, 110.0, sr);
    CHECK(std::abs(an::estimate_tuning(in_tune, sr)) <= 5.0);
}

TEST_CASE("AN-05: silence has no key; a lone tone is not a confident key", "[harmony][AN-05]")
{
    const double sr = 44100.0;
    CHECK(an::estimate_key(silence(10.0, sr), sr).key.empty());
    const auto tone = an::estimate_key(sine(440.0, 10.0, sr), sr);
    INFO("tone -> " << tone.key << " conf " << tone.confidence);
    CHECK(tone.confidence < 0.3);
}

TEST_CASE("AN-05: every key profile finds a clean progression", "[harmony][AN-05]")
{
    const double sr = 44100.0;
    for (auto p : { an::KeyProfile::krumhansl, an::KeyProfile::temperley, an::KeyProfile::electronic }) {
        an::KeyOptions o;
        o.profile = p;
        for (int root : { 0, 7 })
            for (bool minor : { false, true }) {
                const auto audio = chord_progression(root, minor, 120.0, sr);
                INFO("profile " << (int) p << " key " << key_name(root, minor));
                CHECK(an::estimate_key(audio, sr, o).key == key_name(root, minor));
            }
    }
}

TEST_CASE("AN-05: wheel position follows the circle of fifths", "[harmony][AN-05][wheel]")
{
    const auto c = an::wheel_of("C"), am = an::wheel_of("Am"), g = an::wheel_of("G");
    CHECK(c.number >= 1);
    CHECK(c.number == am.number);
    CHECK_FALSE(c.minor);
    CHECK(am.minor);
    CHECK(g.number == c.number % 12 + 1);                         // a fifth up = next number
    CHECK(an::wheel_of("F").number == (c.number + 10) % 12 + 1);  // a fifth down = previous
    CHECK(an::wheel_of("Gb").number == an::wheel_of("F#").number);
    CHECK(an::wheel_of("").number == 0);
    CHECK(an::wheel_of("H").number == 0);

    // All 24 keys land on distinct (number, mode) pairs.
    std::set<std::pair<int, bool>> seen;
    for (int r = 0; r < 12; ++r)
        for (bool m : { false, true }) {
            const auto w = an::wheel_of(key_name(r, m));
            CHECK(w.number >= 1);
            CHECK(w.number <= 12);
            seen.insert({ w.number, w.minor });
        }
    CHECK(seen.size() == 24);
}

TEST_CASE("AN-05: key distance on the wheel", "[harmony][AN-05][wheel]")
{
    CHECK(an::key_distance("C", "C") == 0);
    CHECK(an::key_distance("C", "G") == 1);
    CHECK(an::key_distance("C", "F") == 1);
    CHECK(an::key_distance("C", "Am") == 1);
    CHECK(an::key_distance("C", "D") == 2);
    CHECK(an::key_distance("C", "Cm") == 4);
    CHECK(an::key_distance("C", "F#") == 6);
    CHECK(an::key_distance("C", "") == -1);
    for (int a = 0; a < 24; ++a)
        for (int b = 0; b < 24; ++b) {
            const auto ka = key_name(a / 2, a % 2), kb = key_name(b / 2, b % 2);
            const int d = an::key_distance(ka, kb);
            CHECK(d == an::key_distance(kb, ka));
            CHECK(d >= 0);
            CHECK(d <= 7);
            CHECK((d == 0) == (a == b));
        }
}

TEST_CASE("AN-05: semitone_delta is unchanged", "[harmony][AN-05]")
{
    CHECK(an::semitone_delta("Am", "C") == 0);
    CHECK(an::semitone_delta("C", "Cm") == 0);
    CHECK(an::semitone_delta("C", "D") == 2);
    CHECK(an::semitone_delta("C", "F#") == 6);
}

TEST_CASE("AN-11: HPSS splits sustained tones from clicks", "[harmony][AN-11]")
{
    const double sr = 44100.0;
    const double bar = 2.0;
    const auto chords = sine_chord({ 220.0, 277.18, 329.63 }, 8.0, sr, 0.5f);
    const auto clicks = click_track(240.0, 8.0, sr);
    juce::AudioBuffer<float> both;
    both.makeCopyOf(chords);
    for (int c = 0; c < 2; ++c) both.addFrom(c, 0, clicks, c, 0, both.getNumSamples());
    const auto bars = fixed_bars(bar, 8.0);

    const auto pc = an::percussive_ratio_per_bar(chords, sr, bars);
    const auto pk = an::percussive_ratio_per_bar(clicks, sr, bars);
    const auto pb = an::percussive_ratio_per_bar(both, sr, bars);
    REQUIRE(pc.size() == bars.size());
    for (size_t i = 0; i < bars.size(); ++i) {
        INFO("bar " << i << ": chords " << pc[i] << " clicks " << pk[i] << " both " << pb[i]);
        CHECK(pc[i] < 0.2f);
        CHECK(pk[i] > 0.8f);
        CHECK(pb[i] > pc[i]);
        CHECK(pb[i] < pk[i]);
    }
}
