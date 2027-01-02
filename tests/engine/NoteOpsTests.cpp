#include <catch2/catch_test_macros.hpp>

#include <engine/NoteOps.h>

#include <algorithm>
#include <cmath>

using namespace looper::engine;

namespace
{
    constexpr double kStep = 0.25; // a 16th note

    Note noteAt(double startBeats, int noteNumber = 60)
    {
        return { startBeats, kStep, noteNumber, 0.8f };
    }

    bool near(double a, double b) { return std::abs(a - b) < 1.0e-9; }
}

TEST_CASE("Quantize snaps notes to the nearest step", "[engine][noteops]")
{
    std::vector<Note> notes { noteAt(0.03), noteAt(0.27), noteAt(0.71) };

    NoteOps::quantizeNotes(notes, kStep, 0.0);

    REQUIRE(near(notes[0].startBeats, 0.0));
    REQUIRE(near(notes[1].startBeats, 0.25));
    REQUIRE(near(notes[2].startBeats, 0.75));
}

TEST_CASE("Quantize leaves an already-quantized pattern alone", "[engine][noteops]")
{
    std::vector<Note> notes { noteAt(0.0), noteAt(0.25), noteAt(0.5) };
    const auto        before = notes;

    NoteOps::quantizeNotes(notes, kStep, 0.0);

    for (size_t i = 0; i < notes.size(); ++i)
        REQUIRE(near(notes[i].startBeats, before[i].startBeats));
}

TEST_CASE("Swing delays off-beats and leaves down-beats alone", "[engine][noteops]")
{
    // Steps 0 and 2 are on the beat grid; 1 and 3 are the off-beats swing moves.
    std::vector<Note> notes { noteAt(0.0), noteAt(0.25), noteAt(0.5), noteAt(0.75) };

    NoteOps::quantizeNotes(notes, kStep, 0.5);

    REQUIRE(near(notes[0].startBeats, 0.0));
    REQUIRE(near(notes[1].startBeats, 0.25 + 0.5 * kStep));
    REQUIRE(near(notes[2].startBeats, 0.5));
    REQUIRE(near(notes[3].startBeats, 0.75 + 0.5 * kStep));
}

TEST_CASE("Swing is idempotent, even when heavy", "[engine][noteops]")
{
    // The failure this guards: quantizing to the nearest *step* and then
    // nudging would push a heavily swung note onto the following step the
    // second time it's applied, so repeating the command would walk the part
    // forwards. Quantizing to the swung grid itself can't do that.
    std::vector<Note> notes { noteAt(0.0), noteAt(0.25), noteAt(0.5), noteAt(0.75) };

    NoteOps::quantizeNotes(notes, kStep, 0.66);
    const auto afterFirst = notes;

    NoteOps::quantizeNotes(notes, kStep, 0.66);
    NoteOps::quantizeNotes(notes, kStep, 0.66);

    for (size_t i = 0; i < notes.size(); ++i)
        REQUIRE(near(notes[i].startBeats, afterFirst[i].startBeats));
}

TEST_CASE("Swing never reorders notes", "[engine][noteops]")
{
    std::vector<Note> notes { noteAt(0.0), noteAt(0.25), noteAt(0.5), noteAt(0.75) };

    NoteOps::quantizeNotes(notes, kStep, 5.0); // absurd amount, clamped

    for (size_t i = 1; i < notes.size(); ++i)
        REQUIRE(notes[i].startBeats > notes[i - 1].startBeats);
}

TEST_CASE("Quantize applies only to the selection when there is one", "[engine][noteops]")
{
    std::vector<Note> notes { noteAt(0.03), noteAt(0.27), noteAt(0.71) };

    NoteOps::quantizeNotes(notes, kStep, 0.0, { 1 });

    REQUIRE(near(notes[0].startBeats, 0.03)); // untouched
    REQUIRE(near(notes[1].startBeats, 0.25)); // quantized
    REQUIRE(near(notes[2].startBeats, 0.71)); // untouched
}

TEST_CASE("An out-of-range selection index is ignored", "[engine][noteops]")
{
    std::vector<Note> notes { noteAt(0.03) };

    NoteOps::quantizeNotes(notes, kStep, 0.0, { 7, -1 });

    REQUIRE(near(notes[0].startBeats, 0.03));
}

TEST_CASE("Quantize never moves a note before the start", "[engine][noteops]")
{
    std::vector<Note> notes { noteAt(0.01) };

    NoteOps::quantizeNotes(notes, kStep, 0.5);

    REQUIRE(notes[0].startBeats >= 0.0);
}

namespace
{
    constexpr double kBpm    = 120.0;
    constexpr double kBeatMs = 60000.0 / kBpm;

    const HumanizeAmount& heavy() { return kHumanizeAmounts[kNumHumanizeAmounts - 1]; }

    Pattern patternOf(std::vector<Note> notes, double length = 4.0)
    {
        Pattern pattern;
        pattern.notes       = std::move(notes);
        pattern.lengthBeats = length;
        return pattern;
    }

    /** Four bars of 16ths on one pitch, each running into the next. */
    Pattern sixteenths()
    {
        std::vector<Note> notes;
        for (int i = 0; i < 64; ++i)
            notes.push_back(noteAt(i * kStep));
        return patternOf(std::move(notes), 16.0);
    }
}

TEST_CASE("Humanize moves notes a little, and no further than it says", "[engine][noteops]")
{
    const auto before = sixteenths();
    double     last   = 0.0;

    for (const auto& amount : kHumanizeAmounts)
    {
        auto pattern = before;
        NoteOps::humanizeNotes(pattern, amount, kBpm, {}, 3);

        double moved = 0.0, sum = 0.0;
        for (size_t i = 0; i < before.notes.size(); ++i)
        {
            const double ms = (pattern.notes[i].startBeats - before.notes[i].startBeats) * kBeatMs;
            REQUIRE(std::abs(ms) <= amount.timingMs + 1.0e-6);
            REQUIRE(std::abs(pattern.notes[i].velocity - 0.8f) <= 0.8 * amount.loudness + 1.0e-6);
            moved += std::abs(ms);
            sum   += ms;
        }

        INFO(amount.name << ": moved " << moved / 64.0 << " ms on average");
        REQUIRE(moved / 64.0 > last);                       // each amount is looser than the one before
        REQUIRE(moved / 64.0 > amount.timingMs * 0.15);     // and does something
        REQUIRE(std::abs(sum / 64.0) < amount.timingMs * 0.2); // without rushing or dragging
        last = moved / 64.0;
    }
}

TEST_CASE("Humanize is the same for the same seed and not for another", "[engine][noteops]")
{
    auto a = sixteenths(), b = a, c = a;
    NoteOps::humanizeNotes(a, heavy(), kBpm, {}, 5);
    NoteOps::humanizeNotes(b, heavy(), kBpm, {}, 5);
    NoteOps::humanizeNotes(c, heavy(), kBpm, {}, 6);

    REQUIRE(a == b);
    REQUIRE_FALSE(a == c);
}

TEST_CASE("Humanize keeps a strum in order, even at the very start", "[engine][noteops]")
{
    // 3 ms between strings, which is far less than a note may move.
    const double      gap = 3.0 / kBeatMs;
    std::vector<Note> strum;
    for (int beat : { 0, 1, 2 })
        for (int string = 0; string < 6; ++string)
            strum.push_back(noteAt(beat + string * gap, 40 + string * 5));

    for (uint32_t seed = 1; seed <= 200; ++seed)
    {
        auto pattern = patternOf(strum);
        for (int again = 0; again < 5; ++again)
            NoteOps::humanizeNotes(pattern, heavy(), kBpm, {}, seed + (uint32_t) again * 1000);

        for (size_t i = 1; i < pattern.notes.size(); ++i)
            REQUIRE(pattern.notes[i].startBeats > pattern.notes[i - 1].startBeats);
        REQUIRE(pattern.notes[0].startBeats >= 0.0);
    }
}

TEST_CASE("Humanize keeps a chord together", "[engine][noteops]")
{
    double spread = 0.0, moved = 0.0;
    for (uint32_t seed = 1; seed <= 200; ++seed)
    {
        auto pattern = patternOf({ noteAt(2.0, 60), noteAt(2.0, 64), noteAt(2.0, 67) });
        NoteOps::humanizeNotes(pattern, heavy(), kBpm, {}, seed);

        const auto [lowest, highest] = std::minmax({ pattern.notes[0].startBeats, pattern.notes[1].startBeats,
                                                     pattern.notes[2].startBeats });
        spread = std::max(spread, (highest - lowest) * kBeatMs);
        moved  = std::max(moved, std::abs(lowest - 2.0) * kBeatMs);
    }

    INFO("spread " << spread << " ms, moved " << moved << " ms");
    REQUIRE(spread > 1.0);               // not welded together
    REQUIRE(spread < heavy().timingMs * 0.55); // and not two events
    REQUIRE(moved > spread);
}

TEST_CASE("Humanize lets go of a repeated note before striking it again", "[engine][noteops]")
{
    // A release ends whatever is sounding at that pitch, so a note that came
    // early would be cut off by the end of the one before.
    for (uint32_t seed = 1; seed <= 100; ++seed)
    {
        auto pattern = sixteenths();
        NoteOps::humanizeNotes(pattern, heavy(), kBpm, {}, seed);

        for (size_t i = 1; i < pattern.notes.size(); ++i)
        {
            const auto& before = pattern.notes[i - 1];
            REQUIRE(before.lengthBeats > 0.1);
            REQUIRE(before.startBeats + before.lengthBeats < pattern.notes[i].startBeats);
        }
    }
}

TEST_CASE("Humanize leaves a joined line joined", "[engine][noteops]")
{
    // A gap would re-strike a slide on a guitar, and a glide on a synth.
    auto pattern = patternOf({ noteAt(1.0, 60), noteAt(1.25, 62), noteAt(1.5, 64) });
    NoteOps::humanizeNotes(pattern, heavy(), kBpm, {}, 4);

    REQUIRE_FALSE(near(pattern.notes[1].startBeats, 1.25));
    for (size_t i = 1; i < pattern.notes.size(); ++i)
        REQUIRE(near(pattern.notes[i - 1].startBeats + pattern.notes[i - 1].lengthBeats, pattern.notes[i].startBeats));
}

TEST_CASE("Humanize changes only what is selected, and works around the rest", "[engine][noteops]")
{
    const auto before = sixteenths();
    for (uint32_t seed = 1; seed <= 100; ++seed)
    {
        auto pattern = before;
        NoteOps::humanizeNotes(pattern, heavy(), kBpm, { 5, 9, 99, -1 }, seed);

        for (int i = 0; i < 64; ++i)
        {
            if (i != 5 && i != 9)
                REQUIRE(pattern.notes[(size_t) i] == before.notes[(size_t) i]);
            else
            {
                REQUIRE_FALSE(pattern.notes[(size_t) i] == before.notes[(size_t) i]);
                REQUIRE(pattern.notes[(size_t) i].startBeats >= i * kStep); // the one before is still sounding
                REQUIRE(pattern.notes[(size_t) i].startBeats + pattern.notes[(size_t) i].lengthBeats < (i + 1) * kStep);
            }
        }
    }
}

TEST_CASE("Humanize stays inside the loop, and keeps everything else about a note", "[engine][noteops]")
{
    for (uint32_t seed = 1; seed <= 100; ++seed)
    {
        auto pattern = patternOf({ noteAt(0.0), noteAt(3.99, 62), noteAt(5.0, 64) });
        pattern.notes[1].articulation = Articulation::Bend;
        pattern.notes[1].velocity     = 1.0f;
        NoteOps::humanizeNotes(pattern, heavy(), 300.0, {}, seed);

        REQUIRE(pattern.notes[0].startBeats >= 0.0);
        REQUIRE(pattern.notes[1].startBeats < 4.0);
        REQUIRE(pattern.notes[1].velocity <= 1.0f);
        REQUIRE(pattern.notes[1].velocity > 0.0f);
        REQUIRE(pattern.notes[1].noteNumber == 62);
        REQUIRE(pattern.notes[1].articulation == Articulation::Bend);
        REQUIRE(pattern.notes[2] == noteAt(5.0, 64)); // never heard, so not touched
    }

    auto empty = patternOf({});
    NoteOps::humanizeNotes(empty, heavy(), kBpm);
    REQUIRE(empty.notes.empty());
}

TEST_CASE("Humanize copes with a part of many notes", "[engine][noteops]")
{
    // An imported MIDI file can hold tens of thousands.
    std::vector<Note> notes;
    for (int i = 0; i < 40000; ++i)
        notes.push_back(noteAt((i / 4) * kStep, 40 + (i % 4) * 7));
    auto pattern = patternOf(std::move(notes), 2500.0);

    NoteOps::humanizeNotes(pattern, heavy(), kBpm);
    for (size_t i = 4; i < pattern.notes.size(); ++i)
        REQUIRE(pattern.notes[i].startBeats > pattern.notes[i - 4].startBeats);
}
