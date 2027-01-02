#include <catch2/catch_test_macros.hpp>

#include <engine/DrumKitNode.h>
#include <engine/DrumKitStyle.h>
#include <engine/DrumSynth.h>
#include <engine/EffectSlotFactory.h>
#include <engine/GuitarNode.h>
#include <model/GuitarTonePresets.h>

#include <algorithm>
#include <cmath>
#include <vector>

// Whether the one-click sounds leave room: for playing softly, for silence, and
// for more than one drum at a time.

using namespace looper;
using namespace looper::engine;

namespace
{
    constexpr double kRate = 48000.0;

    struct Struck { double at; int note; float velocity; double length; Articulation how = Articulation::Normal; };

    /** A guitar tone, through its pedals. */
    juce::AudioBuffer<float> play(GuitarTone tone, const std::vector<Struck>& notes, double seconds)
    {
        const auto  preset = model::presetForGuitarTone(tone);
        const auto& g      = preset.guitar;
        GuitarNode  node;
        node.prepare(kRate, 480);
        node.setDecaySeconds(g.decaySeconds);
        node.setBrightness(g.brightness);
        node.setPickPosition(g.pickPosition);
        node.setPickHardness(g.pickHardness);
        node.setNaturalPick(g.naturalPick);
        node.setBloom(g.bloom);
        node.setVelocitySensitivity(g.velocitySensitivity);
        node.setCoupling(g.stringCoupling);
        node.setStiffness(g.stiffness);
        node.setWidth(g.stereoWidth);
        node.setMuteOnNoteOff(g.muteOnNoteOff);
        node.setPalmMuteDecaySeconds(g.palmMuteDecaySeconds);
        node.setPalmMuteBrightness(g.palmMuteBrightness);
        node.setPickupResonanceHz(g.pickupResonanceHz);
        node.setPickupQ(g.pickupQ);
        for (int s = 0; s < kNumGuitarStrings; ++s)
            node.setOpenNote(s, g.tuning[(size_t) s]);

        EffectChain chain;
        for (const auto& slot : preset.effectChain)
            chain.add(makeConfiguredNode(slot));
        chain.prepare(kRate, 480);

        const int                blocks = (int) (seconds * 100.0);
        juce::AudioBuffer<float> out(2, blocks * 480);
        out.clear();
        for (int block = 0; block < blocks; ++block)
        {
            juce::MidiBuffer midi;
            for (const auto& n : notes)
                if (juce::roundToInt((n.at + n.length) * 100.0) == block)
                    midi.addEvent(juce::MidiMessage::noteOff(1, n.note), 0);
            for (const auto& n : notes)
                if (juce::roundToInt(n.at * 100.0) == block)
                    midi.addEvent(juce::MidiMessage::noteOn(PatternPlayback::channelFor(n.how), n.note, n.velocity), 0);
            juce::AudioBuffer<float> view(out.getArrayOfWritePointers(), 2, block * 480, 480);
            ProcessContext           context;
            context.sampleRate        = kRate;
            context.numSamples        = 480;
            context.transport.playing = true;
            node.process(view, midi, context);
            chain.process(view);
        }
        return out;
    }

    juce::AudioBuffer<float> metal(const std::vector<Struck>& notes, double seconds)
    {
        return play(GuitarTone::ModernMetal, notes, seconds);
    }

    double db(const juce::AudioBuffer<float>& audio, double at, double seconds)
    {
        return juce::Decibels::gainToDecibels((double) audio.getRMSLevel(0, (int) (at * kRate), (int) (seconds * kRate)), -140.0);
    }
}

TEST_CASE("Modern Metal answers to how hard it is played, and fades", "[guitar][levels]")
{
    const double soft = db(metal({ { 0.0, 48, 0.25f, 0.5 } }, 0.6), 0.05, 0.4);
    const double hard = db(metal({ { 0.0, 48, 1.0f, 0.5 } }, 0.6), 0.05, 0.4);
    INFO("soft " << soft << " dB, hard " << hard << " dB"); // they were the same
    REQUIRE(hard - soft > 3.0);

    const auto chord = metal({ { 0.0, 36, 1.0f, 5.0 }, { 0.0, 43, 1.0f, 5.0 }, { 0.0, 48, 1.0f, 5.0 } }, 5.0);
    INFO("a chord's level: " << db(chord, 0.1, 0.2) << ", " << db(chord, 1.0, 0.2) << ", " << db(chord, 2.0, 0.2) << ", "
                             << db(chord, 4.0, 0.2) << " dB, peak " << chord.getMagnitude(0, chord.getNumSamples()));
    REQUIRE(chord.getMagnitude(0, chord.getNumSamples()) < 0.95f);
    REQUIRE(db(chord, 1.0, 0.2) > db(chord, 0.1, 0.2) - 10.0); // it does sustain
    REQUIRE(db(chord, 2.0, 0.2) < db(chord, 0.1, 0.2) - 10.0);
    REQUIRE(db(chord, 4.0, 0.2) < -80.0);
}

TEST_CASE("Modern Metal is silent between palm-muted notes", "[guitar][levels]")
{
    std::vector<Struck> riff;
    for (int i = 0; i < 4; ++i)
        for (const int above : { 0, 7, 12 })
            riff.push_back({ 0.5 * i, 36 + above, 0.9f, 0.2, Articulation::PalmMute });
    const auto audio = metal(riff, 2.0);
    INFO("hit " << db(audio, 1.02, 0.08) << " dB, gap " << db(audio, 1.4, 0.08) << " dB"); // two apart, before
    REQUIRE(db(audio, 1.4, 0.08) < db(audio, 1.02, 0.08) - 40.0);
}

TEST_CASE("Funk doesn't overload, played as hard as can be", "[guitar][levels]")
{
    // One string at a time, which is the worst of it, and then all of them.
    std::vector<std::vector<Struck>> parts;
    for (const int open : model::GuitarSettings {}.tuning)
        for (const int fret : { 0, 5, 12 })
            parts.push_back({ { 0.0, open + fret, 1.0f, 0.3 } });
    parts.push_back({});
    for (const int note : { 40, 47, 52, 56, 59, 64 })
        parts.back().push_back({ 0.01 * (double) parts.back().size(), note, 1.0f, 0.3 });

    float loudest = 0.0f;
    for (const auto& part : parts)
    {
        const auto audio = play(GuitarTone::FunkPercussive, part, 0.4);
        loudest          = juce::jmax(loudest, audio.getMagnitude(0, audio.getNumSamples()));
    }
    INFO("reaches " << loudest); // 1.66, before
    REQUIRE(loudest < 1.0f);
    REQUIRE(loudest > 0.5f);
}

TEST_CASE("A kick, snare and hat struck together fit, in every kit", "[drums][levels]")
{
    DrumSoundBank bank;

    // The Classic kit's are files the app writes; these are the same sounds.
    const auto sampleFor = [](const juce::String& stem) -> std::shared_ptr<ClipData>
    {
        std::vector<float> samples;
        if (stem == "Kick Tight")  samples = synthesizeKick(kRate, 180.0f, 55.0f, 15.0f, 150.0f, 2.0f);
        if (stem == "Snare Crisp") samples = synthesizeSnare(kRate, 200.0f, 0.25f, 140.0f, 3000.0f, 201u);
        if (stem == "Hat Closed")  samples = synthesizeHat(kRate, 7000.0f, 60.0f, 301u);
        if (samples.empty())
            return nullptr;
        normalizePeak(samples);
        auto clip              = std::make_shared<ClipData>();
        clip->numChannels      = 1;
        clip->lengthSamples    = (int) samples.size();
        clip->sourceSampleRate = kRate;
        clip->audio.setSize(1, clip->lengthSamples);
        clip->audio.copyFrom(0, 0, samples.data(), clip->lengthSamples);
        return clip;
    };

    for (int style = 0; style < kNumDrumKitStyles; ++style)
    {
        auto* map = new DrumPadMap();
        for (const auto& pad : padsForDrumKitStyle((DrumKitStyle) style))
        {
            DrumPadAssignment a;
            a.noteNumber = pad.noteNumber;
            a.gain       = juce::Decibels::decibelsToGain(pad.gainDb);
            a.pan        = pad.pan;
            if (pad.sound[0] != 0)
                a.hits = bank.get(pad.sound);
            else
                a.clipData = sampleFor(pad.sampleStem);
            map->push_back(std::move(a));
        }
        bank.waitUntilReady();

        DrumKitNode kit;
        kit.prepare(kRate, 512);
        kit.setPadMap(map);
        float loudest = 0.0f;
        for (int take = 0; take < 6; ++take) // each strike has several
        {
            juce::AudioBuffer<float> audio(2, (int) kRate);
            audio.clear();
            juce::MidiBuffer midi;
            for (const int note : { 36, 38, 42 })
                midi.addEvent(juce::MidiMessage::noteOn(1, note, 1.0f), 0);
            kit.process(audio, midi, {});
            loudest = juce::jmax(loudest, audio.getMagnitude(0, audio.getNumSamples()));
        }
        INFO(drumKitStyleName((DrumKitStyle) style) << " reaches " << loudest); // 1.4 to 2.3, before
        CHECK(loudest < 0.97f); // a Mac's came to 5% more than these do on Windows
        CHECK(loudest > 0.6f);
    }
}
