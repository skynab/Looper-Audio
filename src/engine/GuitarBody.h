#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "engine/ModalBody.h"

namespace looper::engine
{
/** Which wooden box a guitar track's strings are on. Saved by number. */
enum class GuitarBodyKind
{
    Guitar     = 0,
    DoubleBass = 1
};

inline constexpr int kNumGuitarBodyKinds = 2;

/**
    The body of an acoustic guitar or a double bass.

    What makes one sound like itself is its few lowest resonances. The air in
    the box breathes through the hole, the top moves against it, then the back
    joins in, and those three are far enough apart to be heard one by one: a
    note that lands on one is full and short, its neighbour thinner. Above them
    the wood has so many that only their unevenness is heard, so those are
    scattered, from a fixed seed, the same every time.

    Unlike a piano's board, which is heard along with its strings, a guitar's
    strings move hardly any air themselves. So some of the bare string goes as
    the body comes up.
*/
class GuitarBody final : public ModalBody
{
public:
    explicit GuitarBody(GuitarBodyKind kind) : kind_(kind)
    {
        dryLoss_ = 0.35;
        if (kind == GuitarBodyKind::DoubleBass)
        {
            matchLowHz_  = 35.0;
            matchHighHz_ = 1200.0;
        }
        else
        {
            matchLowHz_ = 80.0;
        }
    }

private:
    /** How many cycles a resonance lasts, near enough, as a time to fall 60dB. */
    static double ringTime(double q, double hz) noexcept { return 2.2 * q / hz; }

    void buildModes() override
    {
        const bool bass = kind_ == GuitarBodyKind::DoubleBass;

        // The air, the top, and the back.
        double hz = 0.0;
        if (bass)
        {
            addMode(61.0,  ringTime(10.0, 61.0),  1.0, 1.0, 1.0);
            addMode(104.0, ringTime(13.0, 104.0), 1.1, 1.0, 0.8);
            addMode(137.0, ringTime(15.0, 137.0), 0.7, 0.6, 1.0);
            hz = 175.0;
        }
        else
        {
            addMode(101.0, ringTime(12.0, 101.0), 1.0, 1.0, 1.0);
            addMode(193.0, ringTime(17.0, 193.0), 1.3, 1.0, 0.8);
            addMode(232.0, ringTime(18.0, 232.0), 0.8, 0.6, 1.0);
            hz = 300.0;
        }

        uint32_t   state  = bass ? 0x42415353u : 0x47544152u;
        const auto random = [&state] // 0..1, deterministic
        {
            state = state * 1664525u + 1013904223u;
            return (double) (state >> 8) / 16777216.0;
        };

        const double highest = std::min(bass ? 2200.0 : 4800.0, 0.45 * sampleRate_);
        const double corner  = bass ? 700.0 : 2600.0; // where the wood stops keeping up
        while (modeCount_ < kMaxModes && hz < highest)
        {
            const double sign  = random() < 0.5 ? -1.0 : 1.0;
            const double peak  = (0.45 + 0.45 * random()) / (1.0 + (hz / corner) * (hz / corner));
            const double left  = 0.3 + 0.7 * random();
            const double right = 0.3 + 0.7 * random();
            addMode(hz, ringTime(20.0 + 15.0 * random(), hz), sign * peak, left, right);
            hz *= 1.0 + 0.09 * (0.6 + 0.8 * random());
        }
    }

    GuitarBodyKind kind_;
};

} // namespace looper::engine
