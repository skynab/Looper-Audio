#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <array>
#include <functional>
#include <vector>

#include "engine/SynthTone.h"
#include "model/SynthSettings.h"
#include "model/Track.h"

#include "TrackColours.h"

namespace looper
{
/**
    Editor for the currently selected Instrument track's timbre
    (model::SynthSettings): oscillator waveform, amp envelope, an optional
    per-voice filter, and an output trim — organized into labelled sections
    the way Reason's Objekt panel groups Oscillator/Filter/Amp controls,
    built from this app's existing plain slider/combo-box widgets rather than
    a new rotary-knob look, to stay visually consistent with the rest of the
    app (see the Mixer master panel's filter/delay/reverb controls).

    Shows a centred placeholder instead of the controls when no Instrument
    track is selected (see setNoTrackSelected) — Drum and Audio tracks have
    no synth to edit.
*/
class SynthEditor final : public juce::Component
{
public:
    // Fires with the whole updated settings on any control change — cheap
    // enough to always send the full struct rather than one callback per
    // field (mirrors how MainComponent::syncEngineTracks already pushes every
    // field together).
    std::function<void(const model::SynthSettings&)> onSettingsChanged;

    /** Brackets a change to the settings, so the owner can commit the whole
        drag as one undo step — see EffectChainPanel's identical pair, which
        this mirrors for the same reason: settings are one struct changed as
        a unit, not one field per callback. */
    std::function<void()> onSettingsDragStart;
    std::function<void()> onSettingsDragEnd;

    /** Presets are named elsewhere (MainComponent owns the files); this pane
        only shows names and reports intent, the same separation ArrangementView
        keeps from track colours and EffectChainPanel keeps from the plugin
        list. Index is into whatever list setPresetNames() was last given. */
    std::function<void(int index)> onPresetSelected;
    std::function<void()>          onSavePresetRequested;
    std::function<void(int index)> onDeletePresetRequested;

    /** A one-click starting sound: settings plus an effect chain tuned for
        the picked engine::SynthTone — see model::presetForSynthTone, which
        is what actually knows the values, the same way this pane never has
        document mutation logic of its own. Complements the preset box above
        rather than replacing it: these are always present and can't be
        deleted, where a saved preset is a file the user made. */
    std::function<void(engine::SynthTone)> onSynthToneRequested;

    SynthEditor()
    {
        placeholderLabel_.setText("Select an Instrument track to edit its synth", juce::dontSendNotification);
        placeholderLabel_.setJustificationType(juce::Justification::centred);
        placeholderLabel_.setColour(juce::Label::textColourId, juce::Colours::white.withAlpha(0.5f));
        addAndMakeVisible(placeholderLabel_);

        // "(no preset)" occupies id 1 so that loading a project whose synth
        // doesn't match any saved preset has something honest to show,
        // rather than the box silently defaulting to whatever preset
        // happens to be first.
        presetBox_.addItem("(no preset)", 1);
        presetBox_.setSelectedId(1, juce::dontSendNotification);
        presetBox_.onChange = [this]
        {
            const int index = presetBox_.getSelectedId() - 2; // -1 for "(no preset)", -1 for 1-based ids
            if (index >= 0 && onPresetSelected)
                onPresetSelected(index);
        };
        addAndMakeVisible(presetBox_);

        savePresetButton_.setButtonText("Save...");
        savePresetButton_.setTooltip("Save this track's synth and effect chain as a new preset");
        savePresetButton_.onClick = [this] { if (onSavePresetRequested) onSavePresetRequested(); };
        addAndMakeVisible(savePresetButton_);

        deletePresetButton_.setButtonText("Delete");
        deletePresetButton_.setTooltip("Delete the selected preset");
        deletePresetButton_.onClick = [this]
        {
            const int index = presetBox_.getSelectedId() - 2;
            if (index >= 0 && onDeletePresetRequested)
                onDeletePresetRequested(index);
        };
        addAndMakeVisible(deletePresetButton_);

        // Tone templates: one button per engine::SynthTone, each applying a
        // whole SynthSettings + effect chain in one click. Laid out the same "divide what's actually there" way FretboardPane
        // lays out its guitar tones.
        for (int i = 0; i < engine::kNumSynthTones; ++i)
        {
            const auto tone   = (engine::SynthTone) i;
            auto*      button = toneButtons_.add(new juce::TextButton(engine::synthToneName(tone)));
            button->onClick   = [this, tone] { if (onSynthToneRequested) onSynthToneRequested(tone); };
            addAndMakeVisible(button);
        }

        setupSectionHeader(oscHeader_, "Oscillator");
        waveformBox_.addItem("Sine", 1);
        waveformBox_.addItem("Saw", 2);
        waveformBox_.addItem("Square", 3);
        waveformBox_.addItem("Triangle", 4);
        waveformBox_.setSelectedId(1, juce::dontSendNotification);
        waveformBox_.onChange = [this]
        {
            reportInstantEdit([this] { settings_.waveform = waveformBox_.getSelectedId() - 1; notify(); });
        };
        addAndMakeVisible(waveformBox_);

        setupSectionHeader(osc2Header_, "Second Oscillator");
        for (int i = 0; i < waveformBox_.getNumItems(); ++i)
            osc2WaveformBox_.addItem(waveformBox_.getItemText(i), i + 1);
        osc2WaveformBox_.setSelectedId(1, juce::dontSendNotification);
        osc2WaveformBox_.onChange = [this]
        {
            reportInstantEdit([this] { settings_.osc2Waveform = osc2WaveformBox_.getSelectedId() - 1; notify(); });
        };
        addAndMakeVisible(osc2WaveformBox_);
        setupSectionHeader(fmHeader_, "FM");

        setupSectionHeader(ampHeader_, "Amp Envelope");
        setupSectionHeader(filterEnvHeader_, "Filter Envelope");

        for (size_t i = 0; i < kRows.size(); ++i)
            setupRow(i);

        setupSectionHeader(filterHeader_, "Filter");
        filterEnabledButton_.setButtonText("On");
        filterEnabledButton_.setClickingTogglesState(true);
        filterEnabledButton_.onClick = [this]
        {
            reportInstantEdit([this]
            {
                settings_.filterEnabled = filterEnabledButton_.getToggleState();
                updateFilterControlsEnabled();
                notify();
            });
        };
        addAndMakeVisible(filterEnabledButton_);

        filterModeBox_.addItem("Low-pass", 1);
        filterModeBox_.addItem("High-pass", 2);
        filterModeBox_.addItem("Band-pass", 3);
        filterModeBox_.setSelectedId(1, juce::dontSendNotification);
        filterModeBox_.onChange = [this]
        {
            reportInstantEdit([this]
            {
                settings_.filterMode = juce::jmax(0, filterModeBox_.getSelectedId() - 1);
                notify();
            });
        };
        addAndMakeVisible(filterModeBox_);

        filterSlopeBox_.addItem("12 dB", 1);
        filterSlopeBox_.addItem("24 dB", 2);
        filterSlopeBox_.setSelectedId(1, juce::dontSendNotification);
        filterSlopeBox_.setTooltip("How steeply the filter cuts, per octave - 24 is darker and heavier");
        filterSlopeBox_.onChange = [this]
        {
            reportInstantEdit([this] { settings_.filterSteep = filterSlopeBox_.getSelectedId() == 2; notify(); });
        };
        addAndMakeVisible(filterSlopeBox_);

        setupSectionHeader(outputHeader_, "Output");

        updateFilterControlsEnabled();
        setControlsVisible(false);
    }

    /** Reflects @p settings without firing onSettingsChanged, and reveals the
        controls (hiding the placeholder). Called whenever the selected track
        changes, or its synth settings change from elsewhere (undo/redo). */
    void setSettings(const model::SynthSettings& settings)
    {
        settings_ = settings;

        waveformBox_.setSelectedId(settings.waveform + 1, juce::dontSendNotification);
        osc2WaveformBox_.setSelectedId(settings.osc2Waveform + 1, juce::dontSendNotification);
        for (size_t i = 0; i < kRows.size(); ++i)
            sliders_[i].setValue(kRows[i].get(settings) * kRows[i].scale, juce::dontSendNotification);
        filterEnabledButton_.setToggleState(settings.filterEnabled, juce::dontSendNotification);
        filterModeBox_.setSelectedId(settings.filterMode + 1, juce::dontSendNotification);
        filterSlopeBox_.setSelectedId(settings.filterSteep ? 2 : 1, juce::dontSendNotification);

        updateFilterControlsEnabled();
        setControlsVisible(true);

        // Selecting a track (or undoing/redoing into different settings)
        // doesn't correspond to any particular saved preset — leaving the
        // box on whatever it last showed would claim otherwise.
        presetBox_.setSelectedId(1, juce::dontSendNotification);
    }

    /** The names of the presets available to load, in the order they should
        be listed — MainComponent owns the actual files, this only shows
        what it's told. */
    void setPresetNames(const juce::StringArray& names)
    {
        presetBox_.clear(juce::dontSendNotification);
        presetBox_.addItem("(no preset)", 1);
        for (int i = 0; i < names.size(); ++i)
            presetBox_.addItem(names[i], i + 2);
        presetBox_.setSelectedId(1, juce::dontSendNotification);
    }

    /** Shows the placeholder instead of the controls — the selected track
        isn't an Instrument track (or none is selected). */
    void setNoTrackSelected(const juce::String& reason = "Select an Instrument track to edit its synth")
    {
        placeholderLabel_.setText(reason, juce::dontSendNotification);
        setControlsVisible(false);
    }

    /** Which track this is, so the header says so — this tab's title never
        changes per track, so without this there was no on-screen way to
        tell which track's patch was actually open after switching tracks
        while parked here. */
    void setTrackInfo(const juce::String& name, juce::uint32 colour)
    {
        trackName_   = name;
        trackColour_ = colour;
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        if (controlsVisible_)
            paintTrackHeader(g, headerBounds(), trackName_, trackColour_, model::TrackType::Instrument);
    }

    void resized() override
    {
        placeholderLabel_.setBounds(getLocalBounds());

        if (! controlsVisible_)
            return;

        auto area = getLocalBounds();
        area.removeFromTop(kTrackHeaderHeight);
        area = area.reduced(juce::jmin(10, area.getWidth() / 12), juce::jmin(8, area.getHeight() / 12));

        // Everything is a line of the same height, a few at the top and then
        // columns of them, so a short pane squeezes the lines rather than
        // losing the last ones off the bottom.
        const bool wide       = area.getWidth() >= kWidthForThreeColumns;
        const int  toneLines  = wide ? 1 : 2;
        const int  lineHeight = juce::jlimit(1, kRowHeight, area.getHeight()
                                    / (1 + toneLines + (wide ? kLinesInThreeColumns : kLinesInTwoColumns)));

        auto      presetRow   = area.removeFromTop(lineHeight);
        const int buttonWidth = juce::jmin(64, presetRow.getWidth() / 4);
        deletePresetButton_.setBounds(presetRow.removeFromRight(buttonWidth).reduced(1, 0));
        savePresetButton_.setBounds(presetRow.removeFromRight(buttonWidth).reduced(1, 0));
        presetBox_.setBounds(presetRow.reduced(1, 0));

        // Divide what's actually there rather than imposing a minimum width:
        // a minimum overflows the row in a narrow pane and the buttons past
        // the edge get zero width - present, hit-testable at nothing, and
        // indistinguishable from a button that doesn't work. Same loop, and
        // same reason, as FretboardPane's tone row.
        const int perLine = (toneButtons_.size() + toneLines - 1) / toneLines;
        for (int first = 0; first < toneButtons_.size(); first += perLine)
        {
            auto      toneRow = area.removeFromTop(lineHeight);
            const int end     = juce::jmin(first + perLine, toneButtons_.size());
            for (int i = first; i < end; ++i)
            {
                const int width = juce::jmax(1, toneRow.getWidth() / (end - i));
                toneButtons_[i]->setBounds(toneRow.removeFromLeft(width).reduced(1, 0));
            }
        }

        using enum Section;
        const std::vector<std::vector<Section>> columns = wide
            ? std::vector<std::vector<Section>> { { Oscillator, Output }, { SecondOscillator, Fm, Amp }, { Filter, FilterEnvelope } }
            : std::vector<std::vector<Section>> { { Oscillator, SecondOscillator, Fm }, { Filter, FilterEnvelope, Amp, Output } };

        for (size_t c = 0; c < columns.size(); ++c)
        {
            auto column = area.removeFromLeft(area.getWidth() / (int) (columns.size() - c));
            column      = column.withTrimmedLeft(c > 0 ? 3 : 0).withTrimmedRight(c + 1 < columns.size() ? 3 : 0);
            for (const auto section : columns[c])
                layoutSection(section, column, lineHeight);
        }
    }

private:
    static constexpr int kRowHeight = 24;

    enum class Section { Oscillator, SecondOscillator, Fm, Amp, Output, Filter, FilterEnvelope };

    /** One slider: which setting it drives and how it is shown. A table, so that
        a control can't be laid out without also being parented and wired. */
    struct Row
    {
        Section     section;
        const char* name;
        const char* tooltip;
        double low, high, step;
        double scale;    // slider value per setting unit
        double midPoint; // the value at the slider's middle, or 0 for evenly spread
        const char* suffix;
        double (*get)(const model::SynthSettings&);
        void (*set)(model::SynthSettings&, double);
    };

    template <float model::SynthSettings::* field>
    static double getField(const model::SynthSettings& s) { return (double) (s.*field); }
    template <float model::SynthSettings::* field>
    static void setField(model::SynthSettings& s, double value) { s.*field = (float) value; }

    using S = model::SynthSettings;
    static double getVoices(const S& s) { return (double) s.unisonVoices; }
    static void   setVoices(S& s, double value) { s.unisonVoices = juce::roundToInt(value); }
    static double getSub(const S& s) { return s.subOscEnabled ? (double) s.subOscLevel : 0.0; }
    static void   setSub(S& s, double value)
    {
        s.subOscEnabled = value > 0.0;
        s.subOscLevel   = (float) value;
    }

    static constexpr std::array<Row, 32> kRows {{
        { Section::Oscillator, "Voices", "Copies of the oscillator on every note - more is thicker",
          1.0, 7.0, 1.0, 1.0, 0.0, "", getVoices, setVoices },
        { Section::Oscillator, "Detune", "How far apart the copies are tuned (needs two or more voices)",
          0.0, 50.0, 0.1, 1.0, 0.0, " cents", getField<&S::unisonDetuneCents>, setField<&S::unisonDetuneCents> },
        { Section::Oscillator, "Width", "Spreads the copies left to right (needs two or more voices)",
          0.0, 100.0, 1.0, 100.0, 0.0, " %", getField<&S::unisonWidth>, setField<&S::unisonWidth> },
        { Section::Oscillator, "Analog", "Oscillators that drift slightly and never start a note the same way twice",
          0.0, 100.0, 1.0, 100.0, 0.0, " %", getField<&S::analog>, setField<&S::analog> },
        { Section::Oscillator, "Sub", "A pure tone an octave below, for weight",
          0.0, 100.0, 1.0, 100.0, 0.0, " %", getSub, setSub },
        { Section::Oscillator, "Pulse", "How wide a square's pulses are - narrower is thinner and reedier (Square only)",
          5.0, 50.0, 1.0, 100.0, 0.0, " %", getField<&S::pulseWidth>, setField<&S::pulseWidth> },
        { Section::Oscillator, "Noise", "Hiss under the note, for breath, bow and air",
          0.0, 100.0, 1.0, 100.0, 20.0, " %", getField<&S::noise>, setField<&S::noise> },
        { Section::Oscillator, "Slide", "How long each note takes to slide from the one before - 0 is off",
          0.0, 1000.0, 1.0, 1.0, 150.0, " ms", getField<&S::slideMs>, setField<&S::slideMs> },
        { Section::Oscillator, "Vibrato", "How far the pitch wavers, growing as the note is held",
          0.0, 100.0, 1.0, 1.0, 25.0, " cents", getField<&S::vibratoCents>, setField<&S::vibratoCents> },
        { Section::Oscillator, "Vib rate", "How fast the vibrato is",
          0.1, 12.0, 0.1, 1.0, 0.0, " Hz", getField<&S::vibratoHz>, setField<&S::vibratoHz> },

        { Section::SecondOscillator, "Level", "How loud the second oscillator is - 0 is off",
          0.0, 100.0, 1.0, 100.0, 0.0, " %", getField<&S::osc2Level>, setField<&S::osc2Level> },
        { Section::SecondOscillator, "Pitch", "How far above or below the note it plays - 12 is an octave",
          -24.0, 24.0, 1.0, 1.0, 0.0, " st", getField<&S::osc2Semitones>, setField<&S::osc2Semitones> },
        { Section::SecondOscillator, "Fine", "A little more, so the two beat against each other",
          -50.0, 50.0, 0.1, 1.0, 0.0, " cents", getField<&S::osc2Cents>, setField<&S::osc2Cents> },

        { Section::Fm, "Amount", "Bends the main oscillator for bell, electric piano and metal tones - more when played harder",
          0.0, 100.0, 0.5, 100.0, 25.0, " %", getField<&S::fmAmount>, setField<&S::fmAmount> },
        { Section::Fm, "Ratio", "Whole numbers ring in tune; anything between clangs like a bell",
          0.5, 16.0, 0.01, 1.0, 3.0, "", getField<&S::fmRatio>, setField<&S::fmRatio> },
        { Section::Fm, "Decay", "How long it takes to fade after the strike - 0 holds it",
          0.0, 4000.0, 1.0, 1.0, 600.0, " ms", getField<&S::fmDecayMs>, setField<&S::fmDecayMs> },

        { Section::Amp, "Attack", "How long the note takes to reach full volume",
          0.0, 2000.0, 1.0, 1.0, 200.0, " ms", getField<&S::attackMs>, setField<&S::attackMs> },
        { Section::Amp, "Decay", "How long it takes to settle from there to the sustain level",
          0.0, 2000.0, 1.0, 1.0, 400.0, " ms", getField<&S::decayMs>, setField<&S::decayMs> },
        { Section::Amp, "Sustain", "The level it holds while the note is down",
          0.0, 100.0, 1.0, 100.0, 0.0, " %", getField<&S::sustain>, setField<&S::sustain> },
        { Section::Amp, "Release", "How long it takes to die away after the note ends",
          0.0, 4000.0, 1.0, 1.0, 600.0, " ms", getField<&S::releaseMs>, setField<&S::releaseMs> },

        { Section::Output, "Gain", "This synth's own level, before the track's effects",
          -24.0, 24.0, 0.1, 1.0, 0.0, " dB", getField<&S::gainDb>, setField<&S::gainDb> },

        { Section::Filter, "Cutoff", "Where the filter starts to cut",
          20.0, 18000.0, 1.0, 1.0, 1000.0, " Hz", getField<&S::filterCutoff>, setField<&S::filterCutoff> },
        { Section::Filter, "Resonance", "Emphasis right at the cutoff",
          0.1, 5.0, 0.01, 1.0, 0.0, " Q", getField<&S::filterResonance>, setField<&S::filterResonance> },
        { Section::Filter, "Key track", "How far the cutoff follows the note, so high notes stay as bright as low ones",
          0.0, 100.0, 1.0, 100.0, 0.0, " %", getField<&S::filterKeyTrack>, setField<&S::filterKeyTrack> },
        { Section::Filter, "Velocity", "How much playing harder opens the filter, and softer closes it",
          0.0, 100.0, 1.0, 100.0, 0.0, " %", getField<&S::filterVelocity>, setField<&S::filterVelocity> },
        { Section::Filter, "Wobble", "How far the cutoff swings up and down while a note is held",
          0.0, 100.0, 1.0, 100.0, 0.0, " %", getField<&S::wobble>, setField<&S::wobble> },
        { Section::Filter, "Wob rate", "How fast the wobble is",
          0.1, 20.0, 0.1, 1.0, 4.0, " Hz", getField<&S::wobbleHz>, setField<&S::wobbleHz> },

        { Section::FilterEnvelope, "Amount", "How far each note sweeps the cutoff, up or down",
          -10000.0, 10000.0, 10.0, 1.0, 0.0, " Hz", getField<&S::filterEnvAmount>, setField<&S::filterEnvAmount> },
        { Section::FilterEnvelope, "Attack", "How long the sweep takes to get there",
          0.0, 2000.0, 1.0, 1.0, 200.0, " ms", getField<&S::filterEnvAttackMs>, setField<&S::filterEnvAttackMs> },
        { Section::FilterEnvelope, "Decay", "How long it takes to fall back to its sustain level",
          0.0, 2000.0, 1.0, 1.0, 400.0, " ms", getField<&S::filterEnvDecayMs>, setField<&S::filterEnvDecayMs> },
        { Section::FilterEnvelope, "Sustain", "How much of the sweep stays while the note is down",
          0.0, 100.0, 1.0, 100.0, 0.0, " %", getField<&S::filterEnvSustain>, setField<&S::filterEnvSustain> },
        { Section::FilterEnvelope, "Release", "How long the sweep takes to close after the note ends",
          0.0, 4000.0, 1.0, 1.0, 600.0, " ms", getField<&S::filterEnvReleaseMs>, setField<&S::filterEnvReleaseMs> },
    }};

    // Lines in the tallest column: headers and dropdowns as well as sliders.
    // Either way the sections are dealt out, every column comes to the same.
    static constexpr int kLinesInTwoColumns   = 21;
    static constexpr int kLinesInThreeColumns = 14;
    static constexpr int kWidthForThreeColumns = 600;

    void setupSectionHeader(juce::Label& label, const juce::String& text)
    {
        label.setText(text, juce::dontSendNotification);
        label.setFont(juce::Font(juce::FontOptions(13.0f, juce::Font::bold)));
        label.setColour(juce::Label::textColourId, juce::Colours::white.withAlpha(0.85f));
        addAndMakeVisible(label);
    }

    void setupRow(size_t i)
    {
        const auto& row    = kRows[i];
        auto&       slider = sliders_[i];

        labels_[i].setText(row.name, juce::dontSendNotification);
        labels_[i].setFont(juce::Font(juce::FontOptions(12.0f)));
        labels_[i].setColour(juce::Label::textColourId, juce::Colours::white.withAlpha(0.7f));
        labels_[i].setMinimumHorizontalScale(0.7f);
        addAndMakeVisible(labels_[i]);

        slider.setRange(row.low, row.high, row.step);
        if (row.midPoint > 0.0)
            slider.setSkewFactorFromMidPoint(row.midPoint);
        slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 66, 18);
        slider.setTextValueSuffix(row.suffix);
        slider.setName(row.name);
        slider.setTooltip(row.tooltip);
        slider.onValueChange = [this, i]
        {
            kRows[i].set(settings_, sliders_[i].getValue() / kRows[i].scale);
            notify();
        };
        slider.onDragStart = [this] { if (onSettingsDragStart) onSettingsDragStart(); };
        slider.onDragEnd   = [this] { if (onSettingsDragEnd)   onSettingsDragEnd(); };
        addAndMakeVisible(slider);
    }

    /** For a discrete control (toggle, dropdown): a click has no "during" to
        bracket, so both ends fire back to back around the one edit it
        makes — same reasoning as EffectChainPanel::reportInstantEdit. */
    void reportInstantEdit(std::function<void()> apply)
    {
        if (onSettingsDragStart) onSettingsDragStart();
        apply();
        if (onSettingsDragEnd) onSettingsDragEnd();
    }

    /** Same top strip resized() carves out before the rest of the layout —
        kept in one place so paint() and resized() can't drift apart. */
    juce::Rectangle<int> headerBounds() const
    {
        return getLocalBounds().removeFromTop(kTrackHeaderHeight);
    }

    void layoutSection(Section section, juce::Rectangle<int>& column, int lineHeight)
    {
        auto& header = section == Section::Oscillator       ? oscHeader_
                     : section == Section::SecondOscillator ? osc2Header_
                     : section == Section::Fm               ? fmHeader_
                     : section == Section::Amp              ? ampHeader_
                     : section == Section::Filter           ? filterHeader_
                     : section == Section::FilterEnvelope   ? filterEnvHeader_
                                                            : outputHeader_;
        header.setBounds(column.removeFromTop(lineHeight));

        if (section == Section::Oscillator)
            waveformBox_.setBounds(column.removeFromTop(lineHeight).reduced(1, 0));
        if (section == Section::SecondOscillator)
            osc2WaveformBox_.setBounds(column.removeFromTop(lineHeight).reduced(1, 0));
        if (section == Section::Filter)
        {
            auto      filterRow = column.removeFromTop(lineHeight);
            const int third     = filterRow.getWidth() / 3;
            filterEnabledButton_.setBounds(filterRow.removeFromLeft(juce::jmin(50, third)).reduced(1, 0));
            filterSlopeBox_.setBounds(filterRow.removeFromRight(juce::jmin(80, third)).reduced(1, 0));
            filterModeBox_.setBounds(filterRow.reduced(1, 0));
        }
        layoutRows(section, column, lineHeight);
    }

    void layoutRows(Section section, juce::Rectangle<int>& column, int lineHeight)
    {
        for (size_t i = 0; i < kRows.size(); ++i)
        {
            if (kRows[i].section != section)
                continue;
            auto line = column.removeFromTop(lineHeight);
            labels_[i].setBounds(line.removeFromLeft(juce::jmin(64, line.getWidth() / 3)));
            sliders_[i].setBounds(line);
        }
    }

    void updateFilterControlsEnabled()
    {
        const bool on = filterEnabledButton_.getToggleState();
        filterModeBox_.setEnabled(on);
        filterSlopeBox_.setEnabled(on);
        for (size_t i = 0; i < kRows.size(); ++i)
            if (kRows[i].section == Section::Filter || kRows[i].section == Section::FilterEnvelope)
                sliders_[i].setEnabled(on);
    }

    /** Every control this pane shows and hides, in one place — see the same
        list in FretboardPane and EffectChainPanel, and the bug that made it
        worth having: a control laid out and shown from one list while being
        parented from another drifts silently, and the failure looks like a
        control that simply doesn't draw. */
    std::vector<juce::Component*> managedControls()
    {
        std::vector<juce::Component*> controls {
            &presetBox_, &savePresetButton_, &deletePresetButton_,
            &oscHeader_, &waveformBox_, &osc2Header_, &osc2WaveformBox_, &fmHeader_, &ampHeader_,
            &filterHeader_, &filterEnabledButton_, &filterModeBox_, &filterSlopeBox_,
            &filterEnvHeader_, &outputHeader_
        };

        for (size_t i = 0; i < kRows.size(); ++i)
        {
            controls.push_back(&labels_[i]);
            controls.push_back(&sliders_[i]);
        }
        for (auto* button : toneButtons_)
            controls.push_back(button);

        return controls;
    }

    void setControlsVisible(bool visible)
    {
        controlsVisible_ = visible;
        placeholderLabel_.setVisible(! visible);
        for (auto* c : managedControls())
            c->setVisible(visible);
        resized();
    }

    void notify()
    {
        if (onSettingsChanged)
            onSettingsChanged(settings_);
    }

    model::SynthSettings settings_;
    bool                  controlsVisible_ = false;
    juce::String          trackName_;
    juce::uint32          trackColour_ = 0;

    juce::Label      placeholderLabel_;

    juce::ComboBox   presetBox_;
    juce::TextButton savePresetButton_, deletePresetButton_;
    juce::OwnedArray<juce::TextButton> toneButtons_;

    juce::Label      oscHeader_;
    juce::ComboBox   waveformBox_;
    juce::Label      osc2Header_, fmHeader_;
    juce::ComboBox   osc2WaveformBox_;

    juce::Label      ampHeader_;

    juce::Label       filterHeader_;
    juce::TextButton  filterEnabledButton_;
    juce::ComboBox    filterModeBox_, filterSlopeBox_;
    juce::Label       filterEnvHeader_;

    juce::Label       outputHeader_;

    std::array<juce::Slider, kRows.size()> sliders_;
    std::array<juce::Label, kRows.size()>  labels_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SynthEditor)
};

} // namespace looper
