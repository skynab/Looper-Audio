#pragma once

#include <array>
#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "engine/PianoTone.h"
#include "model/PianoSettings.h"
#include "model/Track.h"

#include "TrackColours.h"

namespace looper
{
/**
    Editor for the selected Piano track's sound (model::PianoSettings): a row of
    one-click tones over one slider per setting.

    Notes are written in the Keys pane like any other MIDI track's, so unlike
    the fretboard this has no playing surface of its own — the keyboard already
    is one.

    Owns no document state: it shows a settings snapshot and reports intent
    through the callbacks.
*/
class PianoPane final : public juce::Component
{
public:
    std::function<void(const model::PianoSettings&)> onSettingsChanged;

    /** Brackets a change, so the owner can commit a whole drag as one undo
        step — the same pair SynthEditor and FretboardPane have. */
    std::function<void()> onSettingsDragStart;
    std::function<void()> onSettingsDragEnd;

    /** A one-click starting tone — see model::presetForPianoTone, which is
        what knows the values. */
    std::function<void(engine::PianoTone)> onPianoToneRequested;

    PianoPane()
    {
        placeholder_.setText("Select a Piano track to edit its sound", juce::dontSendNotification);
        placeholder_.setJustificationType(juce::Justification::centred);
        placeholder_.setColour(juce::Label::textColourId, juce::Colours::white.withAlpha(0.5f));
        addAndMakeVisible(placeholder_);

        for (int i = 0; i < engine::kNumPianoTones; ++i)
        {
            const auto tone   = (engine::PianoTone) i;
            auto*      button = toneButtons_.add(new juce::TextButton(engine::pianoToneName(tone)));
            button->onClick   = [this, tone] { if (onPianoToneRequested) onPianoToneRequested(tone); };
            addChildComponent(button);
        }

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
    void setSettings(const model::PianoSettings& settings)
    {
        settings_ = settings;
        for (size_t i = 0; i < kRows.size(); ++i)
            sliders_[i].setValue((double) (settings.*(kRows[i].field)) * kRows[i].scale,
                                 juce::dontSendNotification);
        setContentVisible(true);
    }

    void setNoPianoTrackSelected() { setContentVisible(false); }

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
                             trackName_, trackColour_, model::TrackType::Piano);
    }

    void resized() override
    {
        placeholder_.setBounds(getLocalBounds());
        if (! contentVisible_)
            return;

        auto area = getLocalBounds();
        area.removeFromTop(kTrackHeaderHeight);
        area = area.reduced(6);

        // Divide what's there rather than imposing a minimum width — see the
        // same loop in FretboardPane.
        auto toneRow = area.removeFromTop(kRowHeight);
        for (int i = 0; i < toneButtons_.size(); ++i)
        {
            const int width = juce::jmax(1, toneRow.getWidth() / (toneButtons_.size() - i));
            toneButtons_[i]->setBounds(toneRow.removeFromLeft(width).reduced(1));
        }
        area.removeFromTop(4);

        // Rows shrink in a short pane rather than running off the bottom of it.
        const int count = (int) kRows.size();
        for (int i = 0; i < count; ++i)
        {
            const int height = juce::jlimit(1, kRowHeight, area.getHeight() / (count - i));
            auto      row    = area.removeFromTop(height);
            labels_[(size_t) i].setBounds(row.removeFromLeft(juce::jmin(76, row.getWidth() / 3)));
            sliders_[(size_t) i].setBounds(row.reduced(2, 0));
        }
    }

private:
    static constexpr int kRowHeight = 24;

    /** One slider: which setting it drives and how it is shown. A table, so a
        control can't be laid out without also being parented and wired. */
    struct Row
    {
        const char* name;
        const char* tooltip;
        float model::PianoSettings::* field;
        double low, high, step;
        double scale; // slider value per setting unit
        const char* suffix;
    };

    static constexpr std::array<Row, 11> kRows {{
        { "Sustain", "How long the lowest strings ring - higher notes are always shorter",
          &model::PianoSettings::decaySeconds, 2.0, 40.0, 0.5, 1.0, " s" },
        { "Brightness", "How much of each string's top end survives as it rings",
          &model::PianoSettings::brightness, 0.0, 100.0, 1.0, 100.0, " %" },
        { "Hammer", "Soft felt to hard - harder hammers give a sharper, brighter attack",
          &model::PianoSettings::hammerHardness, 0.0, 100.0, 1.0, 100.0, " %" },
        { "Strike pos", "Where along the string the hammer lands",
          &model::PianoSettings::strikePosition, 5.0, 50.0, 0.5, 100.0, " %" },
        { "Detune", "How far apart each note's strings are tuned - a little is natural, a lot is honky-tonk",
          &model::PianoSettings::detuneCents, 0.0, 25.0, 0.1, 1.0, " cents" },
        { "Bridge", "How strongly the strings are joined - more gives a faster first decay and a longer tail",
          &model::PianoSettings::coupling, 0.0, 100.0, 1.0, 100.0, " %" },
        { "Stiffness", "How far the overtones stretch sharp, strongest in the lowest and highest notes",
          &model::PianoSettings::stiffness, 0.0, 100.0, 1.0, 100.0, " %" },
        { "Soundboard", "How much of the wooden soundboard is heard over the bare strings",
          &model::PianoSettings::soundboard, 0.0, 100.0, 1.0, 100.0, " %" },
        { "Resonance", "With the pedal down, how much the strings you didn't play ring along",
          &model::PianoSettings::resonance, 0.0, 100.0, 1.0, 100.0, " %" },
        { "Width", "Spreads the keyboard across the speakers, low notes left and high notes right",
          &model::PianoSettings::stereoWidth, 0.0, 100.0, 1.0, 100.0, " %" },
        { "Damper", "How firmly a released key stops its strings",
          &model::PianoSettings::damperStrength, 0.0, 100.0, 1.0, 100.0, " %" },
    }};

    void setContentVisible(bool visible)
    {
        contentVisible_ = visible;
        placeholder_.setVisible(! visible);
        for (auto* button : toneButtons_)
            button->setVisible(visible);
        for (size_t i = 0; i < kRows.size(); ++i)
        {
            sliders_[i].setVisible(visible);
            labels_[i].setVisible(visible);
        }
        resized();
        repaint();
    }

    model::PianoSettings settings_;
    bool                 contentVisible_ = false;
    juce::String         trackName_;
    juce::uint32         trackColour_ = 0;

    juce::Label                             placeholder_;
    juce::OwnedArray<juce::TextButton>      toneButtons_;
    std::array<juce::Slider, kRows.size()>  sliders_;
    std::array<juce::Label, kRows.size()>   labels_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PianoPane)
};

} // namespace looper
