#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>
#include <vector>
#include "PluginProcessor.h"
#include "AutoRemixLookAndFeel.h"
#include "ModelStatusDot.h"
#include "ScreenContext.h"
#include "ScreenBase.h"
#include "dsp/NativePresetTypes.h"
#include "jobs/JobRunner.h"
#include "jobs/NativeJobs.h"

class AutoRemixAudioProcessorEditor : public juce::AudioProcessorEditor,
                                       public juce::FileDragAndDropTarget {
public:
    explicit AutoRemixAudioProcessorEditor(AutoRemixAudioProcessor&);
    ~AutoRemixAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

    bool keyPressed(const juce::KeyPress& key) override;    // Ctrl/Cmd+Z undo, +Shift+Z / +Y redo
    void mouseDown(const juce::MouseEvent&) override;       // starts an undo step

private:
    AutoRemixAudioProcessor& audioProcessor;

    AutoRemixLookAndFeel laf_;

    // ── Header widgets (always visible, owned by editor) ──────────────────────
    juce::Label    title_lbl;
    juce::ComboBox separator_combo_;
    juce::Label    sidecar_lbl_;
    ModelStatusDot health_dot_;

    // ── Footer ────────────────────────────────────────────────────────────────
    juce::Label status_lbl;

    // ── File dialog ───────────────────────────────────────────────────────────
    std::unique_ptr<juce::FileChooser> chooser_;

    // ── Tooltip support ───────────────────────────────────────────────────────
    juce::TooltipWindow tooltip_window_{ this, 750 };

    // ── Registry data — populated from native loaders at startup ─────────────
    std::vector<autoremix::PresetInfo>    presets_;
    std::vector<autoremix::SeparatorInfo> separators_;
    std::vector<autoremix::dsp::presets::NativeRemixPreset> native_remix_presets_;

    // ── Screen infrastructure ─────────────────────────────────────────────────
    ScreenContext                ctx_;
    std::unique_ptr<ScreenBase>  screen_;
    ScreenId                     current_screen_ = ScreenId::Empty;

    // ── Session restore (plan 34.5-09) ────────────────────────────────────────
    // The processor owns the session; the editor fills ScreenContext from it
    // when it opens and copies ScreenContext back when screens change it.
    // Until a restore is settled (hash check, relink) nothing is copied back,
    // so the saved session is never overwritten by a half-restored one.
    bool session_ready_  = false;
    bool relink_pending_ = false;   // source file missing: relink panel shown
    struct RelinkPanel;
    std::unique_ptr<RelinkPanel> relink_panel_;
    void restoreSession();
    void applyRestore(autoremix::session::Session s);
    void restoreAnalysis(const autoremix::session::Session& s);
    void applyRefinedAnalysis(std::shared_ptr<const autoremix::dsp::analysis::TrackAnalysis> a,
                              const std::string& hash);
    void loadAsNewFile(const juce::String& path, const juce::String& why);
    void showRelink(const autoremix::session::Session& s);
    void locateMissing(autoremix::session::Session s);
    void forgetSession();
    void syncSession();
    juce::ComponentAnimator      screen_animator_;

    void loadFile();
    void startMashupFlow();
    void reloadRemixPresets();
    int  presetIndex(const std::string& id) const;
    void selectPreset(int idx, bool undoable);
    void onTempoDetected(float bpm);
    juce::String saveUserPreset(const juce::String& name);   // empty = saved
    float chop_derived_bpm_ = 0.0f;   // tempo the current chop length was derived at
    void drawAndConfigComponents();
    void navigateTo(ScreenId id, bool animate = true);
    void installScreen(ScreenId id, bool animate);

    // Background work goes through the processor's JobRunner (plan 34.5-02).
    // Job bodies live in jobs/NativeJobs.h and never touch the editor.
    autoremix::jobs::JobEvents makeJobEvents();
    void trackJob(autoremix::jobs::CancelToken t);

    // Declared last: destroyed first, so no callback can see a half-destroyed
    // editor. Guards every completion and status post the editor makes.
    std::vector<autoremix::jobs::CancelToken> jobs_started_;
    autoremix::jobs::Lifetime                 alive_ = autoremix::jobs::make_lifetime();

    // Test-only access to internals (tests/plugin). No effect on the shipped plugin.
    friend struct EditorTestAccess;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AutoRemixAudioProcessorEditor)
};
