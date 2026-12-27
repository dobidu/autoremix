#pragma once
// Stem separation method picker: a label and a combo bound to
// ScreenContext::selected_separator_idx. Shown on the first screen (picked
// before Prepare Stems) and on the stems screen (separate again with another
// method).

#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <functional>
#include <string>

#include "AutoRemixLookAndFeel.h"
#include "ScreenContext.h"

class SeparatorPicker : public juce::Component
{
public:
    explicit SeparatorPicker(ScreenContext& ctx) : ctx_(ctx)
    {
        addAndMakeVisible(label_);
        label_.setText("Separation", juce::dontSendNotification);
        label_.setFont(AR::font(AR::FontRole::section_label));
        label_.setColour(juce::Label::textColourId, juce::Colour(AR::COMMENT));
        label_.setJustificationType(juce::Justification::centredRight);

        addAndMakeVisible(combo_);
        combo_.setComponentID("separator_picker");
        combo_.setColour(juce::ComboBox::backgroundColourId, juce::Colour(AR::ELEVATED));
        combo_.setColour(juce::ComboBox::outlineColourId,    juce::Colour(AR::SURFACE));
        combo_.setColour(juce::ComboBox::arrowColourId,      juce::Colour(AR::FG));
        combo_.setTooltip("How the song is split into stems: the fast split takes seconds; "
                          "Demucs (machine learning) is cleaner but takes longer");
        combo_.onChange = [this] {
            const int i = combo_.getSelectedItemIndex();
            if (i < 0) return;
            ctx_.selected_separator_idx = i;
            if (onChange) onChange();
        };
        refresh();
    }

    /** Reloads the methods and shows the context's selection. */
    void refresh()
    {
        combo_.clear(juce::dontSendNotification);
        for (int i = 0; i < (int) ctx_.separators.size(); ++i)
            combo_.addItem(ctx_.separators[(size_t) i].display_name, i + 1);
        if (!ctx_.separators.empty())
            combo_.setSelectedItemIndex(std::clamp(ctx_.selected_separator_idx, 0,
                                                   (int) ctx_.separators.size() - 1),
                                        juce::dontSendNotification);
        combo_.setEnabled(!ctx_.separators.empty());
    }

    /** Selects the method with this id, if listed (no change callback). */
    void select_id(const std::string& id)
    {
        for (int i = 0; i < (int) ctx_.separators.size(); ++i)
            if (ctx_.separators[(size_t) i].id == id) {
                ctx_.selected_separator_idx = i;
                combo_.setSelectedItemIndex(i, juce::dontSendNotification);
            }
    }

    /** Id of the selected method ("" when none is listed). */
    std::string selected_id() const
    {
        const int i = combo_.getSelectedItemIndex();
        return i >= 0 && i < (int) ctx_.separators.size() ? ctx_.separators[(size_t) i].id : std::string();
    }

    /** Display name for a method id (the id itself when not listed). */
    juce::String name_of(const std::string& id) const
    {
        for (const auto& s : ctx_.separators)
            if (s.id == id) return s.display_name;
        return juce::String(id);
    }

    std::function<void()> onChange;

    void resized() override
    {
        auto b = getLocalBounds();
        label_.setBounds(b.removeFromLeft(88));
        b.removeFromLeft(8);
        combo_.setBounds(b);
    }

private:
    ScreenContext&  ctx_;
    juce::Label     label_;
    juce::ComboBox  combo_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SeparatorPicker)
};
