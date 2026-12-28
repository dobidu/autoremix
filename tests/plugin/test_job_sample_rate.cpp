// Job-level sample-rate handling (REVIEW R-10, R-11; plan 34.5-05).
// Lives in the plugin test target because NativeJobs.h pulls in the model
// downloader (juce::URL, which needs the curl-enabled JUCE build), which only
// the plugin's shared code links.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include "dsp/NativeLoudness.h"
#include "jobs/NativeJobs.h"
#include "SignalFactory.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <memory>

using namespace autoremix::test;
namespace an = autoremix::dsp::analysis;

namespace {

/** Fresh empty directory under the system temp dir for one test. */
juce::File scratch_dir(const juce::String& name)
{
    auto d = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("autoremix_tests")
                 .getChildFile(name);
    d.deleteRecursively();
    d.createDirectory();
    return d;
}

bool write_wav(const juce::File& f, const juce::AudioBuffer<float>& buf, double sr)
{
    f.deleteFile();
    auto os = f.createOutputStream();
    if (!os) return false;
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w(
        wav.createWriterFor(os.get(), sr, (unsigned) buf.getNumChannels(), 24, {}, 0));
    if (!w) return false;
    os.release();
    return w->writeFromAudioSampleBuffer(buf, 0, buf.getNumSamples());
}

std::pair<juce::AudioBuffer<float>, double> read_wav(juce::AudioFormatManager& fmt,
                                                     const juce::File& f)
{
    std::unique_ptr<juce::AudioFormatReader> r(fmt.createReaderFor(f));
    if (!r) return { {}, 0.0 };
    juce::AudioBuffer<float> b((int) r->numChannels, (int) r->lengthInSamples);
    r->read(&b, 0, (int) r->lengthInSamples, 0, true, true);
    return { std::move(b), r->sampleRate };
}

std::unordered_map<std::string, float> only(const std::string& stem)
{
    std::unordered_map<std::string, float> g{
        { "vocals", 0.0f }, { "drums", 0.0f }, { "bass", 0.0f }, { "other", 0.0f } };
    if (!stem.empty()) g[stem] = 1.0f;
    return g;
}

const std::unordered_map<std::string, float> kMute = only("");

} // namespace

// ── AC-4 (R-10): mixed sample rates in run_mashup (R-10) ───────────────────────────

TEST_CASE("R-10: a 48 kHz B mixed with a 44.1 kHz A keeps its pitch and tempo",
          "[mashup][R-10]")
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("r10");

    auto make = [&](const juce::String& tag, double sr) {
        autoremix::StemPaths sp;
        const auto drums = dir.getChildFile(tag + "_drums.wav");
        const auto other = dir.getChildFile(tag + "_other.wav");
        const auto quiet = dir.getChildFile(tag + "_silent.wav");
        REQUIRE(write_wav(drums, drum_pattern(120.0, 10.0, sr), sr));
        REQUIRE(write_wav(other, sine(440.0, 10.0, sr, 0.3f), sr));
        REQUIRE(write_wav(quiet, silence(10.0, sr), sr));
        sp.vocals = quiet.getFullPathName().toStdString();
        sp.drums  = drums.getFullPathName().toStdString();
        sp.bass   = quiet.getFullPathName().toStdString();
        sp.other  = other.getFullPathName().toStdString();
        return sp;
    };
    const auto sa = make("a", 44100.0);
    const auto sb = make("b", 48000.0);

    autoremix::MashupParams p;
    p.file_a = dir.getChildFile("a.wav").getFullPathName().toStdString();
    p.file_b = dir.getChildFile("b.wav").getFullPathName().toStdString();
    autoremix::jobs::CancelToken cancel;

    p.stem_gains_a = kMute;
    p.stem_gains_b = only("other");
    const auto r_tone = autoremix::jobs::run_mashup(fmt, sa, sb, p, cancel);
    REQUIRE(r_tone.success);
    const auto [tone, tone_sr] = read_wav(fmt, juce::File(juce::String(r_tone.output_path.string())));
    CHECK(tone_sr == 44100.0);
    const double f = tone_hz(tone, tone_sr, 1.0, 8.0);
    INFO("B tone " << f << " Hz (" << cents(f, 440.0) << " cents)");
    CHECK(std::abs(cents(f, 440.0)) < 5.0);

    p.stem_gains_b = only("drums");
    const auto r_drums = autoremix::jobs::run_mashup(fmt, sa, sb, p, cancel);
    REQUIRE(r_drums.success);
    const auto [drums, drums_sr] = read_wav(fmt, juce::File(juce::String(r_drums.output_path.string())));
    const double bpm = an::estimate_tempo(drums, drums_sr).bpm;
    INFO("B drums " << bpm << " BPM, " << drums.getNumSamples() / drums_sr << " s");
    CHECK(std::abs(bpm - 120.0) <= 1.0);
    CHECK(std::abs(drums.getNumSamples() / drums_sr - 10.0) <= 0.1);
}


// ── AC-5 (R-11): Demucs path accepts any rate ──────────────────────────────

TEST_CASE("R-11: a 48 kHz file goes through Demucs at 44.1 kHz and comes back at 48 kHz",
          "[separate][R-11]")
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("r11");
    const auto in  = dir.getChildFile("in48k.wav");
    const double sr = 48000.0;
    const auto src = sine(1000.0, 3.0, sr);
    REQUIRE(write_wav(in, src, sr));

    int seen_len = -1;
    // Fake model: everything goes to "vocals", the other stems are silent.
    autoremix::jobs::DemucsStep fake = [&seen_len](const juce::AudioBuffer<float>& a,
                                                   const autoremix::jobs::CancelToken&,
                                                   const autoremix::jobs::JobEvents&) {
        seen_len = a.getNumSamples();
        autoremix::dsp::separators::DemucsResult r;
        r.ok = true;
        r.stems.vocals.makeCopyOf(a);
        for (auto* b : { &r.stems.drums, &r.stems.bass, &r.stems.other }) {
            b->setSize(a.getNumChannels(), a.getNumSamples());
            b->clear();
        }
        return r;
    };

    juce::String last_status;
    autoremix::jobs::JobEvents ev;
    ev.status = [&last_status](const juce::String& s) { last_status = s; };
    autoremix::jobs::CancelToken cancel;
    const auto stems = autoremix::jobs::separate(
        fmt, in.getFullPathName().toStdString(),
        dir.getChildFile("stems").getFullPathName().toStdString(), "demucs", cancel, ev, fake);

    INFO("last status: " << last_status);
    REQUIRE(seen_len >= 0);
    CHECK(seen_len == (int) std::llround(src.getNumSamples() * 44100.0 / sr));
    REQUIRE(!stems.vocals.empty());

    for (const auto& p : { stems.vocals, stems.drums, stems.bass, stems.other }) {
        const auto [b, bsr] = read_wav(fmt, juce::File(juce::String(p.string())));
        CHECK(bsr == sr);
        CHECK(std::abs(b.getNumSamples() - src.getNumSamples()) <= 1);
    }
    const auto [v, vsr] = read_wav(fmt, juce::File(juce::String(stems.vocals.string())));
    const double f = tone_hz(v, vsr, 0.25, 2.75);
    INFO("vocals tone " << f << " Hz");
    CHECK(std::abs(cents(f, 1000.0)) < 1.0);
}

// ── Plan 36-02: transition mode in run_mashup ───────────────────────────────

TEST_CASE("TR-07: run_mashup renders a transition from cached analyses", "[mashup][TR-07]")
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("tr07");
    const double sr = 44100.0;

    auto analysis = [](double bpm, int bars, const char* first, const char* last) {
        an::TrackAnalysis a;
        const double bar = 240.0 / bpm;
        a.duration_sec = bar * bars;
        a.sample_rate = 44100.0;
        a.tempo_bpm = bpm;
        a.key = "C";
        a.structure.num_bars = bars;
        for (int i = 0; i < bars; ++i) a.structure.bar_times.push_back(bar * i);
        an::Section s1, s2;
        s1.label = first; s1.start_bar = 0; s1.end_bar = bars - 8;
        s2.label = last;  s2.start_bar = bars - 8; s2.end_bar = bars;
        if (std::string(first) == "intro") { s1.end_bar = 8; s2.start_bar = 8; }
        a.sections = { s1, s2 };
        return a;
    };
    const auto ta = analysis(124.0, 16, "drop", "outro"), tb = analysis(124.0, 16, "intro", "drop");

    auto make = [&](const juce::String& tag, double hz, double seconds) {
        autoremix::StemPaths sp;
        const auto other = dir.getChildFile(tag + "_other.wav");
        const auto quiet = dir.getChildFile(tag + "_silent.wav");
        REQUIRE(write_wav(other, sine(hz, seconds, sr, 0.3f), sr));
        REQUIRE(write_wav(quiet, silence(seconds, sr), sr));
        sp.vocals = sp.drums = sp.bass = quiet.getFullPathName().toStdString();
        sp.other = other.getFullPathName().toStdString();
        sp.valid = true;
        sp.source_hash = std::string(tag.toStdString()) + "_hash";
        return sp;
    };
    const auto sa = make("a", 440.0, ta.duration_sec), sb = make("b", 660.0, tb.duration_sec);

    autoremix::MashupParams p;
    p.file_a = dir.getChildFile("a.wav").getFullPathName().toStdString();
    p.file_b = dir.getChildFile("b.wav").getFullPathName().toStdString();
    p.mode = "transition";
    autoremix::jobs::CancelToken cancel;
    const autoremix::session::AnalysisCache cache(dir.getChildFile("cache"));

    const auto missing = autoremix::jobs::run_mashup(fmt, sa, sb, p, cancel, cache);
    CHECK_FALSE(missing.success);
    CHECK(missing.error_message == "Analyse both tracks first");

    REQUIRE(cache.store(sa.source_hash, ta).wasOk());
    REQUIRE(cache.store(sb.source_hash, tb).wasOk());
    const auto ok = autoremix::jobs::run_mashup(fmt, sa, sb, p, cancel, cache);
    INFO(ok.error_message);
    REQUIRE(ok.success);
    const auto [out, out_sr] = read_wav(fmt, juce::File(juce::String(ok.output_path.string())));
    CHECK(out_sr == sr);
    // A's 8 bars before the window, then B's 16 bars.
    CHECK(std::abs(out.getNumSamples() / sr - (ta.structure.bar_times[8] + tb.duration_sec)) < 0.5);
}

TEST_CASE("AR-01: run_mashup renders an arrangement from cached analyses", "[mashup][AR-01]")
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("ar01");
    const double sr = 44100.0;

    auto analysis = [](double bpm, int bars) {
        an::TrackAnalysis a;
        const double bar = 240.0 / bpm;
        a.duration_sec = bar * bars;
        a.sample_rate = 44100.0;
        a.tempo_bpm = bpm;
        a.key = "C";
        a.structure.num_bars = bars;
        for (int i = 0; i < bars; ++i) a.structure.bar_times.push_back(bar * i);
        an::Section s1, s2, s3;
        s1.label = "verse"; s1.start_bar = 0;  s1.end_bar = 8;
        s2.label = "drop";  s2.start_bar = 8;  s2.end_bar = 16;
        s3.label = "outro"; s3.start_bar = 16; s3.end_bar = bars;
        a.sections = { s1, s2, s3 };
        return a;
    };
    const auto ta = analysis(120.0, 24), tb = analysis(120.0, 24);
    auto make = [&](const juce::String& tag, double seconds) {
        autoremix::StemPaths sp;
        const auto drums = dir.getChildFile(tag + "_drums.wav");
        const auto other = dir.getChildFile(tag + "_other.wav");
        const auto quiet = dir.getChildFile(tag + "_silent.wav");
        REQUIRE(write_wav(drums, drum_pattern(120.0, seconds, sr), sr));
        REQUIRE(write_wav(other, sine(440.0, seconds, sr, 0.3f), sr));
        REQUIRE(write_wav(quiet, silence(seconds, sr), sr));
        sp.vocals = sp.bass = quiet.getFullPathName().toStdString();
        sp.drums = drums.getFullPathName().toStdString();
        sp.other = other.getFullPathName().toStdString();
        sp.valid = true;
        sp.source_hash = std::string(tag.toStdString()) + "_hash";
        return sp;
    };
    const auto sa = make("a", ta.duration_sec), sb = make("b", tb.duration_sec);

    autoremix::MashupParams p;
    p.file_a = dir.getChildFile("a.wav").getFullPathName().toStdString();
    p.file_b = dir.getChildFile("b.wav").getFullPathName().toStdString();
    p.arrangement = "drum_swap";
    autoremix::jobs::CancelToken cancel;
    const autoremix::session::AnalysisCache cache(dir.getChildFile("cache"));

    const auto missing = autoremix::jobs::run_mashup(fmt, sa, sb, p, cancel, cache);
    CHECK_FALSE(missing.success);
    CHECK(missing.error_message == "Analyse both tracks first");

    REQUIRE(cache.store(sa.source_hash, ta).wasOk());
    REQUIRE(cache.store(sb.source_hash, tb).wasOk());
    const auto ok = autoremix::jobs::run_mashup(fmt, sa, sb, p, cancel, cache);
    INFO(ok.error_message);
    REQUIRE(ok.success);
    const auto [out, out_sr] = read_wav(fmt, juce::File(juce::String(ok.output_path.string())));
    CHECK(std::abs(out.getNumSamples() / sr - ta.duration_sec) < 0.1);   // A's timeline

    p.arrangement = "half_time";   // 120 vs 120: too far apart for half-time
    const auto far = autoremix::jobs::run_mashup(fmt, sa, sb, p, cancel, cache);
    CHECK_FALSE(far.success);
    CHECK(far.error_message == "Tempos too far apart for half-time");
}

TEST_CASE("34-04: render_remix places a structured slot on the cached drop", "[remix][anchors]")
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("anchors");
    const double sr = 44100.0;
    const double bpm = 124.0, bar = 240.0 / bpm;
    const int bars = 24;

    an::TrackAnalysis ta;
    ta.duration_sec = bar * bars;
    ta.sample_rate = sr;
    ta.tempo_bpm = bpm;
    ta.key = "C";
    ta.structure.bpm = bpm;
    ta.structure.num_bars = bars;
    ta.structure.duration_seconds = ta.duration_sec;
    for (int i = 0; i < bars; ++i) ta.structure.bar_times.push_back(bar * i);
    an::Section s1, s2, s3;
    s1.label = "intro"; s1.start_bar = 0;  s1.end_bar = 6;
    s2.label = "drop";  s2.start_bar = 6;  s2.end_bar = 18;
    s3.label = "outro"; s3.start_bar = 18; s3.end_bar = bars;
    ta.sections = { s1, s2, s3 };

    autoremix::StemPaths sp;
    const auto drums = dir.getChildFile("drums.wav");
    const auto quiet = dir.getChildFile("silent.wav");
    REQUIRE(write_wav(drums, drum_pattern(bpm, ta.duration_sec, sr), sr));
    REQUIRE(write_wav(quiet, silence(ta.duration_sec, sr), sr));
    sp.vocals = sp.bass = sp.other = quiet.getFullPathName().toStdString();
    sp.drums = drums.getFullPathName().toStdString();
    sp.valid = true;
    sp.source_hash = "anchors_hash";

    namespace pre = autoremix::dsp::presets;
    pre::NativeRemixPreset preset;
    preset.id = "anchor_test";
    preset.name = "anchor test";
    preset.engine = "structured_remix";
    preset.structure.enabled = true;
    pre::ArrangementSlot slot;
    slot.source_anchor = "drop";
    slot.length_bars = 0;
    preset.structure.arrangement = { slot };
    autoremix::RemixParams params;
    params.engine_id = "anchor_test";

    const autoremix::session::AnalysisCache cache(dir.getChildFile("cache"));
    REQUIRE(cache.store(sp.source_hash, ta).wasOk());
    autoremix::jobs::CancelToken cancel;
    const auto out_path = std::filesystem::path(dir.getChildFile("out.wav").getFullPathName().toStdString());
    const auto r = autoremix::jobs::render_remix(fmt, { preset }, sp, params, out_path, cancel, cache);
    INFO(r.error_message);
    REQUIRE(r.success);
    const auto [out, out_sr] = read_wav(fmt, juce::File(juce::String(r.output_path.string())));
    INFO("length " << out.getNumSamples() / sr << " s, drop " << 12 * bar << " s");
    CHECK(std::abs(out.getNumSamples() / sr - 12 * bar) < 0.05);
}

TEST_CASE("SG-03: swap_ab puts B's vocal over A's music", "[mashup][SG-03]")
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("swap");
    const double sr = 44100.0;

    auto analysis = [](int bars) {
        an::TrackAnalysis a;
        const double bar = 2.0;                      // 120 BPM
        a.duration_sec = bar * bars;
        a.sample_rate = 44100.0;
        a.tempo_bpm = 120.0;
        a.key = "C";
        a.structure.num_bars = bars;
        for (int i = 0; i < bars; ++i) a.structure.bar_times.push_back(bar * i);
        an::Section s1, s2;
        s1.label = "verse"; s1.start_bar = 0; s1.end_bar = 8;
        s2.label = "drop";  s2.start_bar = 8; s2.end_bar = bars;
        a.sections = { s1, s2 };
        return a;
    };
    const auto ta = analysis(16), tb = analysis(24);
    auto make = [&](const juce::String& tag, double seconds, double vocal_hz) {
        autoremix::StemPaths sp;
        const auto vocals = dir.getChildFile(tag + "_vocals.wav");
        const auto drums  = dir.getChildFile(tag + "_drums.wav");
        const auto quiet  = dir.getChildFile(tag + "_silent.wav");
        REQUIRE(write_wav(vocals, sine(vocal_hz, seconds, sr, 0.3f), sr));
        REQUIRE(write_wav(drums, drum_pattern(120.0, seconds, sr), sr));
        REQUIRE(write_wav(quiet, silence(seconds, sr), sr));
        sp.vocals = vocals.getFullPathName().toStdString();
        sp.drums  = drums.getFullPathName().toStdString();
        sp.bass = sp.other = quiet.getFullPathName().toStdString();
        sp.valid = true;
        sp.source_hash = std::string(tag.toStdString()) + "_hash";
        return sp;
    };
    const auto sa = make("a", ta.duration_sec, 440.0), sb = make("b", tb.duration_sec, 880.0);
    const autoremix::session::AnalysisCache cache(dir.getChildFile("cache"));
    REQUIRE(cache.store(sa.source_hash, ta).wasOk());
    REQUIRE(cache.store(sb.source_hash, tb).wasOk());

    autoremix::MashupParams p;
    p.file_a = dir.getChildFile("a.wav").getFullPathName().toStdString();
    p.file_b = dir.getChildFile("b.wav").getFullPathName().toStdString();
    p.arrangement = "vocal_over_instrumental";
    autoremix::jobs::CancelToken cancel;

    auto vocal_db = [&](const autoremix::MashupResult& r, double hz) {
        const auto [out, out_sr] = read_wav(fmt, juce::File(juce::String(r.output_path.string())));
        return std::pair { 10.0 * std::log10(tone_power(out, out_sr, hz, 4.0, 20.0) + 1e-30),
                           out.getNumSamples() / out_sr };
    };

    const auto plain_run = autoremix::jobs::run_mashup(fmt, sa, sb, p, cancel, cache);
    INFO(plain_run.error_message);
    REQUIRE(plain_run.success);
    const auto [a440, a_len] = vocal_db(plain_run, 440.0);
    const auto [a880, a_len2] = vocal_db(plain_run, 880.0);
    CHECK(a440 > a880 + 20.0);                       // A's vocal
    CHECK(std::abs(a_len - ta.duration_sec) < 0.1);

    p.swap_ab = true;
    const auto swapped = autoremix::jobs::run_mashup(fmt, sa, sb, p, cancel, cache);
    INFO(swapped.error_message);
    REQUIRE(swapped.success);
    const auto [b440, b_len] = vocal_db(swapped, 440.0);
    const auto [b880, b_len2] = vocal_db(swapped, 880.0);
    CHECK(b880 > b440 + 20.0);                       // B's vocal
    CHECK(std::abs(b_len - tb.duration_sec) < 0.1);  // on B's timeline
    CHECK(juce::String(swapped.note).contains("B's vocal"));
    (void) a_len2; (void) b_len2;
}

// ── Plan 37-01: export format, ceiling and markers in the job output ─────────

namespace {

std::unique_ptr<juce::AudioFormatReader> open_wav(const std::filesystem::path& p)
{
    juce::WavAudioFormat w;
    auto in = juce::File(juce::String(p.string())).createInputStream();
    if (!in) return nullptr;
    return std::unique_ptr<juce::AudioFormatReader>(w.createReaderFor(in.release(), true));
}

juce::StringArray cue_labels(const juce::StringPairArray& m)
{
    juce::StringArray out;
    const int n = m.getValue("NumCueLabels", "0").getIntValue();
    for (int i = 0; i < n; ++i) out.add(m.getValue("CueLabel" + juce::String(i) + "Text", ""));
    return out;
}

} // namespace

TEST_CASE("EX-03: run_mashup writes the chosen format, -1 dBTP and transition markers",
          "[mashup][EX-02][EX-03]")
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("ex03_mashup");
    const double sr = 44100.0;

    auto analysis = [](double bpm, int bars, const char* first, const char* last, int split) {
        an::TrackAnalysis a;
        const double bar = 240.0 / bpm;
        a.duration_sec = bar * bars;
        a.sample_rate = 44100.0;
        a.tempo_bpm = bpm;
        a.key = "Am";
        a.structure.num_bars = bars;
        for (int i = 0; i < bars; ++i) a.structure.bar_times.push_back(bar * i);
        an::Section s1, s2;
        s1.label = first; s1.start_bar = 0;     s1.end_bar = split;
        s2.label = last;  s2.start_bar = split; s2.end_bar = bars;
        a.sections = { s1, s2 };
        return a;
    };
    const auto ta = analysis(124.0, 16, "drop", "outro", 8), tb = analysis(124.0, 16, "intro", "drop", 8);

    auto make = [&](const juce::String& tag, double hz, double seconds) {
        autoremix::StemPaths sp;
        const auto other = dir.getChildFile(tag + "_other.wav");
        const auto quiet = dir.getChildFile(tag + "_silent.wav");
        REQUIRE(write_wav(other, sine(hz, seconds, sr, 0.9f), sr));
        REQUIRE(write_wav(quiet, silence(seconds, sr), sr));
        sp.vocals = sp.drums = sp.bass = quiet.getFullPathName().toStdString();
        sp.other = other.getFullPathName().toStdString();
        sp.valid = true;
        sp.source_hash = std::string(tag.toStdString()) + "_ex03";
        return sp;
    };
    const auto sa = make("a", 440.0, ta.duration_sec), sb = make("b", 660.0, tb.duration_sec);

    autoremix::MashupParams p;
    p.file_a = dir.getChildFile("a.wav").getFullPathName().toStdString();
    p.file_b = dir.getChildFile("b.wav").getFullPathName().toStdString();
    p.mode = "transition";
    p.export_format = "wav16";
    autoremix::jobs::CancelToken cancel;
    const autoremix::session::AnalysisCache cache(dir.getChildFile("cache"));
    REQUIRE(cache.store(sa.source_hash, ta).wasOk());
    REQUIRE(cache.store(sb.source_hash, tb).wasOk());

    const auto r = autoremix::jobs::run_mashup(fmt, sa, sb, p, cancel, cache);
    INFO(r.error_message);
    REQUIRE(r.success);
    auto rd = open_wav(r.output_path);
    REQUIRE(rd != nullptr);
    CHECK(rd->bitsPerSample == 16);
    const auto labels = cue_labels(rd->metadataValues);
    INFO(rd->metadataValues.getDescription());
    CHECK(labels.contains("Transition start"));
    CHECK(labels.contains("Transition end"));
    CHECK(labels.contains("drop"));                         // A's section before the window
    CHECK(std::abs(rd->metadataValues.getValue(juce::WavAudioFormat::acidTempo, "0").getDoubleValue() - 124.0) < 0.05);

    juce::AudioBuffer<float> out((int) rd->numChannels, (int) rd->lengthInSamples);
    rd->read(&out, 0, out.getNumSamples(), 0, true, true);
    const double tp = autoremix::dsp::loudness::peaks(out).second;
    INFO("true peak " << 20 * std::log10(tp));
    CHECK(20 * std::log10(tp) <= -0.95);
}

TEST_CASE("EX-03: render_remix writes 32-bit float with one marker per structured slot",
          "[remix][EX-02][EX-03]")
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("ex03_remix");
    const double sr = 44100.0;
    const double bpm = 124.0, bar = 240.0 / bpm;
    const int bars = 24;

    an::TrackAnalysis ta;
    ta.duration_sec = bar * bars;
    ta.sample_rate = sr;
    ta.tempo_bpm = bpm;
    ta.key = "C";
    ta.structure.bpm = bpm;
    ta.structure.num_bars = bars;
    ta.structure.duration_seconds = ta.duration_sec;
    for (int i = 0; i < bars; ++i) ta.structure.bar_times.push_back(bar * i);
    an::Section s1, s2, s3;
    s1.label = "intro"; s1.start_bar = 0;  s1.end_bar = 6;
    s2.label = "drop";  s2.start_bar = 6;  s2.end_bar = 18;
    s3.label = "outro"; s3.start_bar = 18; s3.end_bar = bars;
    ta.sections = { s1, s2, s3 };

    autoremix::StemPaths sp;
    const auto drums = dir.getChildFile("drums.wav");
    const auto quiet = dir.getChildFile("silent.wav");
    REQUIRE(write_wav(drums, drum_pattern(bpm, ta.duration_sec, sr), sr));
    REQUIRE(write_wav(quiet, silence(ta.duration_sec, sr), sr));
    sp.vocals = sp.bass = sp.other = quiet.getFullPathName().toStdString();
    sp.drums = drums.getFullPathName().toStdString();
    sp.valid = true;
    sp.source_hash = "ex03_remix_hash";

    namespace pre = autoremix::dsp::presets;
    pre::NativeRemixPreset preset;
    preset.id = "ex03_test";
    preset.name = "ex03 test";
    preset.engine = "structured_remix";
    preset.structure.enabled = true;
    pre::ArrangementSlot drop, outro;
    drop.source_anchor = "drop";   drop.length_bars = 4;
    outro.source_anchor = "outro"; outro.length_bars = 4;
    preset.structure.arrangement = { drop, outro };
    autoremix::RemixParams params;
    params.engine_id = "ex03_test";
    params.export_format = "wav32f";

    const autoremix::session::AnalysisCache cache(dir.getChildFile("cache"));
    REQUIRE(cache.store(sp.source_hash, ta).wasOk());
    autoremix::jobs::CancelToken cancel;
    const auto out_path = std::filesystem::path(dir.getChildFile("out.wav").getFullPathName().toStdString());
    const auto r = autoremix::jobs::render_remix(fmt, { preset }, sp, params, out_path, cancel, cache);
    INFO(r.error_message);
    REQUIRE(r.success);
    auto rd = open_wav(r.output_path);
    REQUIRE(rd != nullptr);
    CHECK(rd->bitsPerSample == 32);
    CHECK(rd->usesFloatingPointData);
    const auto& m = rd->metadataValues;
    INFO(m.getDescription());
    CHECK(m.getValue("NumCuePoints", "0") == "2");
    const auto labels = cue_labels(m);
    CHECK(labels.contains("drop"));
    CHECK(labels.contains("outro"));
    // The second slot starts 4 bars in (±1 sample).
    const auto second = m.getValue("Cue1Offset", "0").getLargeIntValue();
    CHECK(std::abs((double) second - 4 * bar * sr) <= 1.0 + 0.0 * second);
}

// ── Plan 37-02: stem export bundle (EX-01) ──────────────────────────────────

namespace {

juce::AudioBuffer<float> load_all(juce::AudioFormatManager& fmt, const juce::File& f)
{
    return read_wav(fmt, f).first;
}

double residual_vs(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& ref)
{
    double e = 0.0, p = 0.0;
    const int n = std::min(a.getNumSamples(), ref.getNumSamples());
    for (int c = 0; c < std::min(a.getNumChannels(), ref.getNumChannels()); ++c)
        for (int i = 0; i < n; ++i) {
            const double d = (double) a.getSample(c, i) - ref.getSample(c, i);
            e += d * d;
            p += (double) ref.getSample(c, i) * ref.getSample(c, i);
        }
    return p > 0.0 ? 10.0 * std::log10(std::max(e, 1e-30) / p) : 0.0;
}

/** Sum of every file in the bundle except the mix, against the mix. */
double bundle_residual(juce::AudioFormatManager& fmt, const autoremix::jobs::StemExportResult& r)
{
    juce::AudioBuffer<float> mix, sum;
    for (const auto& f : r.files) {
        auto b = load_all(fmt, f);
        if (f.getFileNameWithoutExtension().endsWith(" - mix")) { mix = std::move(b); continue; }
        if (sum.getNumSamples() == 0) { sum.setSize(b.getNumChannels(), b.getNumSamples()); sum.clear(); }
        for (int c = 0; c < std::min(b.getNumChannels(), sum.getNumChannels()); ++c)
            sum.addFrom(c, 0, b, c, 0, std::min(b.getNumSamples(), sum.getNumSamples()));
    }
    return residual_vs(sum, mix);
}

juce::StringArray file_names(const autoremix::jobs::StemExportResult& r)
{
    juce::StringArray out;
    for (const auto& f : r.files) out.add(f.getFileName());
    return out;
}

} // namespace

TEST_CASE("EX-01: export_remix_stems writes dry and post-FX bundles", "[remix][EX-01]")
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("ex01_remix");
    const double sr = 44100.0, seconds = 8.0;

    autoremix::StemPaths sp;
    const auto v = dir.getChildFile("vocals.wav"), d = dir.getChildFile("drums.wav"),
               b = dir.getChildFile("bass.wav"),   o = dir.getChildFile("other.wav");
    REQUIRE(write_wav(v, sine(440.0, seconds, sr, 0.3f), sr));
    REQUIRE(write_wav(d, drum_pattern(120.0, seconds, sr), sr));
    REQUIRE(write_wav(b, sine(55.0, seconds, sr, 0.4f), sr));
    REQUIRE(write_wav(o, silence(seconds, sr), sr));
    sp.vocals = v.getFullPathName().toStdString();
    sp.drums  = d.getFullPathName().toStdString();
    sp.bass   = b.getFullPathName().toStdString();
    sp.other  = o.getFullPathName().toStdString();
    sp.valid = true;
    sp.source_hash = "ex01_remix_hash";

    namespace pre = autoremix::dsp::presets;
    namespace eng = autoremix::dsp::engines;
    pre::NativeRemixPreset preset;
    preset.id = "ex01_chain";
    preset.name = "ex01 chain";
    preset.engine = "effect_chain";
    eng::EffectStep chop;  chop.op = "chop_beats"; chop.stems = { "all" };
    eng::EffectStep verb;  verb.op = "reverb";     verb.stems = { "vocals" }; verb.params.mix = 0.3;
    preset.effects = { chop, verb };
    autoremix::RemixParams params;
    params.engine_id = "ex01_chain";
    params.export_format = "wav24";

    autoremix::jobs::CancelToken cancel;
    const auto dest = dir.getChildFile("export");
    REQUIRE(dest.createDirectory());
    const auto out_path = std::filesystem::path(dir.getChildFile("out.wav").getFullPathName().toStdString());
    const auto plain = autoremix::jobs::render_remix(fmt, { preset }, sp, params, out_path, cancel);
    REQUIRE(plain.success);

    SECTION("dry: the separated stems and the mix") {
        const auto r = autoremix::jobs::export_remix_stems(fmt, { preset }, sp, params, dest, "Song", false, cancel);
        INFO(r.error_message);
        REQUIRE(r.success);
        CHECK(r.folder == dest.getChildFile("Song stems"));
        const auto names = file_names(r);
        INFO(names.joinIntoString(", "));
        CHECK(names.size() == 5);
        for (const char* n : { "Song - mix.wav", "Song - vocals.wav", "Song - drums.wav", "Song - bass.wav", "Song - other.wav" })
            CHECK(names.contains(n));
        juce::int64 len = -1;
        for (const auto& f : r.files) {
            auto rd = open_wav(f.getFullPathName().toStdString());
            REQUIRE(rd != nullptr);
            if (len < 0) len = rd->lengthInSamples;
            CHECK(rd->lengthInSamples == len);
            CHECK(rd->bitsPerSample == 24);
        }
    }

    SECTION("post-FX: stems + fx, the mix file equals the plain render") {
        int last_done = 0, last_total = 0;
        const auto r = autoremix::jobs::export_remix_stems(fmt, { preset }, sp, params, dest, "Song", true, cancel,
                                                           autoremix::session::AnalysisCache(), {},
                                                           [&](int done, int total) { last_done = done; last_total = total; });
        INFO(r.error_message);
        REQUIRE(r.success);
        const auto names = file_names(r);
        INFO(names.joinIntoString(", "));
        CHECK(names.size() == 6);
        CHECK(names.contains("Song - fx.wav"));
        CHECK(last_total > 0);
        CHECK(last_done == last_total);
        juce::MemoryBlock a, m;
        REQUIRE(juce::File(juce::String(out_path.string())).loadFileAsData(a));
        REQUIRE(r.folder.getChildFile("Song - mix.wav").loadFileAsData(m));
        CHECK(a == m);
    }

    SECTION("post-FX stems sum to the mix (32-bit float, linear chain)") {
        params.export_format = "wav32f";
        const auto r = autoremix::jobs::export_remix_stems(fmt, { preset }, sp, params, dest, "Float", true, cancel);
        INFO(r.error_message);
        REQUIRE(r.success);
        const double res = bundle_residual(fmt, r);
        INFO("residual " << res << " dB");
        CHECK(res <= -80.0);
    }
}

TEST_CASE("EX-01: export_mashup_stems writes A and B stems for a transition", "[mashup][EX-01]")
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("ex01_mashup");
    const double sr = 44100.0;

    auto analysis = [](double bpm, int bars, const char* first, const char* last, int split) {
        an::TrackAnalysis a;
        const double bar = 240.0 / bpm;
        a.duration_sec = bar * bars;
        a.sample_rate = 44100.0;
        a.tempo_bpm = bpm;
        a.key = "Am";
        a.structure.num_bars = bars;
        for (int i = 0; i < bars; ++i) a.structure.bar_times.push_back(bar * i);
        an::Section s1, s2;
        s1.label = first; s1.start_bar = 0;     s1.end_bar = split;
        s2.label = last;  s2.start_bar = split; s2.end_bar = bars;
        a.sections = { s1, s2 };
        return a;
    };
    const auto ta = analysis(124.0, 16, "drop", "outro", 8), tb = analysis(124.0, 16, "intro", "drop", 8);

    auto make = [&](const juce::String& tag, double hz, double seconds) {
        autoremix::StemPaths sp;
        const auto voc = dir.getChildFile(tag + "_vocals.wav");
        const auto drm = dir.getChildFile(tag + "_drums.wav");
        const auto oth = dir.getChildFile(tag + "_other.wav");
        const auto quiet = dir.getChildFile(tag + "_silent.wav");
        REQUIRE(write_wav(voc, sine(hz * 2.0, seconds, sr, 0.3f), sr));
        REQUIRE(write_wav(drm, drum_pattern(124.0, seconds, sr), sr));
        REQUIRE(write_wav(oth, sine(hz, seconds, sr, 0.5f), sr));
        REQUIRE(write_wav(quiet, silence(seconds, sr), sr));
        sp.vocals = voc.getFullPathName().toStdString();
        sp.drums  = drm.getFullPathName().toStdString();
        sp.bass   = quiet.getFullPathName().toStdString();
        sp.other  = oth.getFullPathName().toStdString();
        sp.valid = true;
        sp.source_hash = std::string(tag.toStdString()) + "_ex01";
        return sp;
    };
    const auto sa = make("a", 440.0, ta.duration_sec), sb = make("b", 660.0, tb.duration_sec);

    autoremix::MashupParams p;
    p.file_a = dir.getChildFile("a.wav").getFullPathName().toStdString();
    p.file_b = dir.getChildFile("b.wav").getFullPathName().toStdString();
    p.mode = "transition";
    p.add_riser = true;
    p.export_format = "wav32f";
    autoremix::jobs::CancelToken cancel;
    const autoremix::session::AnalysisCache cache(dir.getChildFile("cache"));
    REQUIRE(cache.store(sa.source_hash, ta).wasOk());
    REQUIRE(cache.store(sb.source_hash, tb).wasOk());
    const auto dest = dir.getChildFile("export");
    REQUIRE(dest.createDirectory());

    const auto r = autoremix::jobs::export_mashup_stems(fmt, sa, sb, p, dest, "A x B", true, cancel, cache);
    INFO(r.error_message);
    REQUIRE(r.success);
    const auto names = file_names(r);
    INFO(names.joinIntoString(", "));
    CHECK(names.size() == 10);
    for (const char* n : { "A x B - mix.wav", "A x B - A vocals.wav", "A x B - A other.wav",
                           "A x B - B drums.wav", "A x B - B other.wav", "A x B - fx.wav" })
        CHECK(names.contains(n));
    juce::int64 len = -1;
    for (const auto& f : r.files) {
        auto rd = open_wav(f.getFullPathName().toStdString());
        REQUIRE(rd != nullptr);
        if (len < 0) len = rd->lengthInSamples;
        CHECK(rd->lengthInSamples == len);
    }
    const double res = bundle_residual(fmt, r);
    INFO("residual " << res << " dB");
    CHECK(res <= -30.0);
    // The transition markers are on the files too.
    auto mix = open_wav(r.folder.getChildFile("A x B - mix.wav").getFullPathName().toStdString());
    REQUIRE(mix != nullptr);
    CHECK(cue_labels(mix->metadataValues).contains("Transition start"));
}

TEST_CASE("EX-01: a cancelled stem export leaves no folder", "[remix][EX-01]")
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("ex01_cancel");
    const double sr = 44100.0;
    autoremix::StemPaths sp;
    const auto v = dir.getChildFile("vocals.wav");
    REQUIRE(write_wav(v, sine(440.0, 4.0, sr, 0.3f), sr));
    sp.vocals = sp.drums = sp.bass = sp.other = v.getFullPathName().toStdString();
    sp.valid = true;
    autoremix::RemixParams params;
    params.engine_id = "chopped_screwed";
    const auto dest = dir.getChildFile("export");
    REQUIRE(dest.createDirectory());
    auto cancel = autoremix::jobs::make_cancel_token();
    cancel->store(true);
    const auto r = autoremix::jobs::export_remix_stems(fmt, {}, sp, params, dest, "Song", true, cancel);
    CHECK_FALSE(r.success);
    CHECK(r.error_message == "cancelled");
    CHECK(dest.findChildFiles(juce::File::findFilesAndDirectories, false).isEmpty());
}

// ── Plan 37-03 (TS-01): R3 for final renders, R2 for previews ───────────────

namespace {

autoremix::StemPaths ts01_stems(const juce::File& dir, double seconds)
{
    const double sr = 44100.0;
    autoremix::StemPaths sp;
    const auto v = dir.getChildFile("vocals.wav"), d = dir.getChildFile("drums.wav"),
               b = dir.getChildFile("bass.wav"),   o = dir.getChildFile("other.wav");
    REQUIRE(write_wav(v, sine(440.0, seconds, sr, 0.3f), sr));
    REQUIRE(write_wav(d, drum_pattern(124.0, seconds, sr), sr));
    REQUIRE(write_wav(b, sine(55.0, seconds, sr, 0.4f), sr));
    REQUIRE(write_wav(o, sine(330.0, seconds, sr, 0.2f), sr));
    sp.vocals = v.getFullPathName().toStdString();
    sp.drums  = d.getFullPathName().toStdString();
    sp.bass   = b.getFullPathName().toStdString();
    sp.other  = o.getFullPathName().toStdString();
    sp.valid = true;
    sp.source_hash = (dir.getFileName() + "_hash").toStdString();
    return sp;
}

} // namespace

TEST_CASE("TS-01: render_remix and its stem export stretch with R3", "[remix][TS-01]")
{
    namespace stretch = autoremix::dsp::stretch;
    namespace pre = autoremix::dsp::presets;
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("ts01_remix");
    const auto sp = ts01_stems(dir, 8.0);

    pre::NativeRemixPreset preset;
    preset.id = "ts01_cs";
    preset.name = "ts01 C&S";
    preset.engine = "chopped_screwed";
    autoremix::RemixParams params;
    params.engine_id = "ts01_cs";
    params.export_format = "wav32f";
    autoremix::jobs::CancelToken cancel;

    stretch::counts().reset();
    const auto out_path = std::filesystem::path(dir.getChildFile("out.wav").getFullPathName().toStdString());
    const auto plain = autoremix::jobs::render_remix(fmt, { preset }, sp, params, out_path, cancel);
    INFO(plain.error_message);
    REQUIRE(plain.success);
    INFO("render: r2 " << stretch::counts().r2 << ", r3 " << stretch::counts().r3);
    CHECK(stretch::counts().r3 > 0);
    CHECK(stretch::counts().r2 == 0);
    CHECK(stretch::current() == stretch::Quality::fast);   // the scope is closed again

    const auto dest = dir.getChildFile("export");
    dest.deleteRecursively();
    REQUIRE(dest.createDirectory());
    stretch::counts().reset();
    const auto r = autoremix::jobs::export_remix_stems(fmt, { preset }, sp, params, dest, "Song", true, cancel);
    INFO(r.error_message);
    REQUIRE(r.success);
    INFO("export: r2 " << stretch::counts().r2 << ", r3 " << stretch::counts().r3);
    CHECK(stretch::counts().r3 > 0);
    CHECK(stretch::counts().r2 == 0);
    const double res = bundle_residual(fmt, r);
    INFO("residual " << res << " dB");
    CHECK(res <= -30.0);
    // The bundle's mix is the plain render.
    const auto a = load_all(fmt, juce::File(juce::String(out_path.string())));
    const auto m = load_all(fmt, r.folder.getChildFile("Song - mix.wav"));
    CHECK(residual_vs(m, a) <= -120.0);
}

TEST_CASE("TS-01: a final mashup stretches with R3, a preview with R2", "[mashup][TS-01]")
{
    namespace stretch = autoremix::dsp::stretch;
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    const auto dir = scratch_dir("ts01_mashup");

    auto analysis = [](double bpm, int bars, const char* first, const char* last) {
        an::TrackAnalysis a;
        const double bar = 240.0 / bpm;
        a.duration_sec = bar * bars;
        a.sample_rate = 44100.0;
        a.tempo_bpm = bpm;
        a.key = "Am";
        a.structure.num_bars = bars;
        for (int i = 0; i < bars; ++i) a.structure.bar_times.push_back(bar * i);
        an::Section s1, s2;
        s1.label = first; s1.start_bar = 0; s1.end_bar = 8;
        s2.label = last;  s2.start_bar = 8; s2.end_bar = bars;
        a.sections = { s1, s2 };
        return a;
    };
    // B at a different tempo, so both sides are stretched.
    const auto ta = analysis(124.0, 16, "drop", "outro"), tb = analysis(118.0, 16, "intro", "drop");
    const auto da = dir.getChildFile("a"), db = dir.getChildFile("b");
    REQUIRE(da.createDirectory());
    REQUIRE(db.createDirectory());
    const auto sa = ts01_stems(da, ta.duration_sec), sb = ts01_stems(db, tb.duration_sec);

    autoremix::MashupParams p;
    p.file_a = dir.getChildFile("a.wav").getFullPathName().toStdString();
    p.file_b = dir.getChildFile("b.wav").getFullPathName().toStdString();
    p.mode = "transition";
    autoremix::jobs::CancelToken cancel;
    const autoremix::session::AnalysisCache cache(dir.getChildFile("cache"));
    REQUIRE(cache.store(sa.source_hash, ta).wasOk());
    REQUIRE(cache.store(sb.source_hash, tb).wasOk());

    stretch::counts().reset();
    const auto full = autoremix::jobs::run_mashup(fmt, sa, sb, p, cancel, cache);
    INFO(full.error_message);
    REQUIRE(full.success);
    INFO("final: r2 " << stretch::counts().r2 << ", r3 " << stretch::counts().r3);
    CHECK(stretch::counts().r3 > 0);
    CHECK(stretch::counts().r2 == 0);

    p.preview = true;
    stretch::counts().reset();
    const auto pv = autoremix::jobs::run_mashup(fmt, sa, sb, p, cancel, cache);
    INFO(pv.error_message);
    REQUIRE(pv.success);
    INFO("preview: r2 " << stretch::counts().r2 << ", r3 " << stretch::counts().r3);
    CHECK(stretch::counts().r2 > 0);
    CHECK(stretch::counts().r3 == 0);
}
