#pragma once

#include <algorithm>
#include <array>
#include <cstddef>

namespace looper::engine
{
/** One track, as far as delay is concerned. */
struct LatencyInput
{
    bool active  = false;
    bool isBus   = false;
    int  bus     = -1; // the group bus it feeds, or -1 for the master
    int  latency = 0;  // samples its own effects hold the sound back
};

/** How long a track has to wait for the others. */
struct LatencyOutput
{
    int toOutput = 0; // before its bus, or the master
    int toMaster = 0; // before the master, for what skips the bus: its send, and a stem
    int content  = 0; // how far behind the song its sound already is, at its fader
};

/**
    Works out how to bring every track back into time when some are late.

    An effect that needs to look ahead, as many plugins do, delays the track it is
    on. The cure is to hold everything else back to match the latest of them. A
    bus is late by its latest member and then by its own effects, so members are
    matched to each other first, and the buses then to the rest.

    Returns how late the whole mix ends up. No JUCE, and no allocation.
*/
template <std::size_t N>
int planLatency(const std::array<LatencyInput, N>& tracks, std::array<LatencyOutput, N>& plan)
{
    const auto busOf = [&tracks](const LatencyInput& track)
    {
        // The same rule as the mixer's: a bus that isn't one any more, or isn't
        // playing, means straight to the master.
        const bool valid = ! track.isBus && track.bus >= 0 && track.bus < (int) N
                        && tracks[(std::size_t) track.bus].active && tracks[(std::size_t) track.bus].isBus;
        return valid ? track.bus : -1;
    };

    std::array<int, N> arriving {}; // at each bus, once its members are level
    for (const auto& track : tracks)
        if (const int bus = busOf(track); track.active && bus >= 0)
            arriving[(std::size_t) bus] = std::max(arriving[(std::size_t) bus], track.latency);

    int total = 0;
    for (std::size_t i = 0; i < N; ++i)
        if (tracks[i].active && busOf(tracks[i]) < 0)
            total = std::max(total, arriving[i] + tracks[i].latency);

    for (std::size_t i = 0; i < N; ++i)
    {
        plan[i] = {};
        if (! tracks[i].active)
            continue;

        const int bus     = busOf(tracks[i]);
        plan[i].content  = arriving[i] + tracks[i].latency;
        plan[i].toMaster = total - plan[i].content;
        plan[i].toOutput = bus >= 0 ? arriving[(std::size_t) bus] - plan[i].content : plan[i].toMaster;
    }
    return total;
}

} // namespace looper::engine
