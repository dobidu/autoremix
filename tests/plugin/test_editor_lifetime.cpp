// Lifetime tests: UI objects destroyed while background work is still in
// flight must never be touched afterwards (REVIEW R-01..R-04).
//
// Linked against the plugin's shared-code library (target AutoRemix), so the
// real editor, screens and status dot are exercised. Run under the asan
// preset: a use-after-free shows up as an ASan abort.

#include <catch2/catch_test_macros.hpp>

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "ModelStatusDot.h"
#include "ScreenEmpty.h"
#include "ScreenMashup.h"

#include "SignalFactory.h"
#include "TestHelpers.h"
#include <functional>

#include <atomic>
#include <chrono>
#include <thread>

using namespace autoremix::test;

/** Test-only access to editor internals (declared a friend in PluginEditor.h). */
struct EditorTestAccess {
    static ScreenContext& ctx(AutoRemixAudioProcessorEditor& e) { return e.ctx_; }
};

namespace {

void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

/** Pump the message loop until `pred` holds or `timeout_ms` (scaled for
 *  sanitizer builds) passes. Returns pred(). */
bool wait_for(const std::function<bool()>& pred, int timeout_ms)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) (timeout_ms * kTimeScale);
    while (juce::Time::getMillisecondCounter() < end) {
        if (pred()) return true;
        pump(50);
    }
    return pred();
}

juce::File write_wav(const juce::AudioBuffer<float>& buf, double sr, const juce::String& name)
{
    auto f = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("autoremix_tests").getChildFile(name + ".wav");
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w(
        wav.createWriterFor(new juce::FileOutputStream(f), sr,
                            (unsigned) buf.getNumChannels(), 16, {}, 0));
    REQUIRE(w != nullptr);
    w->writeFromAudioSampleBuffer(buf, 0, buf.getNumSamples());
    return f;
}

juce::Button* find_button(juce::Component& root, const juce::String& text)
{
    for (auto* c : root.getChildren()) {
        if (auto* b = dynamic_cast<juce::Button*>(c); b && b->getButtonText() == text) return b;
        if (auto* deeper = find_button(*c, text)) return deeper;
    }
    return nullptr;
}

/** Adapts a FileAnalysis-returning fake to ScreenEmpty's cached-analysis hook. */
template <typename F>
ScreenEmpty::AnalyzeFn fake_analysis(F f)
{
    return [f](const juce::String& path, const autoremix::jobs::CancelToken&) {
        const autoremix::FileAnalysis fa = f(path);
        autoremix::jobs::CachedAnalysis out;
        auto a = std::make_shared<autoremix::dsp::analysis::TrackAnalysis>();
        a->duration_sec = 1.0;
        a->tempo_bpm    = fa.bpm;
        a->key          = fa.key;
        out.analysis = std::move(a);
        return out;
    };
}

} // namespace

TEST_CASE("R-01: editor status callback after editor deletion", "[editor][lifetime][R-01]")
{
    REQUIRE_DISPLAY();
    auto proc = std::make_unique<AutoRemixAudioProcessor>();
    std::unique_ptr<juce::AudioProcessorEditor> ed(proc->createEditor());
    auto* editor = dynamic_cast<AutoRemixAudioProcessorEditor*>(ed.get());
    REQUIRE(editor != nullptr);

    // A worker thread reporting status is exactly what set_status is for.
    auto set_status = EditorTestAccess::ctx(*editor).set_status;
    pump(500);      // let the status dot's startup check deliver first (that is R-03)
    ed.reset();                                     // host closes the plugin window
    set_status("late status from a worker");        // posts callAsync([this]...)
    pump(500);                                      // R-01: label of a dead editor
    proc.reset();
    SUCCEED("no use-after-free");
}

TEST_CASE("R-02: mashup completion after the screen is gone", "[editor][lifetime][R-02]")
{
    REQUIRE_DISPLAY();
    ScreenContext ctx;
    ctx.file_path   = "a.wav";
    ctx.file_path_b = "b.wav";
    // Stand-in for the editor's run_mashup: the job finishes later, after the
    // user has left the screen (or closed the editor).
    std::function<void(autoremix::MashupResult)> pending;
    ctx.run_mashup = [&pending](autoremix::MashupParams,
                                std::function<void(autoremix::MashupResult)> done) {
        pending = std::move(done);
    };

    auto screen = std::make_unique<ScreenMashup>(ctx);
    screen->setSize(960, 520);
    auto* gen = find_button(*screen, "Generate >");
    REQUIRE(gen != nullptr);
    gen->triggerClick();                            // async click
    pump(100);                                      // click -> handleGenerate -> run_mashup
    REQUIRE(pending);
    screen.reset();                                 // user navigates away / editor closes
    juce::MessageManager::callAsync([pending] {     // the job completes afterwards
        autoremix::MashupResult r;
        r.error_message = "synthetic";
        pending(r);
    });
    pump(500);                                      // R-02: handleResult on a dead screen
    SUCCEED("no use-after-free");
}

TEST_CASE("R-03: model status dot background check after deletion", "[editor][lifetime][R-03]")
{
    REQUIRE_DISPLAY();
    // Heap-allocated: ASan only tracks use-after-free on the heap by default.
    auto dot = std::make_unique<ModelStatusDot>();  // constructor starts a background check
    std::this_thread::sleep_for(std::chrono::milliseconds(300)); // check finishes, posts back
    dot.reset();                                    // destroyed before the post is delivered
    pump(1000);                                     // R-03: lambda reads alive_ via dead this
    SUCCEED("no use-after-free");
}

TEST_CASE("R-04: a newer file's analysis is not overwritten by an older one",
          "[editor][lifetime][R-04]")
{
    REQUIRE_DISPLAY();
    const double sr = 44100.0;
    const auto slow = write_wav(click_track(90.0, 8.0, sr), sr, "r04_slow_90");
    const auto fast = write_wav(click_track(128.0, 2.0, sr), sr, "r04_fast_128");

    autoremix::jobs::JobRunner runner;               // outlives the screen
    ScreenContext ctx;
    ctx.jobs = &runner;
    // Deterministic analysis: the first file takes longer than the second.
    ScreenEmpty::AnalyzeFn analyze = fake_analysis([slow](const juce::String& path) {
        autoremix::FileAnalysis fa;
        if (juce::File(path) == slow) {
            std::this_thread::sleep_for(std::chrono::milliseconds(3000));
            fa.bpm = 90.0f;
        } else {
            fa.bpm = 128.0f;
        }
        fa.key = "C";
        return fa;
    });
    ScreenEmpty screen(ctx, analyze, [] {});
    screen.setSize(960, 520);

    screen.fileWasSelected(slow);
    screen.fileWasSelected(fast);                   // user changes their mind quickly
    pump(8000);                                     // both analyses finish, slow one last

    CHECK(ctx.file_path == fast.getFullPathName());
    CHECK(ctx.detected_bpm == 128.0f);              // R-04b: stale result must be dropped
}

TEST_CASE("Closing the editor mid-analysis and mid-separation is safe and shutdown is bounded",
          "[editor][lifetime][R-01][R-19]")
{
    REQUIRE_DISPLAY();
    const double sr = 44100.0;
    const auto track = write_wav(pink_noise(30.0, sr, 3), sr, "lifetime_30s");

    auto proc = std::make_unique<AutoRemixAudioProcessor>();
    {
        std::unique_ptr<juce::AudioProcessorEditor> ed(proc->createEditor());
        auto* editor = dynamic_cast<AutoRemixAudioProcessorEditor*>(ed.get());
        REQUIRE(editor != nullptr);
        editor->filesDropped({ track.getFullPathName() }, 0, 0);   // analysis job
        pump(20);
        ed.reset();                                                // host closes the window
        pump(3000);
    }
    {
        std::unique_ptr<juce::AudioProcessorEditor> ed(proc->createEditor());
        auto* editor = dynamic_cast<AutoRemixAudioProcessorEditor*>(ed.get());
        auto& ctx = EditorTestAccess::ctx(*editor);
        ctx.file_path = track.getFullPathName();
        ctx.navigate(ScreenId::Separating);                        // algorithmic separation job
        pump(20);
        ed.reset();
        pump(3000);
    }
    const auto t0 = std::chrono::steady_clock::now();
    proc.reset();                                                  // cancels + joins jobs
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0).count();
    CAPTURE(ms);
    REQUIRE(ms < 5000 * kTimeScale);   // sanitizers run several times slower
}

TEST_CASE("Prepare Stems stays disabled until the file's analysis lands",
          "[editor][analysis][race]")
{
    REQUIRE_DISPLAY();
    const double sr = 44100.0;
    const auto track = write_wav(click_track(100.0, 2.0, sr), sr, "race_100");

    autoremix::jobs::JobRunner runner;
    ScreenContext ctx;
    ctx.jobs = &runner;
    std::atomic<bool> release { false };
    ScreenEmpty::AnalyzeFn analyze = fake_analysis([&release](const juce::String&) {
        while (!release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        autoremix::FileAnalysis fa;
        fa.bpm = 100.0f;
        fa.key = "Am";
        return fa;
    });
    ScreenEmpty screen(ctx, analyze, [] {});
    screen.setSize(960, 520);
    auto* prepare = find_button(screen, "Prepare Stems >");
    REQUIRE(prepare != nullptr);

    screen.fileWasSelected(track);
    pump(200);
    CHECK_FALSE(prepare->isEnabled());              // analysis still running

    release = true;
    CHECK(wait_for([&] { return prepare->isEnabled(); }, 3000));
    CHECK(ctx.detected_bpm == 100.0f);
    CHECK(ctx.detected_key == "Am");
}

TEST_CASE("Only the newest file's analysis enables Prepare Stems",
          "[editor][analysis][race]")
{
    REQUIRE_DISPLAY();
    const double sr = 44100.0;
    const auto first  = write_wav(click_track(90.0, 2.0, sr), sr, "race_first");
    const auto second = write_wav(click_track(128.0, 2.0, sr), sr, "race_second");

    autoremix::jobs::JobRunner runner;
    ScreenContext ctx;
    ctx.jobs = &runner;
    std::atomic<bool> release_second { false };
    ScreenEmpty::AnalyzeFn analyze = fake_analysis([&](const juce::String& path) {
        autoremix::FileAnalysis fa;
        if (juce::File(path) == second) {
            while (!release_second.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            fa.bpm = 128.0f;
        } else {
            fa.bpm = 90.0f;                         // the older file finishes first
        }
        fa.key = "C";
        return fa;
    });
    ScreenEmpty screen(ctx, analyze, [] {});
    screen.setSize(960, 520);
    auto* prepare = find_button(screen, "Prepare Stems >");
    REQUIRE(prepare != nullptr);

    screen.fileWasSelected(first);
    screen.fileWasSelected(second);
    pump(500);                                      // first file's result arrives and is dropped
    CHECK_FALSE(prepare->isEnabled());
    CHECK(ctx.detected_bpm == 0.0f);

    release_second = true;
    CHECK(wait_for([&] { return prepare->isEnabled(); }, 3000));
    CHECK(ctx.detected_bpm == 128.0f);
}

TEST_CASE("An unknown tempo still enables Prepare Stems and is not re-analysed on return",
          "[editor][analysis][race]")
{
    REQUIRE_DISPLAY();
    const double sr = 44100.0;
    const auto track = write_wav(silence(2.0, sr), sr, "race_silence");

    autoremix::jobs::JobRunner runner;
    ScreenContext ctx;
    ctx.jobs = &runner;
    std::atomic<int> calls { 0 };
    ScreenEmpty::AnalyzeFn analyze = fake_analysis([&calls](const juce::String&) {
        ++calls;
        autoremix::FileAnalysis fa;             // bpm 0, key "": unknown
        fa.loaded = true;
        return fa;
    });
    ScreenEmpty screen(ctx, analyze, [] {});
    screen.setSize(960, 520);
    auto* prepare = find_button(screen, "Prepare Stems >");
    REQUIRE(prepare != nullptr);

    screen.fileWasSelected(track);
    CHECK(wait_for([&] { return prepare->isEnabled(); }, 2000));
    CHECK(ctx.detected_bpm == 0.0f);
    CHECK(ctx.detected_key.isEmpty());

    screen.onExit();
    screen.onEnter();
    pump(500);
    CHECK(prepare->isEnabled());
    CHECK(calls.load() == 1);
}
