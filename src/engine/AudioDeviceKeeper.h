#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

namespace looper::engine
{
/**
    Opens audio devices so that losing the input never costs the output.

    JUCE opens the two as a pair: if either fails, it closes both and leaves
    nothing open. No output means the transport never advances, so the whole
    app looks dead because of a microphone. This remembers the last pair that
    worked and goes back to it, or drops only the input.

    Failures it did not cause itself (a choice made in the Audio Settings
    dialog, a device unplugged) reach it through update(), which has to be
    called whenever the device manager broadcasts a change.

    Message thread only.
*/
class AudioDeviceKeeper
{
public:
    static constexpr int kMaxInputs  = 2;
    static constexpr int kMaxOutputs = 2;

    explicit AudioDeviceKeeper(juce::AudioDeviceManager& devices) : devices_(devices) {}

    /** Opens the system's default devices, or only the output if the input
        won't open. */
    void openDefaults()
    {
        const auto error = devices_.initialiseWithDefaultDevices(kMaxInputs, kMaxOutputs);

        if (error.isNotEmpty())
        {
            auto setup = devices_.getAudioDeviceSetup();
            setup.outputDeviceName = systemDefaultOutputName();
            openWithoutInput(setup);
            inputError_ = error;
        }

        remember();
    }

    /** Opens the devices in @p state, from savedState(). One that is missing is
        replaced by the default for now, without forgetting which was chosen. */
    void openSaved(const juce::String& state)
    {
        const auto xml = juce::parseXML(state);

        juce::AudioIODeviceType* type = nullptr;
        if (xml != nullptr && xml->hasTagName("DEVICESETUP"))
            for (auto* candidate : devices_.getAvailableDeviceTypes()) // also scans
                if (candidate->getTypeName() == xml->getStringAttribute("deviceType"))
                    type = candidate;

        if (type == nullptr)
            return openDefaults();

        const auto defaultFor = [type](bool input)
        {
            return type->getDeviceNames(input)[type->getDefaultDeviceIndex(input)];
        };

        // Left out by savedState() when it wasn't the user's choice.
        const bool outputChosen = xml->hasAttribute(kOutputKey);
        const bool inputChosen  = xml->hasAttribute(kInputKey);
        if (! outputChosen) xml->setAttribute(kOutputKey, defaultFor(false));
        if (! inputChosen)  xml->setAttribute(kInputKey, defaultFor(true));

        auto output = xml->getStringAttribute(kOutputKey);
        auto input  = xml->getStringAttribute(kInputKey);

        // Both off would start an app that can't play, with nothing to say why.
        if (output.isEmpty() && input.isEmpty())
            return openDefaults();

        const auto error = devices_.initialise(kMaxInputs, kMaxOutputs, xml.get(), false);
        if (error.isNotEmpty() || ! isOpen())
        {
            Setup setup;
            setup.sampleRate = xml->getDoubleAttribute("audioDeviceRate");
            setup.bufferSize = xml->getIntAttribute("audioDeviceBufferSize");

            const bool outputGone = output.isNotEmpty() && ! type->getDeviceNames(false).contains(output);
            const bool inputGone  = input.isNotEmpty() && ! type->getDeviceNames(true).contains(input);
            setup.outputDeviceName = outputGone ? defaultFor(false) : output;
            setup.inputDeviceName  = inputGone ? defaultFor(true) : input;

            // Channels picked on one device mean nothing on another.
            readChannels(*xml, "audioDeviceOutChans", outputGone, setup.outputChannels, setup.useDefaultOutputChannels);
            readChannels(*xml, "audioDeviceInChans", inputGone, setup.inputChannels, setup.useDefaultInputChannels);

            const auto secondError = open(setup);
            if (secondError.isNotEmpty() && ! dropInput(setup, secondError))
                return openDefaults();
        }

        outputFollowed_ = ! outputChosen;
        inputTurnedOff_ = inputChosen && input.isEmpty();
        openMissingInputChannels();
        remember();
    }

    /** The devices the user has chosen, to pass to openSaved() at the next
        launch, or empty if they have chosen none. */
    juce::String savedState() const
    {
        const auto xml = devices_.createStateXml();
        if (xml == nullptr)
            return {};

        // The system's choice, so the next launch should ask the system again.
        if (outputFollowed_)
            xml->removeAttribute(kOutputKey);

        // JUCE writes down what is open. An input that failed is not one that
        // was switched off.
        if (xml->getStringAttribute(kInputKey).isEmpty() && ! inputTurnedOff_)
        {
            if (lostInput_.isNotEmpty())
                xml->setAttribute(kInputKey, lostInput_);
            else
                xml->removeAttribute(kInputKey);
        }

        return xml->toString(juce::XmlElement::TextFormat().singleLine());
    }

    /** Asks for the input again, keeping the devices already in use. Does
        nothing if the user has switched the input off. */
    bool reopenInput()
    {
        if (inputTurnedOff_)
            return hasInput();

        if (good_.outputDeviceName.isEmpty() && good_.inputDeviceName.isEmpty())
        {
            openDefaults();
            return hasInput();
        }

        auto setup = good_;
        if (setup.inputDeviceName.isEmpty())
        {
            setup.inputDeviceName = isListed(true, lostInput_) ? lostInput_ : defaultName(true);
            if (setup.inputDeviceName.isEmpty())
                return false; // nothing to open, so leave the output playing

            askForAllInputs(setup);
        }

        // Closed first because JUCE ignores a request for what is already
        // open, and an input opened before permission was granted looks the same.
        devices_.closeAudioDevice();

        const auto error = open(setup);
        if (error.isNotEmpty())
            dropInput(setup, error);

        remember();
        return hasInput();
    }

    /** Moves to the system's default output, keeping the input if the two will
        open together. Returns the new device's name, or empty if it stayed. */
    juce::String followSystemOutput()
    {
        const auto name = systemDefaultOutputName();
        if (name.isEmpty())
            return {};

        auto setup = devices_.getAudioDeviceSetup();
        if (isOpen() && setup.outputDeviceName == name)
        {
            outputFollowed_ = true;
            return {};
        }

        // Every attempt broadcasts a change, and a change is what leads here:
        // without this, a default that won't open is retried for ever.
        const auto attempt = devices_.getCurrentAudioDeviceType() + "\n" + name + "\n"
                           + listed(false).joinIntoString("\n");
        if (attempt == failedFollow_)
            return {};

        setup.outputDeviceName         = name;
        setup.useDefaultOutputChannels = true;

        const auto error = open(setup);
        if (error.isNotEmpty() && (setup.inputDeviceName.isEmpty() || ! dropInput(setup, error)))
        {
            failedFollow_ = attempt;
            restore();
            return {};
        }

        failedFollow_.clear();
        outputFollowed_ = true;
        remember();
        return name;
    }

    /** Call when the device manager broadcasts a change. Puts back whatever a
        failure took away, and returns what to tell the user, if anything. */
    juce::String update()
    {
        if (! isOpen())
        {
            if (bothTurnedOff())
            {
                good_           = {};
                inputTurnedOff_ = true;
            }

            if (good_.outputDeviceName.isEmpty() && good_.inputDeviceName.isEmpty())
                return {};

            if (! restore())
                return "The audio device could not be opened - choose another in File > Audio Settings";

            return inputError_.isEmpty() ? "That audio device could not be opened - using the previous one"
                                         : "The audio input could not be opened - playback only";
        }

        if (stateNow() != goodState_)
            outputFollowed_ = false; // chosen in the dialog, unless followSystemOutput() says otherwise

        const auto setup = devices_.getAudioDeviceSetup();
        const auto input = setup.inputDeviceName;

        if (input.isNotEmpty() && setup.outputDeviceName.isNotEmpty() && ! isListed(true, input))
        {
            if (! dropInput(setup, input + " was disconnected"))
                restore();

            remember();
            return input + " was disconnected - choose another input in File > Audio Settings";
        }

        if (input.isEmpty() && isListed(true, good_.inputDeviceName))
        {
            inputTurnedOff_ = true;
            inputError_.clear();
        }

        openMissingInputChannels();
        remember();
        return {};
    }

    bool hasInput() const
    {
        auto* device = devices_.getCurrentAudioDevice();
        return device != nullptr && ! device->getActiveInputChannels().isZero();
    }

    /** Why there is no input, or empty if there is one or none was wanted. */
    juce::String inputError() const { return inputError_; }

    juce::String systemDefaultOutputName()
    {
        // Without a rescan, a device that has just been plugged in isn't in
        // the list yet, which is precisely when this gets asked.
        if (auto* type = devices_.getCurrentDeviceTypeObject())
            type->scanForDevices();

        return defaultName(false);
    }

private:
    using Setup = juce::AudioDeviceManager::AudioDeviceSetup;

    static constexpr const char* kOutputKey = "audioOutputDeviceName"; // JUCE's names
    static constexpr const char* kInputKey  = "audioInputDeviceName";

    static void readChannels(const juce::XmlElement& xml, const char* key, bool ignore,
                             juce::BigInteger& channels, bool& useDefault)
    {
        useDefault = ignore || ! xml.hasAttribute(key);
        if (! useDefault)
            channels.parseString(xml.getStringAttribute(key), 2);
    }

    /** Changes only when the user chooses something: see open(). */
    juce::String stateNow() const
    {
        const auto xml = devices_.createStateXml();
        return xml != nullptr ? xml->toString() : juce::String {};
    }

    bool isOpen() const { return devices_.getCurrentAudioDevice() != nullptr; }

    juce::StringArray listed(bool input) const
    {
        auto* type = devices_.getCurrentDeviceTypeObject();
        return type != nullptr ? type->getDeviceNames(input) : juce::StringArray {};
    }

    bool isListed(bool input, const juce::String& name) const
    {
        return name.isNotEmpty() && listed(input).contains(name);
    }

    juce::String defaultName(bool input) const
    {
        auto* type = devices_.getCurrentDeviceTypeObject();
        return type != nullptr ? listed(input)[type->getDefaultDeviceIndex(input)] : juce::String {};
    }

    static void askForAllInputs(Setup& setup)
    {
        setup.useDefaultInputChannels = false;
        setup.inputChannels.clear();
        setup.inputChannels.setRange(0, kMaxInputs, true);
    }

    /** Not saved as the user's choice: only the dialog does that. */
    juce::String open(const Setup& setup)
    {
        const auto error = devices_.setAudioDeviceSetup(setup, false);
        return error.isEmpty() && ! isOpen() ? juce::String("No audio device") : error;
    }

    bool openWithoutInput(Setup setup)
    {
        if (setup.outputDeviceName.isEmpty())
            return false;

        // The channels are still asked for, though there is no device to have
        // them: JUCE takes from here how many to open on the next input chosen.
        setup.inputDeviceName.clear();
        askForAllInputs(setup);
        return open(setup).isEmpty();
    }

    /** Opens @p setup without its input, and keeps note of what was lost. */
    bool dropInput(const Setup& setup, const juce::String& error)
    {
        if (! openWithoutInput(setup))
            return false;

        lostInput_  = setup.inputDeviceName;
        inputError_ = error;
        juce::Logger::writeToLog("Audio input unavailable (" + error + ") - using output only");
        return true;
    }

    /** Gets some output back after a failure closed everything. */
    bool restore()
    {
        const auto previous     = good_;
        const auto previousType = goodType_;
        const juce::String error("The audio input could not be opened");

        // Another kind of device was asked for: use it if its output opens.
        if (previousType.isNotEmpty() && devices_.getCurrentAudioDeviceType() != previousType)
        {
            auto setup = previous;
            setup.inputDeviceName.clear();
            setup.outputDeviceName = defaultName(false);

            if (! dropInput(setup, error))
                devices_.setCurrentAudioDeviceType(previousType, false);
        }

        if (! isOpen() && open(previous).isNotEmpty() && ! dropInput(previous, error))
        {
            auto setup = previous;
            setup.outputDeviceName = systemDefaultOutputName();
            dropInput(setup, error);
        }

        if (! isOpen())
            good_ = {}; // or the next change would try all of this again, for ever

        remember();
        return isOpen();
    }

    /** JUCE opens a chosen input with as many channels as were last in use,
        which is none after a spell without an input. */
    void openMissingInputChannels()
    {
        auto  setup  = devices_.getAudioDeviceSetup();
        auto* device = devices_.getCurrentAudioDevice();

        if (setup.inputDeviceName.isEmpty() || ! setup.useDefaultInputChannels // none ticked, on purpose
            || hasInput() || device->getInputChannelNames().isEmpty())
            return;

        askForAllInputs(setup);
        const auto error = open(setup);
        if (error.isNotEmpty() && ! dropInput(setup, error))
            restore();
    }

    /** Both set to "none" in the dialog, as opposed to failing to open. */
    bool bothTurnedOff() const
    {
        const auto xml = devices_.createStateXml();
        return xml != nullptr && xml->toString() != goodState_
            && xml->getStringAttribute(kOutputKey).isEmpty()
            && xml->getStringAttribute(kInputKey).isEmpty();
    }

    void remember()
    {
        if (! isOpen())
            return;

        good_      = devices_.getAudioDeviceSetup();
        goodType_  = devices_.getCurrentAudioDeviceType();
        goodState_ = stateNow();

        if (good_.inputDeviceName.isNotEmpty())
        {
            inputTurnedOff_ = false;
            inputError_.clear();
            lostInput_.clear();
        }
    }

    juce::AudioDeviceManager& devices_;

    Setup        good_; // the last devices that opened, and their type
    juce::String goodType_, goodState_;

    juce::String inputError_, lostInput_, failedFollow_;
    bool         inputTurnedOff_ = false;
    bool         outputFollowed_ = false; // the output in use is the system's choice
};

} // namespace looper::engine
