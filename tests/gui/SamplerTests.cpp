#include <catch2/catch_test_macros.hpp>

#include <engine/AudioEngine.h>
#include <engine/OfflineRenderer.h>
#include <engine/SamplerNode.h>

#include <cmath>
#include <memory>
#include <vector>

using namespace looper;
using namespace looper::engine;

namespace
{
    constexpr double kRate = 48000.0;

    /** A folder of recordings, each a steady tone so that it can be told which
        is playing, and how far it was moved. */
    struct Folder
    {
        juce::File at = juce::File::createTempFile("instrument");
        Folder() { REQUIRE(at.createDirectory()); }
        ~Folder() { at.deleteRecursively(); }

        juce::File tone(const juce::String& name, double hz, double seconds = 1.0, double rate = kRate) const
        {
            juce::AudioBuffer<float> audio(1, (int) (seconds * rate));
            for (int i = 0; i < audio.getNumSamples(); ++i)
                audio.setSample(0, i, 0.5f * (float) std::sin(juce::MathConstants<double>::twoPi * hz * i / rate));
            const auto file = at.getChildFile(name);
            REQUIRE(file.getParentDirectory().createDirectory());
            REQUIRE(OfflineRenderer::writeWav(file, audio, rate));
            return file;
        }
        juce::File sfz(const juce::String& text) const
        {
            const auto file = at.getChildFile("Instrument.sfz");
            REQUIRE(file.replaceWithText(text));
            return file;
        }
    };

    struct Event { int block; juce::MidiMessage message; };
    juce::MidiMessage on(int note, float velocity = 1.0f) { return juce::MidiMessage::noteOn(1, note, velocity); }
    juce::MidiMessage off(int note)                       { return juce::MidiMessage::noteOff(1, note); }

    struct Player
    {
        SampleLibrary library;
        SamplerNode   node;

        explicit Player(const juce::File& file)
        {
            node.prepare(kRate, 480);
            node.setGainDb(0.0f);
            instrument = library.get(file);
            library.waitUntilReady();
            node.setInstrument(instrument);
        }
        std::shared_ptr<const SampledInstrument> instrument;

        /** In blocks of 10ms. */
        juce::AudioBuffer<float> play(const std::vector<Event>& events, int blocks, bool playing = true)
        {
            juce::AudioBuffer<float> out(2, blocks * 480);
            out.clear();
            for (int block = 0; block < blocks; ++block)
            {
                juce::MidiBuffer midi;
                for (const auto& event : events)
                    if (event.block == block)
                        midi.addEvent(event.message, 100);
                juce::AudioBuffer<float> view(out.getArrayOfWritePointers(), 2, block * 480, 480);
                ProcessContext           context;
                context.sampleRate        = kRate;
                context.numSamples        = 480;
                context.transport.playing = playing;
                node.process(view, midi, context);
            }
            return out;
        }
    };

    double strengthAt(const juce::AudioBuffer<float>& audio, double hz, int fromBlock, int blocks = 10)
    {
        double    re = 0.0, im = 0.0;
        const int count = blocks * 480;
        for (int i = 0; i < count; ++i)
        {
            const double window = 0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * i / count);
            const double angle  = juce::MathConstants<double>::twoPi * hz * i / kRate;
            re += window * audio.getSample(0, fromBlock * 480 + i) * std::cos(angle);
            im += window * audio.getSample(0, fromBlock * 480 + i) * std::sin(angle);
        }
        return 4.0 * std::hypot(re, im) / count; // a tone's own height
    }
    float loudness(const juce::AudioBuffer<float>& audio, int block, int blocks = 2, int channel = 0)
    {
        return audio.getRMSLevel(channel, block * 480, blocks * 480);
    }
    bool near(double a, double b, double within) { return std::abs(a - b) <= within; }
}

TEST_CASE("One recording plays across the keyboard, in tune at any sample rate", "[engine][sampler]")
{
    const Folder folder;
    Player       player(folder.tone("note.wav", 500.0, 2.0, 32000.0));
    REQUIRE(player.instrument->state == SampledInstrument::State::Ready);

    REQUIRE(near(strengthAt(player.play({ { 0, on(60) } }, 20), 500.0, 5), 0.5, 0.01));
    REQUIRE(near(strengthAt(player.play({ { 0, on(72) } }, 20), 1000.0, 5), 0.5, 0.01));
    player.node.setTranspose(-12.0f);
    REQUIRE(near(strengthAt(player.play({ { 0, on(60) } }, 20), 250.0, 5), 0.5, 0.01));
}

TEST_CASE("The key and how hard it is struck choose the recording", "[engine][sampler]")
{
    const Folder folder;
    folder.tone("Soft one.wav", 300.0);
    folder.tone("sub/loud.wav", 700.0);
    folder.tone("high.wav", 1500.0);
    // Backwards slashes and other capitals, as in many made on Windows.
    Player player(folder.sfz("<global> amp_veltrack=0\n"
                             "<region> sample=Soft one.wav key=60 hivel=63\n<region> sample=SUB\\Loud.wav key=60 lovel=64\n"
                             "<region> sample=high.wav lokey=61 pitch_keycenter=61 pan=100"));
    REQUIRE(player.instrument->problem.isEmpty());
    REQUIRE(player.instrument->regions.size() == 3);

    const auto soft = player.play({ { 0, on(60, 0.3f) }, { 15, off(60) } }, 30);
    REQUIRE(strengthAt(soft, 300.0, 3) > 0.45);
    REQUIRE(strengthAt(soft, 700.0, 3) < 0.01);
    const auto loud = player.play({ { 0, on(60, 0.9f) }, { 15, off(60) } }, 30);
    REQUIRE(strengthAt(loud, 700.0, 3) > 0.45);
    REQUIRE(strengthAt(loud, 300.0, 3) < 0.01);

    const auto high = player.play({ { 0, on(61) } }, 20);
    REQUIRE(loudness(high, 5, 2, 0) < 0.001f); // hard right
    REQUIRE(loudness(high, 5, 2, 1) > 0.3f);
    REQUIRE(loudness(player.play({ { 0, off(61) }, { 1, on(59) } }, 20), 10) < 0.001f); // nothing is there
}

TEST_CASE("Velocity turns a note down, unless it is told not to", "[engine][sampler]")
{
    const Folder folder;
    Player       player(folder.tone("note.wav", 500.0));
    const auto   level = [&](float velocity)
    {
        player.node.prepare(kRate, 480);
        return strengthAt(player.play({ { 0, on(60, velocity) } }, 20), 500.0, 5);
    };
    REQUIRE(near(level(64.0f / 127.0f), 0.5 * std::pow(64.0 / 127.0, 2.0), 0.01));
    player.node.setDynamics(0.0f);
    REQUIRE(near(level(64.0f / 127.0f), 0.5, 0.01));
}

TEST_CASE("A looped recording holds as long as the key, and then lets go", "[engine][sampler]")
{
    const Folder folder;
    folder.tone("note.wav", 480.0, 0.5); // 100 samples a cycle, so this loop joins up
    Player player(folder.sfz("<region> sample=note.wav key=60 loop_mode=loop_continuous loop_start=4800 loop_end=9599 ampeg_release=0.2"));

    const auto audio = player.play({ { 0, on(60) }, { 300, off(60) } }, 400);
    REQUIRE(near(strengthAt(audio, 480.0, 250), 0.5, 0.01));
    for (int i = 480; i < 290 * 480; ++i) // no step where it goes round
        if (std::abs(audio.getSample(0, i) - audio.getSample(0, i - 1)) > 0.04f)
            FAIL("a click at sample " << i);
    REQUIRE(loudness(audio, 305) > 0.01f);
    REQUIRE(loudness(audio, 325) < 0.001f);
    REQUIRE(player.node.soundingVoices() == 0);

    // Without a loop it is over when the recording is.
    Player once(folder.at.getChildFile("note.wav"));
    REQUIRE(loudness(once.play({ { 0, on(60) } }, 80), 60) < 1.0e-5f);
}

TEST_CASE("The sustain pedal holds notes until it is lifted, and stopping ends them", "[engine][sampler]")
{
    const Folder folder;
    folder.tone("note.wav", 480.0, 5.0);
    Player     player(folder.sfz("<region> sample=note.wav key=60 ampeg_release=0.05"));
    const auto pedal = [](bool down) { return juce::MidiMessage::controllerEvent(1, 64, down ? 127 : 0); };

    const auto audio = player.play({ { 0, pedal(true) }, { 1, on(60) }, { 10, off(60) }, { 50, pedal(false) } }, 80);
    REQUIRE(loudness(audio, 45) > 0.3f);
    REQUIRE(loudness(audio, 60) < 0.001f);

    player.play({ { 0, on(60) } }, 10);
    REQUIRE(loudness(player.play({}, 30, false), 15) < 0.001f);
}

TEST_CASE("Takes go round in turn, and a closed hat stops an open one", "[engine][sampler]")
{
    const Folder folder;
    folder.tone("a.wav", 300.0);
    folder.tone("b.wav", 700.0);
    Player turns(folder.sfz("<group> key=60 seq_length=2\n<region> sample=a.wav seq_position=1\n<region> sample=b.wav seq_position=2"));
    const auto audio = turns.play({ { 0, on(60) }, { 15, off(60) }, { 20, on(60) }, { 35, off(60) }, { 40, on(60) } }, 60);
    REQUIRE(strengthAt(audio, 300.0, 3) > 0.4);
    REQUIRE(strengthAt(audio, 700.0, 23) > 0.4);
    REQUIRE(strengthAt(audio, 300.0, 43) > 0.4);

    Player hats(folder.sfz("<region> sample=a.wav key=46 group=1 off_by=2 loop_mode=one_shot\n<region> sample=b.wav key=42 group=2"));
    const auto closed = hats.play({ { 0, on(46) }, { 1, off(46) }, { 20, on(42) } }, 50);
    REQUIRE(strengthAt(closed, 300.0, 8) > 0.4); // one shot: letting go doesn't matter
    REQUIRE(strengthAt(closed, 300.0, 25) < 0.01);
    REQUIRE(strengthAt(closed, 700.0, 25) > 0.4);
}

TEST_CASE("A crowd of notes stays within bounds and ends", "[engine][sampler]")
{
    const Folder folder;
    Player       player(folder.tone("note.wav", 200.0, 3.0));
    std::vector<Event> events { { 0, juce::MidiMessage::controllerEvent(1, 64, 127) } };
    for (int i = 0; i < 300; ++i)
        events.push_back({ i / 3, on(30 + i % 80, 0.4f) });
    events.push_back({ 110, juce::MidiMessage::controllerEvent(1, 64, 0) });
    for (int note = 30; note < 110; ++note)
        events.push_back({ 105, off(note) });

    const auto audio = player.play(events, 160);
    REQUIRE(std::isfinite(audio.getMagnitude(0, audio.getNumSamples())));
    REQUIRE(loudness(audio, 155) < 1.0e-4f);
    REQUIRE(player.node.soundingVoices() == 0);
}

TEST_CASE("An instrument that can't be read says so, and is silent", "[engine][sampler]")
{
    const Folder folder;
    folder.tone("there.wav", 300.0);
    Player some(folder.sfz("<region> sample=there.wav key=60\n<region> sample=gone.wav key=61\n<region> sample=gone.wav key=62"));
    REQUIRE(some.instrument->state == SampledInstrument::State::Ready);
    REQUIRE(some.instrument->problem.startsWith("1 recording is"));

    const auto text = folder.at.getChildFile("text.wav");
    REQUIRE(text.replaceWithText("not a recording"));
    for (const auto& file : { folder.at.getChildFile("no such.sfz"), text })
    {
        Player none(file);
        REQUIRE(none.instrument->state == SampledInstrument::State::Failed);
        REQUIRE(none.instrument->problem.isNotEmpty());
        REQUIRE(loudness(none.play({ { 0, on(60) } }, 10), 5) == 0.0f);
    }

    // And can be tried again once it has been put right.
    SampleLibrary library;
    const auto    later = folder.at.getChildFile("later.wav");
    REQUIRE(library.get(later) != nullptr);
    library.waitUntilReady();
    folder.tone("later.wav", 300.0);
    const auto again = library.get(later);
    library.waitUntilReady();
    REQUIRE(again->state == SampledInstrument::State::Ready);
}

TEST_CASE("Swapping the instrument while it plays is safe", "[engine][sampler]")
{
    const Folder folder;
    Player       player(folder.tone("a.wav", 300.0, 3.0));
    folder.tone("b.wav", 700.0, 3.0);
    player.play({ { 0, on(60) } }, 5);

    player.node.setInstrument(nullptr);
    player.instrument = nullptr;
    REQUIRE(loudness(player.play({}, 5), 2) == 0.0f);
    player.node.collectRetired();

    player.instrument = player.library.get(folder.at.getChildFile("b.wav")); // forgets the first
    player.library.waitUntilReady();
    player.node.setInstrument(player.instrument);
    REQUIRE(strengthAt(player.play({ { 0, on(60) } }, 20), 700.0, 5) > 0.4);
}

TEST_CASE("A sampler track is heard in an export, and edits don't interrupt it", "[gui][engine][sampler]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const Folder                          folder;
    model::SamplerSettings                settings;
    settings.file   = folder.tone("note.wav", 500.0, 3.0).getFullPathName().toStdString();
    settings.gainDb = 0.0f;

    const auto owned  = std::make_unique<AudioEngine>(AudioEngine::WithoutDevice {}); // too big for the stack
    auto&      engine = *owned;
    struct Device final : juce::AudioIODevice
    {
        Device() : juce::AudioIODevice("Pretend", "Pretend") {}
        juce::StringArray   getOutputChannelNames() override { return { "L", "R" }; }
        juce::StringArray   getInputChannelNames() override { return {}; }
        juce::Array<double> getAvailableSampleRates() override { return { kRate }; }
        juce::Array<int>    getAvailableBufferSizes() override { return { 512 }; }
        int                 getDefaultBufferSize() override { return 512; }
        juce::String open(const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
        void close() override {}
        bool isOpen() override { return true; }
        void start(juce::AudioIODeviceCallback*) override {}
        void stop() override {}
        bool isPlaying() override { return true; }
        juce::String getLastError() override { return {}; }
        int  getCurrentBufferSizeSamples() override { return 512; }
        double getCurrentSampleRate() override { return kRate; }
        int  getCurrentBitDepth() override { return 32; }
        juce::BigInteger getActiveOutputChannels() const override { return 3; }
        juce::BigInteger getActiveInputChannels() const override { return {}; }
        int getOutputLatencyInSamples() override { return 0; }
        int getInputLatencyInSamples() override { return 0; }
    } device;
    engine.audioDeviceAboutToStart(&device);

    REQUIRE_FALSE(engine.trackSamplerStatus(0).has_value());
    engine.setTrackInstrument(0, TrackInstrument::Sampler);
    engine.setTrackSamplerSettings(0, settings);
    REQUIRE(engine.trackSamplerStatus(0).has_value());
    ClipSlot clip;
    clip.lengthBeats = clip.pattern.lengthBeats = 4.0;
    clip.pattern.notes.push_back({ 0.0, 4.0, 60, 1.0f });
    engine.setTrackClips(0, { clip });
    engine.setActiveTrackCount(1);

    AudioEngine::OfflineRenderOptions options;
    options.lengthBeats = 2.0;
    const auto audio    = engine.renderOffline(options); // waits for it to load
    REQUIRE(near(strengthAt(audio, 500.0, 20), 0.5, 0.02));
    REQUIRE(engine.trackSamplerStatus(0)->state == SampledInstrument::State::Ready);
    REQUIRE(engine.trackSamplerStatus(0)->recordings == 1);

    engine.postCommand({ EngineCommand::Type::SetPlaying, 1.0, 0.0 });
    juce::AudioBuffer<float> block(2, 512);
    for (int i = 0; i < 40; ++i)
    {
        engine.setTrackSamplerSettings(0, settings); // as every edit does
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, block.getArrayOfWritePointers(), 2, 512, {});
    }
    REQUIRE(block.getRMSLevel(0, 0, 512) > 0.3f);

    settings.file.clear();
    engine.setTrackSamplerSettings(0, settings);
    engine.audioDeviceIOCallbackWithContext(nullptr, 0, block.getArrayOfWritePointers(), 2, 512, {});
    REQUIRE(block.getRMSLevel(0, 0, 512) == 0.0f);
    REQUIRE_FALSE(engine.trackSamplerStatus(0).has_value());
}
