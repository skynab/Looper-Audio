#include <catch2/catch_test_macros.hpp>

#include <engine/ClipSlot.h>
#include <engine/EffectChain.h>
#include <engine/EffectSlotFactory.h>
#include <engine/EqEffect.h>
#include <engine/InstrumentTrack.h>
#include <engine/MasteringProcessor.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// Moving or switching anything while sound passes through it must not click.
// A click is a corner: a sample far off the line through its neighbours.

using namespace looper;
using namespace looper::engine;

namespace
{
    constexpr double kRate  = 44100.0;
    constexpr int    kBlock = 256;

    // A tenth of a jump that would be plainly heard; the test tone's own
    // sharpest corner is about 0.0004.
    constexpr float kClick = 0.006f;

    float sharpestCorner(const juce::AudioBuffer<float>& audio, int from)
    {
        float worst = 0.0f;
        for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        {
            const float* x = audio.getReadPointer(ch);
            for (int i = from + 1; i + 1 < audio.getNumSamples(); ++i)
                worst = std::max(worst, std::abs(x[i + 1] - 2.0f * x[i] + x[i - 1]));
        }
        return worst;
    }

    juce::AudioBuffer<float> tone(int blocks)
    {
        juce::AudioBuffer<float> audio(2, blocks * kBlock);
        for (int i = 0; i < audio.getNumSamples(); ++i)
            for (int ch = 0; ch < 2; ++ch)
                audio.setSample(ch, i, 0.4f * (float) std::sin(juce::MathConstants<double>::twoPi * 220.0 * i / kRate));
        return audio;
    }

    template <typename Process>
    void eachBlock(juce::AudioBuffer<float>& audio, Process&& process)
    {
        for (int block = 0; block * kBlock < audio.getNumSamples(); ++block)
        {
            juce::AudioBuffer<float> view(audio.getArrayOfWritePointers(), 2, block * kBlock, kBlock);
            process(view, block);
        }
    }

    float upAndDown(int block) { return (float) std::abs(block % 40 - 20) / 20.0f; } // 1..0..1

    ProcessContext contextAt(int block)
    {
        ProcessContext context;
        context.sampleRate                 = kRate;
        context.numSamples                 = kBlock;
        context.transport.playing          = true;
        context.transport.bpm              = 120.0;
        context.transport.playheadSamples  = (int64_t) block * kBlock;
        context.transport.ppqPosition      = block * kBlock / kRate * 2.0;
        return context;
    }

    /** A track holding one steady note from the keyboard. */
    struct HeldNote
    {
        std::unique_ptr<InstrumentTrack> track = std::make_unique<InstrumentTrack>();

        HeldNote()
        {
            track->prepare(kRate, kBlock);
            track->synth.setAttackMs(30.0f);
            track->synth.setSustain(1.0f);
        }

        juce::AudioBuffer<float> play(int blocks, const std::function<void(InstrumentTrack&, int)>& move, int noteOff = -1)
        {
            juce::AudioBuffer<float> out(2, blocks * kBlock), send(2, kBlock);
            out.clear();
            eachBlock(out, [&](juce::AudioBuffer<float>& view, int block)
            {
                juce::MidiBuffer midi;
                if (block == 0)
                    midi.addEvent(juce::MidiMessage::noteOn(1, 57, 1.0f), 0);
                if (block == noteOff)
                    midi.addEvent(juce::MidiMessage::noteOff(1, 57), 0);
                move(*track, block);
                send.clear();
                track->render(view, send, midi, contextAt(block), true, false);
            });
            return out;
        }
    };
}

TEST_CASE("No effect clicks when it is switched or moved", "[engine][clicks]")
{
    using Kind = model::EffectKind;
    using P    = EffectSlotParams;
    struct Move
    {
        std::string                  name;
        Kind                         kind;
        std::function<void(P&, int)> set;
    };

    std::vector<Move> moves {
        { "filter mode", Kind::Filter, [](P& p, int b) { p.filterMode = b / 13 % 3; } },
        { "filter cutoff", Kind::Filter, [](P& p, int b) { p.filterCutoff = 250.0f + 750.0f * upAndDown(b); } },
        { "delay mix", Kind::Delay, [](P& p, int b) { p.delayMix = upAndDown(b); } },
        { "classic mix", Kind::Reverb, [](P& p, int b) { p.reverbMix = upAndDown(b); } },
        { "hall mix", Kind::Reverb, [](P& p, int b) { p.reverbStyle = 2; p.reverbMix = upAndDown(b); } },
        { "drive amount", Kind::Drive, [](P& p, int b) { p.driveAmount = 1.0f + 4.0f * upAndDown(b); } },
        { "drive tone", Kind::Drive, [](P& p, int b) { p.driveTone = upAndDown(b); } },
        { "drive level", Kind::Drive, [](P& p, int b) { p.driveLevel = upAndDown(b); } },
        { "drive speaker", Kind::Drive, [](P& p, int b) { p.driveAmount = 2.0f; p.driveCabinet = b / 13 % 2 == 0; } },
        { "drive mic", Kind::Drive, [](P& p, int b) { p.driveAmount = 2.0f; p.driveCabinetIr = b / 13 % 2 == 1; } },
        { "drive stages", Kind::Drive, [](P& p, int b) { p.driveAmount = 2.0f; p.driveStages = 1 + b / 13 % 3; } },
        { "drive oversampling", Kind::Drive, [](P& p, int b) { p.driveAmount = 2.0f; p.driveOversample = b / 13 % 2 == 1; } },
        { "drive bias", Kind::Drive, [](P& p, int b) { p.driveAmount = 2.0f; p.driveAsymmetry = upAndDown(b); } },
        { "make-up", Kind::Compressor, [](P& p, int b) { p.compMakeUpDb = 12.0f * upAndDown(b); } },
        { "tremolo depth", Kind::Tremolo, [](P& p, int b) { p.tremoloDepth = upAndDown(b); } },
        { "chorus depth", Kind::Chorus, [](P& p, int b) { p.chorusDepth = upAndDown(b); } },
        { "chorus mix", Kind::Chorus, [](P& p, int b) { p.chorusMix = upAndDown(b); } },
        { "wobble mix", Kind::Wobble, [](P& p, int b) { p.wobbleMix = upAndDown(b); } },
    };
    for (const auto kind : { Kind::Filter, Kind::Delay, Kind::Reverb, Kind::Drive, Kind::Compressor, Kind::Tremolo,
                             Kind::Chorus, Kind::Wobble, Kind::Gate, Kind::Eq })
        moves.push_back({ "switching effect " + std::to_string((int) kind), kind, [](P& p, int b)
        {
            p.enabled         = b / 13 % 2 == 0;
            p.gateThresholdDb = 0.0f;  // shut, so switching it matters
            p.delayTimeMs     = 30.0f; // soon enough to hear the first echo of being switched on
            p.eqMidHz         = 300.0f;
            p.eqMidDb         = 12.0f;
        } });

    for (const auto& move : moves)
    {
        EffectChain chain;
        chain.add(makeEffectNode(move.kind));
        chain.prepare(kRate, kBlock);
        auto audio = tone(300);
        eachBlock(audio, [&](juce::AudioBuffer<float>& view, int block)
        {
            P params;
            params.enabled = true;
            move.set(params, std::max(0, block - 100));
            chain.applyParams(0, params);
            chain.process(view);
        });
        const float corner = sharpestCorner(audio, 95 * kBlock);
        INFO(move.name << ": " << corner);
        CHECK(corner < kClick);
    }
}

TEST_CASE("The master EQ and mastering rack switch without a click", "[engine][clicks]")
{
    EqEffect            eq;
    MasteringProcessor  rack;
    eq.prepare(kRate, kBlock);
    rack.prepare(kRate, kBlock);
    eq.setBassDb(12.0f);
    rack.setOutputGainDb(-9.0f);

    auto first = tone(200), second = tone(200);
    eachBlock(first, [&](juce::AudioBuffer<float>& v, int b) { eq.setEnabled(b / 13 % 2 == 1); eq.process(v); });
    eachBlock(second, [&](juce::AudioBuffer<float>& v, int b)
    {
        rack.setEnabled(b / 13 % 2 == 1);
        rack.setReverb(b / 50 % 2 == 1 ? 0.5f : 0.0f, 0.5f, b / 30 % 3);
        rack.process(v);
    });
    CHECK(sharpestCorner(first, 0) < kClick);
    CHECK(sharpestCorner(second, 0) < kClick);
}

TEST_CASE("An effect that is left alone is exact from its first sample", "[engine][clicks]")
{
    EffectChain chain;
    chain.add(makeEffectNode(model::EffectKind::Compressor));
    chain.prepare(kRate, kBlock);
    EffectSlotParams params;
    params.enabled         = true;
    params.compThresholdDb = 0.0f; // never reached
    params.compMakeUpDb    = 6.0f;
    chain.applyParams(0, params);

    auto       audio = tone(10);
    const auto dry   = audio;
    eachBlock(audio, [&](juce::AudioBuffer<float>& view, int) { chain.process(view); });
    const float gain = juce::Decibels::decibelsToGain(6.0f);
    for (int i = 0; i < audio.getNumSamples(); ++i)
        REQUIRE(audio.getSample(0, i) == dry.getSample(0, i) * gain);
}

TEST_CASE("Old echoes do not come back when an effect is switched on again", "[engine][clicks]")
{
    for (const auto kind : { model::EffectKind::Delay, model::EffectKind::Reverb })
        for (const int style : { 0, 2 })
        {
            EffectChain chain;
            chain.add(makeEffectNode(kind));
            chain.prepare(kRate, kBlock);
            auto audio = tone(300);
            audio.clear(80 * kBlock, 220 * kBlock); // the sound stops, then the effect, then it returns
            eachBlock(audio, [&](juce::AudioBuffer<float>& view, int block)
            {
                EffectSlotParams params;
                params.enabled     = block < 85 || block >= 150;
                params.reverbStyle = style;
                chain.applyParams(0, params);
                chain.process(view);
            });
            INFO("effect " << (int) kind << " style " << style);
            REQUIRE(audio.getMagnitude(81 * kBlock, 2 * kBlock) > 0.001f); // there was a tail
            REQUIRE(audio.getMagnitude(150 * kBlock, 150 * kBlock) <= 0.0f);
        }
}

TEST_CASE("The mastering reverb's tail does not come back either", "[engine][clicks]")
{
    for (const int style : { 0, 1, 2 })
    {
        MasteringProcessor rack;
        rack.prepare(kRate, kBlock);
        rack.setReverb(0.5f, 0.8f, style);
        auto audio = tone(300);
        audio.clear(80 * kBlock, 220 * kBlock);
        eachBlock(audio, [&](juce::AudioBuffer<float>& view, int block)
        {
            rack.setEnabled(block < 85 || block >= 150);
            rack.process(view);
        });
        INFO("style " << style);
        REQUIRE(audio.getMagnitude(81 * kBlock, 2 * kBlock) > 0.001f);
        REQUIRE(audio.getMagnitude(150 * kBlock, 150 * kBlock) <= 0.0f);
    }
}

TEST_CASE("Faders, mutes and solos do not click", "[engine][clicks]")
{
    HeldNote note;
    const auto audio = note.play(400, [](InstrumentTrack& track, int block)
    {
        track.gainDb.store(-24.0f + 24.0f * upAndDown(block));
        track.pan.store(upAndDown(block + 10) * 2.0f - 1.0f);
        track.muted.store(block > 200 && block / 17 % 2 == 1);
    });
    INFO("corner " << sharpestCorner(audio, 0));
    REQUIRE(sharpestCorner(audio, 0) < kClick);
}

TEST_CASE("Unmuting comes in where the music is", "[engine][clicks]")
{
    // The note ends while the track is muted, so nothing may be left of it.
    HeldNote note;
    const auto audio = note.play(300, [](InstrumentTrack& track, int block)
                                 { track.muted.store(block >= 50 && block < 200); }, 80);
    REQUIRE(audio.getMagnitude(20 * kBlock, 20 * kBlock) > 0.1f);
    REQUIRE(audio.getMagnitude(52 * kBlock, 148 * kBlock) <= 0.0f);
    REQUIRE(audio.getMagnitude(200 * kBlock, 100 * kBlock) <= 0.0f);
}

TEST_CASE("Adding, changing and removing effects does not click", "[engine][clicks]")
{
    HeldNote note;
    const auto audio = note.play(200, [](InstrumentTrack& track, int block)
    {
        if (block < 40 || block % 20 != 0)
            return;
        auto chain = std::make_unique<EffectChain>();
        if (block % 60 != 0) // every third time, none
        {
            model::EffectSlot slot;
            slot.kind    = block % 60 == 20 ? model::EffectKind::Filter : model::EffectKind::Compressor;
            slot.enabled = true;
            slot.filter.cutoff         = 150.0f;
            slot.compressor.makeUpDb   = 6.0f;
            chain->add(makeConfiguredNode(slot));
        }
        chain->prepare(kRate, kBlock);
        track.setEffectChain(chain.release());
    });
    INFO("corner " << sharpestCorner(audio, 0));
    REQUIRE(sharpestCorner(audio, 0) < kClick);
}

TEST_CASE("Changing a drive's circuit lands on that circuit, and is quick", "[engine][clicks]")
{
    // Whatever the route there, it must end up sounding as if it had been built
    // that way, for a switch in the middle of any size of block.
    for (const int blockSize : { 64, 256, 2048 })
    {
        const auto render = [blockSize](bool switched)
        {
            EffectChain chain;
            chain.add(makeEffectNode(model::EffectKind::Drive));
            chain.prepare(kRate, blockSize);
            auto audio = tone(200);
            for (int start = 0; start + blockSize <= audio.getNumSamples(); start += blockSize)
            {
                EffectSlotParams params;
                params.enabled        = true;
                params.driveStages    = switched && start < 8192 ? 1 : 3;
                params.driveCabinetIr = ! (switched && start < 8192);
                chain.applyParams(0, params);
                juce::AudioBuffer<float> view(audio.getArrayOfWritePointers(), 2, start, blockSize);
                chain.process(view);
            }
            return audio;
        };
        const auto direct = render(false), switched = render(true);

        INFO("block " << blockSize);
        float worst = 0.0f;
        for (int i = 8192 + 22050; i < 40000; ++i)
            worst = std::max(worst, std::abs(direct.getSample(0, i) - switched.getSample(0, i)));
        CHECK(worst < 0.001f);
        CHECK(switched.getMagnitude(0, 8192 + 900, 400) > 0.5f * direct.getMagnitude(0, 8192 + 900, 400));
    }
}
