#include <catch2/catch_test_macros.hpp>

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
