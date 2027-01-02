#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "engine/Sf2Parser.h"
#include "model/SamplerSettings.h"
#include "model/Track.h"

#include "TrackColours.h"

namespace looper
{
/**
    Editor for the selected Sampler track: which instrument it plays, and what is
    changed about it (model::SamplerSettings).

    Built like ThereminPane, and like it owns no document state: it shows a
    settings snapshot and reports intent through the callbacks. How the
    instrument's file is getting on comes from outside too: see setStatus.
*/
class SamplerPane final : public juce::Component
{
public:
    std::function<void(const model::SamplerSettings&)> onSettingsChanged;

    /** Brackets a change, so the owner can commit a whole drag as one undo
        step. */
    std::function<void()> onSettingsDragStart;
    std::function<void()> onSettingsDragEnd;

    /** The Load button. The owner asks for a file and changes the song. */
    std::function<void()> onLoadRequested;

    SamplerPane()
    {
        load_.setButtonText("Load...");
        load_.setTooltip("An SFZ or SF2 instrument, or one recording to play across the whole keyboard");
        load_.onClick = [this] { if (onLoadRequested) onLoadRequested(); };
        addChildComponent(load_);

        presetList_.setTooltip("Which of the instruments in this file to play");
        presetList_.onChange = [this]
        {
            const int row = presetList_.getSelectedItemIndex();
            if (row < 0 || row >= (int) presets_.size())
                return;
            settings_.preset = presets_[(size_t) row].number;
            if (onSettingsDragStart) onSettingsDragStart();
            if (onSettingsChanged)   onSettingsChanged(settings_);
            if (onSettingsDragEnd)   onSettingsDragEnd();
        };
        addChildComponent(presetList_);
        for (auto* label : { &name_, &status_ })
        {
            label->setInterceptsMouseClicks(false, false);
            label->setMinimumHorizontalScale(0.7f);
            addChildComponent(*label);
        }
        status_.setFont(juce::Font(juce::FontOptions(12.0f)));

        placeholder_.setText("Select a Sampler track to choose its instrument", juce::dontSendNotification);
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
    void setSettings(const model::SamplerSettings& settings)
    {
        if (settings.file != settings_.file)
            setPresets({}, -1); // until the new one has been read
        settings_ = settings;
        const auto path = juce::String::fromUTF8(settings.file.c_str());
        name_.setText(path.isEmpty() ? juce::String("No instrument")
                                     : path.replaceCharacter('\\', '/').fromLastOccurrenceOf("/", false, false),
                      juce::dontSendNotification);
        for (size_t i = 0; i < kRows.size(); ++i)
            sliders_[i].setValue((double) (settings.*(kRows[i].field)) * kRows[i].scale,
                                 juce::dontSendNotification);
        setContentVisible(true);
    }

    /** The instruments in the file, if it is the kind with many, and which of
        them is playing. */
    void setPresets(const std::vector<engine::Sf2Parser::Preset>& presets, int playing)
    {
        const auto same = [](const auto& a, const auto& b) { return a.number == b.number && a.name == b.name; };
        if (! std::equal(presets.begin(), presets.end(), presets_.begin(), presets_.end(), same))
        {
            presets_ = presets;
            presetList_.clear(juce::dontSendNotification);
            for (size_t i = 0; i < presets_.size(); ++i)
                presetList_.addItem(juce::String(presets_[i].number / 128) + ":" + juce::String(presets_[i].number % 128).paddedLeft('0', 3)
                                        + "  " + juce::String(presets_[i].name), (int) i + 1);
            presetList_.setVisible(contentVisible_ && ! presets_.empty());
            resized();
        }
        for (size_t i = 0; i < presets_.size(); ++i)
            if (presets_[i].number == playing)
                presetList_.setSelectedItemIndex((int) i, juce::dontSendNotification);
    }

    /** A line on how the instrument is getting on. @p warn is for what the user
        would want to put right. */
    void setStatus(const juce::String& text, bool warn)
    {
        status_.setText(text, juce::dontSendNotification);
        status_.setColour(juce::Label::textColourId, warn ? juce::Colours::orange : juce::Colours::white.withAlpha(0.6f));
    }

    void setNoSamplerTrackSelected() { setContentVisible(false); }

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
                             trackName_, trackColour_, model::TrackType::Sampler);
    }

    void resized() override
    {
        placeholder_.setBounds(getLocalBounds());
        if (! contentVisible_)
            return;

        auto area = getLocalBounds();
        area.removeFromTop(kTrackHeaderHeight);
        area = area.reduced(6);

        auto top = area.removeFromTop(juce::jmin(26, area.getHeight() / 3));
        load_.setBounds(top.removeFromLeft(juce::jmin(80, top.getWidth() / 2)).reduced(1));
        if (! presets_.empty())
            presetList_.setBounds(top.removeFromRight(top.getWidth() / 2).reduced(1));
        name_.setBounds(top.reduced(4, 0));
        status_.setBounds(area.removeFromTop(juce::jmin(20, area.getHeight() / 4)));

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
        float model::SamplerSettings::* field;
        double low, high, step;
        double scale; // slider value per setting unit
        const char* suffix;
    };

    static constexpr std::array<Row, 5> kRows {{
        { "Level", "How loud the instrument plays, before the track's effects",
          &model::SamplerSettings::gainDb, -36.0, 12.0, 0.5, 1.0, " dB" },
        { "Transpose", "Moves every note up or down. Far from where it was recorded, an instrument stops sounding like itself",
          &model::SamplerSettings::transpose, -24.0, 24.0, 1.0, 1.0, " st" },
        { "Attack", "Makes notes start more slowly than they were recorded",
          &model::SamplerSettings::attackMs, 0.0, 2000.0, 1.0, 1.0, " ms" },
        { "Release", "Makes notes ring on for longer once let go, on top of the instrument's own release",
          &model::SamplerSettings::releaseMs, 0.0, 5000.0, 10.0, 1.0, " ms" },
        { "Dynamics", "How much playing softly turns a note down. The recordings chosen for soft notes don't change",
          &model::SamplerSettings::dynamics, 0.0, 100.0, 1.0, 100.0, " %" },
    }};

    void setContentVisible(bool visible)
    {
        contentVisible_ = visible;
        placeholder_.setVisible(! visible);
        for (juce::Component* part : { (juce::Component*) &load_, (juce::Component*) &name_, (juce::Component*) &status_ })
            part->setVisible(visible);
        presetList_.setVisible(visible && ! presets_.empty());
        for (size_t i = 0; i < kRows.size(); ++i)
        {
            sliders_[i].setVisible(visible);
            labels_[i].setVisible(visible);
        }
        resized();
        repaint();
    }

    model::SamplerSettings settings_;
    bool                    contentVisible_ = false;
    juce::String            trackName_;
    juce::uint32            trackColour_ = 0;

    juce::Label                            placeholder_, name_, status_;
    juce::TextButton                       load_;
    juce::ComboBox                         presetList_;
    std::vector<engine::Sf2Parser::Preset> presets_;
    std::array<juce::Slider, kRows.size()> sliders_;
    std::array<juce::Label, kRows.size()>  labels_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SamplerPane)
};

} // namespace looper
