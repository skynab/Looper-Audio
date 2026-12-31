#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace looper::engine
{
/**
    Lines an audio take up with what the player heard while playing it.

    When the engine renders playhead position P, the player hears it one output
    latency later, and what they play in response reaches the engine one input
    latency after that. So input arriving while the playhead is at P was played
    to position P minus the round trip.

    The cure is to throw away the first round trip of input rather than to keep
    it and start the clip earlier. Both line up, but discarding it:
      - starts the clip exactly where capture did, so on the bar line after a
        count-in. A clip starting a few milliseconds before the bar would be
        pulled out of time by the first drag that snapped it to the grid;
      - needs no room before the start of the timeline, where there is none;
      - never reaches back across a loop's wrap point, to a position the player
        was not hearing.

    All in samples at the device's rate, which is also the take's. No JUCE
    dependency, so it is tested headless.
*/
struct RecordingLatency
{
    /** The most the manual offset can move a take, either way. */
    static constexpr double kMaxOffsetMs = 500.0;

    /** Where a take goes, and how much input to discard before keeping any. */
    struct Placement
    {
        int64_t startSample   = 0; // timeline position of the file's first sample
        int64_t samplesToSkip = 0;
    };

    static double clampOffsetMs(double offsetMs) noexcept
    {
        return std::isfinite(offsetMs) ? std::clamp(offsetMs, -kMaxOffsetMs, kMaxOffsetMs) : 0.0;
    }

    /**
        The round trip to compensate for. @p offsetMs is the user's correction
        on top of what the driver reports: positive moves takes earlier. It is
        in milliseconds so that it means the same at any sample rate.

        Can come out negative, if the offset outweighs the reported latency.
    */
    static int64_t roundTripSamples(int inputLatency, int outputLatency,
                                    double offsetMs, double sampleRate) noexcept
    {
        // A driver that doesn't know may answer with a negative number.
        const int64_t reported = (int64_t) std::max(0, inputLatency)
                               + (int64_t) std::max(0, outputLatency);

        if (! (sampleRate > 0.0))
            return reported;

        return reported + (int64_t) std::llround(clampOffsetMs(offsetMs) * sampleRate / 1000.0);
    }

    /** @p captureStart is where the playhead was when capture began, after any
        count-in. A negative round trip can't be met by discarding input that
        has not arrived, so there the clip starts later instead. */
    static Placement place(int64_t captureStart, int64_t roundTrip) noexcept
    {
        if (roundTrip >= 0)
            return { captureStart, roundTrip };

        return { captureStart - roundTrip, 0 };
    }

    /** Uses up as much of @p remaining as fits in @p available samples, and
        returns how many that was. Counts down both the count-in and the
        discarded input, neither of which ends on a block boundary. */
    static int consume(int64_t& remaining, int available) noexcept
    {
        const auto used = (int) std::clamp<int64_t>(remaining, 0, std::max(0, available));
        remaining -= used;
        return used;
    }
};

} // namespace looper::engine
