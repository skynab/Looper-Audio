#include <catch2/catch_test_macros.hpp>

#include "engine/PluginNode.h"

using namespace looper::engine;

namespace
{
/** A plugin with one setting. Like many real ones, it writes its state in its
    current format whatever format it was read in. */
class PretendPlugin final : public juce::AudioPluginInstance
{
public:
    juce::String setting = "default";

    void turnKnob(const juce::String& value, bool report = true)
    {
        setting = value;
        if (report)
            updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    }

    void getStateInformation(juce::MemoryBlock& block) override
    {
        const auto text = "v2:" + setting;
        block.replaceAll(text.toRawUTF8(), text.getNumBytesAsUTF8());
    }

    void setStateInformation(const void* data, int size) override
    {
        ++loads;
        setting = juce::String::fromUTF8((const char*) data, size).fromFirstOccurrenceOf(":", false, false);
    }

    int loads = 0;

    const juce::String getName() const override { return "Pretend"; }
    void   prepareToPlay(double, int) override {}
    void   releaseResources() override {}
    void   processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override { buffer.applyGain(0.5f); }
    using  juce::AudioPluginInstance::processBlock;
    double getTailLengthSeconds() const override { return 0.0; }
    bool   acceptsMidi() const override { return false; }
    bool   producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool   hasEditor() const override { return false; }
    int    getNumPrograms() override { return 1; }
    int    getCurrentProgram() override { return 0; }
    void   setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void   changeProgramName(int, const juce::String&) override {}
    void   fillInPluginDescription(juce::PluginDescription&) const override {}
};

struct Hosted
{
    PretendPlugin* plugin = new PretendPlugin;
    PluginNode     node { std::unique_ptr<juce::AudioPluginInstance>(plugin) };
};

std::string encoded(const juce::String& text)
{
    return juce::MemoryBlock(text.toRawUTF8(), text.getNumBytesAsUTF8()).toBase64Encoding().toStdString();
}
}

TEST_CASE("A plugin's changed settings are captured, and load into a new one", "[plugin]")
{
    Hosted first;
    first.plugin->turnKnob("loud");
    REQUIRE(first.node.settingsMayHaveChanged());

    const auto saved = first.node.captureSettings({});
    REQUIRE_FALSE(saved.empty());
    REQUIRE_FALSE(first.node.settingsMayHaveChanged());
    REQUIRE(first.node.captureSettings(saved) == saved);

    Hosted reopened;
    reopened.node.loadSettings(saved);
    REQUIRE(reopened.plugin->setting == "loud");
}

TEST_CASE("Opening a project doesn't count as changing its plugins", "[plugin]")
{
    // From before settings were saved.
    Hosted old;
    old.node.loadSettings({});
    REQUIRE(old.node.captureSettings({}).empty());

    // Written by an older version of the plugin, so it reads back differently.
    const auto stored = encoded("v1:warm");
    Hosted upgraded;
    upgraded.node.loadSettings(stored);
    REQUIRE(upgraded.plugin->setting == "warm");
    REQUIRE(upgraded.node.saveState() != stored);
    REQUIRE_FALSE(upgraded.node.settingsMayHaveChanged());
    REQUIRE(upgraded.node.captureSettings(stored) == stored);
}

TEST_CASE("A change the plugin never reported is still captured", "[plugin]")
{
    Hosted hosted;
    hosted.plugin->turnKnob("quiet", false);
    REQUIRE_FALSE(hosted.node.settingsMayHaveChanged());
    REQUIRE(hosted.node.captureSettings({}) == encoded("v2:quiet"));
}

TEST_CASE("Syncing an unrelated edit leaves an uncaptured change alone", "[plugin]")
{
    Hosted     hosted;
    const auto stored = encoded("v2:soft");
    hosted.node.loadSettings(stored);
    hosted.plugin->turnKnob("loud");

    hosted.node.loadSettings(stored);
    REQUIRE(hosted.plugin->setting == "loud");
    REQUIRE(hosted.plugin->loads == 1);
    REQUIRE(hosted.node.captureSettings(stored) == encoded("v2:loud"));
}

TEST_CASE("A reused plugin takes on the settings it is given", "[plugin]")
{
    Hosted hosted;
    hosted.plugin->turnKnob("loud");
    hosted.node.captureSettings({});

    hosted.node.loadSettings(encoded("v2:other project"));
    REQUIRE(hosted.plugin->setting == "other project");

    hosted.node.loadSettings({}); // undone to before any were saved
    REQUIRE(hosted.plugin->setting == "default");
}

TEST_CASE("A rebuilt plugin keeps a change that wasn't captured yet", "[plugin]")
{
    Hosted     before;
    const auto stored = encoded("v2:soft");
    before.node.loadSettings(stored);
    before.plugin->turnKnob("loud");

    Hosted after;
    after.node.takeOverFrom(before.node);
    REQUIRE(after.plugin->setting == "loud");
    REQUIRE(after.node.settingsMayHaveChanged());
    REQUIRE(after.node.captureSettings(stored) == encoded("v2:loud"));

    // And with nothing changed, it has nothing to capture.
    Hosted untouched, rebuilt;
    untouched.node.loadSettings(stored);
    rebuilt.node.takeOverFrom(untouched.node);
    REQUIRE(rebuilt.node.captureSettings(stored) == stored);
}

TEST_CASE("A missing plugin keeps its place, its settings and the sound", "[plugin]")
{
    EffectChain chain;
    chain.add(std::make_unique<PluginNode>(nullptr));
    chain.add(std::make_unique<PluginNode>(std::make_unique<PretendPlugin>()));
    chain.prepare(48000.0, 64);

    auto* missing = dynamic_cast<PluginNode*>(chain.nodeAt(0));
    REQUIRE(missing != nullptr);
    REQUIRE(dynamic_cast<PluginNode*>(chain.nodeAt(1))->instance() != nullptr);

    missing->loadSettings("precious");
    REQUIRE(missing->captureSettings("precious") == "precious");

    juce::AudioBuffer<float> buffer(2, 64);
    for (int ch = 0; ch < 2; ++ch)
        juce::FloatVectorOperations::fill(buffer.getWritePointer(ch), 0.25f, 64);
    missing->process(buffer);
    REQUIRE(buffer.getSample(0, 63) == 0.25f);
}
