#include <catch2/catch_test_macros.hpp>

#include <engine/AudioEngine.h>
#include <engine/OfflineRenderer.h>
#include <engine/SamplerNode.h>

#include <cmath>
#include <cstring>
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

// ---- SF2 ----

namespace
{
    /** Writes a small SF2 file, in the order the format wants things. */
    struct Sf2Writer
    {
        struct Gen { int kind, amount; };
        using Zone = std::vector<Gen>;

        static int range(int low, int high) { return low | high << 8; }

        void sample(double hz, int length, int loopStart, int loopEnd, int root = 60, int type = 1)
        {
            const int start = (int) recording.size();
            for (int i = 0; i < length; ++i)
                recording.push_back((juce::int16) juce::roundToInt(16384.0 * std::sin(juce::MathConstants<double>::twoPi * hz * i / kRate)));
            recording.insert(recording.end(), 46, (juce::int16) 0);

            name(shdr, "Sample");
            for (int value : { start, start + length, start + loopStart, start + loopEnd, (int) kRate })
                shdr.writeInt(value);
            shdr.writeByte((char) root);
            shdr.writeByte(0);
            shdr.writeShort(0);
            shdr.writeShort((short) type);
        }
        void instrument(const std::vector<Zone>& zones)
        {
            name(inst, "Instrument");
            inst.writeShort((short) instBags);
            add(zones, ibag, igen, instBags, instGens);
        }
        void preset(const char* title, int bank, int program, const std::vector<Zone>& zones)
        {
            header(title, bank, program);
            add(zones, pbag, pgen, presetBags, presetGens);
        }

        juce::File write(const juce::File& file)
        {
            header("EOP", 0, 0);
            pbag.writeShort((short) presetGens); pbag.writeShort(0);
            pgen.writeInt(0);
            name(inst, "EOI"); inst.writeShort((short) instBags);
            ibag.writeShort((short) instGens); ibag.writeShort(0);
            igen.writeInt(0);
            shdr.writeRepeatedByte(0, 46);

            juce::MemoryOutputStream smpl, info, sdta, pdta, body;
            for (auto value : recording)
                smpl.writeShort(value);
            info.write("INFO", 4);
            chunk(info, "INAM", juce::MemoryOutputStream {});
            sdta.write("sdta", 4);
            chunk(sdta, "smpl", smpl);
            pdta.write("pdta", 4);
            chunk(pdta, "phdr", phdr);
            chunk(pdta, "pbag", pbag);
            chunk(pdta, "pmod", juce::MemoryOutputStream {});
            chunk(pdta, "pgen", pgen);
            chunk(pdta, "inst", inst);
            chunk(pdta, "ibag", ibag);
            chunk(pdta, "imod", juce::MemoryOutputStream {});
            chunk(pdta, "igen", igen);
            chunk(pdta, "shdr", shdr);
            body.write("sfbk", 4);
            chunk(body, "LIST", info);
            chunk(body, "LIST", sdta);
            chunk(body, "LIST", pdta);
            juce::MemoryOutputStream all;
            chunk(all, "RIFF", body);
            REQUIRE(file.replaceWithData(all.getData(), all.getDataSize()));
            return file;
        }

    private:
        static void name(juce::MemoryOutputStream& out, const char* text)
        {
            char padded[20] {};
            std::memcpy(padded, text, juce::jmin<size_t>(19, std::strlen(text)));
            out.write(padded, 20);
        }
        static void chunk(juce::MemoryOutputStream& out, const char* id, const juce::MemoryOutputStream& contents)
        {
            out.write(id, 4);
            out.writeInt((int) contents.getDataSize());
            out.write(contents.getData(), contents.getDataSize());
            if (contents.getDataSize() % 2 != 0)
                out.writeByte(0);
        }
        void header(const char* title, int bank, int program)
        {
            name(phdr, title);
            phdr.writeShort((short) program);
            phdr.writeShort((short) bank);
            phdr.writeShort((short) presetBags);
            phdr.writeRepeatedByte(0, 12);
        }
        static void add(const std::vector<Zone>& zones, juce::MemoryOutputStream& bag, juce::MemoryOutputStream& gen, int& bags, int& gens)
        {
            for (const auto& zone : zones)
            {
                bag.writeShort((short) gens);
                bag.writeShort(0);
                ++bags;
                for (const auto& g : zone)
                {
                    gen.writeShort((short) g.kind);
                    gen.writeShort((short) g.amount);
                    ++gens;
                }
            }
        }
        juce::MemoryOutputStream  phdr, pbag, pgen, inst, ibag, igen, shdr;
        std::vector<juce::int16>  recording;
        int presetBags = 0, presetGens = 0, instBags = 0, instGens = 0;
    };

    // The format's numbers for what is used below.
    enum { Cutoff = 8, Pan = 17, Sustain = 37, Release = 38, InstrumentId = 41, KeyRange = 43, VelocityRange = 44,
           Attenuation = 48, CoarseTune = 51, SampleId = 53, SampleModes = 54, ExclusiveClass = 57, RootKey = 58 };

    juce::File writeBank(const Folder& folder)
    {
        Sf2Writer sf2;
        sf2.sample(480.0, 9600, 4800, 9600);
        sf2.sample(1200.0, 9600, 0, 0);
        sf2.sample(3000.0, 9600, 0, 9600, 60, 0x8001); // in a sound card's memory

        // Low keys loop, high ones don't, and all are let go of slowly.
        sf2.instrument({ { { Release, -1200 }, { SampleModes, 1 } },
                         { { KeyRange, Sf2Writer::range(0, 59) }, { SampleId, 0 } },
                         { { KeyRange, Sf2Writer::range(60, 127) }, { SampleModes, 0 }, { SampleId, 1 } },
                         { { SampleId, 2 } } });
        sf2.instrument({ { { SampleModes, 1 }, { Cutoff, 6000 }, { SampleId, 0 } } }); // 262Hz
        sf2.instrument({ { { ExclusiveClass, 1 }, { KeyRange, Sf2Writer::range(42, 42) }, { RootKey, 42 }, { SampleId, 1 } },
                         { { ExclusiveClass, 1 }, { KeyRange, Sf2Writer::range(46, 46) }, { RootKey, 46 }, { SampleModes, 1 }, { SampleId, 0 } } });

        sf2.preset("Kit", 128, 0, { { { InstrumentId, 2 } } });
        sf2.preset("Split", 0, 0, { { { InstrumentId, 0 } } });
        sf2.preset("Dull", 0, 5, { { { InstrumentId, 1 } } });
        // Settings for all, then one zone up an octave on the left.
        sf2.preset("Added", 1, 5, { { { Attenuation, 150 } },
                                    { { CoarseTune, 12 }, { Pan, -500 }, { VelocityRange, Sf2Writer::range(0, 63) }, { InstrumentId, 0 } } });
        return sf2.write(folder.at.getChildFile("Bank.sf2"));
    }
}

TEST_CASE("An SF2's instruments are listed, and the one asked for is read", "[engine][sampler][sf2]")
{
    const Folder  folder;
    const auto    file = writeBank(folder);
    SampleLibrary library;
    const auto    first = library.get(file), dull = library.get(file, 5), none = library.get(file, 99);
    library.waitUntilReady();

    REQUIRE(first->state == SampledInstrument::State::Ready);
    REQUIRE(first->presets.size() == 4);
    REQUIRE(first->presets[0].name == "Split"); // in order, and not as they were written
    REQUIRE(first->presets[3].name == "Kit");
    REQUIRE(first->presets[3].number == 128 * 128);
    REQUIRE(first->preset == 0);
    REQUIRE(first->regions.size() == 2); // less the one in a sound card's memory
    REQUIRE(dull->preset == 5);
    REQUIRE(none->preset == 0);
}

TEST_CASE("An SF2 instrument plays in tune, loops, and lets go", "[engine][sampler][sf2]")
{
    const Folder folder;
    Player       player(writeBank(folder));

    // A zone in the middle is 3dB down on each side.
    const double middle = 0.5 * std::sqrt(0.5);
    const auto   low    = player.play({ { 0, on(48) }, { 200, off(48) } }, 300);
    REQUIRE(near(strengthAt(low, 240.0, 150), middle, 0.01));
    for (int i = 480; i < 195 * 480; ++i)
        if (std::abs(low.getSample(0, i) - low.getSample(0, i - 1)) > 0.03f)
            FAIL("a click at sample " << i);
    REQUIRE(loudness(low, 210) > 0.02f); // half a second to fall 100dB
    REQUIRE(loudness(low, 260) < 0.001f);

    const auto high = player.play({ { 0, on(72) } }, 30);
    REQUIRE(near(strengthAt(high, 2400.0, 0, 8), middle, 0.05));
    REQUIRE(loudness(high, 20) < 1.0e-4f); // it isn't looped
}

TEST_CASE("An SF2 preset's settings are added to its instrument's", "[engine][sampler][sf2]")
{
    const Folder folder;
    writeBank(folder);
    Player player(folder.at.getChildFile("Bank.sf2"));
    player.instrument = player.library.get(folder.at.getChildFile("Bank.sf2"), 128 + 5);
    player.library.waitUntilReady();
    player.node.setInstrument(player.instrument);
    player.node.setDynamics(0.0f);

    const auto audio = player.play({ { 0, on(48, 0.4f) } }, 30);
    // 15dB asked for is 6 heard, and hard left is all of it on that side.
    REQUIRE(near(strengthAt(audio, 480.0, 10), 0.5 * std::pow(10.0, -6.0 / 20.0), 0.01));
    REQUIRE(loudness(audio, 10, 2, 1) < 1.0e-4f);
    player.play({ { 0, off(48) } }, 100);
    REQUIRE(loudness(player.play({ { 0, on(48, 0.9f) } }, 20), 10) < 1.0e-4f); // only for soft notes
}

TEST_CASE("An SF2's filter and its kit's hats work", "[engine][sampler][sf2]")
{
    const Folder folder;
    const auto   file = writeBank(folder);
    Player       player(file);
    const auto   choose = [&](int preset)
    {
        player.instrument = player.library.get(file, preset);
        player.library.waitUntilReady();
        player.node.setInstrument(player.instrument);
    };

    choose(5);
    const double middle = 0.5 * std::sqrt(0.5);
    const auto   wanted = [&](double hz) { return middle / std::sqrt(1.0 + std::pow(hz / 261.6, 4.0)); }; // 12dB an octave
    const auto   dull   = player.play({ { 0, on(60) }, { 50, off(60) }, { 60, on(36) } }, 100);
    REQUIRE(near(strengthAt(dull, 480.0, 20), wanted(480.0), 0.01));
    REQUIRE(near(strengthAt(dull, 120.0, 80), wanted(120.0), 0.01));

    choose(128 * 128);
    const auto hats = player.play({ { 0, on(46) }, { 20, on(42) } }, 50);
    REQUIRE(strengthAt(hats, 480.0, 8) > 0.3);
    REQUIRE(strengthAt(hats, 480.0, 25) < 0.01);
    REQUIRE(loudness(hats, 24) > 0.1f);
}

TEST_CASE("A damaged SF2 is refused or played as far as it goes", "[engine][sampler][sf2]")
{
    const Folder      folder;
    juce::MemoryBlock whole;
    REQUIRE(writeBank(folder).loadFileAsData(whole));

    juce::Random random(7);
    for (int i = 0; i < 200; ++i)
    {
        juce::MemoryBlock damaged(whole);
        if (i % 2 == 0)
            damaged.setSize((size_t) random.nextInt((int) whole.getSize()));
        else // mostly in the lists at the end, where the indexes are
            for (int n = 0; n < 12; ++n)
                damaged[(int) whole.getSize() - 1 - random.nextInt(900)] = (char) random.nextInt(256);
        const auto file = folder.at.getChildFile("damaged" + juce::String(i) + ".sf2");
        REQUIRE(file.replaceWithData(damaged.getData(), damaged.getSize()));

        Player     player(file);
        const auto audio = player.play({ { 0, on(48) }, { 2, on(72) }, { 4, off(48) } }, 12);
        INFO("number " << i);
        REQUIRE(player.instrument->state != SampledInstrument::State::Loading);
        REQUIRE(std::isfinite(audio.getMagnitude(0, audio.getNumSamples())));
    }
}
