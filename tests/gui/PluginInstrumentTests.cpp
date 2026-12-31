#include <catch2/catch_test_macros.hpp>

#include <engine/InstrumentTrack.h>
#include <engine/PluginNode.h>
#include <model/Serialization.h>

#include <memory>
#include <vector>

using namespace looper;
using namespace looper::engine;

namespace
{
    constexpr int    kBlock = 256;
    constexpr double kRate  = 48000.0;

    /** Holds a steady level for as long as any key is down, and writes down
        what it is sent. */
    class PretendSynth final : public juce::AudioPluginInstance
    {
    public:
        PretendSynth()
            : juce::AudioPluginInstance(BusesProperties()
                  .withOutput("Main", juce::AudioChannelSet::stereo(), true)
                  .withOutput("Drums", juce::AudioChannelSet::stereo(), true))
        {
        }

        std::vector<juce::MidiMessage>        heard;
        juce::Optional<juce::AudioPlayHead::PositionInfo> position;
        int                                   keysDown = 0;

        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
        {
            if (auto* playHead = getPlayHead())
                position = playHead->getPosition();
            for (const auto metadata : midi)
            {
                const auto message = metadata.getMessage();
                heard.push_back(message);
                if (message.isNoteOn())           ++keysDown;
                else if (message.isAllNotesOff()) keysDown = 0;
                else if (message.isNoteOff())     keysDown = std::max(0, keysDown - 1);
            }
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                juce::FloatVectorOperations::fill(buffer.getWritePointer(ch), keysDown > 0 ? 0.25f : 0.0f,
                                                  buffer.getNumSamples());
        }
        using juce::AudioPluginInstance::processBlock;

        const juce::String getName() const override { return "Pretend Synth"; }
        void   prepareToPlay(double, int) override {}
        void   releaseResources() override {}
        bool   isBusesLayoutSupported(const BusesLayout&) const override { return true; }
        double getTailLengthSeconds() const override { return 0.0; }
        bool   acceptsMidi() const override { return true; }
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

    /** A track, and the song going past it a block at a time. */
    struct Player
    {
        std::unique_ptr<InstrumentTrack> track = std::make_unique<InstrumentTrack>();
        int                              block = 0;

        Player()
        {
            track->prepare(kRate, kBlock);
            track->active.store(true);
        }

        /** Puts a plugin instrument on the track, or (nullptr) takes it off. */
        void setInstrument(PretendSynth* plugin)
        {
            auto chain = std::make_unique<EffectChain>();
            if (plugin != nullptr)
                chain->add(std::make_unique<PluginNode>(std::unique_ptr<juce::AudioPluginInstance>(plugin), true));
            chain->prepare(kRate, kBlock);
            track->setEffectChain(chain.release());
        }

        juce::AudioBuffer<float> play(const std::vector<juce::MidiMessage>& messages = {})
        {
            ProcessContext context;
            context.sampleRate                = kRate;
            context.numSamples                = kBlock;
            context.transport.playing         = true;
            context.transport.bpm             = 90.0;
            context.transport.playheadSamples = (int64_t) block * kBlock;
            context.transport.ppqPosition     = block * kBlock * 90.0 / (60.0 * kRate);
            context.transport.ppqAtBlockEnd   = (block + 1) * kBlock * 90.0 / (60.0 * kRate);
            ++block;

            juce::MidiBuffer midi;
            for (const auto& message : messages)
                midi.addEvent(message, 0);

            juce::AudioBuffer<float> mix(2, kBlock), send(2, kBlock);
            mix.clear();
            send.clear();
            track->render(mix, send, midi, context, true, false);
            return mix;
        }
    };

    const auto keyDown = juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100);
    const auto keyUp   = juce::MidiMessage::noteOff(1, 60);
}

TEST_CASE("A plugin instrument plays the track's notes in place of its own sound", "[gui][plugin]")
{
    Player player;
    auto*  plugin = new PretendSynth;
    player.setInstrument(plugin);
    player.play();
    CHECK(plugin->getTotalNumOutputChannels() == 2); // its second bus is turned off

    const auto sounding = player.play({ keyDown });
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < kBlock; ++i)
            REQUIRE(sounding.getSample(ch, i) == 0.25f); // nothing of the synth's mixed in

    CHECK(player.play({ keyUp }).getMagnitude(0, kBlock) == 0.0f);
}

TEST_CASE("A plugin instrument knows the tempo and where the song is", "[gui][plugin]")
{
    Player player;
    auto*  plugin = new PretendSynth;
    player.setInstrument(plugin);
    for (int i = 0; i < 10; ++i)
        player.play();

    REQUIRE(plugin->position.hasValue());
    CHECK(plugin->position->getBpm() == juce::Optional<double>(90.0));
    CHECK(plugin->position->getTimeInSamples() == juce::Optional<int64_t>((int64_t) 9 * kBlock));
    CHECK(plugin->position->getIsPlaying());
}

TEST_CASE("A palm-muted note is let go by a plugin", "[gui][plugin]")
{
    // Its note-on is sent on channel 2, and its note-off on channel 1.
    Player player;
    auto*  plugin = new PretendSynth;
    player.setInstrument(plugin);
    player.play({ juce::MidiMessage::noteOn(2, 60, (juce::uint8) 100) });

    bool sawNote = false;
    for (const auto& message : plugin->heard)
        if (message.isNoteOn())
        {
            sawNote = true;
            CHECK(message.getChannel() == 1);
        }
    CHECK(sawNote);
}

TEST_CASE("Bypassing a plugin instrument silences it, without a stuck note after", "[gui][plugin]")
{
    Player player;
    auto*  plugin = new PretendSynth;
    player.setInstrument(plugin);
    player.play({ keyDown });

    auto* node = player.track->effectChain_->nodeAt(0);
    node->setEnabled(false);
    for (int i = 0; i < 20; ++i)
        player.play();
    CHECK(player.play({ keyUp }).getMagnitude(0, kBlock) == 0.0f); // and the synth doesn't step in

    node->setEnabled(true);
    for (int i = 0; i < 20; ++i)
        player.play();
    CHECK(plugin->keysDown == 0);

    // A key pressed as it comes back is not cut off by the clearing up.
    node->setEnabled(false);
    for (int i = 0; i < 20; ++i)
        player.play();
    node->setEnabled(true);
    player.play({ keyDown });
    CHECK(plugin->keysDown == 1);
}

TEST_CASE("Taking the plugin off gives the track its own sound back, with nothing left ringing", "[gui][plugin]")
{
    Player player;
    player.play({ keyDown }); // held on the track's own synth
    CHECK(player.play().getMagnitude(0, kBlock) > 0.0f);

    player.setInstrument(new PretendSynth);
    player.play();
    player.play({ keyUp }); // which only the plugin hears

    player.setInstrument(nullptr);
    for (int i = 0; i < 400; ++i)
        player.play();
    CHECK(player.play().getMagnitude(0, kBlock) < 1.0e-4f);

    player.play({ keyDown });
    CHECK(player.play().getMagnitude(0, kBlock) > 0.0f);
}

TEST_CASE("An instrument this machine doesn't have leaves the track silent", "[gui][plugin]")
{
    Player player;
    auto   chain = std::make_unique<EffectChain>();
    chain->add(std::make_unique<PluginNode>(nullptr, true));
    chain->prepare(kRate, kBlock);
    player.track->setEffectChain(chain.release());

    player.play();
    player.play({ keyDown });
    CHECK(player.play().getMagnitude(0, kBlock) == 0.0f);
}

TEST_CASE("Which plugin is the instrument survives saving", "[gui][plugin][serialization]")
{
    model::Song song;
    auto&       track = model::addTrack(song, model::TrackType::Instrument, "Keys");
    CHECK_FALSE(track.hasPluginInstrument());

    model::EffectSlot instrument, effect;
    instrument.kind   = effect.kind   = model::EffectKind::Plugin;
    instrument.plugin = { model::PluginFormat::VST3, "a synth.vst3", "A Synth", "c3RhdGU=", true };
    effect.plugin     = { model::PluginFormat::VST3, "an echo.vst3", "An Echo", "", false };
    track.effectChain = { instrument, effect };
    CHECK(track.hasPluginInstrument());

    model::Song restored;
    REQUIRE(model::deserialize(model::serialize(song), restored));
    CHECK(restored == song);
}
