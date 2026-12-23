// Processor-owned session state and editor restore (plan 34.5-09, REVIEW R-12).

#include <catch2/catch_test_macros.hpp>

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "ScreenContext.h"
#include "ScreenEmpty.h"
#include "session/SessionState.h"
#include "session/StemCache.h"
#include "session/AnalysisCache.h"
#include "jobs/NativeJobs.h"

#include "SignalFactory.h"
#include "TestFiles.h"
#include "TestHelpers.h"

using namespace autoremix::test;
namespace S = autoremix::session;

struct EditorTestAccess {
    static ScreenContext& ctx(AutoRemixAudioProcessorEditor& e) { return e.ctx_; }
    static ScreenId       screen(AutoRemixAudioProcessorEditor& e) { return e.current_screen_; }
    static bool           relink_pending(AutoRemixAudioProcessorEditor& e) { return e.relink_pending_; }
    static ScreenBase*    screen_ptr(AutoRemixAudioProcessorEditor& e) { return e.screen_.get(); }
};

namespace {

void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

struct Scratch {
    juce::File dir;
    explicit Scratch(const juce::String& name)
        : dir(juce::File::getSpecialLocation(juce::File::tempDirectory)
                  .getChildFile("autoremix_tests_restore").getChildFile(name))
    {
        dir.deleteRecursively(false);
        dir.createDirectory();
    }
    ~Scratch() { dir.deleteRecursively(false); }
};

juce::File write_wav(const juce::File& f, double seconds = 1.0, float freq = 220.0f)
{
    constexpr double sr = 44100.0;
    juce::AudioBuffer<float> buf(2, (int) (sr * seconds));
    for (int i = 0; i < buf.getNumSamples(); ++i) {
        const float v = 0.3f * std::sin(2.0f * juce::MathConstants<float>::pi * freq * (float) i / (float) sr);
        buf.setSample(0, i, v);
        buf.setSample(1, i, v);
    }
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w(
        wav.createWriterFor(new juce::FileOutputStream(f), sr, 2, 16, {}, 0));
    REQUIRE(w != nullptr);
    w->writeFromAudioSampleBuffer(buf, 0, buf.getNumSamples());
    return f;
}

/** A session with a real source file and stems on disk. */
S::Session make_session(const juce::File& dir, bool with_output)
{
    S::Session s;
    const auto src = write_wav(dir.getChildFile("song.wav"));
    s.a.path  = src.getFullPathName().toStdString();
    s.a.stamp = S::stamp_file(src);
    s.a.bpm   = 128.0f;
    s.a.key   = "A minor";
    s.a.separator_id = "algorithmic";
    const auto stems = dir.getChildFile("stems");
    for (const auto* n : S::kStemNames) write_wav(stems.getChildFile(juce::String(n) + ".wav"), 0.5);
    s.a.stems_dir = stems.getFullPathName().toStdString();
    if (with_output)
        s.output_path = write_wav(dir.getChildFile("out").getChildFile("song_remix.wav"))
                            .getFullPathName().toStdString();
    return s;
}

AutoRemixAudioProcessorEditor* as_editor(std::unique_ptr<juce::AudioProcessorEditor>& ed)
{
    auto* e = dynamic_cast<AutoRemixAudioProcessorEditor*>(ed.get());
    REQUIRE(e != nullptr);
    return e;
}

} // namespace

TEST_CASE("R-12: the plugin state carries the session and round-trips byte-identically", "[session][R-12]")
{
    ensure_gui();
    Scratch t("roundtrip");
    AutoRemixAudioProcessor a;
    a.setSession(make_session(t.dir, true));

    juce::MemoryBlock blob1;
    a.getStateInformation(blob1);

    AutoRemixAudioProcessor b;
    b.setStateInformation(blob1.getData(), (int) blob1.getSize());
    CHECK(b.getSession() == a.getSession());
    CHECK((int) b.getValueTreeState().state.getProperty("state_version", 0) == S::kStateVersion);

    juce::MemoryBlock blob2;
    b.getStateInformation(blob2);
    CHECK(blob1 == blob2);
}

TEST_CASE("R-12: a version-1 plugin state loads its parameters and an empty session", "[session][R-12]")
{
    ensure_gui();
    AutoRemixAudioProcessor a;
    auto* pitch = a.getValueTreeState().getParameter("pitch_semi");
    REQUIRE(pitch != nullptr);
    pitch->setValueNotifyingHost(pitch->convertTo0to1(-5.0f));

    auto state = a.getValueTreeState().copyState();
    state.setProperty("state_version", 1, nullptr);
    juce::MemoryBlock v1;
    a.copyXmlToBinary(*state.createXml(), v1);

    AutoRemixAudioProcessor b;
    b.setStateInformation(v1.getData(), (int) v1.getSize());
    CHECK(b.getSession().empty());
    CHECK(b.getValueTreeState().getRawParameterValue("pitch_semi")->load() == -5.0f);
}

TEST_CASE("R-12: state calls from another thread are safe", "[session][R-12][threads]")
{
    ensure_gui();
    Scratch t("threads");
    AutoRemixAudioProcessor a;
    const auto s = make_session(t.dir, false);
    std::atomic<bool> stop { false };
    std::thread saver([&] {
        while (!stop) { juce::MemoryBlock m; a.getStateInformation(m); }
    });
    for (int i = 0; i < 200; ++i) a.setSession(s);
    stop = true;
    saver.join();
    CHECK(a.getSession() == s);
}

TEST_CASE("R-12: the editor restores to the furthest valid screen", "[session][R-12][editor]")
{
    REQUIRE_DISPLAY();
    Scratch t("restore");
    AutoRemixAudioProcessor proc;

    SECTION("stems on disk: Stems Ready, no separation") {
        proc.setSession(make_session(t.dir, false));
        std::unique_ptr<juce::AudioProcessorEditor> ed(proc.createEditor());
        auto* e = as_editor(ed);
        pump(200);
        CHECK(EditorTestAccess::screen(*e) == ScreenId::StemsReady);
        auto& ctx = EditorTestAccess::ctx(*e);
        CHECK(ctx.stems.valid);
        CHECK(ctx.detected_bpm == 128.0f);
        CHECK(ctx.detected_key == "A minor");

        // A reopened editor shows the same screen without re-running anything.
        ed.reset();
        ed.reset(proc.createEditor());
        pump(200);
        CHECK(EditorTestAccess::screen(*as_editor(ed)) == ScreenId::StemsReady);
    }
    SECTION("an output on disk: the render's done state, no new render") {
        const auto s = make_session(t.dir, true);
        proc.setSession(s);
        std::unique_ptr<juce::AudioProcessorEditor> ed(proc.createEditor());
        auto* e = as_editor(ed);
        pump(300);
        CHECK(EditorTestAccess::screen(*e) == ScreenId::Render);
        CHECK(EditorTestAccess::ctx(*e).output_path.toStdString() == s.output_path);
        CHECK(proc.getSession().output_path == s.output_path);
    }
    SECTION("stems gone: the file is loaded with its analysis, not analysed again") {
        auto s = make_session(t.dir, false);
        juce::File(s.a.stems_dir).deleteRecursively(false);
        proc.setSession(s);
        std::unique_ptr<juce::AudioProcessorEditor> ed(proc.createEditor());
        auto* e = as_editor(ed);
        pump(200);
        CHECK(EditorTestAccess::screen(*e) == ScreenId::Empty);
        auto& ctx = EditorTestAccess::ctx(*e);
        CHECK(ctx.file_path.toStdString() == s.a.path);
        CHECK(ctx.detected_bpm == 128.0f);
        CHECK_FALSE(ctx.stems.valid);
    }
    SECTION("source file missing: relink") {
        auto s = make_session(t.dir, true);
        juce::File(s.a.path).deleteFile();
        proc.setSession(s);
        std::unique_ptr<juce::AudioProcessorEditor> ed(proc.createEditor());
        auto* e = as_editor(ed);
        pump(200);
        CHECK(EditorTestAccess::relink_pending(*e));
        CHECK(EditorTestAccess::screen(*e) == ScreenId::Empty);
        CHECK(proc.getSession().a.path == s.a.path);       // kept until the user decides
    }
    SECTION("source file changed: loaded as a new file") {
        auto s = make_session(t.dir, true);
        write_wav(juce::File(s.a.path), 1.5, 330.0f);       // other content, other size
        proc.setSession(s);
        std::unique_ptr<juce::AudioProcessorEditor> ed(proc.createEditor());
        auto* e = as_editor(ed);
        for (int i = 0; i < 50 && proc.getSession().a.stamp == s.a.stamp; ++i) pump(100);
        CHECK(EditorTestAccess::screen(*e) == ScreenId::Empty);
        CHECK_FALSE(EditorTestAccess::ctx(*e).stems.valid);
        CHECK(proc.getSession().a.path == s.a.path);
        CHECK(proc.getSession().a.stamp.sha256 != s.a.stamp.sha256);
        CHECK(proc.getSession().output_path.empty());
    }
}

TEST_CASE("R-12: loading a file updates the processor's session", "[session][R-12][editor]")
{
    REQUIRE_DISPLAY();
    Scratch t("update");
    AutoRemixAudioProcessor proc;
    std::unique_ptr<juce::AudioProcessorEditor> ed(proc.createEditor());
    auto* e = as_editor(ed);
    pump(100);
    auto* empty = dynamic_cast<ScreenEmpty*>(EditorTestAccess::screen_ptr(*e));
    REQUIRE(empty != nullptr);

    const auto f = write_wav(t.dir.getChildFile("new.wav"), 2.0);
    empty->fileWasSelected(f);
    for (int i = 0; i < 100 && !proc.getSession().a.stamp.known(); ++i) pump(100);

    const auto s = proc.getSession();
    CHECK(s.a.path == f.getFullPathName().toStdString());
    CHECK(s.a.stamp.known());
    CHECK(s.a.stamp.size == f.getSize());
}

TEST_CASE("AN-01: the analysis job decodes once and then reads the cache", "[session][AN-01][cache]")
{
    Scratch t("analysis_job");
    const auto root = t.dir.getChildFile("cache");
    autoremix::session::AnalysisCache cache(root);
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    int decodes = 0;
    autoremix::jobs::DecodeFn decode = [&](const juce::File& f) {
        ++decodes;
        return autoremix::jobs::io::load_audio(fmt, f);
    };
    const auto token = std::make_shared<std::atomic<bool>>(false);

    const auto a = write_wav(t.dir.getChildFile("a.wav"), 3.0);
    const auto first = autoremix::jobs::analyze_track_cached(fmt, a.getFullPathName(), token, cache, decode);
    REQUIRE(first.analysis != nullptr);
    CHECK_FALSE(first.from_cache);
    CHECK(first.stamp.known());
    CHECK(decodes == 1);
    CHECK(cache.file_for(first.stamp.sha256).existsAsFile());

    // The same content under another name: no decode.
    const auto copy = t.dir.getChildFile("copy.wav");
    REQUIRE(a.copyFileTo(copy));
    const auto second = autoremix::jobs::analyze_track_cached(fmt, copy.getFullPathName(), token, cache, decode);
    REQUIRE(second.analysis != nullptr);
    CHECK(second.from_cache);
    CHECK(decodes == 1);
    CHECK(second.analysis->tempo_bpm == first.analysis->tempo_bpm);
    CHECK(second.analysis->structure.bar_times == first.analysis->structure.bar_times);

    // An unreadable file: no analysis, nothing cached.
    const auto junk = t.dir.getChildFile("junk.wav");
    junk.replaceWithText("not audio");
    const auto bad = autoremix::jobs::analyze_track_cached(fmt, junk.getFullPathName(), token, cache, decode);
    CHECK(bad.analysis == nullptr);
    CHECK_FALSE(cache.file_for(bad.stamp.sha256).exists());
}

TEST_CASE("AN-01: a restored session gets its analysis back from the cache", "[session][AN-01][editor]")
{
    REQUIRE_DISPLAY();
    Scratch t("restore_analysis");
    AutoRemixAudioProcessor proc;
    auto s = make_session(t.dir, false);

    // A cached analysis with a marker cue, so the test sees it came from the cache.
    namespace an = autoremix::dsp::analysis;
    an::TrackAnalysis cached;
    cached.duration_sec = 1.0;
    cached.sample_rate  = 44100.0;
    cached.tempo_bpm    = 128.0;
    cached.structure.bar_times = { 0.0, 0.5 };
    cached.structure.num_bars  = 2;
    cached.structure.cue_points.push_back({ "cached_marker", 0.5, 0xFF4A9EDBu, "auto" });
    autoremix::session::AnalysisCache cache;
    REQUIRE(cache.store(s.a.stamp.sha256, cached).wasOk());

    SECTION("stems on disk") {}
    SECTION("stems gone") { juce::File(s.a.stems_dir).deleteRecursively(false); }

    proc.setSession(s);
    std::unique_ptr<juce::AudioProcessorEditor> ed(proc.createEditor());
    auto* e = as_editor(ed);
    auto& ctx = EditorTestAccess::ctx(*e);
    for (int i = 0; i < 50 && ctx.analysis == nullptr; ++i) pump(100);
    REQUIRE(ctx.analysis != nullptr);
    CHECK(ctx.song_structure.bar_times == cached.structure.bar_times);
    const bool has_marker = std::any_of(ctx.cue_points.begin(), ctx.cue_points.end(),
                                        [](const an::CuePoint& c) { return c.name == "cached_marker"; });
    CHECK(has_marker);
    CHECK(ctx.detected_bpm == 128.0f);                     // as the session saved it

    cache.file_for(s.a.stamp.sha256).deleteFile();
}

TEST_CASE("AN-03: after separation the cached analysis records the stems' bar 1, key and vocals", "[session][AN-03][stage2]")
{
    Scratch t("stage2");
    autoremix::session::AnalysisCache cache(t.dir.getChildFile("cache"));
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto token = std::make_shared<std::atomic<bool>>(false);
    const double sr = 44100.0;

    BarSpec spec;
    spec.pickup_beats = 2;
    spec.chord_on_one = false;
    spec.pads_mid_bar = true;
    spec.seconds = 20.0;
    const auto sig = bar_pattern(spec, sr);
    const auto src = t.dir.getChildFile("song.wav");
    REQUIRE(autoremix::test::write_wav(src, sig.mix, sr));

    const auto first = autoremix::jobs::analyze_track_cached(fmt, src.getFullPathName(), token, cache);
    REQUIRE(first.analysis != nullptr);
    REQUIRE(first.analysis->stage == 1);

    autoremix::StemPaths stems;
    const auto dir = t.dir.getChildFile("stems");
    dir.createDirectory();
    auto put = [&](const char* name, const juce::AudioBuffer<float>& b) {
        const auto f = dir.getChildFile(juce::String(name) + ".wav");
        REQUIRE(autoremix::test::write_wav(f, b, sr));
        return std::filesystem::path(f.getFullPathName().toStdString());
    };
    juce::AudioBuffer<float> none(2, sig.mix.getNumSamples());
    none.clear();
    stems.vocals = put("vocals", none);
    stems.drums  = put("drums", sig.drums);
    stems.bass   = put("bass", sig.bass);
    stems.other  = put("other", sig.other);
    stems.valid  = true;
    stems.source_hash  = first.stamp.sha256;
    stems.separator_id = "algorithmic";

    const auto refined = autoremix::jobs::refine_cached_analysis(fmt, stems, token, cache);
    REQUIRE(refined != nullptr);
    CHECK(refined->stage == 2);
    CHECK(std::abs(refined->stem_downbeat_sec - sig.downbeats[0]) <= 0.030);
    CHECK(refined->structure.bar_times == first.analysis->structure.bar_times);
    CHECK_FALSE(refined->stem_key.empty());                      // 35-03: key from the stems
    CHECK(refined->key == refined->stem_key);
    CHECK(refined->key_source == "stems");
    CHECK(refined->stem_sections.size() == refined->sections.size());   // 35-04: relabelled from the stems
    CHECK_FALSE(refined->stem_sections.empty());
    CHECK(refined->vocal_source == "stems");                     // 35-03: vocal curve from the stem
    for (float p : refined->structure.vocal_presence_per_bar) CHECK(p < 0.1f);   // silent vocal stem

    const auto again = cache.lookup(first.stamp.sha256);
    REQUIRE(again.has_value());
    CHECK(again->stage == 2);
}
