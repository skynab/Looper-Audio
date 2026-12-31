#include <catch2/catch_test_macros.hpp>

#include <juce_audio_utils/juce_audio_utils.h>

#include "app/AudioSettingsPanel.h"
#include "engine/AudioDeviceKeeper.h"

using namespace looper;

namespace
{
/** What the pretend hardware does. Shared, so a test can change it. */
struct Hardware
{
    juce::StringArray outputs { "Speakers", "Headphones" };
    juce::StringArray inputs { "Built-in Mic", "Interface" };
    juce::StringArray broken;               // names that won't open
    juce::StringArray refusedPairs;         // "output+input"
    int               defaultOutput = 0;
    int               opens = 0;
};

class FakeDevice final : public juce::AudioIODevice
{
public:
    FakeDevice(Hardware& hw, juce::String out, juce::String in, const juce::String& type)
        : AudioIODevice(out.isNotEmpty() ? out : in, type), hw_(hw), out_(out), in_(in) {}

    juce::StringArray getOutputChannelNames() override { return names(out_); }
    juce::StringArray getInputChannelNames() override { return names(in_); }
    juce::Array<double> getAvailableSampleRates() override { return { 48000.0 }; }
    juce::Array<int> getAvailableBufferSizes() override { return { 512 }; }
    int getDefaultBufferSize() override { return 512; }

    juce::String open(const juce::BigInteger& in, const juce::BigInteger& out, double, int) override
    {
        ++hw_.opens;
        if (hw_.broken.contains(in_) || hw_.broken.contains(out_)
            || hw_.refusedPairs.contains(out_ + "+" + in_))
            return "Can't open";

        activeIn_  = in;
        activeOut_ = out;
        open_      = true;
        return {};
    }

    void close() override { open_ = false; }
    bool isOpen() override { return open_; }
    void start(juce::AudioIODeviceCallback*) override {}
    void stop() override {}
    bool isPlaying() override { return open_; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return 512; }
    double getCurrentSampleRate() override { return 48000.0; }
    int getCurrentBitDepth() override { return 24; }
    juce::BigInteger getActiveOutputChannels() const override { return activeOut_; }
    juce::BigInteger getActiveInputChannels() const override { return activeIn_; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }

private:
    static juce::StringArray names(const juce::String& device)
    {
        return device.isEmpty() ? juce::StringArray {} : juce::StringArray { "Left", "Right" };
    }

    Hardware&        hw_;
    juce::String     out_, in_;
    juce::BigInteger activeIn_, activeOut_;
    bool             open_ = false;
};

class FakeType final : public juce::AudioIODeviceType
{
public:
    FakeType(Hardware& hw, const juce::String& name) : AudioIODeviceType(name), hw_(hw) {}

    void scanForDevices() override {}
    juce::StringArray getDeviceNames(bool input) const override { return input ? hw_.inputs : hw_.outputs; }
    int getDefaultDeviceIndex(bool input) const override { return input ? 0 : hw_.defaultOutput; }
    int getIndexOfDevice(juce::AudioIODevice*, bool) const override { return 0; }
    bool hasSeparateInputsAndOutputs() const override { return true; }
    juce::AudioIODevice* createDevice(const juce::String& out, const juce::String& in) override
    {
        return new FakeDevice(hw_, out, in, getTypeName());
    }

private:
    Hardware& hw_;
};

struct Rig
{
    Rig()
    {
        // Added before anything scans, so the real devices are never touched.
        devices.addAudioDeviceType(std::make_unique<FakeType>(hw, "Fake"));
        devices.addAudioDeviceType(std::make_unique<FakeType>(exclusive, "Exclusive"));
    }

    juce::String output() { return isOpen() ? devices.getAudioDeviceSetup().outputDeviceName : juce::String {}; }
    juce::String input() { return isOpen() ? devices.getAudioDeviceSetup().inputDeviceName : juce::String {}; }
    bool isOpen() { return devices.getCurrentAudioDevice() != nullptr; }
    int inputChannels()
    {
        return isOpen() ? devices.getCurrentAudioDevice()->getActiveInputChannels().countNumberOfSetBits() : 0;
    }

    /** Exactly what the dialog does when a device is picked. */
    juce::String choose(const juce::String& out, const juce::String& in)
    {
        auto setup = devices.getAudioDeviceSetup();
        const bool inputChanged = setup.inputDeviceName != in;
        setup.outputDeviceName  = out;
        setup.inputDeviceName   = in;
        (inputChanged ? setup.useDefaultInputChannels : setup.useDefaultOutputChannels) = true;
        return devices.setAudioDeviceSetup(setup, true);
    }

    juce::ScopedJuceInitialiser_GUI gui;
    Hardware                        hw, exclusive;
    juce::AudioDeviceManager        devices;
    engine::AudioDeviceKeeper       keeper { devices };
};
} // namespace

TEST_CASE("A broken default input still leaves an output, and another input can be chosen", "[devices]")
{
    Rig rig;
    rig.hw.broken.add("Built-in Mic");
    rig.keeper.openDefaults();

    CHECK(rig.output() == "Speakers");
    CHECK_FALSE(rig.keeper.hasInput());
    CHECK(rig.keeper.inputError().isNotEmpty());

    SECTION("chosen straight away")
    {
        CHECK(rig.choose("Speakers", "Interface").isEmpty());
    }
    SECTION("chosen after changing the output, which makes JUCE forget the channel count")
    {
        rig.choose("Headphones", "");
        rig.keeper.update();
        CHECK(rig.choose("Headphones", "Interface").isEmpty());
    }

    rig.keeper.update();
    CHECK(rig.input() == "Interface");
    CHECK(rig.inputChannels() == 2);
    CHECK(rig.keeper.inputError().isEmpty());
}

TEST_CASE("Choosing an input that won't open goes back to the devices in use", "[devices]")
{
    Rig rig;
    rig.keeper.openDefaults();
    rig.choose("Headphones", "Built-in Mic");
    rig.keeper.update();

    rig.hw.broken.add("Interface");
    CHECK(rig.choose("Headphones", "Interface").isNotEmpty());
    REQUIRE_FALSE(rig.isOpen()); // the reason all this exists

    CHECK(rig.keeper.update().isNotEmpty());
    CHECK(rig.output() == "Headphones");
    CHECK(rig.input() == "Built-in Mic");
    CHECK(rig.inputChannels() == 2);
}

TEST_CASE("If the previous input is broken too, the output comes back alone", "[devices]")
{
    Rig rig;
    rig.keeper.openDefaults();
    rig.choose("Headphones", "Built-in Mic");
    rig.keeper.update();

    rig.hw.broken = { "Built-in Mic", "Interface" };
    rig.choose("Headphones", "Interface");
    rig.keeper.update();

    CHECK(rig.output() == "Headphones");
    CHECK_FALSE(rig.keeper.hasInput());
    CHECK(rig.keeper.inputError().isNotEmpty());
}

TEST_CASE("Unplugging the input leaves the output playing", "[devices]")
{
    Rig rig;
    rig.keeper.openDefaults();
    rig.choose("Speakers", "Interface");
    rig.keeper.update();

    rig.hw.inputs.removeString("Interface");
    CHECK(rig.keeper.update().contains("Interface"));
    CHECK(rig.output() == "Speakers");
    CHECK(rig.input().isEmpty());

    SECTION("and asking again uses it once it is back")
    {
        rig.hw.inputs.add("Interface");
        CHECK(rig.keeper.reopenInput());
        CHECK(rig.input() == "Interface");
    }
    SECTION("and asking again uses the default if it is not")
    {
        CHECK(rig.keeper.reopenInput());
        CHECK(rig.input() == "Built-in Mic");
    }
}

TEST_CASE("Re-asking for the input keeps the chosen devices and really re-opens them", "[devices]")
{
    Rig rig;
    rig.keeper.openDefaults();
    rig.choose("Headphones", "Interface");
    rig.keeper.update();

    const int before = rig.hw.opens;
    SECTION("when it works")
    {
        CHECK(rig.keeper.reopenInput());
        CHECK(rig.hw.opens == before + 1);
        CHECK(rig.input() == "Interface");
    }
    SECTION("when it doesn't")
    {
        rig.hw.broken.add("Interface");
        CHECK_FALSE(rig.keeper.reopenInput());
    }
    CHECK(rig.output() == "Headphones");
}

TEST_CASE("An input switched off on purpose stays off", "[devices]")
{
    Rig rig;
    rig.keeper.openDefaults();
    rig.choose("Speakers", "");
    CHECK(rig.keeper.update().isEmpty());

    CHECK_FALSE(rig.keeper.reopenInput());
    CHECK(rig.input().isEmpty());
    CHECK(rig.keeper.inputError().isEmpty());

    rig.choose("Speakers", "Interface");
    rig.keeper.update();
    CHECK(rig.inputChannels() == 2);
    CHECK(rig.keeper.reopenInput());
}

TEST_CASE("Switching both devices off is left alone", "[devices]")
{
    Rig rig;
    rig.keeper.openDefaults();
    rig.choose("", "");
    CHECK(rig.keeper.update().isEmpty());
    CHECK_FALSE(rig.isOpen());
}

TEST_CASE("Unticking every input channel is left alone", "[devices]")
{
    Rig rig;
    rig.keeper.openDefaults();
    auto setup = rig.devices.getAudioDeviceSetup();
    setup.useDefaultInputChannels = false;
    setup.inputChannels.clear();
    rig.devices.setAudioDeviceSetup(setup, true);
    rig.keeper.update();
    CHECK(rig.inputChannels() == 0);
    CHECK(rig.output() == "Speakers");
}

TEST_CASE("Following the system output keeps the chosen input when it can", "[devices]")
{
    Rig rig;
    rig.keeper.openDefaults();
    rig.choose("Speakers", "Interface");
    rig.keeper.update();
    CHECK(rig.keeper.followSystemOutput().isEmpty()); // choosing an input isn't a new output

    rig.hw.defaultOutput = 1;

    SECTION("both open")
    {
        CHECK(rig.keeper.followSystemOutput() == "Headphones");
        CHECK(rig.input() == "Interface");
        CHECK(rig.inputChannels() == 2);
    }
    SECTION("they won't open together")
    {
        rig.hw.refusedPairs.add("Headphones+Interface");
        CHECK(rig.keeper.followSystemOutput() == "Headphones");
        CHECK_FALSE(rig.keeper.hasInput());
        CHECK(rig.keeper.inputError().isNotEmpty());
    }
    SECTION("the new output is broken, which is tried once and not for ever")
    {
        rig.hw.broken.add("Headphones");
        CHECK(rig.keeper.followSystemOutput().isEmpty());
        CHECK(rig.output() == "Speakers");
        CHECK(rig.input() == "Interface");

        const int opens = rig.hw.opens;
        rig.keeper.update();
        CHECK(rig.keeper.followSystemOutput().isEmpty());
        CHECK(rig.hw.opens == opens);
    }
}

TEST_CASE("When nothing opens at all, it gives up instead of retrying", "[devices]")
{
    Rig rig;
    rig.keeper.openDefaults();
    rig.hw.broken = { "Speakers", "Headphones", "Built-in Mic", "Interface" };
    rig.choose("Headphones", "Interface");
    CHECK(rig.keeper.update().isNotEmpty());
    CHECK(rig.keeper.followSystemOutput().isEmpty());

    const int opens = rig.hw.opens;
    CHECK(rig.keeper.update().isEmpty());
    CHECK(rig.keeper.followSystemOutput().isEmpty());
    CHECK(rig.hw.opens == opens);
}

TEST_CASE("Changing the kind of device never ends in silence", "[devices]")
{
    Rig rig;
    rig.keeper.openDefaults();

    SECTION("the input won't open: the new kind is used for output")
    {
        rig.exclusive.broken.add("Built-in Mic");
        rig.devices.closeAudioDevice(); // JUCE sleeps 1.5s if one is open
        rig.devices.setCurrentAudioDeviceType("Exclusive", true);
        REQUIRE_FALSE(rig.isOpen());
        rig.keeper.update();
        CHECK(rig.devices.getCurrentAudioDeviceType() == "Exclusive");
        CHECK(rig.keeper.inputError().isNotEmpty());
    }
    SECTION("the output won't either: back to the kind that worked")
    {
        rig.exclusive.broken.add("Speakers");
        rig.devices.closeAudioDevice();
        rig.devices.setCurrentAudioDeviceType("Exclusive", true);
        rig.keeper.update();
        CHECK(rig.devices.getCurrentAudioDeviceType() == "Fake");
        CHECK(rig.keeper.hasInput());
    }
    CHECK(rig.output() == "Speakers");
}

TEST_CASE("Chosen devices come back at the next launch", "[devices]")
{
    Rig before, after;
    before.keeper.openDefaults();
    CHECK(before.keeper.savedState().isEmpty()); // nothing chosen, so nothing to pin

    SECTION("both, with the channels picked")
    {
        before.choose("Headphones", "Interface");
        auto setup = before.devices.getAudioDeviceSetup();
        setup.useDefaultInputChannels = false;
        setup.inputChannels           = 2; // the second channel only
        before.devices.setAudioDeviceSetup(setup, true);
        before.keeper.update();

        after.keeper.openSaved(before.keeper.savedState());
        CHECK(after.output() == "Headphones");
        CHECK(after.input() == "Interface");
        CHECK(after.devices.getAudioDeviceSetup().inputChannels.toInteger() == 2);
        CHECK(after.keeper.savedState() == before.keeper.savedState());
    }
    SECTION("the kind of device")
    {
        before.devices.closeAudioDevice();
        before.devices.setCurrentAudioDeviceType("Exclusive", true);
        before.keeper.update();
        after.keeper.openSaved(before.keeper.savedState());
        CHECK(after.devices.getCurrentAudioDeviceType() == "Exclusive");
    }
    SECTION("an input switched off stays off")
    {
        before.choose("Speakers", "");
        before.keeper.update();
        after.keeper.openSaved(before.keeper.savedState());
        CHECK(after.output() == "Speakers");
        CHECK(after.input().isEmpty());
        CHECK_FALSE(after.keeper.reopenInput());
    }
    SECTION("an input that failed is not taken for one switched off")
    {
        before.choose("Speakers", "Interface");
        before.keeper.update();
        before.hw.inputs.removeString("Interface");
        before.keeper.update();
        before.choose("Headphones", ""); // changing the output, with no input open
        before.keeper.update();

        after.keeper.openSaved(before.keeper.savedState());
        CHECK(after.output() == "Headphones");
        CHECK(after.input() == "Interface");
    }
    SECTION("an output the system chose is asked for again, not pinned")
    {
        before.choose("Headphones", "Interface");
        before.keeper.update();
        CHECK(before.keeper.followSystemOutput() == "Speakers");

        after.hw.defaultOutput = 1;
        after.keeper.openSaved(before.keeper.savedState());
        CHECK(after.output() == "Headphones");
        CHECK(after.input() == "Interface");
    }
    SECTION("both switched off, which would leave an app that can't play")
    {
        before.choose("", "");
        before.keeper.update();
        after.keeper.openSaved(before.keeper.savedState());
        CHECK(after.output() == "Speakers");
    }
}

TEST_CASE("A saved device that is missing or broken never costs the output", "[devices]")
{
    Rig before, after;
    before.keeper.openDefaults();
    before.choose("Headphones", "Interface");
    before.keeper.update();
    const auto saved = before.keeper.savedState();

    SECTION("input missing: the default stands in, and the choice is kept")
    {
        after.hw.inputs.removeString("Interface");
        after.keeper.openSaved(saved);
        CHECK(after.output() == "Headphones");
        CHECK(after.input() == "Built-in Mic");
        CHECK(after.inputChannels() == 2);
        after.keeper.update();
        CHECK(after.keeper.savedState() == saved);
    }
    SECTION("output missing")
    {
        after.hw.outputs.removeString("Headphones");
        after.keeper.openSaved(saved);
        CHECK(after.output() == "Speakers");
        CHECK(after.input() == "Interface");
        after.keeper.update();
        CHECK(after.keeper.savedState() == saved);
    }
    SECTION("input broken")
    {
        after.hw.broken.add("Interface");
        after.keeper.openSaved(saved);
        CHECK(after.output() == "Headphones");
        CHECK(after.keeper.inputError().isNotEmpty());
        CHECK(after.keeper.savedState() == saved);
    }
    SECTION("output broken")
    {
        after.hw.broken.add("Headphones");
        after.keeper.openSaved(saved);
        CHECK(after.output() == "Speakers");
    }
    SECTION("nonsense in the settings file")
    {
        after.keeper.openSaved("<not xml");
        CHECK(after.output() == "Speakers");
        CHECK(after.keeper.hasInput());
    }
}

TEST_CASE("The Audio Settings dialog lets an input be chosen", "[devices][gui]")
{
    Rig rig;
    rig.keeper.openDefaults();
    AudioSettingsPanel panel(rig.devices, 0.0, [](double) {});

    std::function<juce::ComboBox*(juce::Component&)> findInputs = [&](juce::Component& c) -> juce::ComboBox*
    {
        if (auto* box = dynamic_cast<juce::ComboBox*>(&c))
            for (int i = 0; i < box->getNumItems(); ++i)
                if (box->getItemText(i) == "Interface")
                    return box;
        for (auto* child : c.getChildren())
            if (auto* found = findInputs(*child))
                return found;
        return nullptr;
    };

    auto* inputs = findInputs(panel);
    REQUIRE(inputs != nullptr);
    CHECK(inputs->getText() == "Built-in Mic");

    inputs->setText("Interface", juce::sendNotificationSync);
    CHECK(rig.input() == "Interface");
    CHECK(rig.inputChannels() == 2);
    CHECK(rig.output() == "Speakers");
}
