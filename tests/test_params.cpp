// Parameters (plan 34.5-08; REVIEW R-13, R-15, R-42): one spec table, every
// control consumed by the render, target tempo derived from the analysis,
// Save as Preset, live stem levels.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "params/ParamSpec.h"
#include "params/ParamOverrides.h"
#include "dsp/NativePresetLoaders.h"
#include "dsp/NativePresetWriter.h"
#include "audio/ClipPlayer.h"

#include "SignalFactory.h"
#include "TestFiles.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <map>
#include <string>

using namespace autoremix::test;
namespace P   = autoremix::params;
namespace eng = autoremix::dsp::engines;
namespace pre = autoremix::dsp::presets;
namespace sep = autoremix::dsp::separators;
using Catch::Matchers::WithinAbs;

namespace {

constexpr double kSr = 44100.0;

sep::NativeStems test_stems(double seconds = 4.0)
{
    sep::NativeStems s;
    s.vocals = sine_chord({ 440.0, 660.0 }, seconds, kSr, 0.3f, 2);
    s.drums  = click_track(120.0, seconds, kSr);
    s.bass   = sine_chord({ 55.0, 110.0 }, seconds, kSr, 0.4f, 2);
    s.other  = sine_chord({ 330.0, 495.0 }, seconds, kSr, 0.2f, 2);
    return s;
}

const std::vector<pre::NativeRemixPreset>& builtins()
{
    static const auto v = pre::load_remix_presets(scratch_dir("params_no_user_presets"));
    return v;
}

const pre::NativeRemixPreset& preset(const std::string& id)
{
    for (const auto& p : builtins()) if (p.id == id) return p;
    FAIL("missing built-in preset " << id);
    return builtins().front();
}

/** Per-call format manager: a static one outlives JUCE's leak detector. */
struct Fmt {
    juce::AudioFormatManager f;
    Fmt() { f.registerBasicFormats(); }
    operator juce::AudioFormatManager&() { return f; }
};

/** The preset rendered by its engine with its own values (what it sounded like before 34.5-08). */
juce::AudioBuffer<float> reference(const pre::NativeRemixPreset& p, const sep::NativeStems& s)
{
    if (p.engine == "chopped_screwed") return eng::chopped_and_screwed(s, kSr, p.params);
    if (p.engine == "slowed_reverb")   return eng::slowed_reverb(s, kSr, p.params);
    if (p.engine == "drum_and_bass")   return eng::drum_and_bass(s, kSr, p.params);
    if (p.engine == "effect_chain")    return eng::process_effect_chain(s, p.effects, p.stem_mix, kSr);
    if (p.engine == "structured_remix") { Fmt f; return eng::structured_remix(s, kSr, p.params, p, f); }
    FAIL("unknown engine " << p.engine);
    return {};
}

uint64_t render_hash(const pre::NativeRemixPreset& p, const autoremix::RemixParams& rp)
{
    Fmt f;
    return audio_hash(P::render_stems(test_stems(), kSr, &p, rp, f));
}

nlohmann::json schema()
{
    const juce::File f(juce::String(AUTOREMIX_PRESET_SOURCE_DIR) + "/schema.json");
    return nlohmann::json::parse(f.loadFileAsString().toStdString());
}

} // namespace

// ── AC-1: one table for ranges (R-42) ───────────────────────────────────────

TEST_CASE("R-42: schema.json params ranges equal the parameter table", "[params][R-42]")
{
    const auto props = schema()["properties"]["params"]["properties"];
    for (const auto& f : P::kPresetParamFields) {
        INFO(f.json_key);
        const auto* row = P::find_float(f.param_id);
        REQUIRE(row != nullptr);
        REQUIRE(props.contains(f.json_key));
        CHECK_THAT(props[f.json_key]["minimum"].get<double>(), WithinAbs(row->min, 1e-6));
        CHECK_THAT(props[f.json_key]["maximum"].get<double>(), WithinAbs(row->max, 1e-6));
    }
}

TEST_CASE("R-42: preset values are clamped to the parameter table", "[params][R-42]")
{
    const auto j = nlohmann::json::parse(R"({
        "id": "hostile", "engine": "chopped_screwed",
        "params": { "tempo_factor": 9.0, "pitch_shift_semi": -30.0, "reverb_mix": 2.0,
                    "bass_boost_db": 20.0, "drums_tempo_factor": 0.01 } })");
    const auto p = pre::parse_remix_preset(j);
    CHECK(p.params.tempo_factor       == P::find_float(P::id::tempo_ratio)->max);
    CHECK(p.params.pitch_shift_semi   == P::find_float(P::id::pitch_semi)->min);
    CHECK(p.params.reverb_mix         == P::find_float(P::id::reverb_mix)->max);
    CHECK(p.params.bass_boost_db      == P::find_float(P::id::bass_boost_db)->max);
    CHECK(p.params.drums_tempo_factor == P::find_float(P::id::drums_tempo)->min);
}

TEST_CASE("R-42: mashup feel knobs are clamped to the parameter table", "[params][R-42]")
{
    const auto j = nlohmann::json::parse(R"({
        "id": "hostile_mash", "stem_gains_a": { "vocals": 1.0 }, "stem_gains_b": { "drums": 1.0 },
        "bpm_modifier": 9.0, "master_pitch_offset_semi": 40.0, "master_reverb_mix": -1.0,
        "master_reverb_room": 3.0, "highpass_b_hz": -50.0 })");
    const auto m = pre::parse_mashup_preset(j);
    CHECK(m.bpm_modifier             == P::find_float(P::id::mash_bpm_mod)->max);
    CHECK(m.master_pitch_offset_semi == P::find_float(P::id::mash_pitch)->max);
    CHECK(m.master_reverb_mix        == P::find_float(P::id::mash_reverb_mix)->min);
    CHECK(m.master_reverb_room       == P::find_float(P::id::mash_reverb_room)->max);
    CHECK(m.highpass_b_hz            == P::find_float(P::id::mash_hpf_b_hz)->min);
}

TEST_CASE("R-42: a preset with an unknown major version still loads", "[params][R-42]")
{
    const auto j = nlohmann::json::parse(R"({ "id": "future", "version": "9.0", "engine": "slowed_reverb" })");
    CHECK(pre::parse_remix_preset(j).id == "future");
}

// ── Stem mix (R-13) ─────────────────────────────────────────────────────────

TEST_CASE("R-13: effective stem gain honours mute and solo", "[params][R-13]")
{
    CHECK(P::effective_gain(0.8f, false, false, false) == 0.8f);
    CHECK(P::effective_gain(0.8f, true,  false, false) == 0.0f);
    CHECK(P::effective_gain(0.8f, false, false, true)  == 0.0f);   // another stem is soloed
    CHECK(P::effective_gain(0.8f, false, true,  true)  == 0.8f);
    CHECK(P::effective_gain(0.8f, true,  true,  true)  == 0.8f);   // solo wins over mute

    autoremix::RemixParams p;
    p.vocals_gain = 0.5f;
    p.solo[2] = true;
    const auto g = P::effective_gains(p);
    CHECK(g[0] == 0.0f);
    CHECK(g[2] == 1.0f);
}

// ── Target tempo (R-15) ─────────────────────────────────────────────────────

TEST_CASE("R-15: the tempo ratio comes from the preset, not from a 120 BPM guess", "[params][R-15]")
{
    pre::NativeRemixPreset pr;
    pr.id = "x"; pr.engine = "slowed_reverb";
    pr.params.tempo_factor = 0.7f;
    pr.baseline = pr.params;

    for (float detected : { 0.0f, 100.0f, 174.0f }) {
        INFO("detected " << detected);
        CHECK(P::params_from_preset(pr, detected).tempo_factor == 0.7f);
    }
    CHECK_THAT(P::target_bpm(100.0f, 0.7f), WithinAbs(70.0, 1e-4));
    CHECK(P::target_bpm(0.0f, 0.7f) == 0.0f);                     // unknown stays unknown
    CHECK_THAT(P::chop_interval_ms(2.0f, 100.0f, 0.7f), WithinAbs(2.0 * 60000.0 / 70.0, 1e-3));
    CHECK_THAT(P::chop_interval_ms(1.0f, 0.0f, 1.0f), WithinAbs(500.0, 1e-3));   // 120 assumed
}

TEST_CASE("R-15: a preset's chop interval becomes Fixed chop in beats", "[params][R-15]")
{
    const auto& cs = preset("chopped_screwed");
    const auto p = P::params_from_preset(cs, 100.0f);
    CHECK(p.chop_mode == (int) P::ChopMode::Fixed);
    CHECK_THAT(P::chop_interval_ms(p.chop_beats, 100.0f, p.tempo_factor),
               WithinAbs(cs.params.chop_interval_ms, 0.25 * 60000.0 / 70.0));   // within one step

    const auto q = P::params_from_preset(preset("slowed_reverb"), 100.0f);
    CHECK(q.chop_mode == (int) P::ChopMode::Off);
}

// ── Effect-chain overrides (D7) ─────────────────────────────────────────────

TEST_CASE("D7: slider deltas are applied to the chain's own ops", "[params][R-13]")
{
    const auto& ph = preset("phonk");
    auto p = P::params_from_preset(ph, 120.0f);

    SECTION("no change leaves the chain untouched") {
        const auto c = P::override_chain(ph.effects, ph.baseline, p);
        REQUIRE(c.size() == ph.effects.size());
        for (size_t i = 0; i < c.size(); ++i) {
            CHECK(c[i].op == ph.effects[i].op);
            CHECK(c[i].params.factor    == ph.effects[i].params.factor);
            CHECK(c[i].params.semitones == ph.effects[i].params.semitones);
            CHECK(c[i].params.mix       == ph.effects[i].params.mix);
            CHECK(c[i].params.db        == ph.effects[i].params.db);
        }
    }
    SECTION("tempo scales time_stretch, pitch and reverb shift by the delta") {
        p.tempo_factor     = ph.baseline.tempo_factor * 1.5f;
        p.pitch_shift_semi = ph.baseline.pitch_shift_semi + 2.0f;
        p.reverb_mix       = ph.baseline.reverb_mix + 0.1f;
        p.bass_boost_db    = ph.baseline.bass_boost_db + 3.0f;
        const auto c = P::override_chain(ph.effects, ph.baseline, p);
        for (size_t i = 0; i < ph.effects.size(); ++i) {
            const auto& a = ph.effects[i];
            const auto& b = c[i];
            INFO(a.op);
            if (a.op == "time_stretch") CHECK_THAT(b.params.factor, WithinAbs(a.params.factor * 1.5, 1e-5));
            if (a.op == "pitch_shift")  CHECK_THAT(b.params.semitones, WithinAbs(a.params.semitones + 2.0, 1e-5));
            if (a.op == "reverb")       CHECK_THAT(b.params.mix, WithinAbs(a.params.mix + 0.1, 1e-5));
            if (a.op == "bass_boost" && a.stems == std::vector<std::string>{ "bass" })
                CHECK_THAT(b.params.db, WithinAbs(a.params.db + 3.0, 1e-5));
        }
    }
    SECTION("a missing op is appended") {
        const auto& jc = preset("jersey_club");                     // no reverb op
        auto q = P::params_from_preset(jc, 120.0f);
        q.reverb_mix = 0.3f;
        const auto c = P::override_chain(jc.effects, jc.baseline, q);
        REQUIRE(c.size() == jc.effects.size() + 1);
        CHECK(c.back().op == "reverb");
        CHECK_THAT(c.back().params.mix, WithinAbs(0.3, 1e-5));
    }
}

// ── Chop modes (D7) ─────────────────────────────────────────────────────────

TEST_CASE("D7: chop modes map onto the existing chop ops", "[params][R-13]")
{
    autoremix::RemixParams p;
    p.chop_beats = 1.0f;
    p.detected_bpm = 120.0f;
    auto op_for = [&](P::ChopMode m, const std::string& engine) {
        p.chop_mode = (int) m;
        const auto s = P::chop_post_step(p, engine);
        return s ? s->op : std::string("-");
    };
    CHECK(op_for(P::ChopMode::Off,        "effect_chain")    == "-");
    CHECK(op_for(P::ChopMode::Fixed,      "chopped_screwed") == "-");   // C&S chops internally
    CHECK(op_for(P::ChopMode::Fixed,      "effect_chain")    == "chop");
    CHECK(op_for(P::ChopMode::Beat,       "chopped_screwed") == "chop_beats");
    CHECK(op_for(P::ChopMode::Onset,      "slowed_reverb")   == "chop_onsets");
    CHECK(op_for(P::ChopMode::Bar,        "drum_and_bass")   == "chop_bars");
    CHECK(op_for(P::ChopMode::Energy,     "effect_chain")    == "gate_energy");
    CHECK(op_for(P::ChopMode::Structural, "structured_remix") == "structural_cut");

    p.chop_mode = (int) P::ChopMode::Beat;
    p.chop_beats = 0.5f;
    CHECK(P::chop_post_step(p, "effect_chain")->params.division == 0.5);

    p.chop_mode = (int) P::ChopMode::Off;
    auto cs = P::params_from_preset(preset("chopped_screwed"), 120.0f);
    cs.chop_mode = (int) P::ChopMode::Off;
    CHECK(P::engine_params(cs, preset("chopped_screwed").baseline, "chopped_screwed").chop_interval_ms == 0.0f);
}

// ── AC-3: every control changes the render; defaults do not (R-13) ──────────

TEST_CASE("R-13: defaults reproduce each preset; each control changes the render", "[params][R-13][render]")
{
#if AUTOREMIX_TEST_TIME_SCALE > 1
    // Sanitizer builds: this single-threaded test is 5-15x slower there (over
    // the 300 s limit on CI); two engines keep it in time, the debug and
    // release builds run all six.
    const std::vector<std::string> ids = { "chopped_screwed", "phonk" };
#else
    const std::vector<std::string> ids = {
        "chopped_screwed", "slowed_reverb", "drum_and_bass", "phonk", "jersey_club", "trap_banger_structured"
    };
#endif
    for (const auto& id : ids) {
        const auto& pr = preset(id);
        INFO("preset " << id);
        const auto base = P::params_from_preset(pr, 120.0f);
        const auto ref  = audio_hash(reference(pr, test_stems()));
        const auto h0   = render_hash(pr, base);
        CHECK(h0 == ref);

        std::map<std::string, autoremix::RemixParams> moves;
        auto m = base; m.tempo_factor *= 1.2f;                    moves["tempo"] = m;
        m = base; m.pitch_shift_semi += 1.0f;                     moves["pitch"] = m;
        if (P::param_applies(pr.engine, P::id::reverb_mix)) {
            m = base; m.reverb_mix = std::min(1.0f, m.reverb_mix + 0.3f); moves["reverb"] = m;
        }
        m = base; m.chop_mode = (int) P::ChopMode::Beat; m.chop_beats = 1.0f; moves["chop_mode"] = m;
        m = base; m.vocals_gain = 0.3f;                           moves["gain"] = m;
        m = base; m.muted[1] = true;                              moves["mute"] = m;
        m = base; m.solo[0] = true;                               moves["solo"] = m;
        if (pr.engine == "drum_and_bass") {
            m = base; m.bass_boost_db += 3.0f;                    moves["bass_boost"] = m;
            m = base; m.drums_tempo_factor = 1.5f;                moves["drums_tempo"] = m;
        }
        if (pr.engine == "chopped_screwed") {
            m = base; m.chop_beats = base.chop_beats * 2.0f;      moves["chop_beats"] = m;
        }
        for (const auto& [name, mp] : moves) {
            INFO("moved " << name);
            CHECK(render_hash(pr, mp) != h0);
        }
    }
}

TEST_CASE("R-13: parameters an engine cannot use are reported as inert", "[params][R-13]")
{
    CHECK_FALSE(P::param_applies("chopped_screwed", P::id::drums_tempo));
    CHECK_FALSE(P::param_applies("slowed_reverb",   P::id::bass_boost_db));
    CHECK(P::param_applies("drum_and_bass", P::id::drums_tempo));
    CHECK(P::param_applies("drum_and_bass", P::id::bass_boost_db));
    CHECK(P::param_applies("effect_chain",  P::id::bass_boost_db));
    CHECK_FALSE(P::param_applies("effect_chain", P::id::drums_tempo));
    CHECK(P::param_applies("chopped_screwed", P::id::chop_beats));
    CHECK_FALSE(P::param_applies("drum_and_bass", P::id::reverb_mix));    // found by the render matrix
}

// ── AC-6: Save as Preset ────────────────────────────────────────────────────

TEST_CASE("Save as Preset writes a user preset that renders like base + parameters", "[params][save]")
{
    const auto dir = scratch_dir("params_save_preset");
    const auto& base = preset("phonk");
    auto p = P::params_from_preset(base, 120.0f);
    p.pitch_shift_semi += 1.0f;
    p.reverb_mix = 0.4f;
    p.chop_mode = (int) P::ChopMode::Beat;
    p.chop_beats = 1.0f;

    const auto id = pre::unique_preset_id("Phonk", builtins());
    CHECK(id != "phonk");
    CHECK_FALSE(id.empty());

    const auto r = pre::write_user_preset(base, p, "Phonk", id, dir);
    REQUIRE(r.wasOk());
    REQUIRE(dir.getChildFile(id + ".json").existsAsFile());

    const auto all = pre::load_remix_presets(dir);
    const pre::NativeRemixPreset* saved = nullptr;
    for (const auto& x : all) if (x.id == id) saved = &x;
    REQUIRE(saved != nullptr);
    CHECK(saved->name == "Phonk");

    const auto again = P::params_from_preset(*saved, 120.0f);
    CHECK(render_hash(*saved, again) == render_hash(base, p));
}

TEST_CASE("Save as Preset reports a write failure", "[params][save]")
{
    const juce::File not_a_dir = scratch_dir("params_save_fail").getChildFile("file");
    not_a_dir.replaceWithText("x");
    const auto r = pre::write_user_preset(preset("phonk"), P::params_from_preset(preset("phonk"), 120.0f),
                                          "Bad", "bad", not_a_dir);
    CHECK(r.failed());
}

// ── AC-5: live stem level (R-13) ────────────────────────────────────────────

TEST_CASE("R-13: a voice level scales live playback and mute keeps position", "[params][R-13][audio]")
{
    using namespace autoremix::audio;
    PlayerEngine e;
    ClipStore store(e);
    e.prepare(48000.0, 512);
    auto clip = std::make_shared<Clip>();
    clip->audio = sine_chord({ 440.0 }, 1.0, 48000.0, 0.5f, 2);
    clip->sample_rate = 48000.0;
    store.assign(0, clip);
    e.voice(0).play_from(0);

    juce::AudioBuffer<float> b(2, 4800);
    b.clear(); e.render(b, 2, 4800);
    const float full = b.getMagnitude(0, 2400, 2400);
    REQUIRE(full > 0.1f);

    e.voice(0).set_level(0.5f);
    b.clear(); e.render(b, 2, 4800);
    CHECK_THAT(b.getMagnitude(0, 2400, 2400), WithinAbs(full * 0.5f, full * 0.05f));

    e.voice(0).set_level(0.0f);
    const double before = e.voice(0).position();
    b.clear(); e.render(b, 2, 4800);
    CHECK(b.getMagnitude(0, 2400, 2400) < 1e-6f);
    CHECK(e.voice(0).position() > before + 4000.0);             // muted stems stay in sync
    CHECK(e.voice(0).wants_play());
}

