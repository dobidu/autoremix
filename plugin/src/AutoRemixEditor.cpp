#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "ScreenContext.h"
#include "ScreenBase.h"
#include "ScreenEmpty.h"
#include "ScreenSeparating.h"
#include "ScreenStemsReady.h"
#include "ScreenModeParams.h"
#include "ScreenRender.h"
#include "ScreenMashup.h"
#include "dsp/NativeAnalysis.h"
#include "dsp/NativeAlgorithmicSeparator.h"
#include "dsp/NativeDemucsSeparator.h"
#include "dsp/NativeRemixEngines.h"
#include "dsp/NativeEffectChainEngine.h"
#include "dsp/NativeStructuredRemixEngine.h"
#include "dsp/NativeMashupEngine.h"
#include "dsp/NativePresetTypes.h"
#include "dsp/NativePresetLoaders.h"
#include "dsp/NativePresetWriter.h"
#include "params/ParamLayout.h"
#include "params/ParamOverrides.h"
#include "dsp/ModelDownloader.h"
#include "jobs/JobRunner.h"
#include "jobs/NativeJobs.h"
#include "session/SessionState.h"
#include "session/StemCache.h"
#include <filesystem>
#include <algorithm>
#include <unordered_map>

namespace {
/** The user-placed cues of a list (structured-style anchors, 36-03). */
std::vector<autoremix::dsp::analysis::CuePoint> user_cues(const std::vector<autoremix::dsp::analysis::CuePoint>& all)
{
    std::vector<autoremix::dsp::analysis::CuePoint> out;
    for (const auto& c : all)
        if (c.source != "auto") out.push_back(c);
    return out;
}

static const juce::StringArray kAudioExts {
    ".wav", ".aif", ".aiff", ".mp3", ".flac", ".ogg", ".m4a"
};

// ── Native ↔ editor type adapters ────────────────────────────────────────────
using NRP = autoremix::dsp::presets::NativeRemixPreset;
using NMP = autoremix::dsp::presets::NativeMashupPreset;

static autoremix::PresetInfo
to_preset_info(const NRP& n)
{
    autoremix::PresetInfo p;
    p.id   = n.id;
    p.name = n.name;
    p.default_params.tempo_factor       = n.params.tempo_factor;
    p.default_params.pitch_shift_semi   = n.params.pitch_shift_semi;
    p.default_params.reverb_mix         = n.params.reverb_mix;
    p.default_params.chop_interval_ms   = n.params.chop_interval_ms;
    p.default_params.bass_boost_db      = n.params.bass_boost_db;
    p.default_params.drums_tempo_factor = n.params.drums_tempo_factor;
    p.default_params.engine_id          = n.engine;
    p.default_params.separator_id       = "algorithmic";
    p.default_params.vocals_gain        = n.stem_mix.vocals;
    p.default_params.drums_gain         = n.stem_mix.drums;
    p.default_params.bass_gain          = n.stem_mix.bass;
    p.default_params.other_gain         = n.stem_mix.other;
    return p;
}

static autoremix::MashupPresetInfo
to_mashup_info(const NMP& n)
{
    autoremix::MashupPresetInfo m;
    m.id                          = n.id;
    m.name                        = n.name;
    m.description                 = n.description;
    m.stem_gains_a                = n.stem_gains_a;
    m.stem_gains_b                = n.stem_gains_b;
    m.target_bpm_mode             = n.target_bpm_mode;
    m.target_bpm_absolute         = static_cast<float>(n.target_bpm_absolute);
    m.target_key_mode             = n.target_key_mode;
    m.target_key_absolute         = n.target_key_absolute;
    m.bpm_modifier                = n.bpm_modifier;
    m.master_pitch_offset_semi    = n.master_pitch_offset_semi;
    m.master_reverb_mix           = n.master_reverb_mix;
    m.master_reverb_room          = n.master_reverb_room;
    m.highpass_b_hz               = n.highpass_b_hz;
    return m;
}

} // namespace

//==============================================================================
AutoRemixAudioProcessorEditor::AutoRemixAudioProcessorEditor(AutoRemixAudioProcessor& p)
    : AudioProcessorEditor(&p), audioProcessor(p)
{
    setLookAndFeel(&laf_);
    juce::Component::setSize(960, 600);
    drawAndConfigComponents();
    setWantsKeyboardFocus(true);       // undo / redo shortcuts
    addMouseListener(this, true);      // every click on a control starts an undo step

    ctx_.jobs     = &audioProcessor.getJobRunner();
    ctx_.params   = &audioProcessor.getValueTreeState();
    ctx_.undo     = &audioProcessor.getUndoManager();
    ctx_.select_preset  = [this](int idx) { selectPreset(idx, true); };
    ctx_.save_preset    = [this](const juce::String& name, std::function<void(juce::String)> done) {
        const auto error = saveUserPreset(name);
        if (done) done(error);
    };
    ctx_.tempo_detected = [this](float, float bpm) { onTempoDetected(bpm); };
    ctx_.navigate = [this](ScreenId id) { navigateTo(id); };
    ctx_.session_changed = [this] { syncSession(); };
    // Callable from any thread; the post only runs while this editor is alive (R-01).
    ctx_.set_status = [this, alive = autoremix::jobs::Receiver(alive_)](const juce::String& msg) {
        autoremix::jobs::post_guarded(alive, [this, msg] {
            status_lbl.setText(msg, juce::dontSendNotification);
        });
    };

    ctx_.play_preview = [this](const juce::File& f) {
        audioProcessor.stopPreview();
        audioProcessor.loadPreviewFile(f);
        audioProcessor.togglePreview();
    };
    ctx_.stop_preview        = [this] { audioProcessor.stopPreview(); };
    ctx_.is_preview_playing  = [this] { return audioProcessor.isPreviewPlaying(); };
    ctx_.play_stem           = [this](int idx, const juce::File& f) { audioProcessor.playStem(idx, f); };
    ctx_.stop_stem           = [this](int idx) { audioProcessor.stopStem(idx); };
    ctx_.is_stem_playing     = [this](int idx) { return audioProcessor.isStemPlaying(idx); };
    ctx_.stop_all_stems      = [this] { audioProcessor.stopAllStems(); };
    ctx_.get_preview_position = [this] { return audioProcessor.getPreviewPosition(); };
    ctx_.get_stem_position    = [this](int idx) { return audioProcessor.getStemPosition(idx); };
    ctx_.seek_stem            = [this](int idx, double ratio) { audioProcessor.seekStem(idx, ratio); };
    ctx_.seek_preview         = [this](double ratio) { audioProcessor.seekPreview(ratio); };

    ctx_.run_mashup = [this](autoremix::MashupParams params,
                             std::function<void(autoremix::MashupResult)> on_complete) {
        // Snapshot inputs on the message thread (R-38); the job owns copies only.
        auto work = [fmt = &audioProcessor.getFormatManager(), a = ctx_.stems, b = ctx_.stems_b,
                     params = std::move(params)](const autoremix::jobs::CancelToken& token) {
            return autoremix::jobs::run_mashup(*fmt, a, b, params, token);
        };
        auto done = [on_complete = std::move(on_complete)](autoremix::MashupResult r, bool cancelled) {
            if (cancelled) r.error_message = "cancelled";
            if (on_complete) on_complete(std::move(r));   // caller guards its own lifetime
        };
        trackJob(ctx_.jobs->submit<autoremix::MashupResult>(alive_, std::move(work), std::move(done)));
    };

    ctx_.start_mashup_flow = [this] { startMashupFlow(); };

    // Stem export of the shown render (37-02, EX-01). Inputs are snapshotted
    // here on the message thread; the job owns copies only (R-38).
    ctx_.export_stems = [this](juce::File dest, bool post_fx, std::function<void(int, int)> progress,
                               std::function<void(autoremix::StemExportResult)> on_done) -> autoremix::jobs::CancelToken {
        const bool mashup = ctx_.render_is_mashup;
        if ((mashup && !ctx_.shown_mashup_params) || (!mashup && !ctx_.shown_remix_params)) {
            autoremix::StemExportResult r;
            r.error_message = "render again to export its stems";
            if (on_done) on_done(std::move(r));
            return {};
        }
        const auto base = juce::File(ctx_.output_path).getFileNameWithoutExtension();
        // Worker → message thread, only while the editor lives.
        auto report = [alive = alive_, progress = std::move(progress)](int d, int t) {
            if (progress) autoremix::jobs::post_guarded(alive, [progress, d, t] { progress(d, t); });
        };
        auto done = [on_done = std::move(on_done)](autoremix::StemExportResult r, bool cancelled) {
            // A cancel that came after the folder was written changes nothing.
            if (cancelled && !r.success) r.error_message = "cancelled";
            if (on_done) on_done(std::move(r));
        };
        std::function<autoremix::StemExportResult(const autoremix::jobs::CancelToken&)> work;
        if (mashup) {
            work = [fmt = &audioProcessor.getFormatManager(), a = ctx_.stems, b = ctx_.stems_b,
                    params = *ctx_.shown_mashup_params, dest, base, post_fx, report]
                   (const autoremix::jobs::CancelToken& token) {
                return autoremix::jobs::export_mashup_stems(*fmt, a, b, params, dest, base, post_fx, token,
                                                            autoremix::session::AnalysisCache(), report);
            };
        } else {
            work = [fmt = &audioProcessor.getFormatManager(), presets = native_remix_presets_,
                    cues = user_cues(ctx_.cue_points), stems = ctx_.stems,
                    params = *ctx_.shown_remix_params, dest, base, post_fx, report]
                   (const autoremix::jobs::CancelToken& token) {
                return autoremix::jobs::export_remix_stems(*fmt, presets, stems, params, dest, base, post_fx, token,
                                                           autoremix::session::AnalysisCache(), cues, report);
            };
        }
        auto token = ctx_.jobs->submit<autoremix::StemExportResult>(alive_, std::move(work), std::move(done));
        trackJob(token);
        return token;
    };

    // ── Native registries (synchronous; presets are embedded BinaryData) ─────
    {
        auto native_mashup = autoremix::dsp::presets::load_mashup_presets();
        reloadRemixPresets();

        ctx_.mashup_presets.clear();
        ctx_.mashup_presets.reserve(native_mashup.size());
        for (auto& nm : native_mashup) ctx_.mashup_presets.push_back(to_mashup_info(nm));

        separators_ = {
            { "algorithmic", "Fast split (FFT)" },
            { "demucs",      "Demucs ML (higher quality)" },
        };
        ctx_.separators = separators_;


        // The processor's state names the preset its values came from; a new
        // instance starts on the first preset's values (not an undo step).
        const auto stored = audioProcessor.getValueTreeState().state
                                .getProperty(autoremix::params::kPresetIdProperty).toString().toStdString();
        const int found = presetIndex(stored);
        if (found >= 0) ctx_.selected_preset_idx = found;
        else if (!presets_.empty()) selectPreset(0, false);
    }

    restoreSession();
}

AutoRemixAudioProcessorEditor::~AutoRemixAudioProcessorEditor()
{
    syncSession();   // the window may close with changes not yet copied
    // The host may close the window mid-job: stop what this editor started.
    // Completions are already guarded by alive_, which dies with the editor.
    // Screens cancel their own jobs in their destructors.
    for (auto& t : jobs_started_) if (t) t->store(true);
    setLookAndFeel(nullptr);
}

void AutoRemixAudioProcessorEditor::trackJob(autoremix::jobs::CancelToken t)
{
    jobs_started_.erase(std::remove_if(jobs_started_.begin(), jobs_started_.end(),
                                       [](const autoremix::jobs::CancelToken& x) { return x.use_count() <= 1; }),
                        jobs_started_.end());
    jobs_started_.push_back(std::move(t));
}

autoremix::jobs::JobEvents AutoRemixAudioProcessorEditor::makeJobEvents()
{
    using autoremix::jobs::ModelEvent;
    autoremix::jobs::Receiver alive = alive_;
    autoremix::jobs::JobEvents ev;
    ev.status = [this, alive](const juce::String& msg) {
        autoremix::jobs::post_guarded(alive, [this, msg] {
            status_lbl.setText(msg, juce::dontSendNotification);
        });
    };
    ev.model = [this, alive](ModelEvent e) {
        autoremix::jobs::post_guarded(alive, [this, e] {
            switch (e) {
                case ModelEvent::checking:    health_dot_.setState(ModelStatusDot::State::checking);    break;
                case ModelEvent::downloading: health_dot_.setState(ModelStatusDot::State::downloading); break;
                case ModelEvent::cached:      health_dot_.setState(ModelStatusDot::State::cached);      break;
                case ModelEvent::error:       health_dot_.setState(ModelStatusDot::State::error);       break;
                case ModelEvent::gpu_active:  health_dot_.setState(ModelStatusDot::State::gpu_active);  break;
            }
        });
    };
    return ev;
}

//==============================================================================
void AutoRemixAudioProcessorEditor::loadFile()
{
#if defined(_WIN32) || defined(__APPLE__)
    constexpr bool useNativeDialog = true;
#else
    constexpr bool useNativeDialog = false;
#endif
    chooser_ = std::make_unique<juce::FileChooser>(
        "Load audio file...",
        juce::File::getSpecialLocation(juce::File::userHomeDirectory),
        "*.wav;*.aif;*.aiff;*.mp3;*.flac",
        useNativeDialog);

    chooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& fc) {
            auto results = fc.getResults();
            if (!results.isEmpty()) {
                auto f = results[0];
                ctx_.file_path = f.getFullPathName();
                if (auto* se = dynamic_cast<ScreenEmpty*>(screen_.get()))
                    se->fileWasSelected(f);
            }
        });
}

void AutoRemixAudioProcessorEditor::startMashupFlow()
{
#if defined(_WIN32) || defined(__APPLE__)
    constexpr bool useNativeDialog = true;
#else
    constexpr bool useNativeDialog = false;
#endif
    chooser_ = std::make_unique<juce::FileChooser>(
        "Load track B for mashup...",
        juce::File::getSpecialLocation(juce::File::userHomeDirectory),
        "*.wav;*.aif;*.aiff;*.mp3;*.flac;*.ogg;*.m4a",
        useNativeDialog);

    chooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& fc) {
            auto results = fc.getResults();
            if (results.isEmpty()) return;
            auto f = results[0];
            if (!f.existsAsFile()) return;

            const juce::String b_path_str = f.getFullPathName();
            ctx_.file_path_b = b_path_str;
            if (ctx_.set_status) ctx_.set_status("Track B: analyzing...");

            using Outcome = autoremix::jobs::CachedAnalysis;
            auto work = [fmt = &audioProcessor.getFormatManager(), b_path_str]
                        (const autoremix::jobs::CancelToken& token) {
                return autoremix::jobs::analyze_track_cached(*fmt, b_path_str, token);
            };
            auto done = [this](Outcome o, bool cancelled) {   // guarded by alive_
                if (cancelled) return;
                const auto fa = o.analysis ? autoremix::dsp::analysis::to_file_analysis(*o.analysis)
                                           : autoremix::FileAnalysis {};
                if (fa.bpm > 0.0f) ctx_.detected_bpm_b = fa.bpm;
                ctx_.detected_key_b = juce::String(fa.key);
                ctx_.analysis_b = o.analysis;
                ctx_.stamp_b = o.stamp;
                ctx_.stems_b = {};
                ctx_.mashup_mode_separating = true;
                if (ctx_.navigate) ctx_.navigate(ScreenId::Separating);
            };
            trackJob(ctx_.jobs->submit<Outcome>(alive_, std::move(work), std::move(done)));
        });
}

bool AutoRemixAudioProcessorEditor::isInterestedInFileDrag(const juce::StringArray& files)
{
    if (files.isEmpty()) return false;
    return kAudioExts.contains(juce::File(files[0]).getFileExtension().toLowerCase());
}

void AutoRemixAudioProcessorEditor::filesDropped(const juce::StringArray& files, int, int)
{
    if (files.isEmpty()) return;
    juce::File f(files[0]);
    if (!f.existsAsFile()) return;
    if (!kAudioExts.contains(f.getFileExtension().toLowerCase())) return;

    ctx_.file_path = f.getFullPathName();
    if (auto* se = dynamic_cast<ScreenEmpty*>(screen_.get()))
        se->fileWasSelected(f);
}

void AutoRemixAudioProcessorEditor::drawAndConfigComponents()
{
    // ── Header: title
    addAndMakeVisible(title_lbl);
    title_lbl.setText("AutoRemix", juce::dontSendNotification);
    title_lbl.setFont(AR::font(AR::FontRole::header));
    title_lbl.setColour(juce::Label::textColourId, juce::Colour(AR::FG));
    title_lbl.setBounds(16, 4, 150, 40);

    // ── Header: model status label + dot ─────────────────────────────────────
    addAndMakeVisible(sidecar_lbl_);
    sidecar_lbl_.setText("MODEL", juce::dontSendNotification);
    sidecar_lbl_.setFont(AR::font(AR::FontRole::section_label));
    sidecar_lbl_.setColour(juce::Label::textColourId, juce::Colour(AR::COMMENT));
    sidecar_lbl_.setJustificationType(juce::Justification::centredRight);
    sidecar_lbl_.setBounds(getWidth() - 92, 12, 60, 24);
    sidecar_lbl_.setTooltip("Demucs ONNX model: green = cached, "
                            "amber = downloading, red = missing");

    addAndMakeVisible(health_dot_);
    health_dot_.setBounds(getWidth() - 24, 20, 8, 8);
    health_dot_.setTooltip("Demucs ONNX model: green = cached, "
                           "amber = downloading, red = missing");

    // ── Footer: status label
    addAndMakeVisible(status_lbl);
    status_lbl.setText("Ready", juce::dontSendNotification);
    status_lbl.setFont(AR::font(AR::FontRole::status));
    status_lbl.setJustificationType(juce::Justification::centredLeft);
    status_lbl.setColour(juce::Label::textColourId, juce::Colour(AR::FG));
    status_lbl.setBounds(16, getHeight() - 28, getWidth() - 32, 24);
}

//==============================================================================
int AutoRemixAudioProcessorEditor::presetIndex(const std::string& id) const
{
    for (size_t i = 0; i < presets_.size(); ++i)
        if (presets_[i].id == id) return (int) i;
    return -1;
}

void AutoRemixAudioProcessorEditor::reloadRemixPresets()
{
    native_remix_presets_ = autoremix::dsp::presets::load_remix_presets();
    presets_.clear();
    presets_.reserve(native_remix_presets_.size());
    for (auto& nr : native_remix_presets_) presets_.push_back(to_preset_info(nr));
    ctx_.presets = presets_;
}

void AutoRemixAudioProcessorEditor::selectPreset(int idx, bool undoable)
{
    if (idx < 0 || (size_t) idx >= native_remix_presets_.size()) return;
    namespace P = autoremix::params;
    auto& apvts = audioProcessor.getValueTreeState();
    const auto& preset = native_remix_presets_[(size_t) idx];
    ctx_.selected_preset_idx = idx;
    chop_derived_bpm_ = ctx_.detected_bpm;

    if (undoable) audioProcessor.getUndoManager().beginNewTransaction("Preset " + juce::String(preset.name));
    P::apply_remix_values(apvts, P::params_from_preset(preset, ctx_.detected_bpm), undoable);
    apvts.state.setProperty(P::kPresetIdProperty, juce::String(preset.id), nullptr);
}

void AutoRemixAudioProcessorEditor::onTempoDetected(float bpm)
{
    // A Fixed chop length still at the preset's value follows the new tempo,
    // so the preset's own interval in ms is kept (R-15).
    namespace P = autoremix::params;
    const int idx = ctx_.selected_preset_idx;
    if (idx < 0 || (size_t) idx >= native_remix_presets_.size()) return;
    auto& apvts = audioProcessor.getValueTreeState();
    const auto& base = native_remix_presets_[(size_t) idx].baseline;
    const auto now = P::snapshot_remix(apvts);
    if (now.chop_mode == (int) P::ChopMode::Fixed && base.chop_interval_ms > 0.0f) {
        const float was = P::chop_beats_from_ms(base.chop_interval_ms, chop_derived_bpm_, base.tempo_factor);
        if (std::abs(now.chop_beats - was) < 1e-4f)
            P::set_plain_no_undo(apvts, P::id::chop_beats,
                                 P::chop_beats_from_ms(base.chop_interval_ms, bpm, base.tempo_factor));
    }
    chop_derived_bpm_ = bpm;
}

juce::String AutoRemixAudioProcessorEditor::saveUserPreset(const juce::String& name)
{
    namespace pre = autoremix::dsp::presets;
    const int idx = ctx_.selected_preset_idx;
    if (idx < 0 || (size_t) idx >= native_remix_presets_.size()) return "no preset selected";

    auto p = autoremix::params::snapshot_remix(audioProcessor.getValueTreeState());
    p.detected_bpm = ctx_.detected_bpm;
    const auto id = pre::unique_preset_id(name.toStdString(), native_remix_presets_);
    const auto r  = pre::write_user_preset(native_remix_presets_[(size_t) idx], p, name.toStdString(), id,
                                           pre::user_remix_dir());
    if (r.failed()) return r.getErrorMessage();

    reloadRemixPresets();
    const int found = presetIndex(id);
    if (found >= 0) {
        ctx_.selected_preset_idx = found;
        audioProcessor.getValueTreeState().state.setProperty(autoremix::params::kPresetIdProperty,
                                                             juce::String(id), nullptr);
    }
    return {};
}

bool AutoRemixAudioProcessorEditor::keyPressed(const juce::KeyPress& key)
{
    auto& undo = audioProcessor.getUndoManager();
    const auto mods = key.getModifiers();
    if (!mods.isCommandDown()) return false;
    const int code = key.getKeyCode();
    if ((code == 'Z' || code == 'z') && !mods.isShiftDown()) { undo.beginNewTransaction(); return undo.undo(); }
    if ((code == 'Z' || code == 'z') || code == 'Y' || code == 'y') { undo.beginNewTransaction(); return undo.redo(); }
    return false;
}

void AutoRemixAudioProcessorEditor::mouseDown(const juce::MouseEvent&)
{
    // Each click or drag on a control is its own undo step.
    audioProcessor.getUndoManager().beginNewTransaction();
}

//==============================================================================
void AutoRemixAudioProcessorEditor::navigateTo(ScreenId id, bool animate)
{
    jassert(juce::MessageManager::getInstance()->isThisTheMessageThread());
    if (screen_) {
        screen_->onExit();
        removeChildComponent(screen_.get());
        screen_.reset();
    }
    current_screen_ = id;
    syncSession();
    installScreen(id, animate);
}

//==============================================================================
// Session (plan 34.5-09)

namespace {

autoremix::session::TrackSession track_from(const juce::String& path, const autoremix::session::FileStamp& stamp,
                                            float bpm, const juce::String& key, const autoremix::StemPaths& stems)
{
    autoremix::session::TrackSession t;
    if (path.isEmpty()) return t;
    t.path  = path.toStdString();
    t.stamp = stamp;
    t.bpm   = bpm;
    t.key   = key.toStdString();
    if (stems.valid) {
        t.separator_id = stems.separator_id;
        t.stems_dir    = stems.vocals.parent_path().string();
    }
    return t;
}

autoremix::StemPaths stems_for(const autoremix::session::TrackSession& t)
{
    namespace S = autoremix::session;
    if (!t.stems_dir.empty()) {
        auto p = S::stems_in(juce::File(t.stems_dir));
        if (p.valid) {
            p.source_hash  = t.stamp.sha256;
            p.separator_id = t.separator_id;
            return p;
        }
    }
    if (auto hit = S::StemCache().lookup(t.stamp.sha256, t.separator_id)) return *hit;
    return {};
}

} // namespace

void AutoRemixAudioProcessorEditor::syncSession()
{
    if (!session_ready_) return;
    namespace S = autoremix::session;
    S::Session s;
    s.a = track_from(ctx_.file_path, ctx_.stamp, ctx_.detected_bpm, ctx_.detected_key, ctx_.stems);
    if (ctx_.file_path_b.isNotEmpty() && ctx_.stems_b.valid)
        s.b = track_from(ctx_.file_path_b, ctx_.stamp_b, ctx_.detected_bpm_b, ctx_.detected_key_b, ctx_.stems_b);
    s.output_path      = ctx_.output_path.toStdString();
    s.output_is_mashup = ctx_.render_is_mashup && !s.output_path.empty();
    if (s.a.empty()) s = {};
    audioProcessor.setSession(std::move(s));
}

void AutoRemixAudioProcessorEditor::restoreSession()
{
    namespace S = autoremix::session;
    auto s = audioProcessor.getSession();
    if (s.a.empty()) {
        session_ready_ = true;
        navigateTo(ScreenId::Empty, false);
        return;
    }
    const juce::File src(s.a.path);
    if (!src.existsAsFile()) { showRelink(s); return; }

    // Same size and time as when it was hashed: the same content.
    const auto quick = S::quick_stamp(src);
    if (s.a.stamp.known() && quick.size == s.a.stamp.size && quick.mtime_ms == s.a.stamp.mtime_ms) {
        applyRestore(s);
        return;
    }
    // Otherwise hash it again, off the message thread.
    navigateTo(ScreenId::Empty, false);
    status_lbl.setText("Checking " + src.getFileName() + "...", juce::dontSendNotification);
    auto work = [path = s.a.path](const autoremix::jobs::CancelToken& token) {
        return S::stamp_file(juce::File(path), [&token] { return autoremix::jobs::is_cancelled(token); });
    };
    auto done = [this, s](S::FileStamp now, bool cancelled) mutable {
        if (cancelled) return;
        if (now.known() && now.sha256 == s.a.stamp.sha256) {
            s.a.stamp = now;
            applyRestore(std::move(s));
        } else {
            loadAsNewFile(juce::String(s.a.path), "Source file changed: analysing it again");
        }
    };
    trackJob(ctx_.jobs->submit<S::FileStamp>(alive_, std::move(work), std::move(done)));
}

void AutoRemixAudioProcessorEditor::applyRestore(autoremix::session::Session s)
{
    namespace S = autoremix::session;
    relink_pending_ = false;
    relink_panel_.reset();

    ctx_.file_path    = juce::String(s.a.path);
    ctx_.stamp        = s.a.stamp;
    ctx_.detected_bpm = s.a.bpm;
    ctx_.detected_key = juce::String(s.a.key);
    ctx_.stems        = stems_for(s.a);
    for (int i = 0; i < (int) separators_.size(); ++i)
        if (separators_[(size_t) i].id == s.a.separator_id) {
            ctx_.selected_separator_idx = i;
        }

    const bool has_b = !s.b.empty() && juce::File(s.b.path).existsAsFile();
    ctx_.file_path_b    = has_b ? juce::String(s.b.path) : juce::String();
    ctx_.stamp_b        = has_b ? s.b.stamp : S::FileStamp {};
    ctx_.detected_bpm_b = has_b ? s.b.bpm : 120.0f;
    ctx_.detected_key_b = has_b ? juce::String(s.b.key) : juce::String();
    ctx_.stems_b        = has_b ? stems_for(s.b) : autoremix::StemPaths {};

    S::RestoreFacts f;
    f.has_file      = true;
    f.file_exists   = true;
    f.file_same     = true;
    f.stems_valid   = ctx_.stems.valid;
    f.output_exists = !s.output_path.empty() && juce::File(s.output_path).existsAsFile();
    f.output_mashup = s.output_is_mashup;
    f.b_stems_valid = ctx_.stems_b.valid;

    ctx_.output_path      = {};
    ctx_.render_is_mashup = false;
    session_ready_ = true;
    switch (S::restore_target(f)) {
        case S::RestoreTarget::RemixDone:
            ctx_.output_path     = juce::String(s.output_path);
            ctx_.render_restored = true;
            navigateTo(ScreenId::Render, false);
            break;
        case S::RestoreTarget::MashupDone:
            ctx_.output_path        = juce::String(s.output_path);
            ctx_.mashup_output_path = ctx_.output_path;
            ctx_.render_is_mashup   = true;
            navigateTo(ScreenId::Render, false);
            break;
        case S::RestoreTarget::StemsReady:
            navigateTo(ScreenId::StemsReady, false);
            break;
        default:                                   // FileLoaded
            navigateTo(ScreenId::Empty, false);
            break;
    }
    status_lbl.setText("Session restored: " + juce::File(ctx_.file_path).getFileName(),
                       juce::dontSendNotification);
    restoreAnalysis(s);
}

// The analysis is not part of the session: it comes back from the analysis
// cache by content hash, or is computed again in the background (35-01).
// Tempo and key stay as the session saved them.
// A stage-2 analysis lands (message thread): it belongs to track A or B by hash.
void AutoRemixAudioProcessorEditor::applyRefinedAnalysis(
    std::shared_ptr<const autoremix::dsp::analysis::TrackAnalysis> a, const std::string& hash)
{
    if (!a || hash.empty()) return;
    if (hash == ctx_.stamp_b.sha256 && hash != ctx_.stamp.sha256) {
        ctx_.detected_key_b = juce::String(a->key);            // stage 2 key (35-03)
        ctx_.analysis_b = std::move(a);
        return;
    }
    if (hash != ctx_.stamp.sha256) return;                     // another file took over
    ctx_.detected_key   = juce::String(a->key);
    ctx_.analysis       = a;
    ctx_.song_structure = a->structure;
    ScreenEmpty::mergeCues(ctx_);
    if (screen_) screen_->repaint();
}

void AutoRemixAudioProcessorEditor::restoreAnalysis(const autoremix::session::Session& s)
{
    ctx_.analysis   = {};
    ctx_.analysis_b = {};
    ctx_.song_structure = {};
    ctx_.cue_points     = {};
    using Outcome = autoremix::jobs::CachedAnalysis;
    auto submit = [this](const std::string& path, bool is_b) {
        auto work = [fmt = &audioProcessor.getFormatManager(), path = juce::String(path)]
                    (const autoremix::jobs::CancelToken& token) {
            return autoremix::jobs::analyze_track_cached(*fmt, path, token);
        };
        auto done = [this, path, is_b](Outcome o, bool cancelled) {   // guarded by alive_
            if (cancelled || !o.analysis) return;
            if (is_b) {
                if (ctx_.file_path_b.toStdString() == path) ctx_.analysis_b = o.analysis;
                return;
            }
            if (ctx_.file_path.toStdString() != path) return;          // a newer file took over
            ctx_.analysis       = o.analysis;
            ctx_.song_structure = o.analysis->structure;
            ScreenEmpty::mergeCues(ctx_);
            if (screen_) screen_->repaint();
        };
        trackJob(ctx_.jobs->submit<Outcome>(alive_, std::move(work), std::move(done)));
    };
    submit(s.a.path, false);
    if (ctx_.file_path_b.isNotEmpty()) submit(ctx_.file_path_b.toStdString(), true);
}

void AutoRemixAudioProcessorEditor::loadAsNewFile(const juce::String& path, const juce::String& why)
{
    relink_pending_ = false;
    relink_panel_.reset();
    session_ready_  = true;
    ctx_.file_path_b = {};
    ctx_.stems_b     = {};
    ctx_.stamp_b     = {};
    navigateTo(ScreenId::Empty, false);
    if (auto* se = dynamic_cast<ScreenEmpty*>(screen_.get()))
        se->fileWasSelected(juce::File(path));     // clears stems/output, analyses, updates the session
    status_lbl.setText(why, juce::dontSendNotification);
}

// Shown over the empty screen when the session's source file is missing.
struct AutoRemixAudioProcessorEditor::RelinkPanel : juce::Component {
    juce::Label      text;
    juce::TextButton locate { "Locate..." }, forget { "Forget" };

    explicit RelinkPanel(const juce::String& missing)
    {
        text.setText("The session's source file is missing:\n" + missing
                         + "\nLocate it to restore the session, or forget the session.",
                     juce::dontSendNotification);
        text.setFont(AR::font(AR::FontRole::status));
        text.setColour(juce::Label::textColourId, juce::Colour(AR::FG));
        text.setJustificationType(juce::Justification::centred);
        locate.setComponentID("primary");
        forget.setComponentID("ghost");
        addAndMakeVisible(text);
        addAndMakeVisible(locate);
        addAndMakeVisible(forget);
    }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(AR::ELEVATED));
        g.setColour(juce::Colour(AR::ACCENT));
        g.drawRect(getLocalBounds(), 1);
    }
    void resized() override
    {
        auto b = getLocalBounds().reduced(16);
        auto buttons = b.removeFromBottom(32);
        forget.setBounds(buttons.removeFromRight(120));
        buttons.removeFromRight(8);
        locate.setBounds(buttons.removeFromRight(140));
        text.setBounds(b);
    }
};

void AutoRemixAudioProcessorEditor::showRelink(const autoremix::session::Session& s)
{
    relink_pending_ = true;
    session_ready_  = false;                       // keep the saved session until the user decides
    navigateTo(ScreenId::Empty, false);
    relink_panel_ = std::make_unique<RelinkPanel>(juce::String(s.a.path));
    relink_panel_->locate.onClick = [this, s] { locateMissing(s); };
    relink_panel_->forget.onClick = [this] { forgetSession(); };
    addAndMakeVisible(*relink_panel_);
    relink_panel_->setBounds(getLocalBounds().withSizeKeepingCentre(560, 150));
    status_lbl.setText("Source file missing", juce::dontSendNotification);
}

void AutoRemixAudioProcessorEditor::locateMissing(autoremix::session::Session s)
{
#if defined(_WIN32) || defined(__APPLE__)
    constexpr bool useNativeDialog = true;
#else
    constexpr bool useNativeDialog = false;
#endif
    const juce::File missing(s.a.path);
    auto start = missing.getParentDirectory();
    if (!start.isDirectory()) start = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
    chooser_ = std::make_unique<juce::FileChooser>("Locate " + missing.getFileName(), start,
                                                   "*.wav;*.aif;*.aiff;*.mp3;*.flac;*.ogg;*.m4a",
                                                   useNativeDialog);
    chooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this, s](const juce::FileChooser& fc) {
            const auto results = fc.getResults();
            if (results.isEmpty() || !results[0].existsAsFile()) return;   // panel stays
            const auto picked = results[0];
            status_lbl.setText("Checking " + picked.getFileName() + "...", juce::dontSendNotification);
            namespace S = autoremix::session;
            auto work = [picked](const autoremix::jobs::CancelToken& token) {
                return S::stamp_file(picked, [&token] { return autoremix::jobs::is_cancelled(token); });
            };
            // Own copy: the enclosing lambda's `s` is const.
            auto done = [this, session = s, picked](S::FileStamp now, bool cancelled) mutable {
                if (cancelled) return;
                if (now.known() && now.sha256 == session.a.stamp.sha256) {
                    session.a.path  = picked.getFullPathName().toStdString();
                    session.a.stamp = now;
                    applyRestore(std::move(session));
                } else {
                    loadAsNewFile(picked.getFullPathName(), "A different file: analysing it");
                }
            };
            trackJob(ctx_.jobs->submit<S::FileStamp>(alive_, std::move(work), std::move(done)));
        });
}

void AutoRemixAudioProcessorEditor::forgetSession()
{
    relink_pending_ = false;
    relink_panel_.reset();
    session_ready_  = true;
    ctx_.file_path = {};
    ctx_.stamp     = {};
    ctx_.analysis  = {};
    ctx_.analysis_b = {};
    ctx_.song_structure = {};
    ctx_.cue_points     = {};
    ctx_.stems     = {};
    ctx_.output_path = {};
    ctx_.file_path_b = {};
    ctx_.stems_b     = {};
    ctx_.stamp_b     = {};
    audioProcessor.setSession({});
    navigateTo(ScreenId::Empty, false);
    status_lbl.setText("Ready", juce::dontSendNotification);
}

void AutoRemixAudioProcessorEditor::installScreen(ScreenId id, bool animate)
{
    std::unique_ptr<ScreenBase> newScreen;
    switch (id) {
        case ScreenId::Empty: {
            auto* s = new ScreenEmpty(
                ctx_,
                [fmt = &audioProcessor.getFormatManager()](const juce::String& path,
                                                           const autoremix::jobs::CancelToken& token) {
                    return autoremix::jobs::analyze_track_cached(*fmt, path, token);
                },
                [this] { loadFile(); }
            );
            newScreen.reset(s);
            break;
        }
        case ScreenId::Separating: {
            auto* s = new ScreenSeparating(
                ctx_,
                [this, fmt = &audioProcessor.getFormatManager(), ev = makeJobEvents(),
                 alive = autoremix::jobs::Receiver(alive_)]
                (const std::filesystem::path& in, const std::filesystem::path& out,
                 const std::string& sep_id, const autoremix::jobs::CancelToken& token) {
                    auto stems = autoremix::jobs::separate_cached(*fmt, in, out, sep_id, token, ev);
                    // Stage 2 (35-02): bar 1 as the drums and bass stems see it.
                    if (stems.valid && !autoremix::jobs::is_cancelled(token)) {
                        ev.say("Analysing the stems...");
                        if (auto a = autoremix::jobs::refine_cached_analysis(*fmt, stems, token))
                            autoremix::jobs::post_guarded(alive, [this, a, hash = stems.source_hash] {
                                applyRefinedAnalysis(a, hash);
                            });
                    }
                    return stems;
                }
            );
            newScreen.reset(s);
            break;
        }
        case ScreenId::StemsReady:
            newScreen = std::make_unique<ScreenStemsReady>(ctx_);
            break;

        case ScreenId::ModeParams: {
            newScreen = std::make_unique<ScreenModeParams>(ctx_);
            break;
        }
        case ScreenId::Render: {
            auto* s = new ScreenRender(
                ctx_,
                [fmt = &audioProcessor.getFormatManager(), presets = native_remix_presets_,
                 cues = user_cues(ctx_.cue_points)]
                (const autoremix::StemPaths& stems, const autoremix::RemixParams& params,
                 const std::filesystem::path& out, const autoremix::jobs::CancelToken& token) {
                    // The default cache is the on-disk analysis cache: structured
                    // styles anchor slots on its sections and cues (36-03).
                    return autoremix::jobs::render_remix(*fmt, presets, stems, params, out, token, autoremix::session::AnalysisCache(), cues);
                }
            );
            newScreen.reset(s);
            break;
        }
        case ScreenId::Mashup: {
            newScreen = std::make_unique<ScreenMashup>(ctx_);
            break;
        }
        default:
            jassertfalse;
            return;
    }

    // content area: below 48px header, above 32px footer
    auto contentBounds = juce::Rectangle<int>(0, 48, 960, 520);
    newScreen->setBounds(contentBounds);
    screen_ = std::move(newScreen);
    addAndMakeVisible(*screen_);

    if (animate) {
        screen_->setAlpha(0.0f);
        screen_animator_.animateComponent(screen_.get(), contentBounds, 1.0f, 150, false, 1.0, 1.0);
    } else {
        screen_->setAlpha(1.0f);
    }
    screen_->onEnter();
}

//==============================================================================
void AutoRemixAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(AR::BG));

    g.setColour(juce::Colour(AR::ELEVATED));
    g.fillRect(0, 0, getWidth(), 48);
    g.setColour(juce::Colour(AR::SURFACE));
    g.fillRect(0, 47, getWidth(), 1);

    g.setColour(juce::Colour(AR::ELEVATED));
    g.fillRect(0, getHeight() - 32, getWidth(), 32);
    g.setColour(juce::Colour(AR::SURFACE));
    g.fillRect(0, getHeight() - 33, getWidth(), 1);
}

void AutoRemixAudioProcessorEditor::resized() {}

