#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <vector>

#include "engine/Pattern.h"

namespace looper::engine
{
/** How far Humanize may move a note, and how much louder or softer it may make it. */
struct HumanizeAmount
{
    const char* name     = "";
    double      timingMs = 0.0; // either side of where the note was
    double      loudness = 0.0; // as a share of the note's own velocity
};

inline constexpr int kNumHumanizeAmounts = 3;

/** In milliseconds, since a hand is as unsteady in a slow song as a fast one. */
inline constexpr HumanizeAmount kHumanizeAmounts[kNumHumanizeAmounts] = {
    { "Light",  6.0,  0.07 },
    { "Medium", 12.0, 0.14 },
    { "Heavy",  22.0, 0.24 },
};

/**
    Edit-time operations on a pattern's notes.

    JUCE-free so the timing math is unit-tested headless, like SequencerMath
    and MetronomeMath. These rewrite real note positions rather than acting as
    a playback-time "feel" parameter, which keeps the engine unchanged and the
    result visible and editable in the grid — consistent with this project's
    rule that generated/derived musical data stays editable rather than hiding
    in the signal path.
*/
struct NoteOps
{
    /** The grid position of step @p step, given a swing amount.

        Swing delays every *odd* step by a fraction of a step, which is what
        turns a straight 16th grid into a shuffled one. Expressing the grid as
        a function of the step index (rather than nudging notes after
        quantizing them) is what makes quantizeNotes idempotent at any swing
        amount: a note already sitting on a swung grid position quantizes to
        exactly where it already is. */
    static double gridPosition(int64_t step, double stepBeats, double swingAmount) noexcept
    {
        const double base   = (double) step * stepBeats;
        const bool   offBeat = (step % 2) != 0;
        return offBeat ? base + swingAmount * stepBeats : base;
    }

    /** Snaps @p notes onto the (optionally swung) grid.

        @p swingAmount is the fraction of a step that off-beats are delayed by:
        0 is a straight grid, ~0.25 a light shuffle, ~0.66 a hard triplet
        feel. Clamped below one step so notes can never be pushed past the
        step that follows them, which would reorder the part.

        @p selection lists indices to affect; an empty selection means the
        whole pattern, so the operation is useful before anyone has learned
        the selection gesture. */
    static void quantizeNotes(std::vector<Note>& notes, double stepBeats, double swingAmount,
                              const std::vector<int>& selection = {})
    {
        if (stepBeats <= 0.0 || notes.empty())
            return;

        const double swing = std::clamp(swingAmount, 0.0, 0.9);

        auto quantizeOne = [&](Note& note)
        {
            // Search the steps either side of where the note sits rather than
            // rounding directly: with swing the grid isn't evenly spaced, so
            // the nearest position isn't always the nearest step index.
            const int64_t nearestStep = (int64_t) std::floor(note.startBeats / stepBeats);

            double best         = gridPosition(nearestStep, stepBeats, swing);
            double bestDistance = std::abs(note.startBeats - best);

            for (int64_t step = nearestStep - 1; step <= nearestStep + 2; ++step)
            {
                if (step < 0)
                    continue;
                const double candidate = gridPosition(step, stepBeats, swing);
                const double distance  = std::abs(note.startBeats - candidate);
                if (distance < bestDistance)
                {
                    bestDistance = distance;
                    best         = candidate;
                }
            }

            note.startBeats = std::max(0.0, best);
        };

        if (selection.empty())
        {
            for (auto& note : notes)
                quantizeOne(note);
            return;
        }

        for (int index : selection)
            if (index >= 0 && index < (int) notes.size())
                quantizeOne(notes[(size_t) index]);
    }

    /** Moves notes slightly off where they are, and makes each a little louder
        or softer, as a player would.

        What was true of the part stays true: notes keep their order, so a strum
        is still a strum; notes struck together move mostly together, so a chord
        is still a chord; and a note that ran into the next one still does.

        It works from where the notes are and not from the grid, so it can follow
        Swing, and a part that was played in isn't straightened first. Doing it
        again therefore loosens the part a little more.

        @p selection is as for quantizeNotes, and notes outside it are left
        exactly as they are. The same @p seed gives the same result. */
    static void humanizeNotes(Pattern& pattern, const HumanizeAmount& amount, double bpm,
                              const std::vector<int>& selection = {}, uint32_t seed = 1)
    {
        constexpr double kNone = std::numeric_limits<double>::infinity();

        const auto   old    = pattern.notes;
        const double length = pattern.lengthBeats;
        const int    count  = (int) old.size();
        if (count == 0 || ! (bpm > 0.0))
            return;

        // A note starting past the end is never heard.
        std::vector<bool> chosen((size_t) count, selection.empty());
        for (int index : selection)
            if (index >= 0 && index < count)
                chosen[(size_t) index] = true;
        for (int i = 0; i < count; ++i)
            if (old[(size_t) i].startBeats >= length)
                chosen[(size_t) i] = false;

        std::vector<int> order((size_t) count);
        for (int i = 0; i < count; ++i)
            order[(size_t) i] = i;
        const auto startOf = [&](int place) { return old[(size_t) order[(size_t) place]].startBeats; };
        std::stable_sort(order.begin(), order.end(), [&](int a, int b)
                         { return old[(size_t) a].startBeats < old[(size_t) b].startBeats; });

        std::mt19937 random(seed);
        const auto   within = [&random](double limit) // mostly near the middle, as people are
        {
            const auto unit = [&random] { return (double) random() / 4294967295.0; };
            return (unit() + unit() - 1.0) * limit;
        };

        const double timing   = amount.timingMs * bpm / 60000.0;
        const double together = kTogetherMs * bpm / 60000.0;

        for (int first = 0; first < count;)
        {
            // Everything struck as one: a chord, a strum, a kick with a hat.
            int last = first;
            while (last + 1 < count && startOf(last + 1) - startOf(first) <= together)
                ++last;

            const auto moves = [&](int place)
            { return place >= first && place <= last && chosen[(size_t) order[(size_t) place]]; };

            // How far it is to the nearest note that starts at another time and
            // either moves along with this one or doesn't. No note goes half way
            // to another, so none can pass.
            const auto room = [&](int place, bool movingWithIt)
            {
                double nearest = movingWithIt ? kNone : length - startOf(place);
                for (int step : { -1, 1 })
                    for (int other = place + step; other >= 0 && other < count; other += step)
                    {
                        const double distance = std::abs(startOf(other) - startOf(place));
                        if (distance >= nearest || (movingWithIt && (other < first || other > last)))
                            break;
                        if (distance > kSame && moves(other) == movingWithIt)
                            nearest = distance;
                    }
                return nearest;
            };

            double limit = timing * 0.75;
            for (int place = first; place <= last; ++place)
                if (moves(place))
                    limit = std::min(limit, room(place, false) * 0.3);

            // Not before the beginning, where a strum would bunch up.
            const double shared = std::max(within(limit), -std::max(0.0, startOf(first)));

            for (int place = first; place <= last; ++place)
            {
                if (! moves(place))
                    continue;

                const double own = within(std::min({ timing * 0.25, room(place, false) * 0.15,
                                                     room(place, true) * 0.45 }));
                auto& note = pattern.notes[(size_t) order[(size_t) place]];
                note.startBeats = std::max(0.0, note.startBeats + shared + own);
                note.velocity   = (float) std::clamp(note.velocity * (1.0 + within(amount.loudness)),
                                                     std::min(0.05, (double) note.velocity), 1.0);
            }
            first = last + 1;
        }

        // Now the ends. Releasing a pitch releases whichever note has it, so a
        // repeated note must be let go before it is struck again.
        std::vector<std::vector<int>> samePitch(128);
        for (int index : order)
            if (old[(size_t) index].noteNumber >= 0 && old[(size_t) index].noteNumber < 128)
                samePitch[(size_t) old[(size_t) index].noteNumber].push_back(index);

        for (const auto& line : samePitch)
            for (size_t k = 1; k < line.size(); ++k)
            {
                const auto& before = old[(size_t) line[k - 1]];
                const double end   = before.startBeats + before.lengthBeats;
                if (chosen[(size_t) line[k]] && ! chosen[(size_t) line[k - 1]]
                    && end <= old[(size_t) line[k]].startBeats + kSame)
                    pattern.notes[(size_t) line[k]].startBeats
                        = std::max(pattern.notes[(size_t) line[k]].startBeats,
                                   std::min(end, old[(size_t) line[k]].startBeats));
            }

        for (int i = 0; i < count; ++i)
        {
            if (! chosen[(size_t) i])
                continue;

            auto&        note   = pattern.notes[(size_t) i];
            const double oldEnd = old[(size_t) i].startBeats + old[(size_t) i].lengthBeats;
            double       end    = note.startBeats + note.lengthBeats;

            // Joined to what follows, or to the end of the loop: still joined.
            if (std::abs(oldEnd - length) <= kSame)
                end = length;
            double joined = kNone;
            for (auto it = std::lower_bound(order.begin(), order.end(), oldEnd - kSame, [&](int index, double beat)
                                            { return old[(size_t) index].startBeats < beat; });
                 it != order.end() && old[(size_t) *it].startBeats <= oldEnd + kSame; ++it)
                if (*it != i)
                    joined = std::min(joined, pattern.notes[(size_t) *it].startBeats);
            if (joined < kNone)
                end = joined;

            if (note.noteNumber >= 0 && note.noteNumber < 128)
            {
                const auto& line = samePitch[(size_t) note.noteNumber];
                const auto  next = std::lower_bound(line.begin(), line.end(), oldEnd - kSame, [&](int index, double beat)
                                                    { return old[(size_t) index].startBeats < beat; });
                if (next != line.end() && *next != i)
                    end = std::min(end, pattern.notes[(size_t) *next].startBeats - kLetGo);
            }

            note.lengthBeats = std::max(std::min(old[(size_t) i].lengthBeats, kLetGo), end - note.startBeats);
        }
    }

private:
    static constexpr double kTogetherMs = 35.0;   // a slow strum, and quicker than any run of notes
    static constexpr double kSame       = 1.0e-6; // beats: the same moment, give or take arithmetic
    static constexpr double kLetGo      = 1.0e-4; // beats: a few samples
};

} // namespace looper::engine
