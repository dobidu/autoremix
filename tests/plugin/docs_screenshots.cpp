// README screenshots, captured from the real editor driving the real pipeline.
//
// Hidden test (tag [.screenshots]): ctest never runs it. Regenerate with
//
//   cmake --build --preset debug --target autoremix_plugin_tests
//   xvfb-run -a -s "-screen 0 1280x800x24" \
//       ./build-debug/tests/autoremix_plugin_tests "[.screenshots]"
//
// It renders two synthetic demo tracks (no third-party audio), drops track A on
// the editor, separates it with Demucs (cached model required, else the
// algorithmic separator is used), renders a remix, then runs a mashup with
// track B. Set AUTOREMIX_DEMO_A / AUTOREMIX_DEMO_B to use other audio files. Each step is snapshotted at 2x into docs/screenshots/ (override the
// folder with AUTOREMIX_SCREENSHOT_DIR).

#include <catch2/catch_test_macros.hpp>

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "ScreenEmpty.h"
#include "ScreenSeparating.h"
#include "ScreenStemsReady.h"
#include "ScreenModeParams.h"
#include "ScreenRender.h"
#include "ScreenMashup.h"
#include "dsp/ModelDownloader.h"
#include "jobs/NativeJobs.h"

#include "TestHelpers.h"

#include <cmath>
#include <functional>
#include <random>

using namespace autoremix::test;

/** Test-only access to editor internals (declared a friend in PluginEditor.h). */
struct EditorTestAccess {
    static ScreenContext& ctx(AutoRemixAudioProcessorEditor& e) { return e.ctx_; }
};

namespace {

// ── Demo audio ───────────────────────────────────────────────────────────────

struct DemoSpec {
    double bpm;
    int    root_midi;           // tonic of the progression (bass octave)
    bool   minor;
    std::array<int, 4> chords;  // scale-degree offsets in semitones from the root, one per bar
    std::vector<int>   melody;  // semitone offsets from root+24, -1 = rest (one per 8th note)
    bool   four_on_floor;
    double seconds;
    uint32_t seed;
};

double midi_hz(double m) { return 440.0 * std::pow(2.0, (m - 69.0) / 12.0); }

/** A short, original groove: drums, bass, pad and a formant "voice" lead.
 *  Arranged with a 4-bar intro (pad + voice only) so stems show structure. */
juce::AudioBuffer<float> make_demo(const DemoSpec& s, double sr)
{
    const int n = (int) (s.seconds * sr);
    juce::AudioBuffer<float> out(2, n);
    out.clear();
    auto* L = out.getWritePointer(0);
    auto* R = out.getWritePointer(1);

    std::mt19937 rng(s.seed);
    std::uniform_real_distribution<float> uni(-1.0f, 1.0f);

    const double beat = 60.0 / s.bpm;
    const double bar  = 4.0 * beat;
    const int    bars = (int) (s.seconds / bar);
    const int    intro_bars = 4;

    auto add = [&](int i, float l, float r) {
        if (i >= 0 && i < n) { L[i] += l; R[i] += r; }
    };

    // Drums (from bar 4 on).
    for (int b = intro_bars; b < bars; ++b) {
        for (int k = 0; k < 8; ++k) {
            const double t0 = b * bar + k * beat * 0.5;
            const int    i0 = (int) (t0 * sr);
            const bool on_beat = (k % 2 == 0);
            const int  beat_ix = k / 2;
            const bool kick = s.four_on_floor ? on_beat
                                              : (k == 0 || k == 3 || k == 5);
            if (kick) {
                double ph = 0.0;
                for (int j = 0; j < (int) (0.35 * sr); ++j) {
                    const double t = j / sr;
                    const double f = 45.0 + 85.0 * std::exp(-t * 28.0);
                    ph += 2.0 * juce::MathConstants<double>::pi * f / sr;
                    const float v = (float) (0.9 * std::sin(ph) * std::exp(-t * 9.0));
                    add(i0 + j, v, v);
                }
            }
            if (on_beat && (beat_ix == 1 || beat_ix == 3)) {   // snare
                for (int j = 0; j < (int) (0.2 * sr); ++j) {
                    const double t = j / sr;
                    const float env = (float) std::exp(-t * 18.0);
                    const float v = 0.35f * env * uni(rng)
                                  + 0.25f * env * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 190.0 * t);
                    add(i0 + j, v, v);
                }
            }
            float prev = 0.0f;                                   // hi-hat: differentiated noise
            const float pan = (k % 2) ? 0.35f : 0.65f;
            for (int j = 0; j < (int) (0.05 * sr); ++j) {
                const float x = uni(rng);
                const float v = 0.12f * (x - prev) * (float) std::exp(-(j / sr) * 70.0);
                prev = x;
                add(i0 + j, v * (1.0f - pan) * 2.0f, v * pan * 2.0f);
            }
        }
    }

    // Bass (from bar 4), pad (always), voice lead (phrases with gaps).
    juce::IIRFilter bass_lp;  bass_lp.setCoefficients(juce::IIRCoefficients::makeLowPass(sr, 420.0, 1.2));
    juce::IIRFilter pad_lp_l; pad_lp_l.setCoefficients(juce::IIRCoefficients::makeLowPass(sr, 1800.0));
    juce::IIRFilter pad_lp_r; pad_lp_r.setCoefficients(juce::IIRCoefficients::makeLowPass(sr, 1800.0));
    juce::IIRFilter f1, f2;
    f1.setCoefficients(juce::IIRCoefficients::makeBandPass(sr, 700.0, 6.0));
    f2.setCoefficients(juce::IIRCoefficients::makeBandPass(sr, 1150.0, 8.0));

    const int third = s.minor ? 3 : 4;
    double bass_ph = 0.0, lead_ph = 0.0;
    std::array<double, 6> pad_ph{};
    const double eighth = beat * 0.5;

    for (int i = 0; i < n; ++i) {
        const double t = i / sr;
        const int b = std::min((int) (t / bar), bars - 1);
        const int chord_root = s.root_midi + s.chords[(size_t) (b % 4)];

        // Bass: 8th-note pulse on the chord root, octave jump on the "and" of 4.
        float bass = 0.0f;
        if (b >= intro_bars) {
            const double in_eighth = std::fmod(t, eighth) / eighth;
            const int    e_ix = (int) (std::fmod(t, bar) / eighth);
            const double f = midi_hz(chord_root + (e_ix == 7 ? 12 : 0));
            bass_ph = std::fmod(bass_ph + f / sr, 1.0);
            const float saw = (float) (2.0 * bass_ph - 1.0);
            bass = 0.45f * saw * (float) std::exp(-in_eighth * 2.5);
        }
        bass = bass_lp.processSingleSampleRaw(bass);

        // Pad: detuned triad two octaves up.
        float pl = 0.0f, pr = 0.0f;
        const std::array<int, 3> tri { 12, 12 + third, 19 };
        for (size_t v = 0; v < 6; ++v) {
            const double det = (v < 3) ? 0.997 : 1.003;
            const double f = midi_hz(chord_root + tri[v % 3]) * det;
            pad_ph[v] = std::fmod(pad_ph[v] + f / sr, 1.0);
            const float saw = (float) (2.0 * pad_ph[v] - 1.0);
            (v < 3 ? pl : pr) += saw;
        }
        const double swell = 0.6 + 0.4 * std::sin(2.0 * juce::MathConstants<double>::pi * t / bar);
        pl = pad_lp_l.processSingleSampleRaw(pl) * 0.05f * (float) swell;
        pr = pad_lp_r.processSingleSampleRaw(pr) * 0.05f * (float) swell;

        // Voice: formant-filtered saw with vibrato; rests where melody is -1,
        // and the whole voice drops out for bars 8-9 (a "break").
        float voice = 0.0f;
        const int e_global = (int) (t / eighth);
        const int note = s.melody[(size_t) (e_global % (int) s.melody.size())];
        const bool brk = (b == 8 || b == 9);
        if (note >= 0 && !brk) {
            const double in_e = std::fmod(t, eighth) / eighth;
            const double vib = 1.0 + 0.006 * std::sin(2.0 * juce::MathConstants<double>::pi * 5.5 * t);
            const double f = midi_hz(s.root_midi + 24 + note) * vib;
            lead_ph = std::fmod(lead_ph + f / sr, 1.0);
            const float saw = (float) (2.0 * lead_ph - 1.0);
            const float env = (float) std::min(1.0, in_e * 12.0) * (float) (1.0 - 0.3 * in_e);
            voice = saw * env;
        }
        voice = 1.6f * (f1.processSingleSampleRaw(voice) + 0.7f * f2.processSingleSampleRaw(voice));

        L[i] += bass + pl + voice * 0.9f;
        R[i] += bass + pr + voice * 1.0f;
    }

    const float peak = out.getMagnitude(0, n);
    if (peak > 0.0f) out.applyGain(0.89f / peak);    // about -1 dBFS
    out.applyGainRamp(0, (int) (0.05 * sr), 0.0f, 1.0f);
    out.applyGainRamp(n - (int) (0.5 * sr), (int) (0.5 * sr), 1.0f, 0.0f);
    return out;
}

juce::File write_wav(const juce::AudioBuffer<float>& buf, double sr, const juce::File& f)
{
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

// ── UI driving ───────────────────────────────────────────────────────────────

void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

bool wait_for(const std::function<bool()>& pred, int timeout_ms)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeout_ms;
    while (juce::Time::getMillisecondCounter() < end) {
        if (pred()) return true;
        pump(100);
    }
    return pred();
}

template <typename T>
T* find_child(juce::Component& root, const std::function<bool(T&)>& pred = {})
{
    for (auto* c : root.getChildren()) {
        if (auto* t = dynamic_cast<T*>(c); t && (!pred || pred(*t))) return t;
        if (auto* deeper = find_child<T>(*c, pred)) return deeper;
    }
    return nullptr;
}

juce::Button* button(juce::Component& root, const juce::String& text)
{
    return find_child<juce::Button>(root, [&](juce::Button& b) {
        return b.isVisible() && b.getButtonText() == text;
    });
}

juce::ComboBox* combo_with_item(juce::Component& root, const juce::String& item)
{
    return find_child<juce::ComboBox>(root, [&](juce::ComboBox& c) {
        for (int i = 0; i < c.getNumItems(); ++i)
            if (c.getItemText(i) == item) return true;
        return false;
    });
}

void select_item(juce::ComboBox& c, const juce::String& item)
{
    for (int i = 0; i < c.getNumItems(); ++i)
        if (c.getItemText(i) == item) { c.setSelectedItemIndex(i, juce::sendNotificationSync); return; }
    FAIL("combo item not found: " << item);
}

void click(juce::Component& root, const juce::String& text)
{
    auto* b = button(root, text);
    INFO("button: " << text);
    REQUIRE(b != nullptr);
    b->triggerClick();
    pump(400);   // click is async; let the 150 ms screen fade finish too
}

template <typename S>
bool on_screen(juce::Component& ed) { return find_child<S>(ed) != nullptr; }

/** Runs the processor like a host would, so playback cursors advance. */
void play_for(AutoRemixAudioProcessor& p, double seconds)
{
    pump(3000);   // clips decode on a background job before the voice can sound
    juce::AudioBuffer<float> buf(2, 512);
    juce::MidiBuffer midi;
    const int blocks = (int) (seconds * 44100.0 / 512.0);
    for (int i = 0; i < blocks; ++i) {
        buf.clear();
        p.processBlock(buf, midi);
    }
    pump(300);   // waveform cursor timers repaint
}

juce::File shots_dir()
{
    if (auto* env = std::getenv("AUTOREMIX_SCREENSHOT_DIR"); env && *env)
        return juce::File(juce::String(env));
    return juce::File(AUTOREMIX_SOURCE_DIR).getChildFile("docs/screenshots");
}

void snap(juce::Component& ed, const juce::String& name)
{
    pump(250);
    auto img = ed.createComponentSnapshot(ed.getLocalBounds(), true, 2.0f);
    auto f = shots_dir().getChildFile(name + ".png");
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    juce::FileOutputStream os(f);
    REQUIRE(os.openedOk());
    juce::PNGImageFormat png;
    REQUIRE(png.writeImageToStream(img, os));
    UNSCOPED_INFO("wrote " << f.getFullPathName());
}

} // namespace

TEST_CASE("README screenshots from the real editor", "[.screenshots]")
{
    REQUIRE_DISPLAY();
    const double sr = 44100.0;
    const auto tmp = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("autoremix_docs");

    const DemoSpec a { 124.0, 45, true,  { 0, 8, 3, 10 },
                       { 7, -1, 7, 10, 12, -1, 10, 7,  5, -1, 3, 5, 7, -1, -1, -1 },
                       true, 36.0, 7u };
    const DemoSpec b { 96.0, 48, false, { 0, 9, 5, 7 },
                       { 4, 7, -1, 9, 7, -1, 4, 2,  0, -1, 2, 4, -1, -1, 7, -1 },
                       false, 40.0, 11u };
    // AUTOREMIX_DEMO_A / AUTOREMIX_DEMO_B: use your own tracks instead.
    auto pick = [&](const char* env, const DemoSpec& spec, const char* name) {
        if (auto* p = std::getenv(env); p && *p && juce::File(juce::String(p)).existsAsFile())
            return juce::File(juce::String(p));
        return write_wav(make_demo(spec, sr), sr, tmp.getChildFile(name));
    };
    const auto file_a = pick("AUTOREMIX_DEMO_A", a, "night_drive.wav");
    const auto file_b = pick("AUTOREMIX_DEMO_B", b, "sunrise_funk.wav");

    auto proc = std::make_unique<AutoRemixAudioProcessor>();
    proc->prepareToPlay(sr, 512);
    std::unique_ptr<juce::AudioProcessorEditor> owner(proc->createEditor());
    auto* ed = dynamic_cast<AutoRemixAudioProcessorEditor*>(owner.get());
    REQUIRE(ed != nullptr);
    auto& ctx = EditorTestAccess::ctx(*ed);
    pump(1500);   // model status dot finishes its startup check

    // Demucs when its model is cached; never download from a test.
    const bool demucs = autoremix::dsp::models::htdemucs_cache_path().existsAsFile();
    if (demucs) {
        auto* sep = combo_with_item(*ed, "Demucs ML (higher quality)");
        REQUIRE(sep != nullptr);
        select_item(*sep, "Demucs ML (higher quality)");
    }

    // 1. Drop zone.
    snap(*ed, "01_drop");

    // 2. File loaded and analysed.
    ed->filesDropped({ file_a.getFullPathName() }, 0, 0);
    REQUIRE(wait_for([&] { auto* b = button(*ed, "Prepare Stems >"); return b && b->isEnabled(); }, 30000));
    // The button enables before analysis finishes; wait for BPM + key.
    REQUIRE(wait_for([&] { return ctx.detected_key.isNotEmpty(); }, 120000));
    pump(500);
    snap(*ed, "02_loaded");

    // 3. Separation in progress, then 4. stems ready (vocals playing).
    click(*ed, "Prepare Stems >");
    // Click is async; with stems already in the cache the separation ends at once.
    REQUIRE(wait_for([&] { return on_screen<ScreenSeparating>(*ed) || on_screen<ScreenStemsReady>(*ed); }, 10000));
    if (on_screen<ScreenSeparating>(*ed)) {
        pump(demucs ? 6000 : 300);
        snap(*ed, "03_separating");
    }
    REQUIRE(wait_for([&] { return on_screen<ScreenStemsReady>(*ed); }, 15 * 60 * 1000));
    pump(800);
    {
        auto* play = button(*ed, juce::String::fromUTF8("\xE2\x96\xB6"));   // first row: vocals
        REQUIRE(play != nullptr);
        play->triggerClick();
        pump(300);
        play_for(*proc, 14.0);
    }
    snap(*ed, "04_stems_ready");
    ctx.stop_all_stems();
    pump(300);

    // 5. Style and parameters.
    click(*ed, "Remix >");
    REQUIRE(on_screen<ScreenModeParams>(*ed));
    {
        auto* presets = combo_with_item(*ed, "Phonk");
        REQUIRE(presets != nullptr);
        select_item(*presets, "Phonk");
        pump(300);
    }
    snap(*ed, "05_mode_params");

    // 6. Rendering, then 7. done with the remix playing.
    click(*ed, "Render >");
    REQUIRE(on_screen<ScreenRender>(*ed));
    pump(1200);
    snap(*ed, "06_rendering");
    REQUIRE(wait_for([&] { return button(*ed, "New Remix") != nullptr; }, 10 * 60 * 1000));
    pump(500);
    click(*ed, juce::String::fromUTF8("\xE2\x96\xB6 Remix"));
    play_for(*proc, 18.0);
    snap(*ed, "07_render_done");
    ctx.stop_preview();
    pump(300);

    // 8. Mashup: the editor's track-B flow minus the file chooser.
    ctx.file_path_b = file_b.getFullPathName();
    {
        autoremix::jobs::CancelToken token;
        const auto o = autoremix::jobs::analyze_track_cached(proc->getFormatManager(), ctx.file_path_b, token);
        REQUIRE(o.analysis != nullptr);
        const auto fa = autoremix::dsp::analysis::to_file_analysis(*o.analysis);
        if (fa.bpm > 0.0f) ctx.detected_bpm_b = fa.bpm;
        ctx.detected_key_b = juce::String(fa.key);
        ctx.analysis_b = o.analysis;
        ctx.stamp_b = o.stamp;
    }
    ctx.mashup_mode_separating = true;
    ctx.navigate(ScreenId::Separating);
    REQUIRE(wait_for([&] { return on_screen<ScreenMashup>(*ed); }, 15 * 60 * 1000));
    pump(800);
    click(*ed, "Apply");                          // the top suggestion (36-04)
    pump(300);
    snap(*ed, "08_mashup");

    // 9. Mashup done, mashup playing.
    click(*ed, "Generate >");
    REQUIRE(wait_for([&] { return button(*ed, "New Mashup") != nullptr; }, 15 * 60 * 1000));
    pump(500);
    click(*ed, juce::String::fromUTF8("\xE2\x96\xB6 Mashup"));
    play_for(*proc, 16.0);
    snap(*ed, "09_mashup_done");
    ctx.stop_preview();
    pump(300);

    owner.reset();
    proc->releaseResources();
    proc.reset();
    SUCCEED("screenshots written to " << shots_dir().getFullPathName().toStdString());
}
