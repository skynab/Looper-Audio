#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace looper::engine
{
/**
    Cuts a recording made while the transport went round a loop into one take
    per pass.

    The recording itself is continuous: capture never stops at the wrap, so
    sample k of it was played k samples after capture began, however many times
    the playhead has jumped back since. That is what makes this arithmetic
    rather than something the audio thread has to mark as it goes.

    No JUCE dependency, so it is tested headless.
*/
struct LoopPass
{
    int64_t recordingOffset = 0; // where this pass begins in the recording
    int64_t loopOffset      = 0; // where in the loop it begins: 0 but for the first
    int64_t length          = 0;

    bool operator==(const LoopPass&) const = default;
};

struct LoopTakes
{
    /** A last pass shorter than this much of the loop is someone reaching for
        Stop, not a take. */
    static constexpr double kShortestLastPass = 0.25;

    /**
        The passes in a recording of @p captured samples whose first was played
        at @p captureStart, on a loop from @p loopStart up to @p loopEnd.

        Anything before the loop is left out: it is the run-up, and no other
        pass has it. The last pass is dropped if it is shorter than
        @p shortestLast of the loop, unless it is all there is.
    */
    static std::vector<LoopPass> passes(int64_t captureStart, int64_t captured,
                                        int64_t loopStart, int64_t loopEnd,
                                        double shortestLast = kShortestLastPass)
    {
        const int64_t loopLength = loopEnd - loopStart;
        if (loopLength <= 0 || captured <= 0)
            return {};

        int64_t at       = 0;
        int64_t position = captureStart;
        if (position < loopStart)
        {
            at       = loopStart - position;
            position = loopStart;
        }

        std::vector<LoopPass> result;
        int64_t               offset = (position - loopStart) % loopLength;
        while (at < captured)
        {
            const int64_t length = std::min(loopLength - offset, captured - at);
            result.push_back({ at, offset, length });
            at += length;
            offset = 0;
        }

        if (result.size() > 1 && (double) result.back().length < shortestLast * (double) loopLength)
            result.pop_back();
        return result;
    }

    /** Which pass to play: the last that went all the way round, since someone
        looping a part keeps going until they like it. Failing that, the last. */
    static int preferred(const std::vector<LoopPass>& passes, int64_t loopLength)
    {
        for (int i = (int) passes.size() - 1; i >= 0; --i)
            if (passes[(size_t) i].length >= loopLength)
                return i;
        return std::max(0, (int) passes.size() - 1);
    }
};

} // namespace looper::engine
