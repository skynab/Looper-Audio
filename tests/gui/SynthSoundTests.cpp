#include <catch2/catch_test_macros.hpp>

#include <engine/ReverbEffect.h>
#include <engine/SynthInstrumentNode.h>
#include <model/SynthTonePresets.h>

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
        s.setMovement({ 1.0f, 100.0f, 12.0f, 1.0f, 20.0f, 1000.0f });
        s.setSources({ 0.05f, 1.0f, engine::Waveform::Saw, 1.0f, 24.0f, 50.0f, 1.0f, 16.0f, 0.0f });
    });
    const float peak = audio.getMagnitude(0, audio.getNumSamples());
    REQUIRE(std::isfinite(peak));
    REQUIRE(peak < 4.0f);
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

namespace
{
    struct Played { int ms, note; float velocity; int lengthMs; };

    juce::AudioBuffer<float> perform(const std::vector<Played>& notes, int totalMs, const engine::SynthMovement& movement,
                                     const std::function<void(engine::SynthInstrumentNode&)>& setUp = [](auto&) {})
    {
        engine::SynthInstrumentNode synth;
        synth.prepare(kRate, 512);
        synth.setAttackMs(1.0f);
        synth.setSustain(1.0f);
        synth.setReleaseMs(5.0f);
        synth.setMovement(movement);
        setUp(synth);

        juce::AudioBuffer<float> out(2, totalMs / 10 * 441);
        out.clear();
        for (int block = 0; block < totalMs / 10; ++block)
        {
            juce::MidiBuffer midi;
            for (const auto& n : notes)
            {
                if (n.ms / 10 == block)
                    midi.addEvent(juce::MidiMessage::noteOn(1, n.note, n.velocity), 0);
                if ((n.ms + n.lengthMs) / 10 == block)
                    midi.addEvent(juce::MidiMessage::noteOff(1, n.note), 0);
            }
            juce::AudioBuffer<float> view(out.getArrayOfWritePointers(), 2, block * 441, 441);
            engine::ProcessContext   context;
            synth.process(view, midi, context);
        }
        return out;
    }

    /** The pitch of a lone sine around @p ms, as a MIDI note, from the time
        between its first and last upward zero crossings. */
    double noteAt(const juce::AudioBuffer<float>& audio, int ms, int spanMs = 20)
    {
        const float* x     = audio.getReadPointer(0);
        const int    begin = (int) ((ms - spanMs / 2) * kRate / 1000.0), end = begin + (int) (spanMs * kRate / 1000.0);
        double       first = -1.0, last = -1.0;
        int          cycles = -1;
        for (int i = begin; i < end; ++i)
            if (x[i] <= 0.0f && x[i + 1] > 0.0f)
            {
                last = i + x[i] / (x[i] - x[i + 1]);
                if (first < 0.0)
                    first = last;
                ++cycles;
            }
        return cycles > 0 ? 69.0 + 12.0 * std::log2(cycles * kRate / (last - first) / 440.0) : 0.0;
    }

    void filteredSaw(engine::SynthInstrumentNode& s)
    {
        s.setWaveform(1);
        s.setFilterEnabled(true);
        s.setFilterCutoff(800.0f);
    }

    /** The general path: everything here has to work in both. */
    void withSub(engine::SynthInstrumentNode& s)
    {
        filteredSaw(s);
        s.setSubOscEnabled(true);
        s.setSubOscLevel(0.0f);
    }
}

TEST_CASE("Playing harder opens the synth's filter", "[engine][synth]")
{
    for (const auto& setUp : { filteredSaw, withSub })
    {
        // The eighth partial against the first, so loudness doesn't count.
        const auto brightness = [&](float velocity, float amount)
        {
            const auto audio = perform({ { 0, 57, velocity, 900 } }, 1000, { amount }, setUp);
            return decibels(strengthAt(audio, 1760.0) / strengthAt(audio, 220.0));
        };
        REQUIRE(std::abs(brightness(1.0f, 0.0f) - brightness(0.3f, 0.0f)) < 0.1);
        REQUIRE(std::abs(brightness(0.8f, 1.0f) - brightness(0.8f, 0.0f)) < 0.5); // MIDI rounds 0.8
        REQUIRE(brightness(1.0f, 1.0f) > brightness(0.8f, 1.0f) + 4.0);
        REQUIRE(brightness(0.4f, 1.0f) < brightness(0.8f, 1.0f) - 10.0);
    }
}

TEST_CASE("Vibrato grows as the note is held, and stays in tune", "[engine][synth]")
{
    const auto audio = perform({ { 0, 81, 0.8f, 1900 } }, 2000, { 0.0f, 50.0f, 5.0f });
    const auto range = [&](int fromMs, int toMs)
    {
        double low = 200.0, high = 0.0;
        for (int ms = fromMs; ms <= toMs; ms += 5)
        {
            low  = std::min(low, noteAt(audio, ms, 10));
            high = std::max(high, noteAt(audio, ms, 10));
        }
        return juce::Range<double>(low, high);
    };
    const auto settled = range(1000, 1800);
    INFO(settled.getStart() << " to " << settled.getEnd());
    REQUIRE(std::abs(settled.getEnd() - 81.5) < 0.05);
    REQUIRE(std::abs(settled.getStart() - 80.5) < 0.05);
    REQUIRE(range(10, 90).getLength() < 0.2);
}

TEST_CASE("The filter wobbles at the rate asked for", "[engine][synth]")
{
    for (const auto& setUp : { filteredSaw, withSub })
    {
        // Four a second opens it at 1/16s into each quarter and shuts it at 3/16s.
        const auto audio = perform({ { 0, 57, 0.8f, 1900 } }, 2000, { 0.0f, 0.0f, 5.5f, 0.6f, 4.0f }, setUp);
        const auto high  = [&](int ms) { return strengthAt(audio, 2200.0, ms * 441 / 10 - 1000, 2000); };
        for (const int start : { 500, 750, 1000, 1500 })
            REQUIRE(decibels(high(start + 62) / high(start + 187)) > 12.0);
        REQUIRE(std::abs(decibels(high(562) / high(1562))) < 1.0);
    }
}

TEST_CASE("Notes slide from the one before", "[engine][synth]")
{
    const engine::SynthMovement slide { 0.0f, 0.0f, 5.5f, 0.0f, 2.0f, 200.0f };
    const auto audio = perform({ { 0, 69, 0.8f, 490 }, { 500, 81, 0.8f, 490 } }, 1000, slide);

    REQUIRE(std::abs(noteAt(audio, 30) - 69.0) < 0.05); // nothing to slide from
    REQUIRE(std::abs(noteAt(audio, 600) - 75.0) < 0.3); // half way
    REQUIRE(std::abs(noteAt(audio, 750) - 81.0) < 0.02);

    const auto off = perform({ { 0, 69, 0.8f, 490 }, { 500, 81, 0.8f, 490 } }, 1000, {});
    REQUIRE(std::abs(noteAt(off, 530) - 81.0) < 0.05);

    // After a real silence it starts afresh.
    const auto later = perform({ { 0, 69, 0.8f, 100 }, { 800, 81, 0.8f, 190 } }, 1000, slide);
    REQUIRE(std::abs(noteAt(later, 830) - 81.0) < 0.05);
}

TEST_CASE("The notes of a chord do not slide from each other", "[engine][synth]")
{
    // The same note twice, then a loosely played chord that includes it: that
    // note has nowhere to slide, so it is at full strength from the start.
    const engine::SynthMovement slide { 0.0f, 0.0f, 5.5f, 0.0f, 2.0f, 400.0f };
    const auto audio  = perform({ { 0, 69, 0.8f, 490 }, { 500, 88, 0.8f, 490 }, { 520, 69, 0.8f, 470 } }, 1000, slide);
    const auto steady = perform({ { 0, 69, 0.8f, 490 }, { 500, 88, 0.8f, 490 }, { 520, 69, 0.8f, 470 } }, 1000, {});
    const int  from   = 540 * 441 / 10;
    REQUIRE(std::abs(decibels(strengthAt(audio, 440.0, from, 4000) / strengthAt(steady, 440.0, from, 4000))) < 2.0);
}

namespace
{
    juce::AudioBuffer<float> held(int note, const engine::SynthSources& sources, int waveform = 0, float velocity = 0.8f)
    {
        return perform({ { 0, note, velocity, 1000 } }, 1000, {}, [&](engine::SynthInstrumentNode& s)
        {
            s.setWaveform(waveform);
            s.setSources(sources);
        });
    }

    /** By its series: not every standard library has std::cyl_bessel_j. */
    double bessel(int order, double x)
    {
        double term = order == 0 ? 1.0 : x / 2.0, sum = term;
        for (int k = 1; k < 20; ++k)
            sum += term *= -x * x / 4.0 / (k * (k + order));
        return sum;
    }

    engine::SynthSources fm(float amount, float ratio, float decayMs)
    {
        engine::SynthSources s;
        s.fmAmount  = amount;
        s.fmRatio   = ratio;
        s.fmDecayMs = decayMs;
        return s;
    }
}

TEST_CASE("The second oscillator plays at its own pitch and level", "[engine][synth]")
{
    engine::SynthSources s;
    s.osc2Level     = 0.5f;
    s.osc2Semitones = 7.0f;
    const auto   audio = held(69, s);
    const double first = strengthAt(audio, 440.0), fifth = strengthAt(audio, 440.0 * std::exp2(7.0 / 12.0));
    REQUIRE(std::abs(decibels(fifth / first) + 6.0) < 0.3);

    s.osc2Semitones = 24.0f; // past anything that can be heard: silent, not folded back
    s.osc2Waveform  = engine::Waveform::Saw;
    const auto high  = held(127, s);
    const auto alone = held(127, {});
    REQUIRE(std::abs(decibels(high.getRMSLevel(0, 4410, 30000) / alone.getRMSLevel(0, 4410, 30000))) < 0.1);
}

TEST_CASE("Noise is heard under the note without disturbing it", "[engine][synth]")
{
    engine::SynthSources s;
    s.noise = 0.3f;
    const auto clean = held(69, {}), noisy = held(69, s);
    REQUIRE(std::abs(decibels(strengthAt(noisy, 440.0) / strengthAt(clean, 440.0))) < 0.3);

    double hiss = 0.0, offset = 0.0;
    for (int i = 4410; i < 40000; ++i)
    {
        const double difference = noisy.getSample(0, i) - clean.getSample(0, i);
        hiss += difference * difference;
        offset += difference;
    }
    const double rms = std::sqrt(hiss / 35590.0), expected = 0.3 * 0.3 * (102.0 / 127.0) / std::sqrt(3.0);
    REQUIRE(std::abs(rms / expected - 1.0) < 0.05);
    REQUIRE(std::abs(offset / 35590.0) < 0.05 * rms);
}

TEST_CASE("FM adds the overtones its ratio asks for", "[engine][synth]")
{
    // An index of 0.25 * 6 * (102/127) / 0.8: the sidebands follow Bessel's functions.
    const double index = 0.25 * 6.0 * (102.0 / 127.0) / 0.8;
    const auto   audio = held(57, fm(0.25f, 3.0f, 0.0f));
    const double plain = strengthAt(held(57, {}), 220.0);
    REQUIRE(std::abs(strengthAt(audio, 220.0) / plain - bessel(0, index)) < 0.02);
    REQUIRE(std::abs(strengthAt(audio, 880.0) / plain - bessel(1, index)) < 0.02);
    REQUIRE(strengthAt(audio, 660.0) < 0.01 * plain); // nothing between them
}

TEST_CASE("FM fades after the strike, and is brighter for harder notes", "[engine][synth]")
{
    const auto overtone = [](const juce::AudioBuffer<float>& a, int from)
    { return strengthAt(a, 880.0, from, 4000) / strengthAt(a, 220.0, from, 4000); };

    const auto fading = held(57, fm(0.15f, 3.0f, 600.0f));
    REQUIRE(overtone(fading, 36000) < 0.1 * overtone(fading, 500));
    const auto steady = held(57, fm(0.15f, 3.0f, 0.0f));
    REQUIRE(std::abs(overtone(steady, 36000) / overtone(steady, 500) - 1.0) < 0.05);
    REQUIRE(overtone(held(57, fm(0.15f, 3.0f, 0.0f), 0, 1.0f), 4410)
            > 2.0 * overtone(held(57, fm(0.15f, 3.0f, 0.0f), 0, 0.4f), 4410));
}

TEST_CASE("FM on high notes does not fold back below the note", "[engine][synth]")
{
    const auto audio = held(96, fm(1.0f, 7.0f, 0.0f)); // 2093Hz, overtones 14.7kHz apart
    double     worst = 0.0;
    for (double hz = 100.0; hz < 1900.0; hz += 20.0)
        worst = std::max(worst, strengthAt(audio, hz));
    REQUIRE(decibels(worst / strengthAt(audio, 2093.0)) < -50.0);
}

TEST_CASE("The one-click synth sounds are about as loud as each other", "[engine][synth]")
{
    for (int t = 0; t < engine::kNumSynthTones; ++t)
    {
        const auto p = model::presetForSynthTone((engine::SynthTone) t);
        const auto& s = p.synth;
        // A chord, as most would be played, for long enough to outlast the slow attacks.
        const auto audio = perform({ { 0, 48, 0.8f, 1400 }, { 0, 55, 0.8f, 1400 }, { 0, 64, 0.8f, 1400 } }, 1500,
                                   { s.filterVelocity, s.vibratoCents, s.vibratoHz, s.wobble, s.wobbleHz, s.slideMs },
                                   [&](engine::SynthInstrumentNode& n)
        {
            n.setWaveform(s.waveform);
            n.setAttackMs(s.attackMs);
            n.setDecayMs(s.decayMs);
            n.setSustain(s.sustain);
            n.setReleaseMs(s.releaseMs);
            n.setFilterEnabled(s.filterEnabled);
            n.setFilterMode(s.filterMode);
            n.setFilterCutoff(s.filterCutoff);
            n.setFilterResonance(s.filterResonance);
            n.setGainDb(s.gainDb);
            n.setFilterEnvAmount(s.filterEnvAmount);
            n.setFilterEnvAttackMs(s.filterEnvAttackMs);
            n.setFilterEnvDecayMs(s.filterEnvDecayMs);
            n.setFilterEnvSustain(s.filterEnvSustain);
            n.setFilterEnvReleaseMs(s.filterEnvReleaseMs);
            n.setSubOscEnabled(s.subOscEnabled);
            n.setSubOscLevel(s.subOscLevel);
            n.setUnisonVoices(s.unisonVoices);
            n.setUnisonDetuneCents(s.unisonDetuneCents);
            n.setCharacter(s.unisonWidth, s.analog, s.filterKeyTrack, s.filterSteep);
            n.setSources({ s.pulseWidth, s.noise, (engine::Waveform) s.osc2Waveform, s.osc2Level, s.osc2Semitones,
                           s.osc2Cents, s.fmAmount, s.fmRatio, s.fmDecayMs });
        });
        float loudest = 0.0f;
        for (int from = 0; from + 8820 <= audio.getNumSamples(); from += 4410)
            loudest = std::max(loudest, audio.getRMSLevel(0, from, 8820));
        const float peak = audio.getMagnitude(0, audio.getNumSamples());
        UNSCOPED_INFO(p.name << " loudest " << decibels(loudest) << " dB, peak " << peak);
        CHECK(peak < 1.0f);
        if (t >= 3)
        {
            CHECK(decibels(loudest) > -17.0);
            CHECK(decibels(loudest) < -11.0);
        }
    }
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
