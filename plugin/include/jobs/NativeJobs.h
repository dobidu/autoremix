#pragma once

// NativeJobs — the editor's heavy operations as free functions with explicit
// inputs (moved out of AutoRemixEditor.cpp in plan 34.5-02).
//
// None of these functions touch a UI object. They run on a JobRunner worker,
// take everything by value or by reference to processor-owned objects, check
// their CancelToken between stages, and report through JobEvents callbacks,
// which the caller makes thread-safe (they post to the message thread).
//
// Sample-rate handling: Demucs input is converted to 44.1 kHz and its stems
// back to the file's rate; mashup B is converted to A's rate (34.5-05).

#include "jobs/JobRunner.h"
#include "PluginTypes.h"
#include "params/ParamOverrides.h"
#include "dsp/NativeAnalysis.h"
#include "dsp/NativeAlgorithmicSeparator.h"
#include "dsp/NativeDemucsSeparator.h"
#include "dsp/NativeRemixEngines.h"
#include "dsp/NativeEffectChainEngine.h"
#include "dsp/NativeStructuredRemixEngine.h"
#include "dsp/NativeMashupEngine.h"
#include "dsp/NativeOutputStage.h"
#include "dsp/NativeWavWriter.h"
#include "dsp/NativeRenderTape.h"
#include "dsp/NativeStemBundle.h"
#include "dsp/NativeResample.h"
#include "dsp/NativePresetTypes.h"
#include "dsp/ModelDownloader.h"
#include "session/StemCache.h"
#include "session/AnalysisCache.h"
#include "dsp/NativeCueSidecar.h"
#include "dsp/NativeTrackAnalysis.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <memory>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace autoremix::jobs {

/** Model state changes a job can report (mapped to ModelStatusDot by the UI). */
enum class ModelEvent { checking, downloading, cached, error, gpu_active };

/** Callbacks a job may invoke from its worker thread. The caller supplies
 *  thread-safe implementations (normally post_guarded to the message thread).
 *  Any of them may be empty. */
struct JobEvents {
    std::function<void(const juce::String&)> status;
    std::function<void(ModelEvent)>          model;
    std::function<void(double)>              progress;   // 0..1

    void say(const juce::String& s) const   { if (status) status(s); }
    void set_model(ModelEvent e) const      { if (model) model(e); }
    void report(double f) const             { if (progress) progress(f); }
};

namespace io {

// Load any registered format into a stereo float32 buffer at the file's native
// rate. Returns an empty buffer and sr=0 on failure.
inline std::pair<juce::AudioBuffer<float>, double>
load_audio(juce::AudioFormatManager& fmt, const juce::File& f)
{
    std::unique_ptr<juce::AudioFormatReader> reader(fmt.createReaderFor(f));
    if (!reader) return { juce::AudioBuffer<float>{}, 0.0 };

    const int    chans = static_cast<int>(reader->numChannels);
    const int    n     = static_cast<int>(reader->lengthInSamples);
    const double sr    = reader->sampleRate;

    juce::AudioBuffer<float> buf(std::max(chans, 2), n);
    buf.clear();
    reader->read(&buf, 0, n, 0, true, true);
    if (chans == 1) buf.copyFrom(1, 0, buf, 0, 0, n);  // mono -> duplicate
    buf.setSize(2, n, true, false, true);
    return { std::move(buf), sr };
}

/** Stems for the cache: 24-bit, no dither, no markers (intermediate files). */
inline bool write_wav(const juce::File& dest, const juce::AudioBuffer<float>& buf, double sr)
{
    autoremix::dsp::wav::WavOptions o;
    o.dither = false;
    return autoremix::dsp::wav::write(dest, buf, sr, o);
}

/** A finished render (plan 37-01): the output stage (−1 dBTP, R-39), then the
 *  chosen format with dither and markers (EX-02, EX-03). */
inline bool write_render(const juce::File& dest, juce::AudioBuffer<float>& buf, double sr,
                         autoremix::dsp::wav::WavOptions o)
{
    autoremix::dsp::output::finish_output(buf);
    return autoremix::dsp::wav::write(dest, buf, sr, o);
}

inline autoremix::StemPaths
write_native_stems(const autoremix::dsp::separators::NativeStems& s,
                   const std::filesystem::path& dir, double sr)
{
    autoremix::StemPaths out;
    std::filesystem::create_directories(dir);
    const auto vp = dir / "vocals.wav";
    const auto dp = dir / "drums.wav";
    const auto bp = dir / "bass.wav";
    const auto op = dir / "other.wav";
    const bool ok = write_wav(juce::File(vp.string()), s.vocals, sr)
                 && write_wav(juce::File(dp.string()), s.drums,  sr)
                 && write_wav(juce::File(bp.string()), s.bass,   sr)
                 && write_wav(juce::File(op.string()), s.other,  sr);
    if (!ok) return out;
    out.vocals = vp; out.drums = dp; out.bass = bp; out.other = op;
    out.valid  = true;
    return out;
}

inline autoremix::dsp::separators::NativeStems
load_native_stems(juce::AudioFormatManager& fmt, const autoremix::StemPaths& paths, double& sr_out)
{
    autoremix::dsp::separators::NativeStems s;
    auto [v, sr_v] = load_audio(fmt, juce::File(paths.vocals.string()));
    auto [d, sr_d] = load_audio(fmt, juce::File(paths.drums.string()));
    auto [b, sr_b] = load_audio(fmt, juce::File(paths.bass.string()));
    auto [o, sr_o] = load_audio(fmt, juce::File(paths.other.string()));
    s.vocals = std::move(v); s.drums = std::move(d); s.bass = std::move(b); s.other = std::move(o);
    sr_out = sr_v;  // all four were written at the same rate
    (void) sr_d; (void) sr_b; (void) sr_o;
    return s;
}

inline juce::AudioBuffer<float> to_mono(const juce::AudioBuffer<float>& in)
{
    juce::AudioBuffer<float> mono(1, in.getNumSamples());
    mono.clear();
    for (int ch = 0; ch < in.getNumChannels(); ++ch)
        mono.addFrom(0, 0, in, ch, 0, in.getNumSamples(),
                     1.0f / static_cast<float>(in.getNumChannels()));
    return mono;
}

} // namespace io

// ── Analysis ────────────────────────────────────────────────────────────────

inline autoremix::FileAnalysis analyze_file(juce::AudioFormatManager& fmt, const juce::String& path)
{
    autoremix::FileAnalysis fa;
    auto [buf, sr] = io::load_audio(fmt, juce::File(path));
    if (buf.getNumSamples() == 0 || sr <= 0.0) return fa;
    namespace an = autoremix::dsp::analysis;
    auto mono = io::to_mono(buf);
    const auto tempo = an::estimate_tempo(mono, sr);      // bpm 0 = unknown
    const auto key   = an::estimate_key(mono, sr);        // ""  = unknown
    fa.bpm            = static_cast<float>(tempo.bpm);
    fa.bpm_confidence = static_cast<float>(tempo.confidence);
    fa.key            = key.key;
    fa.key_confidence = static_cast<float>(key.confidence);
    fa.lufs           = static_cast<float>(an::integrated_loudness(buf, sr));
    fa.duration_sec   = static_cast<float>(buf.getNumSamples() / sr);
    fa.loaded         = true;
    return fa;
}

/** Basic analysis plus full structure analysis (cue auto-detection), as the
 *  drop-zone screen needs it. */
struct TrackAnalysis {
    autoremix::FileAnalysis               info;
    autoremix::dsp::analysis::SongStructure structure;
};

inline TrackAnalysis analyze_track(juce::AudioFormatManager& fmt, const juce::String& path,
                                   const CancelToken& cancel)
{
    TrackAnalysis out;
    out.info = analyze_file(fmt, path);
    if (is_cancelled(cancel)) return out;

    std::unique_ptr<juce::AudioFormatReader> reader(fmt.createReaderFor(juce::File(path)));
    if (reader && reader->lengthInSamples > 0) {
        const int    n  = static_cast<int>(reader->lengthInSamples);
        const double sr = reader->sampleRate;
        const int    ch = static_cast<int>(reader->numChannels);
        juce::AudioBuffer<float> buf(std::max(ch, 2), n);
        buf.clear();
        reader->read(&buf, 0, n, 0, true, true);
        juce::AudioBuffer<float> mono(1, n);
        mono.clear();
        const float gain = 1.0f / static_cast<float>(buf.getNumChannels());
        for (int c = 0; c < buf.getNumChannels(); ++c)
            mono.addFrom(0, 0, buf, c, 0, n, gain);
        if (!is_cancelled(cancel))
            out.structure = autoremix::dsp::analysis::analyze_structure(mono, sr);
    }
    return out;
}

/** Result of the cached analysis job (plan 35-01). */
struct CachedAnalysis {
    std::shared_ptr<const autoremix::dsp::analysis::TrackAnalysis> analysis;   // null: unreadable file
    autoremix::session::FileStamp stamp;
    bool from_cache = false;
};

using DecodeFn = std::function<std::pair<juce::AudioBuffer<float>, double>(const juce::File&)>;

/** Hashes the file, then returns its analysis from the cache, or decodes it
 *  once, analyses the mix (stage 1) and stores the result. `decode` is for
 *  tests; by default the file is read with `fmt`. */
inline CachedAnalysis analyze_track_cached(juce::AudioFormatManager& fmt, const juce::String& path,
                                           const CancelToken& cancel,
                                           autoremix::session::AnalysisCache cache = autoremix::session::AnalysisCache(),
                                           DecodeFn decode = {})
{
    namespace an = autoremix::dsp::analysis;
    CachedAnalysis out;
    const juce::File file(path);
    out.stamp = autoremix::session::stamp_file(file, [&cancel] { return is_cancelled(cancel); });
    if (is_cancelled(cancel)) return out;
    if (out.stamp.known()) {
        if (auto hit = cache.lookup(out.stamp.sha256)) {
            out.analysis   = std::make_shared<const an::TrackAnalysis>(std::move(*hit));
            out.from_cache = true;
            return out;
        }
    }
    auto [buf, sr] = decode ? decode(file) : io::load_audio(fmt, file);
    if (buf.getNumSamples() == 0 || sr <= 0.0 || is_cancelled(cancel)) return out;
    auto a = an::analyze_mix(buf, sr, [&cancel] { return is_cancelled(cancel); });
    if (is_cancelled(cancel)) return out;
    if (out.stamp.known()) {
        const auto r = cache.store(out.stamp.sha256, a);
        if (r.failed()) juce::Logger::writeToLog("AutoRemix: analysis cache: " + r.getErrorMessage());
    }
    out.analysis = std::make_shared<const an::TrackAnalysis>(std::move(a));
    return out;
}

/** Stage 2 (35-02/03): after separation, adds bar 1 as the drums and bass stems
 *  see it, the stems' key and the vocal-stem presence curve to the cached analysis of `stems.source_hash` and stores it. Returns the
 *  refined analysis (or the cached one if it is already stage 2), or null when
 *  there is nothing to refine (no hash, no cached analysis, unreadable stems). */
inline std::shared_ptr<const autoremix::dsp::analysis::TrackAnalysis>
refine_cached_analysis(juce::AudioFormatManager& fmt, const autoremix::StemPaths& stems,
                       const CancelToken& cancel, autoremix::session::AnalysisCache cache = autoremix::session::AnalysisCache())
{
    namespace an = autoremix::dsp::analysis;
    if (!stems.valid || stems.source_hash.empty()) return nullptr;
    auto a = cache.lookup(stems.source_hash);
    if (!a) return nullptr;
    if (a->stage >= 2) return std::make_shared<const an::TrackAnalysis>(std::move(*a));

    auto load = [&fmt](const std::filesystem::path& p) { return io::load_audio(fmt, juce::File(p.string())); };
    auto [drums, sr] = load(stems.drums);
    if (is_cancelled(cancel)) return nullptr;
    auto [bass, sr_b] = load(stems.bass);
    if (is_cancelled(cancel)) return nullptr;
    auto [vocals, sr_v] = load(stems.vocals);
    if (is_cancelled(cancel)) return nullptr;
    auto [other, sr_o] = load(stems.other);
    if (is_cancelled(cancel) || sr <= 0.0 || sr_b != sr || sr_v != sr || sr_o != sr
        || drums.getNumSamples() == 0)
        return nullptr;
    for (const auto* b : { &bass, &vocals, &other })
        if (b->getNumSamples() != drums.getNumSamples()) return nullptr;
    an::refine_with_stems(*a, vocals, drums, bass, other, sr);
    if (is_cancelled(cancel)) return nullptr;
    const auto r = cache.store(stems.source_hash, *a);
    if (r.failed()) juce::Logger::writeToLog("AutoRemix: analysis cache: " + r.getErrorMessage());
    return std::make_shared<const an::TrackAnalysis>(std::move(*a));
}

// ── Separation ──────────────────────────────────────────────────────────────

/** The ML separation step: takes 44.1 kHz audio, returns stems at 44.1 kHz.
 *  The default downloads/verifies the model and runs NativeDemucsSeparator;
 *  tests inject a fake so the rate handling runs without the 186 MB model.
 *  Reports its own status messages; on failure returns ok = false with
 *  `error` set (empty error = already reported). */
using DemucsStep = std::function<autoremix::dsp::separators::DemucsResult(
    const juce::AudioBuffer<float>& audio_44k, const CancelToken&, const JobEvents&)>;

inline autoremix::dsp::separators::DemucsResult
run_demucs_44k(const juce::AudioBuffer<float>& audio_44k, const CancelToken& cancel,
               const JobEvents& ev)
{
    autoremix::dsp::separators::DemucsResult res;
    ev.say("Demucs: checking model cache...");
    ev.set_model(ModelEvent::downloading);

    auto download = autoremix::dsp::models::ensure_htdemucs([&ev, &cancel](double frac) {
        if (is_cancelled(cancel)) return;
        ev.say("Demucs: downloading model... " + juce::String((int) (frac * 100.0)) + "%");
    });
    if (is_cancelled(cancel)) { res.cancelled = true; return res; }
    if (!download.ok) {
        ev.set_model(ModelEvent::error);
        ev.say("Demucs model download failed: " + download.error);
        return res;   // error left empty: already reported
    }
    ev.set_model(ModelEvent::cached);

    ev.say("Separating (demucs)...");
    return autoremix::dsp::separators::separate_demucs(
        audio_44k, autoremix::dsp::separators::kModelSampleRate, download.path,
        [&ev, &cancel](double frac) {
            if (is_cancelled(cancel)) return;
            ev.report(frac);
            ev.say("Demucs: separating... " + juce::String((int) (frac * 100.0)) + "%");
        },
        cancel.get());
}

/** Resample every stem to `to_sr` and pad/trim to exactly `length` samples. */
inline void conform_stems(autoremix::dsp::separators::NativeStems& s, double from_sr,
                          double to_sr, int length)
{
    for (auto* b : { &s.vocals, &s.drums, &s.bass, &s.other }) {
        if (b->getNumSamples() == 0) continue;
        auto r = autoremix::dsp::resample(*b, from_sr, to_sr);
        r.setSize(r.getNumChannels(), length, true, true, true);
        *b = std::move(r);
    }
}

inline autoremix::StemPaths separate(juce::AudioFormatManager& fmt,
                                     const std::filesystem::path& in,
                                     const std::filesystem::path& out,
                                     const std::string& sep_id,
                                     const CancelToken& cancel,
                                     const JobEvents& ev,
                                     const DemucsStep& demucs = {})
{
    autoremix::StemPaths empty;
    auto [buf, sr] = io::load_audio(fmt, juce::File(in.string()));
    if (buf.getNumSamples() == 0 || sr <= 0.0) {
        ev.say("Could not read input file");
        return empty;
    }
    if (is_cancelled(cancel)) return empty;

    autoremix::dsp::separators::NativeStems stems;

    if (sep_id == "demucs") {
        // The model only runs at 44.1 kHz (R-11): convert in and back out.
        constexpr double model_sr = autoremix::dsp::separators::kModelSampleRate;
        const bool convert = std::abs(sr - model_sr) > 0.5;
        if (convert) ev.say("Resampling to 44.1 kHz for Demucs...");
        const auto model_in = convert ? autoremix::dsp::resample(buf, sr, model_sr)
                                      : juce::AudioBuffer<float>(buf);
        if (is_cancelled(cancel)) return empty;

        auto res = demucs ? demucs(model_in, cancel, ev) : run_demucs_44k(model_in, cancel, ev);
        if (res.cancelled || is_cancelled(cancel)) return empty;
        if (!res.ok) {
            if (res.error.isNotEmpty()) ev.say("Demucs separation failed: " + res.error);
            return empty;
        }
        if (res.gpu_used) ev.set_model(ModelEvent::gpu_active);
        stems = std::move(res.stems);
        if (convert) {
            ev.say("Resampling stems to " + juce::String(sr / 1000.0, 1) + " kHz...");
            conform_stems(stems, model_sr, sr, buf.getNumSamples());
        }
    } else {
        ev.say("Separating (algorithmic)...");
        stems = autoremix::dsp::separators::separate_algorithmic(buf, sr);
    }

    if (is_cancelled(cancel)) return empty;
    return io::write_native_stems(stems, out, sr);
}

/** separate() through the stem cache (plan 34.5-09, decision D8): a file whose
 *  content and separator were seen before reuses those stems; new stems are
 *  copied into the cache and the job dir is removed. If the cache cannot be
 *  written, the job-dir stems are returned. Result carries hash + separator. */
inline autoremix::StemPaths separate_cached(juce::AudioFormatManager& fmt,
                                            const std::filesystem::path& in,
                                            const std::filesystem::path& out,
                                            const std::string& sep_id,
                                            const CancelToken& cancel,
                                            const JobEvents& ev,
                                            autoremix::session::StemCache cache = autoremix::session::StemCache(),
                                            const DemucsStep& demucs = {})
{
    const auto stamp = autoremix::session::stamp_file(juce::File(in.string()),
                                                      [&cancel] { return is_cancelled(cancel); });
    if (is_cancelled(cancel)) return {};
    if (stamp.known()) {
        if (auto hit = cache.lookup(stamp.sha256, sep_id)) {
            ev.say("Stems loaded from cache");
            return *hit;
        }
    }
    auto stems = separate(fmt, in, out, sep_id, cancel, ev, demucs);
    stems.separator_id = sep_id;
    stems.source_hash  = stamp.sha256;
    if (!stems.valid || !stamp.known() || is_cancelled(cancel)) return stems;

    autoremix::StemPaths cached;
    const auto r = cache.store(stamp.sha256, sep_id, stems, cached);
    if (r.failed()) {
        juce::Logger::writeToLog("AutoRemix: stem cache: " + r.getErrorMessage());
        return stems;
    }
    juce::File(juce::String(out.string())).deleteRecursively(false);
    return cached;
}

// ── Remix render ────────────────────────────────────────────────────────────

inline autoremix::ProcessResult
render_remix(juce::AudioFormatManager& fmt,
             const std::vector<autoremix::dsp::presets::NativeRemixPreset>& presets,
             const autoremix::StemPaths& stems,
             const autoremix::RemixParams& params,
             const std::filesystem::path& out_path,
             const CancelToken& cancel,
             autoremix::session::AnalysisCache cache = autoremix::session::AnalysisCache(),
             std::vector<autoremix::dsp::analysis::CuePoint> user_cues = {})
{
    // A final render: stretch with R3 (plan 37-03, TS-01).
    const autoremix::dsp::stretch::Scope quality(autoremix::dsp::stretch::Quality::best);
    autoremix::ProcessResult result;
    double sr = 0.0;
    auto native_stems = io::load_native_stems(fmt, stems, sr);
    if (sr <= 0.0) { result.error_message = "Could not read stems"; return result; }
    if (is_cancelled(cancel)) { result.error_message = "cancelled"; return result; }

    // Look up the preset by id (engine_id carries the preset's id), falling
    // back to the engine name in params.engine_id.
    const autoremix::dsp::presets::NativeRemixPreset* preset = nullptr;
    for (auto& p : presets)
        if (p.id == params.engine_id) { preset = &p; break; }

    // Parameter values → engine call: overrides, chop, stem mix (34.5-08).
    juce::AudioBuffer<float> out_buf;
    autoremix::params::RenderInfo info;
    try {
        // fmt is processor-owned and only used for createReaderFor(), which is
        // safe to call concurrently once formats are registered.
        // The cached analysis of the source (36-03): the structured engine
        // places slots and samples by its sections and cues.
        const auto track = cache.lookup(stems.source_hash);
        out_buf = autoremix::params::render_stems(std::move(native_stems), sr, preset, params, fmt,
                                                  track ? &*track : nullptr, user_cues, &info);
    } catch (const std::exception& e) {
        result.error_message = std::string("engine exception: ") + e.what();
        return result;
    }
    if (is_cancelled(cancel)) { result.error_message = "cancelled"; return result; }

    autoremix::dsp::wav::WavOptions wo;
    wo.format    = autoremix::dsp::wav::format_from_id(params.export_format);
    wo.markers   = std::move(info.markers);
    wo.tempo_bpm = info.tempo_bpm;
    wo.key       = info.key;
    if (!io::write_render(juce::File(out_path.string()), out_buf, sr, std::move(wo))) {
        result.error_message = "WAV write failed";
        return result;
    }
    result.success     = true;
    result.output_path = out_path;
    return result;
}

// ── Mashup ──────────────────────────────────────────────────────────────────

namespace detail_mashup {

namespace eng = autoremix::dsp::engines;

/** Stems at one rate and engine parameters for a mashup job; error set when
 *  it cannot run. The analyses are held here (the parameters point at them). */
struct Prepared {
    autoremix::dsp::separators::NativeStems a, b;
    double sr = 0.0;
    eng::MashupParams mp;
    std::shared_ptr<const autoremix::dsp::analysis::TrackAnalysis> an_a, an_b;
    std::string error;
};

inline std::unique_ptr<Prepared>
prepare(juce::AudioFormatManager& fmt, const autoremix::StemPaths& stems_a_paths,
        const autoremix::StemPaths& stems_b_paths, const autoremix::MashupParams& params,
        const CancelToken& cancel, const autoremix::session::AnalysisCache& cache)
{
    auto job = std::make_unique<Prepared>();
    double sr_b = 0.0;
    job->a = io::load_native_stems(fmt, stems_a_paths, job->sr);
    job->b = io::load_native_stems(fmt, stems_b_paths, sr_b);
    const double sr_a = job->sr;
    if (sr_a <= 0.0 || sr_b <= 0.0) { job->error = "Mashup needs both tracks' stems"; return job; }
    if (is_cancelled(cancel)) { job->error = "cancelled"; return job; }

    // The engine works at one rate: bring B to A's rate, which is also the
    // output rate (R-10).
    if (std::abs(sr_a - sr_b) > 0.5) {
        for (auto* b : { &job->b.vocals, &job->b.drums, &job->b.bass, &job->b.other })
            *b = autoremix::dsp::resample(*b, sr_b, sr_a);
        if (is_cancelled(cancel)) { job->error = "cancelled"; return job; }
    }

    auto& mp = job->mp;
    mp.stem_gains_a             = params.stem_gains_a;
    mp.stem_gains_b             = params.stem_gains_b;
    mp.has_target_bpm           = params.has_target_bpm;
    mp.target_bpm               = params.target_bpm;
    mp.target_key               = params.target_key;
    mp.bpm_modifier             = params.bpm_modifier;
    mp.master_pitch_offset_semi = params.master_pitch_offset_semi;
    mp.master_reverb_mix        = params.master_reverb_mix;
    mp.master_reverb_room       = params.master_reverb_room;
    mp.highpass_b_hz            = params.highpass_b_hz;
    mp.auto_tempo_ratio         = params.auto_tempo_ratio;
    mp.auto_key_shift           = params.auto_key_shift;
    mp.auto_gain_match          = params.auto_gain_match;
    // Cached analyses of the source files (36-01): the engine takes tempo and
    // key from them, and the auto match needs them.
    if (auto x = cache.lookup(stems_a_paths.source_hash))
        job->an_a = std::make_shared<const autoremix::dsp::analysis::TrackAnalysis>(std::move(*x));
    if (auto x = cache.lookup(stems_b_paths.source_hash))
        job->an_b = std::make_shared<const autoremix::dsp::analysis::TrackAnalysis>(std::move(*x));
    mp.analysis_a = job->an_a.get();
    mp.analysis_b = job->an_b.get();
    // Transition mode (36-02): B takes over from A on the analyses' bars.
    mp.mode            = params.mode;
    mp.transition_type = params.transition_type;
    mp.transition_bars = params.transition_bars;
    mp.crossfade_curve = params.crossfade_curve;
    mp.add_riser       = params.add_riser;
    // Arrangements (36-03) and phrase lock; user cues from the sources' sidecars.
    mp.arrangement     = params.arrangement;
    mp.phrase_lock     = params.phrase_lock;
    mp.preview         = params.preview;   // EX-06: the window ±8 bars only
    if (!params.file_a.empty()) mp.cues_a = load_user_cues(juce::File(juce::String(params.file_a.string())));
    if (!params.file_b.empty()) mp.cues_b = load_user_cues(juce::File(juce::String(params.file_b.string())));
    const bool arranged = !mp.arrangement.empty() && mp.arrangement != "none";
    if ((mp.mode == "transition" || arranged) && (!job->an_a || !job->an_b))
        job->error = "Analyse both tracks first";
    return job;
}

/** How a mashup render is written: format, markers, tempo, key. */
inline autoremix::dsp::wav::WavOptions
wav_options(const autoremix::MashupParams& params, eng::MashupResult& mr, const eng::MashupParams& mp)
{
    autoremix::dsp::wav::WavOptions wo;
    wo.format    = autoremix::dsp::wav::format_from_id(params.export_format);
    wo.markers   = std::move(mr.markers);
    wo.tempo_bpm = mr.target_bpm;
    wo.key       = autoremix::dsp::wav::shift_key(mr.target_key, (int) std::lround(mp.master_pitch_offset_semi));
    return wo;
}

} // namespace detail_mashup

inline autoremix::MashupResult
run_mashup(juce::AudioFormatManager& fmt,
           const autoremix::StemPaths& stems_a_paths,
           const autoremix::StemPaths& stems_b_paths,
           const autoremix::MashupParams& params,
           const CancelToken& cancel,
           autoremix::session::AnalysisCache cache = autoremix::session::AnalysisCache())
{
    // Final render R3, preview R2 (plan 37-03, TS-01).
    const autoremix::dsp::stretch::Scope quality(params.preview ? autoremix::dsp::stretch::Quality::fast
                                                                : autoremix::dsp::stretch::Quality::best);
    // B's vocal over A's music (36-04, SG-03): the tracks swap before the
    // engine, so the output follows B.
    if (params.swap_ab) {
        auto swapped = params;
        swapped.swap_ab = false;
        std::swap(swapped.file_a, swapped.file_b);
        auto r = run_mashup(fmt, stems_b_paths, stems_a_paths, swapped, cancel, cache);
        if (r.success)
            r.note = "B's vocal over A's music (tracks swapped)" + (r.note.empty() ? std::string() : "; " + r.note);
        return r;
    }

    autoremix::MashupResult result;
    namespace eng = autoremix::dsp::engines;
    auto job = detail_mashup::prepare(fmt, stems_a_paths, stems_b_paths, params, cancel, cache);
    if (!job->error.empty()) { result.error_message = job->error; return result; }
    const double sr_a = job->sr;
    const auto& mp = job->mp;

    try {
        auto mr = eng::mashup(job->a, job->b, sr_a, mp);
        if (mr.buffer.getNumSamples() == 0) {
            result.error_message = mr.note.empty() ? "Mashup produced empty buffer" : mr.note;
            return result;
        }
        if (is_cancelled(cancel)) { result.error_message = "cancelled"; return result; }

        const auto out_dir  = unique_job_dir("mashup", "mix");
        const auto out_name = juce::File(juce::String(params.file_a.string())).getFileNameWithoutExtension()
                            + "_x_"
                            + juce::File(juce::String(params.file_b.string())).getFileNameWithoutExtension()
                            + (params.preview ? "_preview.wav" : "_mashup.wav");
        const auto out_path = out_dir.getChildFile(out_name);
        if (!io::write_render(out_path, mr.buffer, sr_a, detail_mashup::wav_options(params, mr, mp))) {
            result.error_message = "Mashup WAV write failed";
            return result;
        }
        result.success     = true;
        result.output_path = out_path.getFullPathName().toStdString();
        result.target_bpm  = static_cast<float>(mr.target_bpm);
        result.target_key  = mr.target_key;
        result.length_sec  = static_cast<float>(mr.buffer.getNumSamples() / sr_a);
        result.note        = mr.note;
        result.preview_start_sec = static_cast<float>(mr.preview_start_sec);
    } catch (const std::exception& e) {
        result.error_message = std::string("mashup exception: ") + e.what();
    }
    return result;
}

// ── Stem export bundle (37-02, EX-01) ───────────────────────────────────────
//
// The mix is rendered with a render tape recording; each post-FX stem is the
// same render with the other stems silenced, replaying the tape (same tempo,
// beats, gates, seeds, loudness and output trim), with generators off; the
// "fx" render has every stem silent and generators on. Dry bundles carry the
// separated stems instead. All files go through stems::write_bundle.

using StemExportResult = autoremix::StemExportResult;

/** Called after each render or file of the export: (done, total). */
using StemProgress = std::function<void(int, int)>;

namespace detail_stems {

namespace sep = autoremix::dsp::separators;
inline constexpr const char* kStemNames[4] = { "vocals", "drums", "bass", "other" };

inline constexpr int kNone = -1;   // solo(): every stem silenced (the fx render)
inline constexpr int kAll  = -2;   // solo(): every stem kept (the mix render)

/** A copy of the stems with all but `keep` (0..3) silenced, or kNone / kAll. */
inline sep::NativeStems solo(const sep::NativeStems& in, int keep)
{
    sep::NativeStems s;
    const juce::AudioBuffer<float>* src[4] = { &in.vocals, &in.drums, &in.bass, &in.other };
    juce::AudioBuffer<float>* dst[4] = { &s.vocals, &s.drums, &s.bass, &s.other };
    for (int i = 0; i < 4; ++i) {
        dst[i]->makeCopyOf(*src[i]);
        if (keep != kAll && i != keep) dst[i]->clear();
    }
    return s;
}

inline juce::AudioBuffer<float> copy_of(const juce::AudioBuffer<float>& b)
{
    juce::AudioBuffer<float> c;
    c.makeCopyOf(b);
    return c;
}

/** Note for stems that went over full scale in a fixed-point format. */
inline void check_over(std::string& note, const std::string& name, const juce::AudioBuffer<float>& b,
                       autoremix::dsp::wav::Format f)
{
    if (f == autoremix::dsp::wav::Format::float32 || b.getNumSamples() == 0) return;
    if (b.getMagnitude(0, b.getNumSamples()) <= 1.0f) return;
    note += (note.empty() ? "" : "; ") + name + " peaks over 0 dBFS (choose 32-bit float to keep it)";
}

/** The renders of a post-FX bundle: the mix (recording), then one replay per
 *  part. `render(stems, a_keep, b_keep)` renders with only the given stems
 *  (-1 = none on that side); `parts` names them. Returns false if cancelled. */
struct Part { std::string name; int a_keep; int b_keep; bool additive; };

template <class RenderFn>
bool render_parts(RenderFn&& render, const std::vector<Part>& parts,
                  std::vector<autoremix::dsp::stems::NamedBuffer>& files, autoremix::dsp::tape::RenderTape& t,
                  const CancelToken& cancel, const StemProgress& progress, int done, int total,
                  std::string& note, autoremix::dsp::wav::Format format)
{
    namespace tape = autoremix::dsp::tape;
    int mismatch = 0;
    for (const auto& part : parts) {
        if (is_cancelled(cancel)) return false;
        t.replay(part.additive);
        juce::AudioBuffer<float> b;
        {
            tape::Scope scope(t);
            b = render(part.a_keep, part.b_keep);
        }
        mismatch += t.mismatch;
        check_over(note, part.name, b, format);
        files.push_back({ part.name, std::move(b) });
        if (progress) progress(++done, total);
    }
    if (mismatch > 0)
        note += (note.empty() ? "" : "; ") + std::string("stem renders took ") + std::to_string(mismatch)
              + " decisions of their own (may not add up to the mix exactly)";
    return true;
}

} // namespace detail_stems

inline StemExportResult
export_remix_stems(juce::AudioFormatManager& fmt,
                   const std::vector<autoremix::dsp::presets::NativeRemixPreset>& presets,
                   const autoremix::StemPaths& stems, const autoremix::RemixParams& params,
                   const juce::File& dest_parent, const juce::String& base_name, bool post_fx,
                   const CancelToken& cancel,
                   autoremix::session::AnalysisCache cache = autoremix::session::AnalysisCache(),
                   std::vector<autoremix::dsp::analysis::CuePoint> user_cues = {},
                   StemProgress progress = {})
{
    namespace tape = autoremix::dsp::tape;
    using autoremix::dsp::stems::NamedBuffer;
    // The mix and stem renders stretch with R3, like the plain render (TS-01).
    const autoremix::dsp::stretch::Scope quality(autoremix::dsp::stretch::Quality::best);
    StemExportResult result;
    if (is_cancelled(cancel)) { result.error_message = "cancelled"; return result; }
    double sr = 0.0;
    const auto native = io::load_native_stems(fmt, stems, sr);
    if (sr <= 0.0) { result.error_message = "Could not read stems"; return result; }

    const autoremix::dsp::presets::NativeRemixPreset* preset = nullptr;
    for (auto& p : presets)
        if (p.id == params.engine_id) { preset = &p; break; }
    const auto track = cache.lookup(stems.source_hash);

    const int total = (post_fx ? 6 : 1) + 1;   // renders + the write
    int done = 0;
    std::vector<NamedBuffer> files;
    autoremix::params::RenderInfo info;
    tape::RenderTape t;
    const auto format = autoremix::dsp::wav::format_from_id(params.export_format);
    try {
        auto render = [&](const autoremix::dsp::separators::NativeStems& in, autoremix::params::RenderInfo* inf) {
            auto out = autoremix::params::render_stems(detail_stems::solo(in, detail_stems::kAll), sr, preset, params, fmt,
                                                       track ? &*track : nullptr, user_cues, inf);
            autoremix::dsp::output::finish_output(out);
            return out;
        };
        {
            tape::Scope scope(t);
            files.push_back({ "mix", render(native, &info) });
        }
        if (progress) progress(++done, total);

        if (post_fx) {
            std::vector<detail_stems::Part> parts;
            for (int k = 0; k < 4; ++k) parts.push_back({ detail_stems::kStemNames[k], k, -1, false });
            parts.push_back({ "fx", -1, -1, true });
            auto solo_render = [&](int keep, int) { return render(detail_stems::solo(native, keep), nullptr); };
            if (!detail_stems::render_parts(solo_render, parts, files, t, cancel, progress, done, total,
                                            result.note, format)) {
                result.error_message = "cancelled";
                return result;
            }
            done += (int) parts.size();
        } else {
            for (int k = 0; k < 4; ++k) {
                const juce::AudioBuffer<float>* src[4] = { &native.vocals, &native.drums, &native.bass, &native.other };
                files.push_back({ detail_stems::kStemNames[k], detail_stems::copy_of(*src[k]) });
            }
        }
    } catch (const std::exception& e) {
        result.error_message = std::string("engine exception: ") + e.what();
        return result;
    }
    if (is_cancelled(cancel)) { result.error_message = "cancelled"; return result; }

    autoremix::dsp::wav::WavOptions wo;
    wo.format    = format;
    wo.markers   = post_fx ? info.markers : std::vector<autoremix::dsp::wav::Marker>{};
    wo.tempo_bpm = info.tempo_bpm;
    wo.key       = info.key;
    // A dry bundle is on the source's timeline: the mix keeps its own markers
    // only when it shares that timeline, so a dry bundle gets none.
    auto bundle = autoremix::dsp::stems::write_bundle(dest_parent, base_name, std::move(files), sr, wo);
    if (!bundle.ok) { result.error_message = bundle.error; return result; }
    if (progress) progress(total, total);
    result.success = true;
    result.folder  = bundle.folder;
    result.files   = std::move(bundle.files);
    return result;
}

inline StemExportResult
export_mashup_stems(juce::AudioFormatManager& fmt,
                    const autoremix::StemPaths& stems_a_paths, const autoremix::StemPaths& stems_b_paths,
                    const autoremix::MashupParams& params_in, const juce::File& dest_parent,
                    const juce::String& base_name, bool post_fx, const CancelToken& cancel,
                    autoremix::session::AnalysisCache cache = autoremix::session::AnalysisCache(),
                    StemProgress progress = {})
{
    namespace tape = autoremix::dsp::tape;
    namespace eng  = autoremix::dsp::engines;
    // The mix and stem renders stretch with R3, like the plain render (TS-01).
    const autoremix::dsp::stretch::Scope quality(autoremix::dsp::stretch::Quality::best);
    using autoremix::dsp::stems::NamedBuffer;
    StemExportResult result;
    if (is_cancelled(cancel)) { result.error_message = "cancelled"; return result; }

    // B's vocal over A's music (SG-03) swaps the tracks before the engine; the
    // files keep the names of the tracks as the user loaded them.
    auto params = params_in;
    const bool swapped = params.swap_ab;
    if (swapped) { params.swap_ab = false; std::swap(params.file_a, params.file_b); }
    auto job = detail_mashup::prepare(fmt, swapped ? stems_b_paths : stems_a_paths,
                                      swapped ? stems_a_paths : stems_b_paths, params, cancel, cache);
    if (!job->error.empty()) { result.error_message = job->error; return result; }
    const char* name_a = swapped ? "B" : "A";
    const char* name_b = swapped ? "A" : "B";

    const int total = (post_fx ? 10 : 1) + 1;
    int done = 0;
    std::vector<NamedBuffer> files;
    autoremix::dsp::wav::WavOptions wo;
    tape::RenderTape t;
    const auto format = autoremix::dsp::wav::format_from_id(params.export_format);
    try {
        auto render = [&](int a_keep, int b_keep, eng::MashupResult* keep_result) {
            auto mr = eng::mashup(a_keep == detail_stems::kAll ? job->a : detail_stems::solo(job->a, a_keep),
                                  b_keep == detail_stems::kAll ? job->b : detail_stems::solo(job->b, b_keep), job->sr, job->mp);
            autoremix::dsp::output::finish_output(mr.buffer);
            auto out = std::move(mr.buffer);
            if (keep_result) *keep_result = std::move(mr);
            return out;
        };
        {
            tape::Scope scope(t);
            eng::MashupResult mr;
            auto mix = render(detail_stems::kAll, detail_stems::kAll, &mr);
            if (mix.getNumSamples() == 0) {
                result.error_message = mr.note.empty() ? "Mashup produced empty buffer" : mr.note;
                return result;
            }
            wo = detail_mashup::wav_options(params, mr, job->mp);
            files.push_back({ "mix", std::move(mix) });
        }
        if (progress) progress(++done, total);

        if (post_fx) {
            std::vector<detail_stems::Part> parts;
            for (int side = 0; side < 2; ++side)
                for (int k = 0; k < 4; ++k)
                    parts.push_back({ std::string(side == 0 ? name_a : name_b) + " " + detail_stems::kStemNames[k],
                                      side == 0 ? k : -1, side == 1 ? k : -1, false });
            // Same file order for a swapped mashup: A's stems first.
            if (swapped) std::rotate(parts.begin(), parts.begin() + 4, parts.end());
            parts.push_back({ "fx", -1, -1, true });
            auto part_render = [&](int a_keep, int b_keep) { return render(a_keep, b_keep, nullptr); };
            if (!detail_stems::render_parts(part_render, parts, files, t, cancel, progress, done, total,
                                            result.note, format)) {
                result.error_message = "cancelled";
                return result;
            }
        } else {
            // Dry: each track's separated stems on its own timeline.
            for (int side = 0; side < 2; ++side) {
                const bool is_a = (side == 0) != swapped;   // internal track for the user's A / B
                const auto& st = is_a ? job->a : job->b;
                const juce::AudioBuffer<float>* src[4] = { &st.vocals, &st.drums, &st.bass, &st.other };
                for (int k = 0; k < 4; ++k)
                    files.push_back({ std::string(side == 0 ? "A " : "B ") + detail_stems::kStemNames[k],
                                      detail_stems::copy_of(*src[k]) });
            }
            wo.markers.clear();   // the stems are on the sources' timelines
        }
    } catch (const std::exception& e) {
        result.error_message = std::string("mashup exception: ") + e.what();
        return result;
    }
    if (is_cancelled(cancel)) { result.error_message = "cancelled"; return result; }

    auto bundle = autoremix::dsp::stems::write_bundle(dest_parent, base_name, std::move(files), job->sr, wo);
    if (!bundle.ok) { result.error_message = bundle.error; return result; }
    if (progress) progress(total, total);
    result.success = true;
    result.folder  = bundle.folder;
    result.files   = std::move(bundle.files);
    return result;
}

} // namespace autoremix::jobs
