#include <catch2/catch_test_macros.hpp>

#include <app/AutomationPane.h>
#include <app/MixerStrip.h>
#include <engine/EffectSlotFactory.h>
#include <engine/InstrumentTrack.h>
#include <engine/PluginNode.h>

#include <cmath>
#include <memory>
#include <set>
#include <string>

using namespace looper;
using namespace looper::engine;

namespace
{
    constexpr int    kBlock = 256;
    constexpr double kRate  = 48000.0;

    /** One that notes what its one parameter is set to. */
    struct PretendPlugin final : juce::AudioPluginInstance
    {
        PretendPlugin() { addParameter(knob = new juce::AudioParameterFloat({ "knob", 1 }, "Knob", 0.0f, 1.0f, 0.2f)); }
        juce::AudioParameterFloat* knob = nullptr;

        void addParameter(juce::AudioProcessorParameter* p) { juce::AudioProcessor::addParameter(p); }
        const juce::String getName() const override { return "Pretend"; }
        void   prepareToPlay(double, int) override {}
        void   releaseResources() override {}
        void   processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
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
        void   getStateInformation(juce::MemoryBlock&) override {}
        void   setStateInformation(const void*, int) override {}
        void   fillInPluginDescription(juce::PluginDescription&) const override {}
    };

    EffectAutomation automate(int slot, const EffectParam* param, std::initializer_list<std::pair<double, float>> points)
    {
        EffectAutomation effect;
        effect.slot  = slot;
        effect.param = param;
        for (const auto& [beat, value] : points)
            effect.curve.addPoint(beat, value);
        return effect;
    }

    /** Plays a held note through @p track from beat @p beat, and returns how loud it is. */
    float playAt(InstrumentTrack& track, double beat, int blocks = 80)
    {
        float loudest = 0.0f;
        for (int i = 0; i < blocks; ++i)
        {
            ProcessContext context;
            context.sampleRate              = kRate;
            context.numSamples              = kBlock;
            context.transport.playing       = true;
            context.transport.bpm           = 120.0;
            context.transport.ppqPosition   = beat;
            context.transport.ppqAtBlockEnd = beat + 1.0e-6; // all but standing still

            juce::MidiBuffer midi;
            if (i == 0)
                midi.addEvent(juce::MidiMessage::noteOn(1, 72, (juce::uint8) 100), 0);
            if (i == blocks - 1) // or the next note plays on top of this one
                midi.addEvent(juce::MidiMessage::noteOff(1, 72), 0);
            juce::AudioBuffer<float> mix(2, kBlock), send(2, kBlock);
            mix.clear();
            send.clear();
            track.render(mix, send, midi, context, true, false);
            if (i >= blocks / 2 && i < blocks - 1)
                loudest = std::max(loudest, mix.getMagnitude(0, kBlock));
        }
        return loudest;
    }
}

TEST_CASE("Every automatable setting moves the setting it says it does", "[gui][automation]")
{
    std::set<std::string> names;
    for (const auto& param : kEffectParams)
    {
        INFO(param.name << " (" << param.key << ") of effect " << (int) param.kind);
        CHECK(names.insert(std::to_string((int) param.kind) + param.key).second); // no two alike
        CHECK(findEffectParam(param.kind, param.key) == &param);

        // Its range maps onto 0..1 and back.
        CHECK(std::abs(param.toValue(0.0f) - param.low) <= std::abs(param.low) * 1.0e-4f);
        CHECK(std::abs(param.toValue(1.0f) - param.high) <= std::abs(param.high) * 1.0e-3f);
        CHECK(std::abs(param.toPosition(param.toValue(0.3f)) - 0.3f) < 1.0e-3f);

        // The document and the engine agree on which one it is.
        model::EffectSlot slot;
        slot.kind = (model::EffectKind) (int) param.kind;
        REQUIRE(slotValue(slot, param) != nullptr);
        setSlotValue(slot, param, param.toValue(0.3f));
        CHECK(toSlotParams(slot).*param.field == param.toValue(0.3f));

        // And it can be applied to the node that kind is made into.
        auto node = makeEffectNode(slot.kind);
        REQUIRE(node != nullptr);
        REQUIRE(node->kind() == param.kind);
        param.apply(*node, param.toValue(0.3f));
    }
}

TEST_CASE("An effect's setting follows its curve, and goes back when the curve is removed", "[gui][automation]")
{
    const auto* level = findEffectParam(EffectNodeKind::Drive, "level");
    REQUIRE(level != nullptr);

    auto track = std::make_unique<InstrumentTrack>();
    track->prepare(kRate, kBlock);
    track->active.store(true);

    auto chain = std::make_unique<EffectChain>();
    chain->add(std::make_unique<DriveNode>());
    EffectSlotParams params;
    params.enabled    = true;
    params.driveLevel = 0.75f;
    chain->applyParams(0, params);
    chain->prepare(kRate, kBlock);
    track->setEffectChain(chain.release());

    const float resting = playAt(*track, 0.0);
    REQUIRE(resting > 0.01f);

    auto* curves = new TrackAutomation;
    curves->effects.push_back(automate(0, level, { { 0.0, 0.0f }, { 8.0, 1.0f } }));
    track->setAutomation(curves);
    CHECK(playAt(*track, 0.0) < resting * 0.05f);
    CHECK(playAt(*track, 8.0) > resting * 1.5f);

    auto* cleared = new TrackAutomation;
    auto  rest    = automate(0, level, {});
    rest.restingValue = 0.75f;
    cleared->effects.push_back(rest);
    track->setAutomation(cleared);
    track->setAutomation(new TrackAutomation); // straight after, as two edits in a row are
    CHECK(std::abs(playAt(*track, 8.0) - resting) < resting * 0.1f);
}

TEST_CASE("Automation for an effect that isn't there is ignored", "[gui][automation]")
{
    auto track = std::make_unique<InstrumentTrack>();
    track->prepare(kRate, kBlock);
    auto chain = std::make_unique<EffectChain>();
    chain->add(std::make_unique<TremoloNode>());
    chain->prepare(kRate, kBlock);
    track->setEffectChain(chain.release());

    auto* curves = new TrackAutomation;
    curves->effects.push_back(automate(0, findEffectParam(EffectNodeKind::Filter, "cutoff"), { { 0.0, 0.0f } }));
    curves->effects.push_back(automate(7, findEffectParam(EffectNodeKind::Tremolo, "depth"), { { 0.0, 0.0f } }));
    curves->effects.push_back(automate(0, nullptr, { { 0.0, 0.0f } }));
    track->setAutomation(curves);
    CHECK(playAt(*track, 0.0) > 0.01f);
}

TEST_CASE("A hosted plugin's parameter follows its curve", "[gui][automation][plugin]")
{
    auto* plugin = new PretendPlugin;
    auto  node   = std::make_unique<PluginNode>(std::unique_ptr<juce::AudioPluginInstance>(plugin));

    const auto id = PluginNode::parameterId(*plugin->knob);
    CHECK(node->parameterIndex(id) == 0);
    CHECK(node->parameterIndex("nothing called this") == -1);

    auto chain = std::make_unique<EffectChain>();
    chain->add(std::move(node));
    chain->prepare(kRate, kBlock);

    auto track = std::make_unique<InstrumentTrack>();
    track->prepare(kRate, kBlock);
    track->setEffectChain(chain.release());

    auto* curves = new TrackAutomation;
    auto  effect = automate(0, nullptr, { { 0.0, 0.0f }, { 4.0, 1.0f } });
    effect.pluginParameter = 0;
    curves->effects.push_back(effect);
    track->setAutomation(curves);

    playAt(*track, 3.0, 2);
    CHECK(std::abs(plugin->knob->get() - 0.75f) < 1.0e-3f);
}

TEST_CASE("The automation picker offers the track's effects", "[gui][automation]")
{
    const juce::ScopedJuceInitialiser_GUI juce;

    AutomationPane pane;
    pane.setSize(800, 240);
    pane.setLane("Bass", model::TrackType::Instrument, {}, 64.0);
    pane.onChoicesWanted = []
    {
        std::vector<AutomationPane::Choice> choices;
        choices.push_back({ { {}, 0, "cutoff" }, "1. Filter", "Cutoff" });
        for (int i = 0; i < 100; ++i) // enough to need splitting up
            choices.push_back({ { {}, 1, std::to_string(i) }, "2. Plugin", "Parameter " + juce::String(i) });
        return choices;
    };

    AutomationTarget chosen, edited, learned;
    pane.onParamChanged   = [&](const AutomationTarget& t) { chosen = t; };
    pane.onLaneEdited     = [&](const AutomationTarget& t, const model::AutomationLane&) { edited = t; };
    pane.onLearnRequested = [&](const AutomationTarget& t) { learned = t; };

    pane.chooseForTesting(1);
    CHECK(chosen == AutomationTarget { model::TrackParam::Pan, -1, {} });

    pane.chooseForTesting(3); // after the track's own three
    CHECK(chosen == AutomationTarget { {}, 0, "cutoff" });
    CHECK(pane.target() == chosen);

    pane.chooseForTesting(3 + 1 + 99);
    CHECK(chosen == AutomationTarget { {}, 1, "99" });
    REQUIRE(pane.choicesForTesting().size() == 104);
}

TEST_CASE("Right-clicking a fader asks for its menu without moving it", "[gui][midi]")
{
    const juce::ScopedJuceInitialiser_GUI juce;

    MixerStrip strip;
    strip.setSize(96, 300);

    int  menus = 0, changes = 0;
    strip.onFaderMenu  = [&](MixerStrip::Fader) { ++menus; };
    strip.onGainChange = [&](float) { ++changes; };
    strip.onPanChange  = [&](float) { ++changes; };
    strip.onSendChange = [&](float) { ++changes; };

    int sliders = 0;
    for (auto* child : strip.getChildren())
        if (auto* slider = dynamic_cast<juce::Slider*>(child))
        {
            ++sliders;
            juce::Component&              mouse = *slider;
            const juce::Point<float>      a { 5.0f, 5.0f }, b { 40.0f, 60.0f };
            const juce::ModifierKeys      right(juce::ModifierKeys::rightButtonModifier);
            const auto event = [&](juce::Point<float> at)
            {
                return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at, right, 1.0f, 0.0f, 0.0f,
                                        0.0f, 0.0f, slider, slider, juce::Time(), a, juce::Time(), 1, true);
            };
            mouse.mouseDown(event(a));
            mouse.mouseDrag(event(b));
            mouse.mouseUp(event(b));
        }
    CHECK(sliders == 3);
    CHECK(menus == 3);
    CHECK(changes == 0);
}
