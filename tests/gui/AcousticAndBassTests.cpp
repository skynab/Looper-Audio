#include <catch2/catch_test_macros.hpp>

#include <engine/EffectSlotFactory.h>
#include <engine/GuitarNode.h>
#include <engine/MidiFileIO.h>
#include <model/GuitarTonePresets.h>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace looper;
using Tone = engine::GuitarTone;

namespace
{
    constexpr double kRate  = 48000.0;
    constexpr int    kBlock = 480; // 10ms

    constexpr Tone kAcousticsAndBasses[] = { Tone::SteelString, Tone::NylonString, Tone::FingerBass,
                                             Tone::PickBass,    Tone::SlapBass,    Tone::UprightBass };

    /** One held note, set up as AudioEngine::setTrackGuitarSettings does. */
    juce::AudioBuffer<float> play(const model::GuitarSettings& g, int note, float velocity, int blocks,
                                  const std::vector<model::EffectSlot>& effects = {})
    {
        engine::GuitarNode node;
        node.prepare(kRate, kBlock);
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
        node.setPickupResonanceHz(g.pickupResonanceHz);
        node.setPickupQ(g.pickupQ);
        node.setMagneticPickup(g.magneticPickup);
        node.setBody((engine::GuitarBodyKind) g.bodyKind, g.body);
        node.setSlap(g.slap);
        for (int s = 0; s < engine::kNumGuitarStrings; ++s)
            node.setOpenNote(s, g.tuning[(size_t) s]);

        engine::EffectChain chain;
        for (const auto& slot : effects)
            if (auto effect = engine::makeConfiguredNode(slot))
                chain.add(std::move(effect));
        chain.prepare(kRate, kBlock);

        juce::AudioBuffer<float> out(2, blocks * kBlock);
        out.clear();
        for (int block = 0; block < blocks; ++block)
        {
            juce::MidiBuffer midi;
            if (block == 0)
                midi.addEvent(juce::MidiMessage::noteOn(1, note, velocity), 0);
            juce::AudioBuffer<float> view(out.getArrayOfWritePointers(), 2, block * kBlock, kBlock);
            engine::ProcessContext   context;
            context.sampleRate        = kRate;
            context.numSamples        = kBlock;
            context.transport.playing = true;
            node.process(view, midi, context);
            chain.process(view);
        }
        return out;
    }

    double strengthAt(const juce::AudioBuffer<float>& audio, double hz, int from, int count)
    {
        double re = 0.0, im = 0.0;
        for (int i = 0; i < count; ++i)
        {
            const double window = 0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * i / count);
            const double angle  = juce::MathConstants<double>::twoPi * hz * i / kRate;
            re += window * audio.getSample(0, from + i) * std::cos(angle);
            im += window * audio.getSample(0, from + i) * std::sin(angle);
        }
        return std::hypot(re, im);
    }

    /** How high the sound's energy sits, in Hz. */
    double brightness(const juce::AudioBuffer<float>& audio, int from, int count)
    {
        double change = 0.0, energy = 1.0e-20;
        for (int i = from + 1; i < from + count; ++i)
        {
            const double now = audio.getSample(0, i), before = audio.getSample(0, i - 1);
            change += (now - before) * (now - before);
            energy += now * now;
        }
        return std::sqrt(change / energy) * kRate / juce::MathConstants<double>::twoPi;
    }

    bool same(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
    {
        for (int i = 0; i < a.getNumSamples(); ++i)
            if (a.getSample(0, i) != b.getSample(0, i) || a.getSample(1, i) != b.getSample(1, i))
                return false;
        return true;
    }
}

TEST_CASE("Every acoustic and bass string sounds, in tune, and dies away", "[engine][guitar][bass]")
{
    for (const auto tone : kAcousticsAndBasses)
    {
        const auto g = model::presetForGuitarTone(tone).guitar;
        for (const int note : g.tuning)
        {
            const auto audio = play(g, note, 0.8f, 100);
            INFO(engine::guitarToneName(tone) << " note " << note);
            REQUIRE(std::isfinite(audio.getMagnitude(0, audio.getNumSamples())));
            REQUIRE(audio.getRMSLevel(0, 0, 4800) > 0.005f);
            REQUIRE(audio.getRMSLevel(0, 43200, 4800) < 0.7f * audio.getRMSLevel(0, 0, 4800));

            // By the second partial: a low B's own 31Hz is barely there.
            const double wanted = 2.0 * 440.0 * std::exp2((note - 69) / 12.0);
            double       found = 0.0, loudest = 0.0;
            for (double cents = -60.0; cents <= 60.0; cents += 2.0)
                if (const double level = strengthAt(audio, wanted * std::exp2(cents / 1200.0), 4800, 24000); level > loudest)
                {
                    loudest = level;
                    found   = cents;
                }
            INFO("off by " << found << " cents");
            REQUIRE(std::abs(found) <= 12.0);
        }
    }
}

TEST_CASE("The acoustic and bass tones don't overload, played as hard as can be", "[engine][guitar][bass]")
{
    for (const auto tone : kAcousticsAndBasses)
    {
        const auto preset = model::presetForGuitarTone(tone);
        for (const int string : { 1, 3, 5 })
        {
            const auto  audio = play(preset.guitar, preset.guitar.tuning[(size_t) string] + 5, 1.0f, 50, preset.effectChain);
            const float peak  = audio.getMagnitude(0, audio.getNumSamples());
            INFO(engine::guitarToneName(tone) << " string " << string << " peaks at " << peak
                 << ", first 50ms " << audio.getRMSLevel(0, 0, 2400));
            CHECK(peak < 1.0f);
            CHECK(peak > 0.1f);
        }
    }
}

TEST_CASE("Slap clacks on hard notes and leaves soft ones alone", "[engine][guitar][bass]")
{
    auto g = model::presetForGuitarTone(Tone::SlapBass).guitar;
    g.magneticPickup = false;
    const auto with = [&](float slap, float velocity) { g.slap = slap; return play(g, 33, velocity, 50); };

    // From after the first time round the string, when it has met the frets.
    const double plain = brightness(with(0.0f, 1.0f), 1200, 4800), slapped = brightness(with(0.7f, 1.0f), 1200, 4800);
    INFO("hard: " << plain << " Hz, slapped " << slapped << " Hz");
    REQUIRE(slapped > 1.15 * plain);

    // The thumb's own noise is still there, so this is the ring that follows.
    const float ring = with(0.0f, 0.3f).getRMSLevel(0, 9600, 9600), slappedRing = with(0.7f, 0.3f).getRMSLevel(0, 9600, 9600);
    INFO("soft: " << ring << " against " << slappedRing);
    REQUIRE(std::abs(slappedRing - ring) < 0.1f * ring);

    REQUIRE(same(with(0.0f, 1.0f), with(0.0f, 1.0f)));
}

TEST_CASE("A pickup that isn't there shapes nothing", "[engine][guitar]")
{
    model::GuitarSettings g;
    g.magneticPickup    = false;
    g.pickupResonanceHz = 1000.0f;
    const auto low      = play(g, 45, 0.8f, 30);
    g.pickupResonanceHz = 6000.0f;
    REQUIRE(same(low, play(g, 45, 0.8f, 30)));

    g.magneticPickup = true;
    REQUIRE_FALSE(same(low, play(g, 45, 0.8f, 30)));
}

TEST_CASE("Acoustics and basses come back from a MIDI file as themselves", "[engine][midifile][bass]")
{
    model::Song song;
    const auto  add = [&song](const model::GuitarSettings& settings)
    {
        auto& track          = model::addTrack(song, model::TrackType::Guitar, "Track");
        track.guitarSettings = settings;
        model::Clip clip;
        clip.id          = model::allocateId(song);
        clip.type        = model::ClipType::Instrument;
        clip.lengthBeats = clip.pattern.lengthBeats = 4.0;
        clip.pattern.notes.push_back({ 0.0, 1.0, settings.tuning[1], 0.8f });
        track.clips.push_back(clip);
    };
    for (const auto tone : kAcousticsAndBasses)
        add(model::presetForGuitarTone(tone).guitar);
    add(model::GuitarSettings {});

    const juce::TemporaryFile file(".mid");
    REQUIRE(engine::exportMidiFile(file.getFile(), song));
    model::Song restored;
    REQUIRE(engine::importMidiFile(file.getFile(), restored).ok);
    REQUIRE(restored.tracks.size() == song.tracks.size());
    for (size_t i = 0; i < song.tracks.size(); ++i)
    {
        INFO("track " << i);
        REQUIRE(restored.tracks[i].type == model::TrackType::Guitar);
        REQUIRE(restored.tracks[i].guitarSettings == song.tracks[i].guitarSettings);
    }

    // A synth bass is still a synth's.
    REQUIRE(engine::MidiFileRules::typeFor(38) == model::TrackType::Instrument);
    REQUIRE(engine::MidiFileRules::typeFor(33) == model::TrackType::Guitar);
}
