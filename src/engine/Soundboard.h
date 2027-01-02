#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "engine/ModalBody.h"

namespace looper::engine
{
/**
    A piano's soundboard: the large wooden plate the strings drive, and the
    thing you actually hear.

    A string on its own moves almost no air. What reaches the ear is the board
    it pushes through the bridge, and a board is not neutral: it has dozens of
    resonances of its own, each lifting whatever partials land near it and
    ringing on briefly after them. That uneven, slightly blurred response is the
    "body" missing from a bare string model, and it is also the knock at the
    front of a note, which is the board answering the hammer.

    **Modes, not an impulse response.** docs/PLAN.md §34 expected this to reuse
    CabinetIr's direct convolution. That works for a close-mic'd speaker because
    its response is over in ten milliseconds. A soundboard's low modes ring for
    a few tenths of a second, which is tens of thousands of taps per sample —
    unaffordable directly, and an FFT convolver would add latency to an
    instrument played live. A resonance *is* a two-pole filter, so running one
    per mode gives the full-length response, no latency, and costs a few dozen
    multiplies.

    The board is a plate, so its modes are not harmonics of anything: they start
    around 60Hz and are spaced irregularly. That irregularity is generated from
    a fixed seed, so a project sounds the same on every run and every machine.

    The bank of resonances itself is ModalBody, shared with GuitarBody.
*/
class Soundboard final : public ModalBody
{
private:
    static constexpr double kLowestMode  = 58.0;
    static constexpr double kHighestMode = 3600.0;

    /** Lays the modes out up the spectrum and works out each one's filter. */
    void buildModes() override
    {
        uint32_t state = 0x50494eu;
        const auto random = [&state] // 0..1, deterministic
        {
            state = state * 1664525u + 1013904223u;
            return (double) (state >> 8) / 16777216.0;
        };

        double hz  = kLowestMode;

        while (modeCount_ < kMaxModes && hz < std::min(kHighestMode, 0.45 * sampleRate_))
        {
            // Wood loses high frequencies faster, so higher modes die sooner:
            // roughly half a second at the bottom, a twentieth at the top.
            const double t60    = 0.45 * std::pow(kLowestMode / hz, 0.55);

            const double sign  = random() < 0.5 ? -1.0 : 1.0;
            const double peak  = (0.6 + 0.4 * random()) / (1.0 + (hz / 2000.0) * (hz / 2000.0));
            const double left  = 0.3 + 0.7 * random();
            const double right = 0.3 + 0.7 * random();

            addMode(hz, t60, sign * peak, left, right);
            hz += (22.0 + 0.075 * hz) * (0.65 + 0.7 * random());
        }
    }
};

} // namespace looper::engine
