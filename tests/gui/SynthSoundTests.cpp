#include <catch2/catch_test_macros.hpp>

#include <engine/ReverbEffect.h>
#include <engine/SynthInstrumentNode.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

using namespace looper;

namespace
{
    constexpr double kRate = 44100.0;

    /** Plays @p notes one after another, a second each. */
    juce::AudioBuffer<float> play(const std::vector<int>& notes,
                                  const std::function<void(engine::SynthInstrumentNode&)>& setUp)
    {
        engine::SynthInstrumentNode synth;
        synth.prepare(kRate, 512);
        synth.setWaveform(1); // saw
        synth.setAttackMs(1.0f);
        synth.setSustain(1.0f);
        synth.setReleaseMs(20.0f);
        setUp(synth);

        const int                second = 44100;
        juce::AudioBuffer<float> out(2, second * (int) notes.size());
        out.clear();
        for (int pos = 0; pos < out.getNumSamples(); pos += 441)
        {
            juce::MidiBuffer midi;
            const int        index = pos / second;
            if (pos % second == 0)
                midi.addEvent(juce::MidiMessage::noteOn(1, notes[(size_t) index], 0.8f), 0);
            if (pos % second == 441 * 90)
                midi.addEvent(juce::MidiMessage::noteOff(1, notes[(size_t) index]), 0);
            juce::AudioBuffer<float> block(out.getArrayOfWritePointers(), 2, pos, 441);
            engine::ProcessContext   context;
            synth.process(block, midi, context);
        }
        return out;
    }

    double strengthAt(const juce::AudioBuffer<float>& audio, double hz, int from = 4410, int count = 30000)
    {
        double re = 0.0, im = 0.0;
        for (int i = 0; i < count; ++i)
        {
            const double window = 0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * i / count);
            const double angle  = juce::MathConstants<double>::twoPi * hz * i / kRate;
            re += window * audio.getSample(0, from + i) * std::cos(angle);
            im += window * audio.getSample(0, from + i) * std::sin(angle);
        }
        return std::hypot(re, im) / count;
    }

    double decibels(double ratio) { return 20.0 * std::log10(ratio); }

    void stack(engine::SynthInstrumentNode& synth)
    {
        synth.setUnisonVoices(5);
        synth.setUnisonDetuneCents(15.0f);
    }
}

TEST_CASE("Unison width is real, balanced, and survives mono", "[engine][synth]")
{
    const auto narrow = play({ 57 }, stack);
    const auto wide   = play({ 57 }, [](auto& s) { stack(s); s.setCharacter(1.0f, 0.0f, 0.0f, false); });

    double narrowSide = 0.0, side = 0.0, mid = 0.0, narrowMid = 0.0;
    for (int i = 0; i < 39000; ++i)
    {
        narrowSide += std::abs(narrow.getSample(0, i) - narrow.getSample(1, i));
        side += std::pow(0.5 * (wide.getSample(0, i) - wide.getSample(1, i)), 2.0);
        mid += std::pow(0.5 * (wide.getSample(0, i) + wide.getSample(1, i)), 2.0);
        narrowMid += std::pow((double) narrow.getSample(0, i), 2.0);
    }
    REQUIRE(narrowSide <= 0.0);
    REQUIRE(side > 0.02 * mid);
    REQUIRE(std::abs(10.0 * std::log10((mid + side) / narrowMid)) < 1.5); // no quieter for being wide
    REQUIRE(std::abs(10.0 * std::log10(mid / narrowMid)) < 3.0);
    REQUIRE(std::abs(decibels(wide.getRMSLevel(0, 0, 39000) / wide.getRMSLevel(1, 0, 39000))) < 1.5);
}

TEST_CASE("Analog oscillators never start a note the same way twice", "[engine][synth]")
{
    const auto differs = [](const juce::AudioBuffer<float>& audio)
    {
        float worst = 0.0f;
        for (int i = 0; i < 2000; ++i)
            worst = std::max(worst, std::abs(audio.getSample(0, i) - audio.getSample(0, 44100 + i)));
        return worst;
    };
    REQUIRE(differs(play({ 57, 57 }, stack)) < 1.0e-4f);
    REQUIRE(differs(play({ 57, 57 }, [](auto& s) { stack(s); s.setCharacter(0.0f, 1.0f, 0.0f, false); })) > 0.02f);
}

TEST_CASE("Analog drift stays in tune", "[engine][synth]")
{
    const auto audio = play({ 69 }, [](auto& s) { s.setCharacter(0.0f, 1.0f, 0.0f, false); });
    double     best = 0.0, loudest = 0.0;
    for (double cents = -30.0; cents <= 30.0; cents += 1.0)
        if (const double level = strengthAt(audio, 440.0 * std::exp2(cents / 1200.0)); level > loudest)
        {
            loudest = level;
            best    = cents;
        }
    REQUIRE(std::abs(best) <= 6.0);
}

TEST_CASE("The steep filter cuts twice as fast", "[engine][synth]")
{
    const auto filtered = [](bool steep)
    {
        return play({ 45 }, [steep](auto& s)
        {
            s.setFilterEnabled(true);
            s.setFilterCutoff(440.0f);
            s.setCharacter(0.0f, 0.0f, 0.0f, steep);
        });
    };
    const auto gentle = filtered(false), steep = filtered(true);

    // Three octaves above the cutoff: 36dB down, against 72.
    const double extra = decibels(strengthAt(steep, 3520.0) / strengthAt(gentle, 3520.0));
    INFO("extra " << extra);
    REQUIRE(extra < -28.0);
    REQUIRE(std::abs(decibels(strengthAt(steep, 110.0) / strengthAt(gentle, 110.0))) < 2.0);
}

TEST_CASE("Key tracking keeps high notes as bright as low ones", "[engine][synth]")
{
    // The fourth partial against the first, two octaves above middle C.
    const auto brightness = [](int note, float tracking)
    {
        const auto audio = play({ note }, [tracking](auto& s)
        {
            s.setFilterEnabled(true);
            s.setFilterCutoff(800.0f);
            s.setCharacter(0.0f, 0.0f, tracking, false);
        });
        const double hz = 440.0 * std::exp2((note - 69) / 12.0);
        return decibels(strengthAt(audio, hz * 4.0) / strengthAt(audio, hz));
    };
    const double low = brightness(60, 0.0f);
    REQUIRE(std::abs(brightness(60, 1.0f) - low) < 0.1); // middle C is where it hinges
    REQUIRE(brightness(84, 0.0f) < low - 4.0);
    REQUIRE(std::abs(brightness(84, 1.0f) - low) < 1.5);
}

TEST_CASE("Every synth setting at once stays finite and bounded", "[engine][synth]")
{
    const auto audio = play({ 24, 60, 108 }, [](auto& s)
    {
        s.setUnisonVoices(7);
        s.setUnisonDetuneCents(50.0f);
        s.setSubOscEnabled(true);
        s.setSubOscLevel(1.0f);
        s.setFilterEnabled(true);
        s.setFilterCutoff(2000.0f);
        s.setFilterResonance(5.0f);
        s.setFilterEnvAmount(10000.0f);
        s.setFilterEnvDecayMs(300.0f);
        s.setFilterEnvSustain(0.0f);
        s.setCharacter(1.0f, 1.0f, 1.0f, true);
    });
    const float peak = audio.getMagnitude(0, audio.getNumSamples());
    REQUIRE(std::isfinite(peak));
    REQUIRE(peak < 3.0f);
    REQUIRE(peak > 0.05f);
}

namespace
{
    /** A steady tone released after @p heldMs, one second in all. */
    juce::AudioBuffer<float> playAndRelease(float decayMs, float sustain, float releaseMs, int heldMs)
    {
        engine::SynthInstrumentNode synth;
        synth.prepare(kRate, 512);
        synth.setAttackMs(5.0f);
        synth.setDecayMs(decayMs);
        synth.setSustain(sustain);
        synth.setReleaseMs(releaseMs);

        juce::AudioBuffer<float> out(2, 44100);
        out.clear();
        for (int block = 0; block < 100; ++block)
        {
            juce::MidiBuffer midi;
            if (block == 0)
                midi.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
            if (block == heldMs / 10)
                midi.addEvent(juce::MidiMessage::noteOff(1, 69), 100);
            juce::AudioBuffer<float> view(out.getArrayOfWritePointers(), 2, block * 441, 441);
            engine::ProcessContext   context;
            synth.process(view, midi, context);
        }
        return out;
    }

    float peakAt(const juce::AudioBuffer<float>& audio, int ms)
    {
        return audio.getMagnitude(0, ms * 441 / 10, 441);
    }

    /** The sharpest corner in the sound: tiny for a low tone, large for a click. */
    float sharpestCorner(const juce::AudioBuffer<float>& audio)
    {
        const float* x     = audio.getReadPointer(0);
        float        worst = 0.0f;
        for (int i = 1; i + 1 < audio.getNumSamples(); ++i)
            worst = std::max(worst, std::abs(x[i + 1] - 2.0f * x[i] + x[i - 1]));
        return worst;
    }
}

TEST_CASE("A released note dies away over its release time, whatever its sustain", "[engine][synth]")
{
    for (const float sustain : { 0.0f, 0.1f, 0.9f })
    {
        INFO("sustain " << sustain);
        const auto audio = playAndRelease(1000.0f, sustain, 200.0f, 100); // released early in the decay

        const float before = peakAt(audio, 90);
        REQUIRE(before > 0.2f);
        REQUIRE(peakAt(audio, 195) > 0.3f * before); // about half way down
        REQUIRE(peakAt(audio, 195) < 0.7f * before);
        REQUIRE(peakAt(audio, 320) < 1.0e-4f);
    }
}

TEST_CASE("Letting go with no release does not click", "[engine][synth]")
{
    const auto audio = playAndRelease(100.0f, 0.8f, 0.0f, 300);
    INFO("corner " << sharpestCorner(audio));
    REQUIRE(sharpestCorner(audio) < 0.01f);
    REQUIRE(peakAt(audio, 320) < 1.0e-4f);
}

TEST_CASE("Notes cut off to make room for new ones do not click", "[engine][synth]")
{
    engine::SynthInstrumentNode synth;
    synth.prepare(kRate, 512);
    synth.setAttackMs(20.0f);
    synth.setSustain(1.0f);
    synth.setReleaseMs(4000.0f);

    // Many more notes than there are voices, each still ringing.
    juce::AudioBuffer<float> out(2, 441 * 120);
    out.clear();
    for (int block = 0; block < 120; ++block)
    {
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 36 + block % 12, 1.0f), 0);
        midi.addEvent(juce::MidiMessage::noteOff(1, 36 + block % 12), 300);
        juce::AudioBuffer<float> view(out.getArrayOfWritePointers(), 2, block * 441, 441);
        engine::ProcessContext   context;
        synth.process(view, midi, context);
    }
    INFO("corner " << sharpestCorner(out));
    REQUIRE(sharpestCorner(out) < 0.02f);
}

TEST_CASE("Changing the reverb type while it rings does not click", "[engine][reverb]")
{
    engine::ReverbEffect reverb;
    reverb.prepare(kRate, 512);
    reverb.setEnabled(true);
    reverb.setRoomSize(0.8f);
    reverb.setMix(1.0f);
    reverb.setStyle(2);

    juce::AudioBuffer<float> out(2, 512 * 200);
    for (int i = 0; i < out.getNumSamples(); ++i)
        for (int ch = 0; ch < 2; ++ch)
            out.setSample(ch, i, (float) std::sin(juce::MathConstants<double>::twoPi * 220.0 * i / kRate));
    for (int block = 0; block < 200; ++block)
    {
        if (block >= 60)
            reverb.setStyle((block / 40) % 3); // through all three
        juce::AudioBuffer<float> view(out.getArrayOfWritePointers(), 2, block * 512, 512);
        reverb.process(view);
    }

    // The tone starts abruptly, so only what follows is judged.
    juce::AudioBuffer<float> later(out.getArrayOfWritePointers(), 2, 512 * 50, 512 * 150);
    INFO("corner " << sharpestCorner(later) << " peak " << later.getMagnitude(0, later.getNumSamples()));
    REQUIRE(sharpestCorner(later) < 0.03f);
}
