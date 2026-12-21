// Host parameters (plan 34.5-08; REVIEW R-12, R-13, R-14): the APVTS layout
// matches the spec table, changes are undoable, the state round-trips, and the
// stem gain/mute/solo parameters drive live stem playback.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "PluginProcessor.h"
#include "params/ParamLayout.h"
#include "params/ParamSpec.h"

#include "SignalFactory.h"
#include "TestHelpers.h"

using namespace autoremix::test;
using Catch::Matchers::WithinAbs;
namespace P = autoremix::params;

namespace {

void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

float plain(juce::AudioProcessorValueTreeState& s, const char* id)
{
    auto* v = s.getRawParameterValue(id);
    REQUIRE(v != nullptr);
    return v->load();
}

void set_plain(juce::AudioProcessorValueTreeState& s, const char* id, float v)
{
    auto* p = s.getParameter(id);
    REQUIRE(p != nullptr);
    p->beginChangeGesture();
    p->setValueNotifyingHost(p->convertTo0to1(v));
    p->endChangeGesture();
}

juce::File write_wav(const juce::AudioBuffer<float>& buf, double sr, const juce::String& name)
{
    auto f = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("autoremix_tests").getChildFile(name + ".wav");
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w(
        wav.createWriterFor(new juce::FileOutputStream(f), sr, (unsigned) buf.getNumChannels(), 24, {}, 0));
    REQUIRE(w != nullptr);
    w->writeFromAudioSampleBuffer(buf, 0, buf.getNumSamples());
    return f;
}

} // namespace

TEST_CASE("R-14: every table row is a host parameter with its range and default", "[params][R-14]")
{
    ensure_gui();                                // hosts run a message loop; the APVTS needs one
    AutoRemixAudioProcessor proc;
    auto& s = proc.getValueTreeState();

    for (size_t i = 0; i < P::kHostFloatCount; ++i) {
        const auto& f = P::kFloats[i];
        INFO(f.id);
        auto* p = dynamic_cast<juce::AudioParameterFloat*>(s.getParameter(f.id));
        REQUIRE(p != nullptr);
        CHECK(p->range.start == f.min);
        CHECK(p->range.end   == f.max);
        CHECK(plain(s, f.id) == f.def);
    }
    for (const auto& b : P::kBools) {
        INFO(b.id);
        REQUIRE(dynamic_cast<juce::AudioParameterBool*>(s.getParameter(b.id)) != nullptr);
    }
    auto* chop = dynamic_cast<juce::AudioParameterChoice*>(s.getParameter(P::id::chop_mode));
    REQUIRE(chop != nullptr);
    CHECK(chop->choices.size() == P::kNumChopModes);
    CHECK(proc.getParameters().size()
          == (int) (P::kHostFloatCount + P::kBools.size() + P::kChoices.size()));
}

TEST_CASE("R-14: parameter changes and preset selection are undoable", "[params][R-14]")
{
    ensure_gui();                                // hosts run a message loop; the APVTS needs one
    AutoRemixAudioProcessor proc;
    auto& s = proc.getValueTreeState();
    auto& undo = proc.getUndoManager();

    undo.beginNewTransaction("tempo");
    set_plain(s, P::id::tempo_ratio, 1.5f);
    CHECK_THAT(plain(s, P::id::tempo_ratio), WithinAbs(1.5f, 1e-5));
    pump(300);                                   // the APVTS copies values into its tree on a timer
    undo.beginNewTransaction();
    REQUIRE(undo.undo());
    pump(300);
    CHECK_THAT(plain(s, P::id::tempo_ratio), WithinAbs(1.0f, 1e-5));

    autoremix::RemixParams preset;
    preset.tempo_factor = 0.7f;
    preset.pitch_shift_semi = -4.0f;
    preset.reverb_mix = 0.1f;
    preset.chop_mode = (int) P::ChopMode::Fixed;
    undo.beginNewTransaction("preset");
    P::apply_remix_values(s, preset);
    pump(300);
    undo.beginNewTransaction();
    CHECK_THAT(plain(s, P::id::pitch_semi), WithinAbs(-4.0f, 1e-5));
    REQUIRE(undo.undo());                        // one step restores every value
    pump(300);
    CHECK_THAT(plain(s, P::id::tempo_ratio), WithinAbs(1.0f, 1e-5));
    CHECK_THAT(plain(s, P::id::pitch_semi), WithinAbs(0.0, 1e-5));
    CHECK_THAT(plain(s, P::id::reverb_mix), WithinAbs(0.0, 1e-5));
    CHECK_THAT(plain(s, P::id::chop_mode), WithinAbs(0.0, 1e-5));
}

TEST_CASE("R-12: state round-trips byte-for-byte and carries a version", "[params][R-12]")
{
    ensure_gui();
    AutoRemixAudioProcessor a;
    set_plain(a.getValueTreeState(), P::id::pitch_semi, 3.0f);
    set_plain(a.getValueTreeState(), P::id::mute[2], 1.0f);
    juce::MemoryBlock first;
    a.getStateInformation(first);
    REQUIRE(first.getSize() > 0);

    AutoRemixAudioProcessor b;
    b.setStateInformation(first.getData(), (int) first.getSize());
    CHECK_THAT(plain(b.getValueTreeState(), P::id::pitch_semi), WithinAbs(3.0f, 1e-5));
    CHECK_THAT(plain(b.getValueTreeState(), P::id::mute[2]), WithinAbs(1.0f, 1e-5));
    CHECK((int) b.getValueTreeState().state.getProperty("state_version", 0) == P::kStateVersion);

    juce::MemoryBlock second;
    b.getStateInformation(second);
    CHECK(first == second);
}

TEST_CASE("R-13: stem mute and solo parameters silence live stems", "[params][R-13][editor][audio]")
{
    REQUIRE_DISPLAY();
    AutoRemixAudioProcessor proc;
    juce::AudioProcessor::BusesLayout layout;
    layout.inputBuses.add(juce::AudioChannelSet::stereo());
    layout.outputBuses.add(juce::AudioChannelSet::stereo());
    REQUIRE(proc.setBusesLayout(layout));
    proc.setRateAndBufferSizeDetails(48000.0, 512);
    proc.prepareToPlay(48000.0, 512);
    juce::MidiBuffer midi;

    proc.playStem(0, write_wav(sine_chord({ 440.0 }, 3.0, 48000.0, 0.5f, 2), 48000.0, "apvts_stem0"));

    juce::AudioBuffer<float> b(2, 512);
    auto level = [&] {
        float m = 0.0f;
        for (int i = 0; i < 8; ++i) { b.clear(); proc.processBlock(b, midi); m = b.getMagnitude(0, 512); }
        return m;
    };
    bool playing = false;
    for (int waited = 0; waited < 5000 && !playing; waited += 10) { playing = level() > 1e-3f; pump(10); }
    REQUIRE(playing);

    auto& s = proc.getValueTreeState();
    set_plain(s, P::id::mute[0], 1.0f);
    CHECK(level() < 1e-5f);
    set_plain(s, P::id::mute[0], 0.0f);
    CHECK(level() > 1e-3f);
    set_plain(s, P::id::solo[1], 1.0f);                 // another stem soloed
    CHECK(level() < 1e-5f);
    set_plain(s, P::id::solo[1], 0.0f);
    set_plain(s, P::id::gain[0], 0.5f);
    CHECK(level() > 1e-3f);

    proc.releaseResources();
}

// ── Editor binding (34.5-08 Task 3) ─────────────────────────────────────────

#include "PluginEditor.h"
#include "ScreenContext.h"
#include "params/ParamOverrides.h"

struct EditorTestAccess {
    static ScreenContext& ctx(AutoRemixAudioProcessorEditor& e) { return e.ctx_; }
};

TEST_CASE("Editor: a new instance starts on the first preset; selecting one is one undo step",
          "[params][R-14][editor]")
{
    REQUIRE_DISPLAY();
    AutoRemixAudioProcessor proc;
    auto& s = proc.getValueTreeState();
    std::unique_ptr<juce::AudioProcessorEditor> ed(proc.createEditor());
    auto* editor = dynamic_cast<AutoRemixAudioProcessorEditor*>(ed.get());
    REQUIRE(editor != nullptr);
    auto& ctx = EditorTestAccess::ctx(*editor);
    REQUIRE(ctx.presets.size() > 2);
    pump(300);

    // First preset's values, and not an undo step.
    const auto first = ctx.presets[0].id;
    CHECK(s.state.getProperty(P::kPresetIdProperty).toString().toStdString() == first);
    CHECK_FALSE(proc.getUndoManager().canUndo());

    const float before = plain(s, P::id::pitch_semi);
    int other = -1;                               // a preset with a different pitch
    for (int i = 1; i < (int) ctx.presets.size(); ++i)
        if (std::abs(ctx.presets[(size_t) i].default_params.pitch_shift_semi - before) > 0.5f) { other = i; break; }
    REQUIRE(other > 0);

    ctx.select_preset(other);
    pump(300);
    CHECK_THAT(plain(s, P::id::pitch_semi),
               WithinAbs(ctx.presets[(size_t) other].default_params.pitch_shift_semi, 1e-4));
    REQUIRE(proc.getUndoManager().canUndo());
    proc.getUndoManager().beginNewTransaction();
    proc.getUndoManager().undo();
    pump(300);
    CHECK_THAT(plain(s, P::id::pitch_semi), WithinAbs(before, 1e-4));

    // Reopening the editor keeps the host's values and preset.
    const float other_pitch = ctx.presets[(size_t) other].default_params.pitch_shift_semi;
    ctx.select_preset(other);
    pump(300);
    ed.reset();
    ed.reset(proc.createEditor());
    pump(300);
    auto& ctx2 = EditorTestAccess::ctx(*dynamic_cast<AutoRemixAudioProcessorEditor*>(ed.get()));
    CHECK(ctx2.selected_preset_idx == other);
    CHECK_THAT(plain(s, P::id::pitch_semi), WithinAbs(other_pitch, 1e-4));   // ctx died with the first editor
    ed.reset();
}
