#pragma once

#include <array>
#include <cstddef>
#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "model/ThereminSettings.h"
#include "model/Track.h"

#include "TrackColours.h"

namespace looper
{
/**
    Editor for the selected Theremin track's sound (model::ThereminSettings):
    one slider per setting, the same six the NatNet-Theremin client has.

    Built like PianoPane, and like it owns no document state: it shows a
    settings snapshot and reports intent through the callbacks.
*/
class ThereminPane final : public juce::Component
{
public:
    std::function<void(const model::ThereminSettings&)> onSettingsChanged;

    /** Brackets a change, so the owner can commit a whole drag as one undo
        step. */
    std::function<void()> onSettingsDragStart;
    std::function<void()> onSettingsDragEnd;

    ThereminPane()
    {
        placeholder_.setText("Select a Theremin track to edit its sound", juce::dontSendNotification);
        placeholder_.setJustificationType(juce::Justification::centred);
        placeholder_.setColour(juce::Label::textColourId, juce::Colours::white.withAlpha(0.5f));
        addAndMakeVisible(placeholder_);

        for (size_t i = 0; i < kRows.size(); ++i)
        {
            const auto& row    = kRows[i];
            auto&       slider = sliders_[i];
            auto&       label  = labels_[i];

            slider.setName(row.name);
            slider.setTooltip(row.tooltip);
            slider.setSliderStyle(juce::Slider::LinearHorizontal);
            slider.setRange(row.low, row.high, row.step);
            slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 64, 18);
            slider.setTextValueSuffix(row.suffix);
            slider.onValueChange = [this, i]
            {
                settings_.*(kRows[i].field) = (float) (sliders_[i].getValue() / kRows[i].scale);
                if (onSettingsChanged)
                    onSettingsChanged(settings_);
            };
            slider.onDragStart = [this] { if (onSettingsDragStart) onSettingsDragStart(); };
            slider.onDragEnd   = [this] { if (onSettingsDragEnd)   onSettingsDragEnd(); };
            addChildComponent(slider);

            label.setText(row.name, juce::dontSendNotification);
            label.setFont(juce::Font(juce::FontOptions(11.0f)));
            label.setInterceptsMouseClicks(false, false);
            addChildComponent(label);
        }

        setContentVisible(false);
    }

    /** Reflects @p settings without firing onSettingsChanged, and reveals the
        controls. */
    void setSettings(const model::ThereminSettings& settings)
    {
        settings_ = settings;
        for (size_t i = 0; i < kRows.size(); ++i)
            sliders_[i].setValue((double) (settings.*(kRows[i].field)) * kRows[i].scale,
                                 juce::dontSendNotification);
        setContentVisible(true);
    }

    void setNoThereminTrackSelected() { setContentVisible(false); }

    void setTrackInfo(const juce::String& name, juce::uint32 colour)
    {
        trackName_   = name;
        trackColour_ = colour;
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        if (contentVisible_)
            paintTrackHeader(g, getLocalBounds().removeFromTop(kTrackHeaderHeight),
                             trackName_, trackColour_, model::TrackType::Theremin);
    }

    void resized() override
    {
        placeholder_.setBounds(getLocalBounds());
        if (! contentVisible_)
            return;

        auto area = getLocalBounds();
        area.removeFromTop(kTrackHeaderHeight);
        area = area.reduced(6);

        // Rows shrink in a short pane rather than running off the bottom of it.
        const int count = (int) kRows.size();
        for (int i = 0; i < count; ++i)
        {
            const int height = juce::jlimit(1, kRowHeight, area.getHeight() / (count - i));
            auto      row    = area.removeFromTop(height);
            labels_[(size_t) i].setBounds(row.removeFromLeft(juce::jmin(88, row.getWidth() / 3)));
            sliders_[(size_t) i].setBounds(row.reduced(2, 0));
        }
    }

private:
    static constexpr int kRowHeight = 24;

    struct Row
    {
        const char* name;
        const char* tooltip;
        float model::ThereminSettings::* field;
        double low, high, step;
        double scale; // slider value per setting unit
        const char* suffix;
    };

    static constexpr std::array<Row, 6> kRows {{
        { "Glide", "How slowly it slides between overlapping notes - 0 is instant, 100 to 300 sounds slow and swoopy",
          &model::ThereminSettings::glideMs, 0.0, 500.0, 1.0, 1.0, " ms" },
        { "Brightness", "Adds harmonics over the fundamental - 0 is a pure sine, 100 is the most voice-like",
          &model::ThereminSettings::brightness, 0.0, 100.0, 1.0, 100.0, " %" },
        { "Vibrato rate", "Speed of the vibrato wobble",
          &model::ThereminSettings::vibratoHz, 0.0, 12.0, 0.1, 1.0, " Hz" },
        { "Vibrato depth", "How far the pitch wobbles either way - it fades in once a note is held",
          &model::ThereminSettings::vibratoCents, 0.0, 100.0, 1.0, 1.0, " cents" },
        { "Reverb mix", "How much room sound to mix in - 0 is dry, 100 is reverb only",
          &model::ThereminSettings::reverbMix, 0.0, 100.0, 1.0, 100.0, " %" },
        { "Reverb time", "How long the room's tail rings",
          &model::ThereminSettings::reverbSeconds, 0.2, 6.0, 0.1, 1.0, " s" },
    }};

    void setContentVisible(bool visible)
    {
        contentVisible_ = visible;
        placeholder_.setVisible(! visible);
        for (size_t i = 0; i < kRows.size(); ++i)
        {
            sliders_[i].setVisible(visible);
            labels_[i].setVisible(visible);
        }
        resized();
        repaint();
    }

    model::ThereminSettings settings_;
    bool                    contentVisible_ = false;
    juce::String            trackName_;
    juce::uint32            trackColour_ = 0;

    juce::Label                            placeholder_;
    std::array<juce::Slider, kRows.size()> sliders_;
    std::array<juce::Label, kRows.size()>  labels_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ThereminPane)
};

} // namespace looper
