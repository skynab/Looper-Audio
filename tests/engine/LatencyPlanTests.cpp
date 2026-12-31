#include <catch2/catch_test_macros.hpp>

#include <engine/LatencyPlan.h>

#include <array>

using namespace looper::engine;

namespace
{
    LatencyInput track(int latency, int bus = -1) { return { true, false, bus, latency }; }
    LatencyInput group(int latency) { return { true, true, -1, latency }; }
}

TEST_CASE("With no delay anywhere nothing waits", "[engine][latency]")
{
    const std::array<LatencyInput, 3> tracks { track(0, 2), track(0), group(0) };
    std::array<LatencyOutput, 3>      plan;
    CHECK(planLatency(tracks, plan) == 0);
    for (const auto& p : plan)
        CHECK((p.toOutput == 0 && p.toMaster == 0 && p.content == 0));
}

TEST_CASE("Tracks wait for the latest", "[engine][latency]")
{
    std::array<LatencyInput, 4> tracks { track(100), track(0), track(30), track(500) };
    tracks[3].active = false; // not playing, so not waited for

    std::array<LatencyOutput, 4> plan;
    CHECK(planLatency(tracks, plan) == 100);
    CHECK(plan[0].toOutput == 0);
    CHECK(plan[1].toOutput == 100);
    CHECK(plan[2].toOutput == 70);
    CHECK(plan[3].toOutput == 0);
}

TEST_CASE("Every way to the master takes as long, through a group or not", "[engine][latency]")
{
    // 0 and 1 feed bus 3, which is itself late; 2 goes straight out.
    const std::array<LatencyInput, 4> tracks { track(100, 3), track(20, 3), track(5), group(40) };
    std::array<LatencyOutput, 4>      plan;
    const int                         total = planLatency(tracks, plan);
    CHECK(total == 140);

    CHECK(tracks[0].latency + plan[0].toOutput == tracks[1].latency + plan[1].toOutput); // level at the bus
    CHECK(plan[3].content == 140);
    for (const auto i : { 0, 1, 2 })
        CHECK(tracks[(size_t) i].latency + plan[(size_t) i].toMaster == total); // and so are sends and stems
    CHECK(plan[2].toOutput == 135);
    CHECK(plan[3].toOutput == 0);
}

TEST_CASE("A group that isn't one any more is not waited for as one", "[engine][latency]")
{
    std::array<LatencyInput, 2>  tracks { track(10, 1), track(0) }; // 1 is an ordinary track
    std::array<LatencyOutput, 2> plan;
    CHECK(planLatency(tracks, plan) == 10);
    CHECK(plan[1].toOutput == 10);

    tracks[1]        = group(7);
    tracks[1].active = false;
    CHECK(planLatency(tracks, plan) == 10);
    CHECK(plan[0].toOutput == 0);
}
