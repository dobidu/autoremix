#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include "ScreenBase.h"
#include "AutoRemixLookAndFeel.h"
#include "PluginTypes.h"
#include "params/ParamLayout.h"
#include "params/ParamOverrides.h"

// Remix controls (plan 34.5-08). Every control is bound to a host parameter;
// tempo is a ratio of the detected source tempo, shown as a target BPM.
// Controls the selected preset's engine does not use are disabled.
class ScreenModeParams : public ScreenBase {
public:
    using APVTS = juce::AudioProcessorValueTreeState;

    explicit ScreenModeParams(ScreenContext& ctx)
        : ScreenBase(ctx)
    {
        namespace P = autoremix::params;

        initSection(preset_lbl_, "PRESET");
        addAndMakeVisible(preset_combo_);
        preset_combo_.onChange = [this] { onPresetChanged(); };

        addAndMakeVisible(save_preset_btn_);
        save_preset_btn_.setButtonText("Save as Preset");
        save_preset_btn_.setComponentID("ghost");
        save_preset_btn_.setTooltip("Save these values as a new preset based on the selected one");
        save_preset_btn_.onClick = [this] { onClickSavePreset(); };

        addAndMakeVisible(source_bpm_lbl_);
        source_bpm_lbl_.setFont(AR::font(AR::FontRole::mono_value));
        source_bpm_lbl_.setColour(juce::Label::textColourId, juce::Colour(AR::COMMENT));

        initSection(bpm_section_lbl_, "TARGET BPM");
        initSlider(bpm_slider_, P::id::tempo_ratio, 90);
        initSection(pitch_section_lbl_, "PITCH (SEMITONES)");
        initSlider(pitch_slider_, P::id::pitch_semi, 80, " semi");
        initSection(reverb_section_lbl_, "REVERB MIX");
        initSlider(reverb_slider_, P::id::reverb_mix, 60);

        initSection(chop_mode_lbl_, "CHOP MODE");
        addAndMakeVisible(chop_mode_combo_);
        for (int m = 0; m < P::kNumChopModes; ++m)
            chop_mode_combo_.addItem(P::kChopModeNames[(size_t) m], m + 1);
        chop_mode_combo_.setTooltip("Off, Fixed length, every N beats, at onsets, per bar, "
                                    "energy gate, or cuts at section changes");
        if (ctx_.params != nullptr)
            chop_mode_att_ = std::make_unique<APVTS::ComboBoxAttachment>(*ctx_.params, P::id::chop_mode, chop_mode_combo_);
        chop_mode_combo_.onChange = [this] { updateEnablement(); };

        initSection(chop_beats_lbl_, "CHOP LENGTH (BEATS)");
        initSlider(chop_beats_slider_, P::id::chop_beats, 60);

        initSection(bass_boost_lbl_, "BASS BOOST (dB)");
        initSlider(bass_boost_slider_, P::id::bass_boost_db, 60, " dB");
        initSection(drums_tempo_lbl_, "DRUMS TEMPO");
        initSlider(drums_tempo_slider_, P::id::drums_tempo, 60, juce::String::fromUTF8("\xC3\x97"));

        addAndMakeVisible(back_btn_);
        back_btn_.setButtonText("< Back");
        back_btn_.setComponentID("ghost");
        back_btn_.onClick = [this] { ctx_.navigate(ScreenId::StemsReady); };

        addAndMakeVisible(render_btn_);
        render_btn_.setButtonText("Render >");
        render_btn_.setComponentID("primary");
        render_btn_.onClick = [this] {
            ctx_.render_is_mashup = false;
            ctx_.navigate(ScreenId::Render);
        };
    }

    ~ScreenModeParams() override { save_dialog_.reset(); }

    void onEnter() override
    {
        refreshPresetCombo();

        const bool known = ctx_.detected_bpm > 0.0f;
        source_bpm_lbl_.setText(known ? "Source: " + juce::String(ctx_.detected_bpm, 1) + " BPM"
                                      : juce::String("Source: tempo unknown"),
                                juce::dontSendNotification);
        bpm_section_lbl_.setText(known ? "TARGET BPM" : "TEMPO", juce::dontSendNotification);

        // Shown as ratio x detected tempo; typed BPM values become a ratio.
        const float src = ctx_.detected_bpm;
        bpm_slider_.textFromValueFunction = [src](double ratio) {
            return src > 0.0f ? juce::String(ratio * src, 1) + " BPM"
                              : juce::String::fromUTF8("\xC3\x97") + juce::String(ratio, 2);
        };
        bpm_slider_.valueFromTextFunction = [src](const juce::String& t) {
            const double v = t.retainCharacters("0123456789.").getDoubleValue();
            return src > 0.0f ? v / src : v;
        };
        bpm_slider_.updateText();

        updateEnablement();
        resized();
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(AR::BG));
    }

    void resized() override
    {
        auto b = getLocalBounds().reduced(32, 0);
        auto actionBar = b.removeFromBottom(72);

        constexpr int LABEL_H     = 20;
        constexpr int CONTROL_H   = 32;
        constexpr int SECTION_GAP = 16;
        constexpr int COL_GAP     = 24;

        b.removeFromTop(16);

        preset_lbl_.setBounds(b.removeFromTop(LABEL_H));
        b.removeFromTop(4);
        auto comboRow = b.removeFromTop(CONTROL_H);
        save_preset_btn_.setBounds(comboRow.removeFromRight(140));
        comboRow.removeFromRight(8);
        preset_combo_.setBounds(comboRow);
        b.removeFromTop(SECTION_GAP);

        auto bpmRow = b.removeFromTop(LABEL_H);
        bpm_section_lbl_.setBounds(bpmRow.removeFromLeft(bpmRow.getWidth() / 2));
        source_bpm_lbl_ .setBounds(bpmRow);
        b.removeFromTop(4);
        bpm_slider_.setBounds(b.removeFromTop(CONTROL_H));
        b.removeFromTop(SECTION_GAP);

        pitch_section_lbl_.setBounds(b.removeFromTop(LABEL_H));
        b.removeFromTop(4);
        pitch_slider_.setBounds(b.removeFromTop(CONTROL_H));
        b.removeFromTop(SECTION_GAP);

        reverb_section_lbl_.setBounds(b.removeFromTop(LABEL_H));
        b.removeFromTop(4);
        reverb_slider_.setBounds(b.removeFromTop(CONTROL_H));
        b.removeFromTop(SECTION_GAP);

        auto twoColumns = [&](juce::Label& l1, juce::Component& c1, juce::Label& l2, juce::Component& c2) {
            auto labels   = b.removeFromTop(LABEL_H);
            b.removeFromTop(4);
            auto controls = b.removeFromTop(CONTROL_H);
            const int w = (labels.getWidth() - COL_GAP) / 2;
            l1.setBounds(labels.removeFromLeft(w));   labels.removeFromLeft(COL_GAP);   l2.setBounds(labels);
            c1.setBounds(controls.removeFromLeft(w)); controls.removeFromLeft(COL_GAP); c2.setBounds(controls);
        };
        twoColumns(chop_mode_lbl_, chop_mode_combo_, chop_beats_lbl_, chop_beats_slider_);
        b.removeFromTop(SECTION_GAP);
        twoColumns(bass_boost_lbl_, bass_boost_slider_, drums_tempo_lbl_, drums_tempo_slider_);

        actionBar = actionBar.reduced(0, 16);
        back_btn_  .setBounds(actionBar.removeFromLeft(120));
        render_btn_.setBounds(actionBar.removeFromRight(160));
    }

private:
    void initSection(juce::Label& l, const char* text)
    {
        addAndMakeVisible(l);
        l.setText(text, juce::dontSendNotification);
        l.setFont(AR::font(AR::FontRole::section_label));
        l.setColour(juce::Label::textColourId, juce::Colour(AR::COMMENT));
    }

    void initSlider(juce::Slider& s, const char* param_id, int text_w, const juce::String& suffix = {})
    {
        addAndMakeVisible(s);
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::TextBoxRight, false, text_w, 24);
        if (ctx_.params != nullptr)
            slider_atts_.push_back(std::make_unique<APVTS::SliderAttachment>(*ctx_.params, param_id, s));
        if (suffix.isNotEmpty()) s.setTextValueSuffix(suffix);
    }

    std::string selectedEngine() const
    {
        const int i = ctx_.selected_preset_idx;
        return (i >= 0 && i < (int) ctx_.presets.size()) ? ctx_.presets[(size_t) i].default_params.engine_id
                                                          : std::string{};
    }

    /** Disables the controls the engine ignores, with the reason as tooltip. */
    void updateEnablement()
    {
        namespace P = autoremix::params;
        const auto engine = selectedEngine();
        auto set = [&engine](juce::Component& c, juce::Label& l, const char* id, const char* tip) {
            const bool on = P::param_applies(engine, id);
            c.setEnabled(on);
            l.setAlpha(on ? 1.0f : 0.4f);
            if (auto* tc = dynamic_cast<juce::SettableTooltipClient*>(&c))
                tc->setTooltip(on ? juce::String(tip) : "Not used by the " + juce::String(engine) + " engine");
        };
        set(reverb_slider_,      reverb_section_lbl_, P::id::reverb_mix,    "Reverb amount");
        set(bass_boost_slider_,  bass_boost_lbl_,     P::id::bass_boost_db, "Low-shelf boost on the bass stem");
        set(drums_tempo_slider_, drums_tempo_lbl_,    P::id::drums_tempo,   "Drum tempo relative to the drum-and-bass grid");

        const int mode = chop_mode_combo_.getSelectedItemIndex();
        const bool uses_length = mode == (int) P::ChopMode::Fixed || mode == (int) P::ChopMode::Beat;
        chop_beats_slider_.setEnabled(uses_length);
        chop_beats_lbl_.setAlpha(uses_length ? 1.0f : 0.4f);
        chop_beats_slider_.setTooltip(uses_length ? "Chop length in beats of the target tempo"
                                                  : "Only Fixed and Beat chop use a length");
    }

    void refreshPresetCombo()
    {
        preset_combo_.clear(juce::dontSendNotification);
        for (int i = 0; i < (int)ctx_.presets.size(); ++i)
            preset_combo_.addItem(ctx_.presets[(size_t)i].name, i + 1);
        if (!ctx_.presets.empty())
            preset_combo_.setSelectedItemIndex(ctx_.selected_preset_idx, juce::dontSendNotification);
    }

    void onPresetChanged()
    {
        const int idx = preset_combo_.getSelectedItemIndex();
        if (idx < 0 || idx >= (int)ctx_.presets.size()) return;
        if (ctx_.select_preset) ctx_.select_preset(idx);   // one undo step
        updateEnablement();
    }

    void onClickSavePreset()
    {
        if (!ctx_.save_preset || save_dialog_ != nullptr) return;
        save_dialog_ = std::make_unique<juce::AlertWindow>("Save Preset",
                                                           "Enter a name for this preset:",
                                                           juce::MessageBoxIconType::NoIcon);
        save_dialog_->addTextEditor("name", "", "Preset name:");
        save_dialog_->addButton("Save",   1, juce::KeyPress(juce::KeyPress::returnKey));
        save_dialog_->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        // Async: a modal loop would block the host (and is unavailable in some).
        save_dialog_->enterModalState(true, juce::ModalCallbackFunction::create(
            [safe = juce::Component::SafePointer<ScreenModeParams>(this)](int result) {
                if (safe != nullptr) safe->onSaveDialogClosed(result);
            }), false);
    }

    void onSaveDialogClosed(int result)
    {
        const auto name = save_dialog_ != nullptr ? save_dialog_->getTextEditorContents("name").trim()
                                                  : juce::String();
        save_dialog_.reset();
        if (result != 1 || name.isEmpty()) return;

        ctx_.set_status("Saving preset...");
        ctx_.save_preset(name, [safe = juce::Component::SafePointer<ScreenModeParams>(this), name](juce::String error) {
            if (safe == nullptr) return;
            if (error.isEmpty()) {
                safe->refreshPresetCombo();
                safe->ctx_.set_status("Preset saved: " + name);
            } else {
                safe->ctx_.set_status("Preset not saved: " + error);
            }
        });
    }

    juce::Label    preset_lbl_;
    juce::ComboBox preset_combo_;
    juce::TextButton save_preset_btn_;

    juce::Label  bpm_section_lbl_;
    juce::Label  source_bpm_lbl_;
    juce::Slider bpm_slider_;

    juce::Label  pitch_section_lbl_;
    juce::Slider pitch_slider_;

    juce::Label  reverb_section_lbl_;
    juce::Slider reverb_slider_;

    juce::Label    chop_mode_lbl_;
    juce::ComboBox chop_mode_combo_;
    juce::Label    chop_beats_lbl_;
    juce::Slider   chop_beats_slider_;

    juce::Label  bass_boost_lbl_;
    juce::Slider bass_boost_slider_;
    juce::Label  drums_tempo_lbl_;
    juce::Slider drums_tempo_slider_;

    juce::TextButton back_btn_;
    juce::TextButton render_btn_;

    // After the controls they bind: destroyed first.
    std::vector<std::unique_ptr<APVTS::SliderAttachment>> slider_atts_;
    std::unique_ptr<APVTS::ComboBoxAttachment>            chop_mode_att_;
    std::unique_ptr<juce::AlertWindow>                    save_dialog_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ScreenModeParams)
};
