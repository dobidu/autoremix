// Editor flow (listening check after 36-03): the stem separation method is
// picked on the first screen before Prepare Stems, the stems screen offers a
// clear way to separate again with another method, and Save proposes the
// rendered file's name instead of the Music folder's.

#include <catch2/catch_test_macros.hpp>

#include "PluginProcessor.h"
#include "ScreenEmpty.h"
#include "ScreenMashup.h"
#include "ScreenRender.h"
#include "ScreenStemsReady.h"
#include "dsp/NativeSuggestions.h"

#include "TestHelpers.h"

#include <functional>

namespace {

template <typename T>
T* find_child(juce::Component& root, const juce::String& id)
{
    for (auto* c : root.getChildren()) {
        if (auto* t = dynamic_cast<T*>(c); t && c->getComponentID() == id) return t;
        if (auto* deeper = find_child<T>(*c, id)) return deeper;
    }
    return nullptr;
}

juce::Button* find_button(juce::Component& root, const juce::String& text)
{
    for (auto* c : root.getChildren()) {
        if (auto* b = dynamic_cast<juce::Button*>(c); b && b->getButtonText() == text) return b;
        if (auto* deeper = find_button(*c, text)) return deeper;
    }
    return nullptr;
}

ScreenContext context_with_separators()
{
    ScreenContext ctx;
    ctx.separators = { { "algorithmic", "Fast split (FFT)" }, { "demucs", "Demucs ML (higher quality)" } };
    ctx.selected_separator_idx = 0;
    return ctx;
}

} // namespace

TEST_CASE("UI: the separation method is picked on the first screen", "[editor][flow]")
{
    REQUIRE_DISPLAY();
    auto ctx = context_with_separators();
    ScreenEmpty screen(ctx, {}, [] {});
    screen.setSize(960, 520);
    screen.onEnter();
    auto* picker = find_child<juce::ComboBox>(screen, "separator_picker");
    REQUIRE(picker != nullptr);
    CHECK(picker->isVisible());
    CHECK(picker->getNumItems() == 2);
    CHECK(picker->getSelectedItemIndex() == 0);
    picker->setSelectedItemIndex(1, juce::sendNotificationSync);
    CHECK(ctx.selected_separator_idx == 1);
}

TEST_CASE("UI: the stems screen separates again with another method", "[editor][flow]")
{
    REQUIRE_DISPLAY();
    auto ctx = context_with_separators();
    ctx.stems.valid = true;
    ctx.stems.separator_id = "algorithmic";
    ScreenId went = ScreenId::StemsReady;
    ctx.navigate = [&](ScreenId id) { went = id; };
    ScreenStemsReady screen(ctx);
    screen.setSize(960, 520);
    screen.onEnter();

    auto* picker = find_child<juce::ComboBox>(screen, "separator_picker");
    auto* again  = find_button(screen, "Separate again");
    REQUIRE(picker != nullptr);
    REQUIRE(again != nullptr);
    CHECK(picker->getSelectedItemIndex() == 0);   // the method that made these stems
    CHECK_FALSE(again->isEnabled());               // same method: nothing to redo

    picker->setSelectedItemIndex(1, juce::sendNotificationSync);
    CHECK(ctx.selected_separator_idx == 1);
    CHECK(again->isEnabled());
    again->triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    CHECK(went == ScreenId::Separating);
}

TEST_CASE("UI: Save proposes the rendered file's name", "[editor][flow]")
{
    const auto music = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ar_save_test");
    music.createDirectory();
    const juce::File rendered("/tmp/jobs/output/song_remix.wav");

    CHECK(save_target::initial_file(rendered, music) == music.getChildFile("song_remix.wav"));
    CHECK(save_target::initial_file(juce::File(), music).getFileName() == "remix.wav");

    // A folder picked as the target gets the default name; a name without an
    // extension gets .wav; a typed name is kept.
    CHECK(save_target::resolve(music, rendered) == music.getChildFile("song_remix.wav"));
    CHECK(save_target::resolve(music.getChildFile("my mix"), rendered) == music.getChildFile("my mix.wav"));
    CHECK(save_target::resolve(music.getChildFile("my mix.wav"), rendered) == music.getChildFile("my mix.wav"));
    music.deleteRecursively();
}

// ── Plan 36-04: suggestions on the mashup screen ─────────────────────────────

namespace {

namespace an = autoremix::dsp::analysis;

std::shared_ptr<const an::TrackAnalysis>
club(double bpm, int bars, std::vector<std::tuple<std::string, int, int>> sections, float vocal)
{
    auto a = std::make_shared<an::TrackAnalysis>();
    const double bar = 240.0 / bpm;
    a->duration_sec = bar * bars;
    a->sample_rate = 44100.0;
    a->tempo_bpm = bpm;
    a->key = "C";
    a->structure.bpm = bpm;
    a->structure.num_bars = bars;
    for (int i = 0; i < bars; ++i) a->structure.bar_times.push_back(bar * i);
    for (int i = 0; i < 4 * bars; ++i) a->structure.beat_times.push_back(bar * i / 4.0);
    a->curves.energy.assign((size_t) bars, 0.5f);
    a->curves.energy_db.assign((size_t) bars, -12.0f);
    a->curves.low.assign((size_t) bars, 0.3f);
    a->structure.vocal_presence_per_bar.assign((size_t) bars, vocal);
    for (const auto& [label, st, en] : sections) {
        an::Section sec;
        sec.label = label;
        sec.start_bar = st;
        sec.end_bar = en;
        a->sections.push_back(sec);
    }
    return a;
}

void pump_ms(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

struct MashupRig {
    AutoRemixAudioProcessor proc;
    ScreenContext ctx;
    std::vector<autoremix::MashupParams> sent;
    std::function<void(autoremix::MashupResult)> pending;
    std::vector<juce::File> played;
    std::vector<ScreenId> went;

    MashupRig()
    {
        ctx.params = &proc.getValueTreeState();
        ctx.undo = &proc.getUndoManager();
        ctx.file_path = "/tmp/autoremix_flow/a.wav";
        ctx.file_path_b = "/tmp/autoremix_flow/b.wav";
        ctx.detected_bpm = 128.0f;
        ctx.detected_bpm_b = 126.0f;
        ctx.analysis = club(128.0, 64, { { "intro", 0, 8 }, { "drop", 8, 24 }, { "breakdown", 24, 32 },
                                         { "build", 32, 40 }, { "drop", 40, 56 }, { "outro", 56, 64 } }, 0.8f);
        ctx.analysis_b = club(126.0, 48, { { "intro", 0, 8 }, { "build", 8, 16 }, { "drop", 16, 40 },
                                           { "outro", 40, 48 } }, 0.1f);
        ctx.run_mashup = [this](autoremix::MashupParams p, std::function<void(autoremix::MashupResult)> done) {
            sent.push_back(std::move(p));
            pending = std::move(done);
        };
        ctx.play_preview = [this](const juce::File& f) { played.push_back(f); };
        ctx.navigate = [this](ScreenId id) { went.push_back(id); };
    }
};

} // namespace

TEST_CASE("UI: the mashup screen lists suggestions and Apply sets the arrangement", "[editor][flow][SG]")
{
    REQUIRE_DISPLAY();
    MashupRig rig;
    ScreenMashup screen(rig.ctx);
    screen.setSize(960, 620);
    screen.onEnter();

    auto* list = find_child<juce::ComboBox>(screen, "suggestion_list");
    REQUIRE(list != nullptr);
    const auto expected = autoremix::dsp::suggestions::suggest(*rig.ctx.analysis, *rig.ctx.analysis_b);
    REQUIRE(list->getNumItems() >= 1);
    CHECK(list->getNumItems() == (int) std::min<size_t>(5, expected.size()));

    int pick = -1;                                   // the first suggestion with an arrangement
    for (int i = 0; i < list->getNumItems(); ++i)
        if (expected[(size_t) i].settings.arrangement != "none") { pick = i; break; }
    REQUIRE(pick >= 0);
    list->setSelectedItemIndex(pick, juce::sendNotificationSync);
    auto* reasons = find_child<juce::Label>(screen, "suggestion_reasons");
    REQUIRE(reasons != nullptr);
    CHECK(reasons->getText().isNotEmpty());

    auto* apply = find_button(screen, "Apply");
    REQUIRE(apply != nullptr);
    CHECK(apply->isEnabled());
    apply->triggerClick();
    pump_ms(200);
    auto* arrangement = find_child<juce::ComboBox>(screen, "mash_arrangement");
    REQUIRE(arrangement != nullptr);
    CHECK(arrangement->getSelectedItemIndex() > 0);

    auto* gen = find_button(screen, "Generate >");
    REQUIRE(gen != nullptr);
    gen->triggerClick();
    pump_ms(200);
    REQUIRE(rig.sent.size() == 1);
    CHECK(rig.sent[0].arrangement == expected[(size_t) pick].settings.arrangement);
    CHECK_FALSE(rig.sent[0].has_target_bpm);        // Apply leaves the tempo to follow A
    CHECK(rig.sent[0].auto_tempo_ratio);
}

TEST_CASE("UI: moving the target BPM off A's tempo sends it", "[editor][flow][SG]")
{
    REQUIRE_DISPLAY();
    MashupRig rig;
    ScreenMashup screen(rig.ctx);
    screen.setSize(960, 620);
    screen.onEnter();
    auto* gen = find_button(screen, "Generate >");
    REQUIRE(gen != nullptr);
    gen->triggerClick();
    pump_ms(200);
    REQUIRE(rig.sent.size() == 1);
    CHECK_FALSE(rig.sent[0].has_target_bpm);        // untouched slider: follow A

    if (rig.pending) { autoremix::MashupResult r; r.error_message = "x"; rig.pending(r); }
    auto* bpm = find_child<juce::Slider>(screen, "target_bpm");
    REQUIRE(bpm != nullptr);
    bpm->setValue(140.0, juce::sendNotificationSync);
    gen->triggerClick();
    pump_ms(200);
    REQUIRE(rig.sent.size() == 2);
    CHECK(rig.sent[1].has_target_bpm);
    CHECK(rig.sent[1].target_bpm == 140.0f);
}

TEST_CASE("UI: Preview renders a preview and plays it without leaving the screen", "[editor][flow][EX-06]")
{
    REQUIRE_DISPLAY();
    MashupRig rig;
    ScreenMashup screen(rig.ctx);
    screen.setSize(960, 620);
    screen.onEnter();
    auto* preview = find_button(screen, "Preview");
    REQUIRE(preview != nullptr);
    CHECK(preview->isEnabled());
    preview->triggerClick();
    pump_ms(200);
    REQUIRE(rig.sent.size() == 1);
    CHECK(rig.sent[0].preview);
    REQUIRE(rig.pending);
    autoremix::MashupResult r;
    r.success = true;
    r.output_path = "/tmp/preview.wav";
    rig.pending(r);
    pump_ms(100);
    REQUIRE(rig.played.size() == 1);
    CHECK(rig.played[0].getFileName() == "preview.wav");
    CHECK(rig.went.empty());
}

TEST_CASE("UI: without both analyses the suggestions ask for them", "[editor][flow][SG]")
{
    REQUIRE_DISPLAY();
    MashupRig rig;
    rig.ctx.analysis_b = {};
    ScreenMashup screen(rig.ctx);
    screen.setSize(960, 620);
    screen.onEnter();
    auto* reasons = find_child<juce::Label>(screen, "suggestion_reasons");
    REQUIRE(reasons != nullptr);
    CHECK(reasons->getText().contains("Analyse both tracks first"));
    auto* apply = find_button(screen, "Apply");
    auto* preview = find_button(screen, "Preview");
    REQUIRE(apply != nullptr);
    REQUIRE(preview != nullptr);
    CHECK_FALSE(apply->isEnabled());
    CHECK_FALSE(preview->isEnabled());
}

// ── Plan 37-02: stem export on the render screen ─────────────────────────────

TEST_CASE("UI: the render screen offers Export stems with post-FX once a render is shown", "[editor][flow][EX-01]")
{
    REQUIRE_DISPLAY();
    AutoRemixAudioProcessor proc;
    ScreenContext ctx;
    ctx.params = &proc.getValueTreeState();
    ctx.file_path = "/tmp/autoremix_flow/a.wav";
    ctx.output_path = "/tmp/autoremix_flow/a_remix.wav";
    ctx.render_restored = true;       // show the existing output, no render job
    ctx.shown_remix_params = autoremix::RemixParams{};
    ScreenRender screen(ctx, [](const autoremix::StemPaths&, const autoremix::RemixParams&,
                                const std::filesystem::path&, const autoremix::jobs::CancelToken&) {
        return autoremix::ProcessResult{};
    });
    screen.setSize(960, 600);

    auto* exp = find_child<juce::TextButton>(screen, "export_stems");
    auto* tgl = find_child<juce::ToggleButton>(screen, "export_post_fx");
    REQUIRE(exp != nullptr);
    REQUIRE(tgl != nullptr);
    CHECK_FALSE(exp->isVisible());    // nothing rendered yet

    screen.onEnter();
    CHECK(exp->isVisible());
    CHECK(tgl->isVisible());
    CHECK(tgl->getToggleState());     // post-FX by default
    CHECK(exp->getButtonText() == "Export stems...");
    // Inside the window, not under the next button.
    CHECK(screen.getLocalBounds().contains(exp->getBounds()));
    CHECK(screen.getLocalBounds().contains(tgl->getBounds()));
    screen.onExit();
}

TEST_CASE("UI: a generated mashup leaves its parameters for the stem export", "[editor][flow][EX-01]")
{
    REQUIRE_DISPLAY();
    MashupRig rig;
    ScreenMashup screen(rig.ctx);
    screen.setSize(960, 620);
    screen.onEnter();
    auto* gen = find_button(screen, "Generate >");
    REQUIRE(gen != nullptr);
    gen->triggerClick();
    pump_ms(200);
    REQUIRE(rig.sent.size() == 1);
    REQUIRE(rig.pending);
    CHECK_FALSE(rig.ctx.shown_mashup_params.has_value());
    autoremix::MashupResult r;
    r.success = true;
    r.output_path = "/tmp/autoremix_flow/a_x_b_mashup.wav";
    rig.pending(r);
    pump_ms(100);
    REQUIRE(rig.ctx.shown_mashup_params.has_value());
    CHECK(rig.ctx.shown_mashup_params->target_bpm == rig.sent[0].target_bpm);
    CHECK(rig.ctx.shown_mashup_params->mode == rig.sent[0].mode);
}
