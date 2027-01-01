#include <catch2/catch_test_macros.hpp>

#include <app/PianoRoll.h>
#include <engine/GuitarNode.h>
#include <engine/SynthInstrumentNode.h>
#include <model/GuitarSettings.h>

#include <cmath>
#include <vector>

using namespace looper;
using How = engine::Articulation;

namespace
{
    constexpr double kRate = 44100.0;

    struct Played { int ms, note; How how = How::Normal; int lengthMs = 400; };

    /** What a new guitar track has, less what would blur a measurement. */
    void setUp(engine::GuitarNode& guitar)
    {
        const model::GuitarSettings settings;
        guitar.prepare(kRate, 441);
        guitar.setDecaySeconds(settings.decaySeconds);
        guitar.setBrightness(settings.brightness);
        guitar.setPickPosition(settings.pickPosition);
        guitar.setPickHardness(settings.pickHardness);
        guitar.setNaturalPick(true);
    }

    juce::AudioBuffer<float> perform(engine::GuitarNode& guitar, const std::vector<Played>& notes, int totalMs)
    {
        juce::AudioBuffer<float> out(2, totalMs / 10 * 441);
        out.clear();
        for (int block = 0; block < totalMs / 10; ++block)
        {
            juce::MidiBuffer midi;
            for (const auto& n : notes) // ends first, as when one note follows another
                if ((n.ms + n.lengthMs) / 10 == block)
                    midi.addEvent(juce::MidiMessage::noteOff(1, n.note), 0);
            for (const auto& n : notes)
                if (n.ms / 10 == block)
                    midi.addEvent(juce::MidiMessage::noteOn(engine::PatternPlayback::channelFor(n.how), n.note, 0.8f), 0);

            juce::AudioBuffer<float> view(out.getArrayOfWritePointers(), 2, block * 441, 441);
            engine::ProcessContext   context;
            context.sampleRate        = kRate;
            context.numSamples        = 441;
            context.transport.playing = true;
            guitar.process(view, midi, context);
        }
        return out;
    }

    juce::AudioBuffer<float> perform(const std::vector<Played>& notes, int totalMs)
    {
        engine::GuitarNode guitar;
        setUp(guitar);
        return perform(guitar, notes, totalMs);
    }

    double hertz(double note) { return 440.0 * std::exp2((note - 69.0) / 12.0); }

    double strengthAt(const juce::AudioBuffer<float>& audio, double hz, int ms, int spanMs = 80)
    {
        const int count = spanMs * 441 / 10, from = ms * 441 / 10 - count / 2;
        double    re = 0.0, im = 0.0;
        for (int i = 0; i < count; ++i)
        {
            const double window = 0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * i / count);
            const double angle  = juce::MathConstants<double>::twoPi * hz * i / kRate;
            re += window * audio.getSample(0, from + i) * std::cos(angle);
            im += window * audio.getSample(0, from + i) * std::sin(angle);
        }
        return std::hypot(re, im) / count;
    }

    /** The strongest pitch around @p ms, looking between two notes. */
    double noteAt(const juce::AudioBuffer<float>& audio, int ms, double low, double high, int spanMs = 80)
    {
        double best = low, loudest = 0.0;
        for (double note = low; note <= high; note += 0.02)
            if (const double level = strengthAt(audio, hertz(note), ms, spanMs); level > loudest)
            {
                loudest = level;
                best    = note;
            }
        return best;
    }

    float loudness(const juce::AudioBuffer<float>& audio, int ms, int spanMs = 20)
    {
        return audio.getRMSLevel(0, ms * 441 / 10, spanMs * 441 / 10);
    }
}

TEST_CASE("A slide moves the ringing string to the new note without picking it", "[engine][guitar]")
{
    engine::GuitarNode guitar;
    setUp(guitar);
    const auto audio = perform(guitar, { { 0, 57 }, { 400, 62, How::Slide } }, 1000);

    REQUIRE(std::abs(noteAt(audio, 300, 56, 63) - 57.0) < 0.06);
    REQUIRE(std::abs(noteAt(audio, 700, 56, 63) - 62.0) < 0.06);
    // On its way at the middle of it, 55ms in.
    const double between = noteAt(audio, 455, 56, 63, 30);
    INFO("between " << between);
    REQUIRE(between > 58.0);
    REQUIRE(between < 61.0);

    REQUIRE(loudness(audio, 410) < 1.3f * loudness(audio, 370)); // no new attack
    REQUIRE(loudness(audio, 600) > 0.3f * loudness(audio, 370)); // but still there

    // One string did both.
    for (int s = 0; s < engine::kNumGuitarStrings; ++s)
        REQUIRE(guitar.noteOnString(s) == -1);
}

TEST_CASE("A slide with nothing to slide from is picked", "[engine][guitar]")
{
    const auto first = perform({ { 0, 57, How::Slide } }, 500);
    REQUIRE(loudness(first, 50) > 0.01f);
    REQUIRE(std::abs(noteAt(first, 200, 55, 59) - 57.0) < 0.06);

    // And one from a note long gone is heard, arriving from it.
    const auto late = perform({ { 0, 76, How::DeadNote }, { 800, 79, How::Slide } }, 1300);
    REQUIRE(loudness(late, 850) > 10.0f * loudness(late, 780));
    REQUIRE(std::abs(noteAt(late, 1100, 75, 80) - 79.0) < 0.06);
}

TEST_CASE("A chord slides as a shape", "[engine][guitar]")
{
    // A power chord, up a minor third, in both orders.
    for (const bool lowFirst : { true, false })
    {
        const Played low { 400, 43, How::Slide, 2000 }, high { 400, 50, How::Slide, 2000 };
        engine::GuitarNode node;
        setUp(node);
        const auto audio = perform(node, { { 0, 40 }, { 0, 47 }, lowFirst ? low : high, lowFirst ? high : low }, 900);
        CHECK(node.noteOnString(0) == 43);
        CHECK(node.noteOnString(1) == 50);
        CHECK(std::abs(noteAt(audio, 750, 41.5, 44.5, 200) - 43.0) < 0.1);
        CHECK(std::abs(noteAt(audio, 750, 48.5, 51.5, 200) - 50.0) < 0.1);
    }
}

TEST_CASE("A bent note rises to pitch while another holds still", "[engine][guitar]")
{
    const auto alone = perform({ { 0, 62, How::Bend, 900 } }, 1000);
    REQUIRE(std::abs(noteAt(alone, 30, 58, 64, 50) - 60.0) < 0.25);
    REQUIRE(std::abs(noteAt(alone, 600, 58, 64) - 62.0) < 0.06);

    const auto pair = perform({ { 0, 67, How::Normal, 900 }, { 0, 62, How::Bend, 900 } }, 1000);
    for (const int ms : { 60, 130, 200, 600 })
        REQUIRE(std::abs(noteAt(pair, ms, 66, 68) - 67.0) < 0.12);
    REQUIRE(std::abs(noteAt(pair, 600, 59, 63) - 62.0) < 0.06);
}

TEST_CASE("Vibrato rocks the note upwards, once it has settled", "[engine][guitar]")
{
    const auto audio = perform({ { 0, 69, How::Vibrato, 1500 } }, 1600);
    REQUIRE(std::abs(noteAt(audio, 50, 67, 71, 60) - 69.0) < 0.08);

    double low = 100.0, high = 0.0;
    for (int ms = 700; ms < 1100; ms += 10)
    {
        const double note = noteAt(audio, ms, 68, 70.5, 40);
        low  = std::min(low, note);
        high = std::max(high, note);
    }
    INFO(low << " to " << high);
    REQUIRE(std::abs(low - 69.0) < 0.1);
    REQUIRE(high > 69.28);
    REQUIRE(high < 69.45);
}

TEST_CASE("A harmonic is purer than the note and sounds as written", "[engine][guitar]")
{
    const auto plain = perform({ { 0, 76 } }, 600), chime = perform({ { 0, 76, How::Harmonic } }, 600);
    REQUIRE(std::abs(noteAt(chime, 250, 74, 78) - 76.0) < 0.06);

    const auto overtones = [](const juce::AudioBuffer<float>& a)
    {
        double sum = 0.0;
        for (int n = 2; n <= 6; ++n)
            sum += strengthAt(a, hertz(76) * n, 100);
        return sum / strengthAt(a, hertz(76), 100);
    };
    INFO(overtones(chime) << " against " << overtones(plain));
    REQUIRE(overtones(chime) < 0.5 * overtones(plain));
    REQUIRE(loudness(chime, 50) > 0.3f * loudness(plain, 50));
}

TEST_CASE("A dead note is a click, not a note", "[engine][guitar]")
{
    const auto plain = perform({ { 0, 45 } }, 400), dead = perform({ { 0, 45, How::DeadNote } }, 400);
    INFO(loudness(dead, 0) << " then " << loudness(dead, 100) << ", against " << loudness(plain, 0));
    REQUIRE(loudness(dead, 0) > 0.25f * loudness(plain, 0));
    REQUIRE(loudness(dead, 100) < 0.05f * loudness(dead, 0));
    REQUIRE(loudness(plain, 100) > 0.3f * loudness(plain, 0));
}

TEST_CASE("Strings that share a bridge never grow, and last as long as they should", "[engine][guitar]")
{
    // At the default coupling one held low E was once a hundred times too loud
    // after two seconds, and on its way to infinity.
    const model::GuitarSettings settings;
    const auto play = [&](const std::vector<Played>& notes, float coupling)
    {
        engine::GuitarNode guitar;
        setUp(guitar);
        guitar.setStiffness(settings.stiffness);
        guitar.setBloom(settings.bloom);
        guitar.setCoupling(coupling);
        return perform(guitar, notes, 6000);
    };
    const std::vector<std::vector<Played>> parts = {
        { { 0, 40, How::Normal, 5900 } },
        { { 0, 76, How::Normal, 5900 } },
        { { 0, 40 }, { 0, 45 }, { 0, 50 }, { 0, 55 }, { 0, 59 }, { 0, 64 } },
        { { 0, 40 }, { 0, 52 }, { 0, 64 }, { 500, 40 }, { 500, 52 }, { 500, 64 }, { 1000, 40 }, { 1000, 52 } },
    };
    for (size_t i = 0; i < parts.size(); ++i)
    {
        const auto apart = play(parts[i], 0.0f);
        for (const float coupling : { settings.stringCoupling, 1.0f })
        {
            const auto together = play(parts[i], coupling);
            INFO("part " << i << " coupling " << coupling << ": " << loudness(together, 2500, 500) << " against " << loudness(apart, 2500, 500));
            CHECK(together.getMagnitude(0, together.getNumSamples()) < 1.5f * apart.getMagnitude(0, apart.getNumSamples()));
            CHECK(loudness(together, 2500, 500) < 2.0f * loudness(apart, 2500, 500));
            CHECK(loudness(together, 2500, 500) > 0.5f * loudness(apart, 2500, 500));
        }
    }
}

TEST_CASE("An open string answers a note it shares", "[engine][guitar]")
{
    // A short E on the D string, which the low E's second partial matches.
    const auto after = [](float coupling)
    {
        engine::GuitarNode guitar;
        setUp(guitar);
        guitar.setCoupling(coupling);
        const auto audio = perform(guitar, { { 0, 52, How::PalmMute } }, 1000);
        return strengthAt(audio, hertz(52), 700, 200);
    };
    INFO(after(1.0f) << " against " << after(0.0f));
    REQUIRE(after(1.0f) > 5.0 * after(0.0f));
}

TEST_CASE("Any run of techniques stays bounded and ends cleanly", "[engine][guitar]")
{
    std::vector<Played> notes;
    uint32_t            random = 7;
    const auto          next   = [&](int n) { random = random * 1664525u + 1013904223u; return (int) ((random >> 8) % (uint32_t) n); };
    for (int i = 0; i < 300; ++i)
        notes.push_back({ i * 30, 40 + next(48), (How) next(engine::kNumArticulations), 20 + next(300) });
    engine::GuitarNode guitar;
    setUp(guitar);
    guitar.setCoupling(1.0f);
    guitar.setStiffness(1.0f);
    guitar.setBloom(1.0f);
    const auto audio = perform(guitar, notes, 30000);
    const float peak = audio.getMagnitude(0, audio.getNumSamples());
    REQUIRE(std::isfinite(peak));
    REQUIRE(peak < 3.0f);
    REQUIRE(loudness(audio, 29900, 90) < 0.01f);
}

TEST_CASE("A guitar part's techniques don't leave notes hanging on a synth", "[engine][synth][guitar]")
{
    for (int how = 0; how < engine::kNumArticulations; ++how)
    {
        engine::SynthInstrumentNode synth;
        synth.prepare(kRate, 441);
        synth.setSustain(1.0f);
        synth.setReleaseMs(20.0f);

        juce::AudioBuffer<float> audio(2, 441 * 30);
        audio.clear();
        for (int block = 0; block < 30; ++block)
        {
            juce::MidiBuffer midi;
            if (block == 0)
                midi.addEvent(juce::MidiMessage::noteOn(engine::PatternPlayback::channelFor((How) how), 60, 0.8f), 0);
            if (block == 10)
                midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
            juce::AudioBuffer<float> view(audio.getArrayOfWritePointers(), 2, block * 441, 441);
            synth.process(view, midi, engine::ProcessContext {});
        }
        INFO("articulation " << how);
        REQUIRE(loudness(audio, 50) > 0.05f);
        REQUIRE(loudness(audio, 200) < 1.0e-5f);
    }
}

TEST_CASE("The piano roll sets techniques by key, on a guitar only", "[gui][articulation]")
{
    juce::ScopedJuceInitialiser_GUI juce;

    PianoRoll roll;
    roll.setBounds(0, 0, 800, 500);
    engine::Pattern pattern;
    pattern.lengthBeats = 4.0;
    pattern.notes.push_back({ 0.0, 1.0, 60, 0.9f });
    pattern.notes.push_back({ 1.0, 1.0, 62, 0.9f });
    roll.setPattern(pattern);
    roll.selectForTesting({ 1 });

    int reported = 0;
    roll.onChange = [&](const engine::Pattern&) { ++reported; };
    const auto press = [&](char key) { return roll.keyPressed(juce::KeyPress(key, juce::ModifierKeys(), (juce::juce_wchar) key)); };

    REQUIRE_FALSE(press('s'));
    REQUIRE(reported == 0);

    roll.setTechniquesOffered(true);
    const std::pair<char, How> keys[] = { { 's', How::Slide }, { 'b', How::Bend }, { 'v', How::Vibrato },
                                          { 'h', How::Harmonic }, { 'x', How::DeadNote }, { 'm', How::PalmMute } };
    for (const auto& [key, how] : keys)
    {
        REQUIRE(press(key));
        REQUIRE(roll.pattern().notes[1].articulation == how);
        REQUIRE(roll.pattern().notes[0].articulation == How::Normal);
    }
    REQUIRE(reported == 6);
    REQUIRE(press('m')); // again, and it is a plain note
    REQUIRE(roll.pattern().notes[1].articulation == How::Normal);
}
