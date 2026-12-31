#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <limits>

#include "engine/RecordingLatency.h"

using looper::engine::RecordingLatency;

TEST_CASE("The round trip is input plus output latency", "[recordinglatency]")
{
    CHECK(RecordingLatency::roundTripSamples(480, 960, 0.0, 48000.0) == 1440);
    CHECK(RecordingLatency::roundTripSamples(0, 0, 0.0, 48000.0) == 0);
}

TEST_CASE("The manual offset means the same time at any sample rate", "[recordinglatency]")
{
    CHECK(RecordingLatency::roundTripSamples(100, 100, 10.0, 44100.0) == 200 + 441);
    CHECK(RecordingLatency::roundTripSamples(100, 100, 10.0, 48000.0) == 200 + 480);
    CHECK(RecordingLatency::roundTripSamples(100, 100, 10.0, 96000.0) == 200 + 960);
    CHECK(RecordingLatency::roundTripSamples(480, 480, -5.0, 48000.0) == 960 - 240);
}

TEST_CASE("Nonsense from a driver or a settings file is not acted on", "[recordinglatency]")
{
    // Unknown latencies reported as negative count as zero, each on its own.
    CHECK(RecordingLatency::roundTripSamples(-1, 256, 0.0, 48000.0) == 256);
    CHECK(RecordingLatency::roundTripSamples(256, -4096, 0.0, 48000.0) == 256);

    // Two large figures don't overflow.
    constexpr int big = std::numeric_limits<int>::max();
    CHECK(RecordingLatency::roundTripSamples(big, big, 0.0, 48000.0) == 2 * (int64_t) big);

    // No sample rate: the offset can't be converted, the reported part still counts.
    CHECK(RecordingLatency::roundTripSamples(10, 20, 100.0, 0.0) == 30);

    CHECK(RecordingLatency::clampOffsetMs(1.0e9) == RecordingLatency::kMaxOffsetMs);
    CHECK(RecordingLatency::clampOffsetMs(-1.0e9) == -RecordingLatency::kMaxOffsetMs);
    CHECK(RecordingLatency::clampOffsetMs(std::numeric_limits<double>::quiet_NaN()) == 0.0);
}

TEST_CASE("A take starts where capture did, less the input that came before it", "[recordinglatency]")
{
    // Mid-timeline, and at the very start, where there is nowhere earlier to go.
    for (const int64_t start : { (int64_t) 0, (int64_t) 100, (int64_t) 96000 })
    {
        const auto placed = RecordingLatency::place(start, 1440);
        CHECK(placed.startSample == start);
        CHECK(placed.samplesToSkip == 1440);
    }
}

TEST_CASE("A negative round trip moves the take later", "[recordinglatency]")
{
    const auto placed = RecordingLatency::place(1000, -240);
    CHECK(placed.startSample == 1240);
    CHECK(placed.samplesToSkip == 0);
}

TEST_CASE("Counting down spans blocks and ends mid-block", "[recordinglatency]")
{
    int64_t remaining = 1000;
    CHECK(RecordingLatency::consume(remaining, 512) == 512);
    CHECK(RecordingLatency::consume(remaining, 512) == 488);
    CHECK(remaining == 0);
    CHECK(RecordingLatency::consume(remaining, 512) == 0);

    remaining = 100;
    CHECK(RecordingLatency::consume(remaining, 0) == 0);
    CHECK(remaining == 100);
}
