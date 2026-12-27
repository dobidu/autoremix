#pragma once
#include <array>
#include <filesystem>
#include <juce_gui_basics/juce_gui_basics.h>
#include "AutoRemixLookAndFeel.h"
#include "PluginTypes.h"
#include "ScreenBase.h"
#include "dsp/NativeSuggestions.h"
#include "params/ParamLayout.h"

// ─────────────────────────────────────────────────────────────────────────────
// ScreenMashup — two-column mashup mixer.
//   Track A (left) and Track B (right). Each shows its 4 stems (vocals, drums,
//   bass, other) with an individual volume slider (0–2×). Mashup output =
//   sum of all 8 stems × their gains, with B time-stretched + pitch-shifted
//   to match track A's BPM and key (or user-specified targets).
//   Suggestions (plan 36-04): ranked from both tracks' analyses; Apply writes
//   them into the host parameters (one undo step), Preview renders the
//   transition ±8 bars and plays it here. Phase 38 redesigns this screen.
// ─────────────────────────────────────────────────────────────────────────────
class ScreenMashup : public ScreenBase,
                     private juce::Timer {
public:
    explicit ScreenMashup(ScreenContext& ctx)
        : ScreenBase(ctx)
    {
        addAndMakeVisible(rendering_header_lbl_);
        rendering_header_lbl_.setText("MASHING UP...", juce::dontSendNotification);
        rendering_header_lbl_.setFont(AR::font(AR::FontRole::display_mega));
        rendering_header_lbl_.setColour(juce::Label::textColourId,
                                        juce::Colour(AR::MASHUP));
        rendering_header_lbl_.setJustificationType(juce::Justification::centred);
        rendering_header_lbl_.setVisible(false);

        addAndMakeVisible(rendering_elapsed_lbl_);
        rendering_elapsed_lbl_.setFont(AR::font(AR::FontRole::mono_value));
        rendering_elapsed_lbl_.setColour(juce::Label::textColourId,
                                         juce::Colour(AR::COMMENT));
        rendering_elapsed_lbl_.setJustificationType(juce::Justification::centred);
        rendering_elapsed_lbl_.setVisible(false);

        addAndMakeVisible(rendering_hint_lbl_);
        rendering_hint_lbl_.setText(
            "Separating both tracks, matching tempo + key, mixing 8 stems.",
            juce::dontSendNotification);
        rendering_hint_lbl_.setFont(AR::font(AR::FontRole::status));
        rendering_hint_lbl_.setColour(juce::Label::textColourId,
                                      juce::Colour(AR::COMMENT));
        rendering_hint_lbl_.setJustificationType(juce::Justification::centred);
        rendering_hint_lbl_.setVisible(false);

        addAndMakeVisible(rendering_time_lbl_);
        rendering_time_lbl_.setText(
            juce::String::fromUTF8(
                "Algorithmic: ~30s  \xC2\xB7  Demucs ML: 1-4 min per track"),
            juce::dontSendNotification);
        rendering_time_lbl_.setFont(AR::font(AR::FontRole::secondary));
        rendering_time_lbl_.setColour(juce::Label::textColourId,
                                      juce::Colour(AR::COMMENT).withAlpha(0.6f));
        rendering_time_lbl_.setJustificationType(juce::Justification::centred);
        rendering_time_lbl_.setVisible(false);

        addAndMakeVisible(header_lbl_);
        header_lbl_.setText("MASHUP", juce::dontSendNotification);
        header_lbl_.setFont(AR::font(AR::FontRole::section));
        header_lbl_.setColour(juce::Label::textColourId, juce::Colour(AR::FG));

        addAndMakeVisible(template_lbl_);
        template_lbl_.setText("TEMPLATE", juce::dontSendNotification);
        template_lbl_.setFont(AR::font(AR::FontRole::section_label));
        template_lbl_.setColour(juce::Label::textColourId, juce::Colour(AR::COMMENT));

        addAndMakeVisible(template_combo_);
        template_combo_.onChange = [this] { applyTemplate(template_combo_.getSelectedItemIndex()); };

        addAndMakeVisible(advanced_btn_);
        advanced_btn_.setButtonText(juce::String::fromUTF8("Advanced \xE2\x96\xBE"));
        advanced_btn_.setComponentID("ghost");
        advanced_btn_.onClick = [this] {
            advanced_open_ = !advanced_open_;
            advanced_btn_.setButtonText(juce::String::fromUTF8(
                advanced_open_ ? "Advanced \xE2\x96\xB4" : "Advanced \xE2\x96\xBE"));
            updateAdvancedVisibility();
            resized();
        };

        // Ranges and values come from the host parameters (34.5-08).
        namespace P = autoremix::params;
        initAdvancedSlider(tempo_mod_lbl_,     "TEMPO MOD",    tempo_mod_slider_,     P::id::mash_bpm_mod,
                           juce::String::fromUTF8("\xC3\x97"));   // ×
        initAdvancedSlider(master_pitch_lbl_,  "MASTER PITCH", master_pitch_slider_,  P::id::mash_pitch, " semi");
        initAdvancedSlider(master_reverb_lbl_, "REVERB MIX",   master_reverb_slider_, P::id::mash_reverb_mix);
        initAdvancedSlider(reverb_room_lbl_,   "REVERB ROOM",  reverb_room_slider_,   P::id::mash_reverb_room);
        initAdvancedSlider(hpf_b_lbl_,         "HPF TRACK B",  hpf_b_slider_,         P::id::mash_hpf_b_hz, " Hz");

        // Track A column header
        addAndMakeVisible(a_header_lbl_);
        a_header_lbl_.setFont(AR::font(AR::FontRole::section_label));
        a_header_lbl_.setColour(juce::Label::textColourId, juce::Colour(AR::ACCENT));

        addAndMakeVisible(a_info_lbl_);
        a_info_lbl_.setFont(AR::font(AR::FontRole::mono_value));
        a_info_lbl_.setColour(juce::Label::textColourId, juce::Colour(AR::COMMENT));

        // Track B column header
        addAndMakeVisible(b_header_lbl_);
        b_header_lbl_.setFont(AR::font(AR::FontRole::section_label));
        b_header_lbl_.setColour(juce::Label::textColourId, juce::Colour(AR::MASHUP));

        addAndMakeVisible(b_info_lbl_);
        b_info_lbl_.setFont(AR::font(AR::FontRole::mono_value));
        b_info_lbl_.setColour(juce::Label::textColourId, juce::Colour(AR::COMMENT));

        for (size_t i = 0; i < kStemNames.size(); ++i) {
            initStemRow(rows_a_[i], kStemNames[i], autoremix::params::id::mash_gain_a[i]);
            initStemRow(rows_b_[i], kStemNames[i], autoremix::params::id::mash_gain_b[i]);
        }

        addAndMakeVisible(target_bpm_lbl_);
        target_bpm_lbl_.setText("TARGET BPM", juce::dontSendNotification);
        target_bpm_lbl_.setFont(AR::font(AR::FontRole::section_label));
        target_bpm_lbl_.setColour(juce::Label::textColourId, juce::Colour(AR::COMMENT));

        addAndMakeVisible(target_bpm_slider_);
        target_bpm_slider_.setSliderStyle(juce::Slider::LinearHorizontal);
        target_bpm_slider_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 70, 24);
        target_bpm_slider_.setRange(40.0, 200.0, 0.5);
        target_bpm_slider_.setTextValueSuffix(" BPM");
        target_bpm_slider_.setComponentID("target_bpm");
        target_bpm_slider_.setTooltip("Leave it on A's tempo to let the mashup follow A (and the suggestions' tempo match)");
        target_bpm_slider_.onValueChange = [this] {
            ctx_.mashup_target_bpm = (float)target_bpm_slider_.getValue();
        };

        // ── Suggestions (36-04)
        addAndMakeVisible(suggest_lbl_);
        suggest_lbl_.setText("SUGGESTION", juce::dontSendNotification);
        suggest_lbl_.setFont(AR::font(AR::FontRole::section_label));
        suggest_lbl_.setColour(juce::Label::textColourId, juce::Colour(AR::COMMENT));

        addAndMakeVisible(suggest_combo_);
        suggest_combo_.setComponentID("suggestion_list");
        suggest_combo_.setTooltip("Ideas for this pair, best first, from both tracks' analyses");
        suggest_combo_.onChange = [this] { showReasons(); };

        addAndMakeVisible(reasons_lbl_);
        reasons_lbl_.setComponentID("suggestion_reasons");
        reasons_lbl_.setFont(AR::font(AR::FontRole::secondary));
        reasons_lbl_.setColour(juce::Label::textColourId, juce::Colour(AR::COMMENT));
        reasons_lbl_.setJustificationType(juce::Justification::topLeft);
        reasons_lbl_.setMinimumHorizontalScale(1.0f);

        addAndMakeVisible(apply_btn_);
        apply_btn_.setButtonText("Apply");
        apply_btn_.setTooltip("Set the mashup to this suggestion (Ctrl+Z undoes it)");
        apply_btn_.onClick = [this] { applySuggestion(); };

        addAndMakeVisible(preview_btn_);
        preview_btn_.setButtonText("Preview");
        preview_btn_.setComponentID("ghost");
        preview_btn_.setTooltip("Render only the transition and 8 bars each side, and play it");
        preview_btn_.onClick = [this] { handlePreview(); };

        initChoice(mode_lbl_,        "MODE",        mode_combo_,        autoremix::params::id::mash_mode,
                   autoremix::params::kMashModeNames.data(), (int) autoremix::params::kMashModeNames.size());
        initChoice(arrangement_lbl_, "ARRANGEMENT", arrangement_combo_, autoremix::params::id::mash_arrangement,
                   autoremix::params::kArrangementNames.data(), (int) autoremix::params::kArrangementNames.size());
        initChoice(transition_lbl_,  "TRANSITION",  transition_combo_,  autoremix::params::id::mash_transition,
                   autoremix::params::kTransitionNames.data(), (int) autoremix::params::kTransitionNames.size());

        addAndMakeVisible(target_key_lbl_);
        target_key_lbl_.setText("TARGET KEY", juce::dontSendNotification);
        target_key_lbl_.setFont(AR::font(AR::FontRole::section_label));
        target_key_lbl_.setColour(juce::Label::textColourId, juce::Colour(AR::COMMENT));

        addAndMakeVisible(target_key_combo_);
        target_key_combo_.addItem("Match A's key", 1);
        int id = 2;
        for (auto* note : kNotes) target_key_combo_.addItem(note, id++);
        target_key_combo_.setSelectedItemIndex(0, juce::dontSendNotification);
        target_key_combo_.onChange = [this] {
            int idx = target_key_combo_.getSelectedItemIndex();
            if (idx <= 0) ctx_.mashup_target_key = "";
            else          ctx_.mashup_target_key = juce::String(kNotes[(size_t)(idx - 1)]);
        };

        addAndMakeVisible(status_lbl_);
        status_lbl_.setFont(AR::font(AR::FontRole::status));
        status_lbl_.setColour(juce::Label::textColourId, juce::Colour(AR::WARNING));
        status_lbl_.setVisible(false);

        addAndMakeVisible(back_btn_);
        back_btn_.setButtonText("< Back");
        back_btn_.setComponentID("ghost");
        back_btn_.onClick = [this] {
            if (ctx_.navigate) ctx_.navigate(ScreenId::StemsReady);
        };

        addAndMakeVisible(generate_btn_);
        generate_btn_.setButtonText("Generate >");
        generate_btn_.setComponentID("primary_mashup");
        generate_btn_.onClick = [this] { handleGenerate(); };
    }

    void onExit() override
    {
        stopTimer();
    }

    void onEnter() override
    {
        setRendering(false);
        a_header_lbl_.setText(juce::String::fromUTF8("TRACK A \xC2\xB7 ")
                                  + filenameOf(ctx_.file_path),
                              juce::dontSendNotification);
        a_info_lbl_.setText("BPM " + (ctx_.detected_bpm > 0.0f ? juce::String(ctx_.detected_bpm, 1)
                                                                : juce::String("--"))
                            + "   KEY " + (ctx_.detected_key.isEmpty()
                                           ? juce::String("--") : ctx_.detected_key),
                            juce::dontSendNotification);

        b_header_lbl_.setText(juce::String::fromUTF8("TRACK B \xC2\xB7 ")
                                  + filenameOf(ctx_.file_path_b),
                              juce::dontSendNotification);
        b_info_lbl_.setText("BPM " + juce::String(ctx_.detected_bpm_b, 1)
                            + "   KEY " + (ctx_.detected_key_b.isEmpty()
                                           ? juce::String("--") : ctx_.detected_key_b),
                            juce::dontSendNotification);

        target_bpm_slider_.setValue(
            ctx_.mashup_target_bpm > 0.0f ? ctx_.mashup_target_bpm
                                          : (ctx_.detected_bpm > 0.0f ? ctx_.detected_bpm : 120.0f),
            juce::dontSendNotification);
        ctx_.mashup_target_bpm = (float)target_bpm_slider_.getValue();

        if (ctx_.mashup_target_key.isEmpty())
            target_key_combo_.setSelectedItemIndex(0, juce::dontSendNotification);
        else {
            for (size_t i = 0; i < kNotes.size(); ++i) {
                if (ctx_.mashup_target_key == kNotes[i]) {
                    target_key_combo_.setSelectedItemIndex((int)(i + 1),
                                                           juce::dontSendNotification);
                    break;
                }
            }
        }

        populateTemplateCombo();
        refreshSuggestions();

        status_lbl_.setVisible(false);
        generate_btn_.setEnabled(true);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(AR::BG));

        auto bounds = getLocalBounds();
        const int divX = bounds.getCentreX();
        g.setColour(juce::Colour(AR::SURFACE));
        g.drawLine((float)divX, (float)divider_top_,
                   (float)divX, (float)(getHeight() - kFooterH), 1.0f);
    }

    void timerCallback() override
    {
        if (!is_rendering_) return;
        int elapsed = (int)((juce::Time::getMillisecondCounterHiRes()
                             - render_start_ms_) / 1000.0);
        rendering_elapsed_lbl_.setText(juce::String(elapsed) + " s",
                                       juce::dontSendNotification);
    }

    void resized() override
    {
        auto b = getLocalBounds();
        const int W = b.getWidth();
        const int halfW = W / 2;

        header_lbl_.setBounds(20, 8, 140, kHeaderH - 8);

        // Template row (top-right of header band)
        template_lbl_  .setBounds(180, 12, 70, 20);
        template_combo_.setBounds(260, 8,  380, 28);
        advanced_btn_  .setBounds(W - 140, 8, 120, 28);

        // Suggestions: list + Apply + Preview, reasons, then what Apply sets.
        int y = kHeaderH + 2;
        suggest_lbl_  .setBounds(20, y + 4, 100, 20);
        suggest_combo_.setBounds(124, y, W - 124 - 220, 26);
        apply_btn_    .setBounds(W - 210, y, 90, 26);
        preview_btn_  .setBounds(W - 112, y, 92, 26);
        y += 30;
        reasons_lbl_.setBounds(20, y, W - 40, 30);
        y += 32;
        {
            const int third = (W - 40) / 3;
            auto place_choice = [&](juce::Label& l, juce::ComboBox& c, int x) {
                l.setBounds(x, y + 3, 96, 18);
                c.setBounds(x + 98, y, third - 108, 24);
            };
            place_choice(mode_lbl_,        mode_combo_,        20);
            place_choice(arrangement_lbl_, arrangement_combo_, 20 + third);
            place_choice(transition_lbl_,  transition_combo_,  20 + 2 * third);
        }
        y += 30;

        // Column headers (info)
        divider_top_ = y;
        a_header_lbl_.setBounds(20,        y,      halfW - 30, 16);
        a_info_lbl_  .setBounds(20,        y + 17, halfW - 30, 16);
        b_header_lbl_.setBounds(halfW + 10, y,      halfW - 30, 16);
        b_info_lbl_  .setBounds(halfW + 10, y + 17, halfW - 30, 16);
        y += 36;

        // 4 stem rows × 2 columns
        const int rowH = 28;
        for (size_t i = 0; i < kStemNames.size(); ++i) {
            int ry = y + (int)i * rowH;
            layoutStemRow(rows_a_[i], juce::Rectangle<int>(20,         ry, halfW - 30, rowH));
            layoutStemRow(rows_b_[i], juce::Rectangle<int>(halfW + 10, ry, halfW - 30, rowH));
        }
        y += rowH * (int)kStemNames.size() + 8;

        // Target BPM + Target Key (side by side)
        target_bpm_lbl_   .setBounds(20,         y,      120, 18);
        target_bpm_slider_.setBounds(20,         y + 20, halfW - 30, 22);
        target_key_lbl_   .setBounds(halfW + 10, y,      120, 18);
        target_key_combo_ .setBounds(halfW + 10, y + 20, 200, 22);
        y += 44;

        // Advanced section (5 sliders in 3 rows: tempo_mod | master_pitch ; reverb_mix | reverb_room ; hpf_b alone)
        if (advanced_open_) {
            const int advRow = 22;
            tempo_mod_lbl_      .setBounds(20,         y,         halfW - 30, 16);
            tempo_mod_slider_   .setBounds(20,         y + 16,    halfW - 30, advRow);
            master_pitch_lbl_   .setBounds(halfW + 10, y,         halfW - 30, 16);
            master_pitch_slider_.setBounds(halfW + 10, y + 16,    halfW - 30, advRow);
            y += 40;
            master_reverb_lbl_   .setBounds(20,         y,         halfW - 30, 16);
            master_reverb_slider_.setBounds(20,         y + 16,    halfW - 30, advRow);
            reverb_room_lbl_     .setBounds(halfW + 10, y,         halfW - 30, 16);
            reverb_room_slider_  .setBounds(halfW + 10, y + 16,    halfW - 30, advRow);
            y += 40;
            hpf_b_lbl_   .setBounds(20, y,      halfW - 30, 16);
            hpf_b_slider_.setBounds(20, y + 16, halfW - 30, advRow);
        }

        // Status + footer
        status_lbl_.setBounds(20, b.getBottom() - kFooterH + 4, W - 40, 20);
        back_btn_    .setBounds(20,      b.getBottom() - 44, 100, 32);
        generate_btn_.setBounds(W - 200, b.getBottom() - 44, 180, 32);

        // Rendering overlay (covers most of the screen)
        auto centerH = b.getHeight() - kHeaderH - kFooterH;
        rendering_header_lbl_ .setBounds(0, kHeaderH + centerH / 2 - 60, W, 60);
        rendering_elapsed_lbl_.setBounds(0, kHeaderH + centerH / 2 + 4,  W, 28);
        rendering_hint_lbl_   .setBounds(20, kHeaderH + centerH / 2 + 40, W - 40, 20);
        rendering_time_lbl_   .setBounds(20, kHeaderH + centerH / 2 + 62, W - 40, 18);
    }

private:
    static constexpr int kHeaderH = 36;
    static constexpr int kFooterH = 72;

    static inline const std::array<const char*, 4> kStemNames {
        "vocals", "drums", "bass", "other"
    };
    static inline const std::array<const char*, 12> kNotes {
        "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"
    };

    struct StemRow {
        const char*  name = "";
        juce::Label  lbl;
        juce::Slider gain;
    };

    void initStemRow(StemRow& row, const char* name, const char* param_id)
    {
        row.name = name;

        addAndMakeVisible(row.lbl);
        row.lbl.setText(juce::String(name).toUpperCase(), juce::dontSendNotification);
        row.lbl.setFont(AR::font(AR::FontRole::mono_label));
        row.lbl.setColour(juce::Label::textColourId, juce::Colour(AR::FG));

        addAndMakeVisible(row.gain);
        row.gain.setSliderStyle(juce::Slider::LinearHorizontal);
        row.gain.setTextBoxStyle(juce::Slider::TextBoxRight, false, 60, 22);
        row.gain.setTextValueSuffix(juce::String::fromUTF8("\xC3\x97"));   // ×
        attach(row.gain, param_id);
    }

    void attach(juce::Slider& slider, const char* param_id)
    {
        if (ctx_.params != nullptr)
            attachments_.push_back(std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
                *ctx_.params, param_id, slider));
    }

    void initChoice(juce::Label& lbl, const char* text, juce::ComboBox& combo, const char* param_id,
                    const char* const* names, int count)
    {
        addAndMakeVisible(lbl);
        lbl.setText(text, juce::dontSendNotification);
        lbl.setFont(AR::font(AR::FontRole::mono_label));
        lbl.setColour(juce::Label::textColourId, juce::Colour(AR::COMMENT));
        addAndMakeVisible(combo);
        combo.setComponentID(param_id);
        for (int i = 0; i < count; ++i) combo.addItem(names[i], i + 1);
        combo.setSelectedItemIndex(0, juce::dontSendNotification);
        if (ctx_.params != nullptr)
            combo_attachments_.push_back(std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
                *ctx_.params, param_id, combo));
    }

    // ── Suggestions (36-04) ─────────────────────────────────────────────────

    static constexpr int kShownSuggestions = 5;

    bool haveAnalyses() const { return ctx_.analysis != nullptr && ctx_.analysis_b != nullptr; }

    void refreshSuggestions()
    {
        suggest_combo_.clear(juce::dontSendNotification);
        suggestions_.clear();
        if (haveAnalyses()) {
            // Rules on two analyses: well under a millisecond, fine on the message thread.
            suggestions_ = autoremix::dsp::suggestions::suggest(*ctx_.analysis, *ctx_.analysis_b);
            if (suggestions_.size() > (size_t) kShownSuggestions) suggestions_.resize((size_t) kShownSuggestions);
        }
        for (size_t i = 0; i < suggestions_.size(); ++i) {
            const auto& sg = suggestions_[i];
            suggest_combo_.addItem(juce::String((int) std::lround(100.0 * sg.score)) + " %  "
                                       + juce::String::fromUTF8("\xC2\xB7  ") + juce::String(sg.title),
                                   (int) i + 1);
        }
        if (!suggestions_.empty()) suggest_combo_.setSelectedItemIndex(0, juce::dontSendNotification);
        suggest_combo_.setEnabled(!suggestions_.empty());
        apply_btn_.setEnabled(!suggestions_.empty());
        preview_btn_.setEnabled(haveAnalyses());
        showReasons();
    }

    void showReasons()
    {
        if (!haveAnalyses()) {
            reasons_lbl_.setText("Analyse both tracks first: suggestions and Preview need both analyses.",
                                 juce::dontSendNotification);
            return;
        }
        const int i = suggest_combo_.getSelectedItemIndex();
        if (i < 0 || i >= (int) suggestions_.size()) {
            reasons_lbl_.setText("No suggestion for this pair.", juce::dontSendNotification);
            return;
        }
        juce::String text;
        const auto& r = suggestions_[(size_t) i].reasons;
        for (size_t k = 0; k < r.size() && k < 3; ++k) text << (k ? " " : "") << juce::String(r[k]);
        reasons_lbl_.setText(text, juce::dontSendNotification);
        juce::String all;
        for (const auto& line : r) all << juce::String(line) << "\n";
        reasons_lbl_.setTooltip(all.trim());
    }

    void applySuggestion()
    {
        const int i = suggest_combo_.getSelectedItemIndex();
        if (i < 0 || i >= (int) suggestions_.size() || ctx_.params == nullptr) return;
        const auto& sg = suggestions_[(size_t) i];
        if (ctx_.undo != nullptr) ctx_.undo->beginNewTransaction("Apply suggestion: " + juce::String(sg.title));
        autoremix::params::apply_suggestion(*ctx_.params, sg.settings);
        if (ctx_.undo != nullptr) ctx_.undo->beginNewTransaction();
        // Tempo and key follow A, so the suggestion's auto match runs.
        ctx_.mashup_target_bpm = ctx_.detected_bpm > 0.0f ? ctx_.detected_bpm : 0.0f;
        if (ctx_.detected_bpm > 0.0f) target_bpm_slider_.setValue(ctx_.detected_bpm, juce::dontSendNotification);
        ctx_.mashup_target_key = "";
        target_key_combo_.setSelectedItemIndex(0, juce::dontSendNotification);
        template_combo_.setSelectedItemIndex(0, juce::dontSendNotification);
        ctx_.selected_mashup_preset_idx = -1;
        showStatus("Applied: " + juce::String(sg.title) + " (Ctrl+Z to undo)", AR::COMMENT);
    }

    void showStatus(const juce::String& text, juce::uint32 colour)
    {
        status_lbl_.setText(text, juce::dontSendNotification);
        status_lbl_.setColour(juce::Label::textColourId, juce::Colour(colour));
        status_lbl_.setVisible(text.isNotEmpty());
    }

    void handlePreview()
    {
        if (!ctx_.run_mashup || ctx_.file_path.isEmpty() || ctx_.file_path_b.isEmpty()) return;
        auto params = buildParams();
        params.preview = true;
        preview_btn_.setEnabled(false);
        generate_btn_.setEnabled(false);
        showStatus("Rendering the preview...", AR::COMMENT);
        ctx_.run_mashup(std::move(params),
                        autoremix::jobs::guarded<autoremix::MashupResult>(
                            alive_,
                            [this](autoremix::MashupResult r) {
                                preview_btn_.setEnabled(haveAnalyses());
                                generate_btn_.setEnabled(true);
                                if (!r.success) {
                                    showStatus("Preview failed: " + juce::String(r.error_message), AR::ERR);
                                    return;
                                }
                                const int at = (int) std::lround(r.preview_start_sec);
                                showStatus("Preview from " + juce::String(at / 60) + ":"
                                               + juce::String(at % 60).paddedLeft('0', 2)
                                               + (r.note.empty() ? juce::String() : ". " + juce::String(r.note)),
                                           AR::COMMENT);
                                if (ctx_.play_preview)
                                    ctx_.play_preview(juce::File(juce::String(r.output_path.string())));
                            }));
    }

    static void layoutStemRow(StemRow& row, juce::Rectangle<int> r)
    {
        auto lblArea = r.removeFromLeft(70);
        row.lbl.setBounds(lblArea.reduced(0, 8));
        row.gain.setBounds(r.reduced(4, 6));
    }

    void initAdvancedSlider(juce::Label& lbl, const char* text, juce::Slider& slider,
                            const char* param_id, const juce::String& suffix = {})
    {
        addAndMakeVisible(lbl);
        lbl.setText(text, juce::dontSendNotification);
        lbl.setFont(AR::font(AR::FontRole::mono_label));
        lbl.setColour(juce::Label::textColourId, juce::Colour(AR::COMMENT));
        lbl.setVisible(false);

        addAndMakeVisible(slider);
        slider.setSliderStyle(juce::Slider::LinearHorizontal);
        slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 60, 22);
        if (suffix.isNotEmpty()) slider.setTextValueSuffix(suffix);
        slider.setVisible(false);
        attach(slider, param_id);
    }

    void populateTemplateCombo()
    {
        template_combo_.clear(juce::dontSendNotification);
        template_combo_.addItem("Free mix", 1);
        for (size_t i = 0; i < ctx_.mashup_presets.size(); ++i)
            template_combo_.addItem(ctx_.mashup_presets[i].name, (int)(i + 2));
        template_combo_.setSelectedItemIndex(0, juce::dontSendNotification);
    }

    void applyTemplate(int comboIdx)
    {
        if (comboIdx <= 0 || (size_t)(comboIdx - 1) >= ctx_.mashup_presets.size()) {
            ctx_.selected_mashup_preset_idx = -1;
            return;
        }
        const auto& p = ctx_.mashup_presets[(size_t)(comboIdx - 1)];
        ctx_.selected_mashup_preset_idx = comboIdx - 1;
        if (ctx_.params != nullptr) {            // knobs + gains: one undo step
            if (ctx_.undo != nullptr) ctx_.undo->beginNewTransaction("Mashup template " + juce::String(p.name));
            autoremix::params::apply_mashup_template(*ctx_.params, p);
        }
        if (p.target_bpm_mode == "absolute" && p.target_bpm_absolute > 0.0f)
            ctx_.mashup_target_bpm = p.target_bpm_absolute;
        if (p.target_key_mode == "absolute" && !p.target_key_absolute.empty())
            ctx_.mashup_target_key = juce::String(p.target_key_absolute);

        target_bpm_slider_   .setValue(ctx_.mashup_target_bpm,               juce::dontSendNotification);
    }

    void updateAdvancedVisibility()
    {
        const bool on = advanced_open_ && !is_rendering_;
        for (auto* c : advancedComponents()) c->setVisible(on);
    }

    std::array<juce::Component*, 10> advancedComponents()
    {
        return { &tempo_mod_lbl_,    &tempo_mod_slider_,
                 &master_pitch_lbl_, &master_pitch_slider_,
                 &master_reverb_lbl_,&master_reverb_slider_,
                 &reverb_room_lbl_,  &reverb_room_slider_,
                 &hpf_b_lbl_,        &hpf_b_slider_ };
    }

    void setRendering(bool on)
    {
        is_rendering_ = on;
        const bool show_config = !on;

        // Header + analysis
        header_lbl_  .setVisible(show_config);
        a_header_lbl_.setVisible(show_config);
        a_info_lbl_  .setVisible(show_config);
        b_header_lbl_.setVisible(show_config);
        b_info_lbl_  .setVisible(show_config);

        // 8 stem rows
        for (auto& r : rows_a_) { r.lbl.setVisible(show_config); r.gain.setVisible(show_config); }
        for (auto& r : rows_b_) { r.lbl.setVisible(show_config); r.gain.setVisible(show_config); }

        // Target controls
        target_bpm_lbl_   .setVisible(show_config);
        target_bpm_slider_.setVisible(show_config);
        target_key_lbl_   .setVisible(show_config);
        target_key_combo_ .setVisible(show_config);
        status_lbl_       .setVisible(show_config && status_lbl_.getText().isNotEmpty());
        back_btn_         .setVisible(show_config);
        generate_btn_     .setVisible(show_config);

        // Suggestions
        for (juce::Component* c : std::initializer_list<juce::Component*> {
                 &suggest_lbl_, &suggest_combo_, &reasons_lbl_, &apply_btn_, &preview_btn_,
                 &mode_lbl_, &mode_combo_, &arrangement_lbl_, &arrangement_combo_,
                 &transition_lbl_, &transition_combo_ })
            c->setVisible(show_config);

        // Template combo + advanced toggle
        template_lbl_   .setVisible(show_config);
        template_combo_ .setVisible(show_config);
        advanced_btn_   .setVisible(show_config);
        updateAdvancedVisibility();

        // Rendering overlay
        rendering_header_lbl_ .setVisible(on);
        rendering_elapsed_lbl_.setVisible(on);
        rendering_hint_lbl_   .setVisible(on);
        rendering_time_lbl_   .setVisible(on);

        if (on) {
            render_start_ms_ = juce::Time::getMillisecondCounterHiRes();
            rendering_elapsed_lbl_.setText("0 s", juce::dontSendNotification);
            startTimer(500);
        } else {
            stopTimer();
        }
        repaint();
    }

    static juce::String filenameOf(const juce::String& path)
    {
        if (path.isEmpty()) return "(no file)";
        return juce::File(path).getFileName();
    }

    void handleGenerate()
    {
        if (!ctx_.run_mashup) {
            status_lbl_.setText("run_mashup callback not wired",
                                juce::dontSendNotification);
            status_lbl_.setVisible(true);
            return;
        }
        if (ctx_.file_path.isEmpty() || ctx_.file_path_b.isEmpty()) {
            status_lbl_.setText("Both files A and B must be loaded",
                                juce::dontSendNotification);
            status_lbl_.setVisible(true);
            return;
        }

        generate_btn_.setEnabled(false);
        status_lbl_.setText("", juce::dontSendNotification);
        setRendering(true);

        auto params = buildParams();
        generated_params_ = params;   // the stem export renders with these (37-02)

        // The job can finish after this screen is gone (R-02): guard on our Lifetime.
        ctx_.run_mashup(std::move(params),
                        autoremix::jobs::guarded<autoremix::MashupResult>(
                            alive_,
                            [this](autoremix::MashupResult r) { handleResult(std::move(r)); }));
    }

    autoremix::MashupParams buildParams() const
    {
        autoremix::MashupParams params;
        params.file_a = std::filesystem::path(ctx_.file_path.toStdString());
        params.file_b = std::filesystem::path(ctx_.file_path_b.toStdString());
        if (!ctx_.separators.empty()
            && ctx_.selected_separator_idx >= 0
            && (size_t)ctx_.selected_separator_idx < ctx_.separators.size())
            params.separator_id = ctx_.separators[(size_t)ctx_.selected_separator_idx].id;
        // A target BPM counts only when moved off A's tempo: otherwise the
        // mashup follows A and the auto tempo ratio can run (36-04).
        params.target_bpm              = ctx_.mashup_target_bpm;
        params.has_target_bpm          = ctx_.mashup_target_bpm > 0.0f
                                      && (ctx_.detected_bpm <= 0.0f
                                          || std::abs(ctx_.mashup_target_bpm - ctx_.detected_bpm) > 0.05f);
        params.target_key              = ctx_.mashup_target_key.toStdString();
        if (ctx_.params != nullptr)              // knobs, stem gains, suggestion settings
            autoremix::params::fill_mashup(*ctx_.params, params);
        return params;
    }

    void handleResult(autoremix::MashupResult r)
    {
        setRendering(false);
        if (!r.success) {
            status_lbl_.setText("Error: " + juce::String(r.error_message),
                                juce::dontSendNotification);
            status_lbl_.setColour(juce::Label::textColourId,
                                  juce::Colour(AR::ERR));
            status_lbl_.setVisible(true);
            generate_btn_.setEnabled(true);
            return;
        }
        ctx_.mashup_output_path = juce::String(r.output_path.string());
        ctx_.output_path        = ctx_.mashup_output_path;
        ctx_.render_is_mashup   = true;
        ctx_.shown_mashup_params = generated_params_;
        if (ctx_.set_status)
            ctx_.set_status("Mashup ready: " + juce::String(r.length_sec, 1) + " s"
                            + (r.note.empty() ? juce::String() : ". " + juce::String(r.note)));
        if (ctx_.navigate) ctx_.navigate(ScreenId::Render);
    }

    autoremix::MashupParams generated_params_;   // of the last Generate (37-02)
    juce::Label header_lbl_;

    juce::Label a_header_lbl_, a_info_lbl_;
    juce::Label b_header_lbl_, b_info_lbl_;

    std::array<StemRow, 4> rows_a_;
    std::array<StemRow, 4> rows_b_;

    juce::Label  target_bpm_lbl_;
    juce::Slider target_bpm_slider_;

    juce::Label    target_key_lbl_;
    juce::ComboBox target_key_combo_;

    juce::Label      status_lbl_;
    juce::TextButton back_btn_;
    juce::TextButton generate_btn_;

    juce::Label rendering_header_lbl_;
    juce::Label rendering_elapsed_lbl_;
    juce::Label rendering_hint_lbl_;
    juce::Label rendering_time_lbl_;
    bool        is_rendering_   = false;
    double      render_start_ms_ = 0.0;

    juce::Label    template_lbl_;
    juce::ComboBox template_combo_;
    juce::TextButton advanced_btn_;
    bool advanced_open_ = false;

    juce::Label  tempo_mod_lbl_;    juce::Slider tempo_mod_slider_;
    juce::Label  master_pitch_lbl_; juce::Slider master_pitch_slider_;
    juce::Label  master_reverb_lbl_;juce::Slider master_reverb_slider_;
    juce::Label  reverb_room_lbl_;  juce::Slider reverb_room_slider_;
    juce::Label  hpf_b_lbl_;        juce::Slider hpf_b_slider_;

    // Suggestions (36-04)
    juce::Label      suggest_lbl_;
    juce::ComboBox   suggest_combo_;
    juce::Label      reasons_lbl_;
    juce::TextButton apply_btn_, preview_btn_;
    juce::Label      mode_lbl_, arrangement_lbl_, transition_lbl_;
    juce::ComboBox   mode_combo_, arrangement_combo_, transition_combo_;
    std::vector<autoremix::dsp::suggestions::Suggestion> suggestions_;
    int divider_top_ = kHeaderH;   // the column divider starts under the suggestions

    // After every control they bind: destroyed first.
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>> attachments_;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>> combo_attachments_;

    autoremix::jobs::Lifetime alive_ = autoremix::jobs::make_lifetime();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ScreenMashup)
};
