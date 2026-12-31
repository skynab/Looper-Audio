#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <engine/AudioEngine.h>
#include <engine/OfflineRenderer.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

// Tracks through the real engine, some with a plugin that delays them.

using namespace looper;
using namespace looper::engine;

namespace
{
    constexpr double kRate = 48000.0;
    constexpr int    kLate = 1000; // no multiple of any block here
    constexpr int    kInto = 50;   // where in its file the click is

    /** Passes sound on kLate samples late, and says so. */
    class LatePlugin final : public juce::AudioPluginInstance
    {
    public:
        LatePlugin() { setLatencySamples(kLate); }

        void prepareToPlay(double, int) override { for (auto& h : held_) h.assign((size_t) kLate, 0.0f); at_ = 0; }
        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            for (int i = 0; i < buffer.getNumSamples(); ++i, at_ = (at_ + 1) % (size_t) kLate)
                for (int ch = 0; ch < 2; ++ch)
                {
                    const float in = buffer.getSample(ch, i);
                    buffer.setSample(ch, i, held_[ch][at_]);
                    held_[ch][at_] = in;
                }
        }
        using juce::AudioPluginInstance::processBlock;

        const juce::String getName() const override { return "Late"; }
        void   releaseResources() override {}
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
        void   fillInPluginDescription(juce::PluginDescription& d) const override { d = description(); }

        static juce::PluginDescription description()
        {
            juce::PluginDescription d;
            d.name = d.fileOrIdentifier = "late";
            d.pluginFormatName          = "Pretend";
            return d;
        }

    private:
        std::vector<float> held_[2];
        size_t             at_ = 0;
    };

    class PretendFormat final : public juce::AudioPluginFormat
    {
    public:
        juce::String getName() const override { return "Pretend"; }
        void findAllTypesForFile(juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override {}
        bool fileMightContainThisPluginType(const juce::String&) override { return true; }
        juce::String getNameOfPluginFromIdentifier(const juce::String& id) override { return id; }
        bool pluginNeedsRescanning(const juce::PluginDescription&) override { return false; }
        bool doesPluginStillExist(const juce::PluginDescription&) override { return true; }
        bool canScanForPlugins() const override { return false; }
        bool isTrivialToScan() const override { return true; }
        juce::StringArray searchPathsForPlugins(const juce::FileSearchPath&, bool, bool) override { return {}; }
        juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
        bool requiresUnblockedMessageThreadDuringCreation(const juce::PluginDescription&) const override { return false; }

    protected:
        void createPluginInstance(const juce::PluginDescription&, double, int, PluginCreationCallback done) override
        {
            done(std::make_unique<LatePlugin>(), {});
        }
    };

    class PretendDevice final : public juce::AudioIODevice
    {
    public:
        explicit PretendDevice(int block) : juce::AudioIODevice("Pretend", "Pretend"), block_(block) {}
        juce::StringArray   getOutputChannelNames() override { return { "L", "R" }; }
        juce::StringArray   getInputChannelNames() override { return {}; }
        juce::Array<double> getAvailableSampleRates() override { return { kRate }; }
        juce::Array<int>    getAvailableBufferSizes() override { return { block_ }; }
        int                 getDefaultBufferSize() override { return block_; }
        juce::String open(const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
        void close() override {}
        bool isOpen() override { return true; }
        void start(juce::AudioIODeviceCallback*) override {}
        void stop() override {}
        bool isPlaying() override { return true; }
        juce::String getLastError() override { return {}; }
        int  getCurrentBufferSizeSamples() override { return block_; }
        double getCurrentSampleRate() override { return kRate; }
        int  getCurrentBitDepth() override { return 32; }
        juce::BigInteger getActiveOutputChannels() const override { return 3; }
        juce::BigInteger getActiveInputChannels() const override { return 0; }
        int getOutputLatencyInSamples() override { return 0; }
        int getInputLatencyInSamples() override { return 0; }

    private:
        int block_;
    };

    using Audio = std::vector<float>;

    /** Tracks that each play a single click, so that where it lands can be read off. */
    struct Rig
    {
        juce::ScopedJuceInitialiser_GUI juce;
        std::unique_ptr<AudioEngine>    engine = std::make_unique<AudioEngine>(AudioEngine::WithoutDevice {});
        juce::TemporaryFile             click { ".wav" };
        int                             block;

        explicit Rig(int tracks, int blockSize = 480) : block(blockSize)
        {
            juce::AudioBuffer<float> one(1, 100);
            one.clear();
            one.setSample(0, kInto, 0.5f);
            REQUIRE(OfflineRenderer::writeWav(click.getFile(), one, kRate));

            PretendDevice device(block);
            engine->audioDeviceAboutToStart(&device);
            engine->pluginHost().addFormat(std::make_unique<PretendFormat>());
            juce::XmlElement known("KNOWNPLUGINS");
            known.addChildElement(LatePlugin::description().createXml().release());
            engine->pluginHost().restoreScanCache(known.toString().toStdString());
            engine->setActiveTrackCount(tracks);
        }

        void clickAt(int track, double beat)
        {
            AudioClipSpec spec;
            spec.file        = click.getFile();
            spec.startBeats  = beat;
            spec.lengthBeats = 1.0;
            REQUIRE(engine->setTrackAudioClips(track, { spec }));
        }

        void makeLate(int track, bool enabled = true)
        {
            engine->setTrackEffectChain(track, { { EffectNodeKind::Plugin, "Pretend", "late", {} } });
            REQUIRE(engine->trackPluginNode(track, 0) != nullptr);
            REQUIRE(engine->trackPluginNode(track, 0)->instance() != nullptr);
            EffectSlotParams params;
            params.enabled = enabled;
            engine->setTrackEffectSlotParams(track, 0, params);
            engine->pump();
        }

        Audio play(int samples)
        {
            engine->postCommand({ EngineCommand::Type::SetPlaying, 1.0, 0.0 });
            Audio                    heard;
            juce::AudioBuffer<float> out(2, block);
            while ((int) heard.size() < samples)
            {
                engine->audioDeviceIOCallbackWithContext(nullptr, 0, out.getArrayOfWritePointers(), 2, block, {});
                heard.insert(heard.end(), out.getReadPointer(0), out.getReadPointer(0) + block);
            }
            return heard;
        }

        Audio render(int soloTrack = -1)
        {
            AudioEngine::OfflineRenderOptions options;
            options.lengthBeats    = 2.0; // 48000 samples
            options.soloTrack      = soloTrack;
            options.applyMasterBus = false;
            const auto buffer = engine->renderOffline(options);
            CHECK(buffer.getNumSamples() == 48000);
            return Audio(buffer.getReadPointer(0), buffer.getReadPointer(0) + buffer.getNumSamples());
        }
    };

    /** Where anything can be heard, and how loud it is there. */
    std::vector<std::pair<int, float>> clicks(const Audio& audio)
    {
        std::vector<std::pair<int, float>> found;
        for (int i = 0; i < (int) audio.size(); ++i)
            if (std::abs(audio[(size_t) i]) > 0.01f)
                found.emplace_back(i, std::round(audio[(size_t) i] * 100.0f) / 100.0f);
        return found;
    }
    using Clicks = std::vector<std::pair<int, float>>;

    constexpr int kStart    = kInto;
    constexpr int kHalfBeat = 12000 + kInto; // at 120 BPM
}

TEST_CASE("A track a plugin delays is heard with the others", "[gui][latency]")
{
    Rig rig(2);
    rig.clickAt(0, 0.5);
    rig.clickAt(1, 0.5);
    CHECK(clicks(rig.play(20000)) == Clicks { { kHalfBeat, 1.0f } });

    Rig late(2);
    late.clickAt(0, 0.5);
    late.clickAt(1, 0.5);
    late.makeLate(0);
    CHECK(late.engine->compensatedLatencySamples() == kLate);
    CHECK(clicks(late.play(20000)) == Clicks { { kHalfBeat + kLate, 1.0f } });
}

TEST_CASE("Bypassing a plugin moves nothing in time", "[gui][latency]")
{
    Rig rig(2);
    rig.clickAt(0, 0.5);
    rig.clickAt(1, 0.5);
    rig.makeLate(0, false);
    CHECK(clicks(rig.play(20000)) == Clicks { { kHalfBeat + kLate, 1.0f } });
}

TEST_CASE("Turned off, the late track is late and the rest are not", "[gui][latency]")
{
    Rig rig(2);
    rig.clickAt(0, 0.5);
    rig.clickAt(1, 0.5);
    rig.makeLate(0);
    rig.engine->setLatencyCompensation(false);
    CHECK(clicks(rig.play(20000)) == Clicks { { kHalfBeat, 0.5f }, { kHalfBeat + kLate, 0.5f } });
}

TEST_CASE("An export is in time, to the sample and from the first one", "[gui][latency]")
{
    // With it off for playing live, too: nobody plays along with an export.
    const bool compensating = GENERATE(true, false);

    Rig rig(3);
    rig.clickAt(0, 0.0);
    rig.clickAt(1, 0.5);
    rig.clickAt(2, 0.0);
    rig.makeLate(0);
    rig.engine->setLatencyCompensation(compensating);

    CHECK(clicks(rig.render()) == Clicks { { kStart, 1.0f }, { kHalfBeat, 0.5f } });

    // Stems line up with it, and with each other.
    CHECK(clicks(rig.render(0)) == Clicks { { kStart, 0.5f } });
    CHECK(clicks(rig.render(1)) == Clicks { { kHalfBeat, 0.5f } });
    CHECK(rig.engine->compensatedLatencySamples() == (compensating ? kLate : 0));
}

TEST_CASE("Groups are in time inside and out", "[gui][latency]")
{
    // 0 and 1 in a group that is late itself, 2 on its own; 0 is late as well.
    Rig rig(4);
    for (int track = 0; track < 3; ++track)
        rig.clickAt(track, 0.5);
    rig.engine->setTrackIsBus(3, true);
    rig.engine->setTrackOutputBus(0, 3);
    rig.engine->setTrackOutputBus(1, 3);
    rig.makeLate(0);
    rig.makeLate(3);

    CHECK(rig.engine->compensatedLatencySamples() == 2 * kLate);
    CHECK(clicks(rig.render()) == Clicks { { kHalfBeat, 1.5f } });
    CHECK(clicks(rig.render(1)) == Clicks { { kHalfBeat, 0.5f } });
}

TEST_CASE("The metronome clicks with the mix", "[gui][latency]")
{
    const auto firstSound = [](const Audio& audio)
    {
        return (int) (std::find_if(audio.begin(), audio.end(), [](float x) { return std::abs(x) > 1.0e-4f; }) - audio.begin());
    };

    Rig onTime(1), late(1);
    onTime.engine->setMetronomeEnabled(true);
    late.engine->setMetronomeEnabled(true);
    late.makeLate(0);
    CHECK(firstSound(late.play(9600)) - firstSound(onTime.play(9600)) == kLate);
}

TEST_CASE("Muting lets out what a track was still holding", "[gui][latency]")
{
    Rig rig(2);
    rig.clickAt(1, 0.5);
    rig.makeLate(0);
    const auto before = rig.play(kHalfBeat + 480); // played, but not yet let through
    CHECK(clicks(before).empty());
    rig.engine->setTrackMuted(1, true);
    CHECK(clicks(rig.play(4800)) == Clicks { { kHalfBeat + kLate - (int) before.size(), 0.5f } });
}

TEST_CASE("A plugin that appears while playing doesn't make the others click", "[gui][latency]")
{
    // Steady tone on the track that will have to wait.
    Rig                      rig(2);
    juce::AudioBuffer<float> tone(1, 96000);
    for (int i = 0; i < tone.getNumSamples(); ++i)
        tone.setSample(0, i, 0.4f * (float) std::sin(juce::MathConstants<double>::twoPi * 100.0 * i / kRate));
    REQUIRE(OfflineRenderer::writeWav(rig.click.getFile(), tone, kRate));
    AudioClipSpec spec;
    spec.file        = rig.click.getFile();
    spec.lengthBeats = 4.0;
    REQUIRE(rig.engine->setTrackAudioClips(1, { spec }));

    auto heard = rig.play(9600);
    rig.makeLate(0);
    const auto after = rig.play(4800);
    heard.insert(heard.end(), after.begin(), after.end());

    float step = 0.0f;
    for (size_t i = 4800; i < 9600 + 480; ++i)
        step = std::max(step, std::abs(heard[i] - heard[i - 1]));
    CHECK(step < 0.02f); // the tone's own steepest is 0.005
}
