#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <engine/AudioEngine.h>
#include <engine/OfflineRenderer.h>

#include <cmath>
#include <memory>
#include <vector>

// The real engine, with this test in the place of an audio device.

using namespace looper;
using namespace looper::engine;

namespace
{
    constexpr double kRate = 48000.0;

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

    struct Rig
    {
        juce::ScopedJuceInitialiser_GUI juce;
        std::unique_ptr<AudioEngine>    engine = std::make_unique<AudioEngine>(AudioEngine::WithoutDevice {});
        int                             block;

        explicit Rig(int blockSize = 512) : block(blockSize)
        {
            PretendDevice device(block);
            engine->audioDeviceAboutToStart(&device);
        }

        std::vector<float> play(int blocks)
        {
            std::vector<float> heard;
            juce::AudioBuffer<float> out(2, block);
            for (int i = 0; i < blocks; ++i)
            {
                engine->audioDeviceIOCallbackWithContext(nullptr, 0, out.getArrayOfWritePointers(), 2, block, {});
                heard.insert(heard.end(), out.getReadPointer(0), out.getReadPointer(0) + block);
            }
            return heard;
        }
    };

    /** A clip of held notes, one a beat. */
    ClipSlot steadyNotes(double beats)
    {
        ClipSlot slot;
        slot.lengthBeats = slot.pattern.lengthBeats = beats;
        for (int i = 0; i < (int) beats; ++i)
            slot.pattern.notes.push_back({ (double) i, 0.9, 60, 0.8f });
        return slot;
    }

    double level(const std::vector<float>& x)
    {
        double sum = 0.0;
        for (float s : x) sum += (double) s * s;
        return std::sqrt(sum / (double) std::max<size_t>(1, x.size()));
    }

    double level(const juce::AudioBuffer<float>& x) { return x.getRMSLevel(0, 0, x.getNumSamples()); }

    /** A low-pass so far down that next to nothing gets through. */
    EffectSlotParams shut()
    {
        EffectSlotParams params;
        params.enabled      = true;
        params.filterCutoff = 25.0f;
        return params;
    }
}

TEST_CASE("Exporting keeps a track's effects, and so does playing on afterwards", "[gui][engine]")
{
    Rig  rig;
    auto& engine = *rig.engine;
    engine.setTrackClips(0, { steadyNotes(8.0) });
    engine.setActiveTrackCount(1);

    AudioEngine::OfflineRenderOptions options;
    options.lengthBeats = 4.0;
    const double open = level(engine.renderOffline(options));
    REQUIRE(open > 0.01);

    engine.setTrackEffectChain(0, { { EffectNodeKind::Filter, {}, {}, {} } });
    engine.setTrackEffectSlotParams(0, 0, shut());
    CHECK(level(engine.renderOffline(options)) < open * 0.05);

    engine.postCommand({ EngineCommand::Type::SetPlaying, 1.0, 0.0 });
    CHECK(level(rig.play(100)) < open * 0.05);
}

TEST_CASE("A track added while the engine runs is ready to play", "[gui][engine][tracks]")
{
    Rig  rig;
    auto& engine = *rig.engine;
    engine.setActiveTrackCount(1);
    rig.play(2);

    const int last = AudioEngine::kMaxTracks - 1;
    engine.setTrackClips(last, { steadyNotes(8.0) });
    engine.setActiveTrackCount(AudioEngine::kMaxTracks);
    engine.postCommand({ EngineCommand::Type::SetPlaying, 1.0, 0.0 });
    CHECK(level(rig.play(50)) > 0.01);
}

TEST_CASE("A loop that ends inside a block sounds the same every time round", "[gui][engine][loop]")
{
    // One beat at 120 BPM is 24000 samples: no multiple of the block.
    Rig  rig(500 + 17);
    auto& engine = *rig.engine;
    engine.setTrackClips(0, { steadyNotes(8.0) });
    engine.setTrackSynthReleaseMs(0, 1.0f);
    engine.setActiveTrackCount(1);
    engine.postCommand({ EngineCommand::Type::SetLoopRegion, 24000.0, 48000.0 });
    engine.postCommand({ EngineCommand::Type::SetLooping, 1.0, 0.0 });
    engine.postCommand({ EngineCommand::Type::Seek, 24000.0, 0.0 });
    engine.postCommand({ EngineCommand::Type::SetPlaying, 1.0, 0.0 });

    const auto heard = rig.play(200);
    REQUIRE(heard.size() > 96000);

    // The attack is what went missing: compare how loud the first moments are.
    const auto start = [&](int pass)
    {
        const auto from = heard.begin() + pass * 24000;
        return level(std::vector<float>(from, from + 2400));
    };
    REQUIRE(start(0) > 0.001);
    for (int pass = 1; pass < 4; ++pass)
        CHECK(std::abs(start(pass) - start(0)) < start(0) * 0.1);
}

TEST_CASE("Effects changed many times on a silent track are right when it is heard", "[gui][engine]")
{
    // A track that is muted takes nothing up, so its new chains pile up. Past
    // the eighth, the newest was deleted and then written to.
    Rig   rig;
    auto& engine = *rig.engine;
    engine.setTrackClips(0, { steadyNotes(8.0) });
    engine.setActiveTrackCount(1);

    AudioEngine::OfflineRenderOptions options;
    options.lengthBeats = 4.0;
    const double open = level(engine.renderOffline(options));
    REQUIRE(open > 0.01);

    engine.setTrackMuted(0, true);
    engine.postCommand({ EngineCommand::Type::SetPlaying, 1.0, 0.0 });
    for (int i = 0; i < 20; ++i)
    {
        engine.setTrackEffectChain(0, std::vector<EffectSlotSpec>((size_t) (1 + i % 2), { EffectNodeKind::Chorus, {}, {}, {} }));
        rig.play(1);
        engine.pump();
    }
    engine.setTrackEffectChain(0, { { EffectNodeKind::Filter, {}, {}, {} } });
    engine.setTrackEffectSlotParams(0, 0, shut());

    engine.setTrackMuted(0, false);
    rig.play(20);
    CHECK(level(rig.play(100)) < open * 0.05);
}

TEST_CASE("Every stem of a long song is exported with its effects", "[gui][engine][export]")
{
    // Each stem prepares every track's chain twice, and only its own track
    // plays. The fourth stem used chains that had been deleted.
    Rig           rig;
    auto&         engine = *rig.engine;
    constexpr int kTracks = 10;
    for (int i = 0; i < kTracks; ++i)
    {
        engine.setTrackClips(i, { steadyNotes(4.0) });
        engine.setTrackEffectChain(i, { { EffectNodeKind::Filter, {}, {}, {} } });
        if (i % 2 == 1)
            engine.setTrackEffectSlotParams(i, 0, shut());
    }
    engine.setActiveTrackCount(kTracks);

    AudioEngine::OfflineRenderOptions options;
    options.lengthBeats    = 2.0;
    options.applyMasterBus = false;
    for (int i = 0; i < kTracks; ++i)
    {
        options.soloTrack = i;
        const double stem = level(engine.renderOffline(options));
        INFO("stem " << i << " " << stem);
        CHECK((stem < 0.002) == (i % 2 == 1));
    }

    // What the settings reach afterwards is what is playing.
    engine.pump();
    for (int i = 0; i < kTracks; ++i)
        engine.setTrackEffectSlotParams(i, 0, shut());
    engine.postCommand({ EngineCommand::Type::SetPlaying, 1.0, 0.0 });
    rig.play(20);
    CHECK(level(rig.play(40)) < 0.04); // ten of them; 0.4 with any chain out of reach
}

TEST_CASE("A muted track comes back with its newest drum kit and audio clips", "[gui][engine]")
{
    // Every edit to a song sends these again, and a track that has been muted
    // since it was opened takes none of them. Past the sixteenth, the newest
    // was the one turned away.
    Rig   rig;
    auto& engine = *rig.engine;

    const juce::TemporaryFile file(".wav");
    {
        juce::AudioBuffer<float> tone(1, (int) kRate);
        for (int i = 0; i < tone.getNumSamples(); ++i)
            tone.setSample(0, i, 0.5f * std::sin(0.05f * (float) i));
        REQUIRE(OfflineRenderer::writeWav(file.getFile(), tone, kRate));
    }

    const auto sendKit = [&](float gainDb)
    {
        DrumPadSpec pad;
        pad.noteNumber = 60;
        pad.file       = file.getFile();
        pad.gainDb     = gainDb;
        engine.setTrackDrumKit(0, { pad });
    };
    const auto sendClip = [&](float gainDb)
    {
        AudioClipSpec clip;
        clip.file        = file.getFile();
        clip.lengthBeats = 8.0;
        clip.gainDb      = gainDb;
        engine.setTrackAudioClips(0, { clip });
    };

    const bool drums = GENERATE(true, false);
    const auto send  = [&](float gainDb) { drums ? sendKit(gainDb) : sendClip(gainDb); };
    INFO((drums ? "drum kit" : "audio clips"));
    if (drums)
    {
        engine.setTrackInstrument(0, TrackInstrument::Drum);
        engine.setTrackClips(0, { steadyNotes(8.0) });
    }

    engine.setTrackMuted(0, true);
    engine.setActiveTrackCount(1);
    engine.postCommand({ EngineCommand::Type::SetPlaying, 1.0, 0.0 });
    for (int i = 0; i < 30; ++i)
    {
        send(-60.0f);
        rig.play(1);
        engine.pump();
    }
    send(0.0f);

    engine.setTrackMuted(0, false);
    CHECK(level(rig.play(60)) > 0.05);
}
