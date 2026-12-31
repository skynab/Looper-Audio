#pragma once

#include <functional>
#include <memory>

#include <juce_audio_utils/juce_audio_utils.h>

#include "engine/AudioDeviceKeeper.h"
#include "engine/RecordingLatency.h"

namespace looper
{
/**
    The recording offset, and what the device says its latency is.

    The two are shown together because the offset only makes sense as a
    correction to the reported figure, and a driver reporting zero is the
    commonest reason to need one.
*/
class RecordingOffsetRow final : public juce::Component
{
public:
    RecordingOffsetRow()
    {
        title.setText("Recording offset", juce::dontSendNotification);
        addAndMakeVisible(title);

        offset.setRange(-engine::RecordingLatency::kMaxOffsetMs,
                        engine::RecordingLatency::kMaxOffsetMs, 0.1);
        offset.setTextValueSuffix(" ms");
        offset.setChangeNotificationOnlyOnRelease(true); // each change is saved to disk
        offset.setDoubleClickReturnValue(true, 0.0);
        offset.setTooltip("Raise this if recorded audio lands late, lower it if it lands early. "
                          "It applies to the next take.");
        addAndMakeVisible(offset);

        readout.setMinimumHorizontalScale(0.7f);
        addAndMakeVisible(readout);
    }

    /** Pass a @p sampleRate of 0 when no device is open. */
    void showReported(int inputSamples, int outputSamples, double sampleRate)
    {
        if (sampleRate <= 0.0)
        {
            readout.setText("No audio device is open", juce::dontSendNotification);
            return;
        }

        const auto ms = [sampleRate](int samples)
        {
            return juce::String(1000.0 * juce::jmax(0, samples) / sampleRate, 1) + " ms";
        };
        readout.setText("Device reports " + ms(inputSamples) + " in and " + ms(outputSamples)
                            + " out, already corrected for",
                        juce::dontSendNotification);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        auto top  = area.removeFromTop(area.getHeight() / 2);
        title.setBounds(top.removeFromLeft(130));
        offset.setBounds(top);
        readout.setBounds(area);
    }

    juce::Label  title;
    juce::Slider offset { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    juce::Label  readout;
};

/** The Audio Settings dialog: JUCE's device selector, and the offset below. */
class AudioSettingsPanel final : public juce::Component,
                                 private juce::ChangeListener
{
public:
    AudioSettingsPanel(juce::AudioDeviceManager& devices, double offsetMs,
                       std::function<void(double)> onOffsetChanged)
        : devices_(devices), selector_(devices, 0, engine::AudioDeviceKeeper::kMaxInputs,
                                       0, engine::AudioDeviceKeeper::kMaxOutputs, false, false, false, false)
    {
        addAndMakeVisible(selector_);

        row_.offset.setValue(offsetMs, juce::dontSendNotification);
        row_.offset.onValueChange = [this, changed = std::move(onOffsetChanged)]
        {
            changed(row_.offset.getValue());
        };
        addAndMakeVisible(row_);

        devices_.addChangeListener(this);
        showLatency();
        setSize(500, 540);
    }

    ~AudioSettingsPanel() override { devices_.removeChangeListener(this); }

    void resized() override
    {
        auto area = getLocalBounds();
        row_.setBounds(area.removeFromBottom(60).reduced(12, 4));
        selector_.setBounds(area);
    }

private:
    // A different device or buffer size has a different latency.
    void changeListenerCallback(juce::ChangeBroadcaster*) override { showLatency(); }

    void showLatency()
    {
        if (auto* device = devices_.getCurrentAudioDevice())
            row_.showReported(device->getInputLatencyInSamples(), device->getOutputLatencyInSamples(),
                              device->getCurrentSampleRate());
        else
            row_.showReported(0, 0, 0.0);
    }

    juce::AudioDeviceManager&          devices_;
    juce::AudioDeviceSelectorComponent selector_;
    RecordingOffsetRow                 row_;
};

} // namespace looper
