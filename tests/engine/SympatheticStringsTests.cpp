#include <catch2/catch_test_macros.hpp>

#include <engine/SympatheticStrings.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

using namespace looper::engine;

namespace
{
constexpr double kPi = 3.14159265358979323846;

double hertz(double note) { return 440.0 * std::pow(2.0, (note - 69.0) / 12.0); }

std::unique_ptr<SympatheticStrings> make(double rate = 48000.0)
{
    auto strings = std::make_unique<SympatheticStrings>();
    strings->prepare(rate);
    strings->setAmount(1.0f);
    return strings;
}

/** Runs @p seconds of a tone at @p hz (or silence, at 0) and gives back the
    loudest the strings got in the last tenth of a second. The tone fades in over
    half a second: switched on, it would be a blow that sets every string going. */
float drive(SympatheticStrings& strings, double hz, double seconds, bool lifted,
            const SympatheticStrings::Keys& sounding = {}, double rate = 48000.0)
{
    const int samples = (int) (seconds * rate), last = samples - (int) (0.1 * rate);
    float     peak    = 0.0f;
    for (int i = 0; i < samples; ++i)
    {
        if (i % 512 == 0)
            strings.update(lifted, sounding);
        float left = 0.0f, right = 0.0f;
        strings.process(hz > 0.0 ? (float) (std::min(1.0, 2.0 * i / rate) * std::sin(2.0 * kPi * hz * i / rate)) : 0.0f, left, right);
        if (i >= last)
            peak = std::max(peak, std::abs(left));
    }
    return peak;
}
}

TEST_CASE("Unstruck strings are silent with the dampers down", "[engine][piano][sympathetic]")
{
    auto strings = make();
    REQUIRE(drive(*strings, hertz(60), 0.5, false) == 0.0f);
    REQUIRE_FALSE(strings->isRinging());
}

TEST_CASE("Unstruck strings answer their own pitch, not one between keys", "[engine][piano][sympathetic]")
{
    auto on = make(), between = make();
    REQUIRE(drive(*on, hertz(60), 2.0, true) > 5.0f * drive(*between, hertz(60.5), 2.0, true));
}

TEST_CASE("A string already sounding is not modelled twice", "[engine][piano][sympathetic]")
{
    // The second-lowest key's fundamental: no other string has a partial there.
    SympatheticStrings::Keys sounding;
    sounding.set(22);
    auto open = make(), taken = make();
    REQUIRE(drive(*open, hertz(22), 2.0, true) > 3.0f * drive(*taken, hertz(22), 2.0, true, sounding));
}

TEST_CASE("Letting the pedal up stops the unstruck strings", "[engine][piano][sympathetic]")
{
    auto        strings = make();
    const float ringing = drive(*strings, hertz(48), 1.0, true);
    REQUIRE(ringing > 0.01f);
    REQUIRE(drive(*strings, 0.0, 0.35, false) < 0.001f * ringing);
    drive(*strings, 0.0, 0.5, false);
    REQUIRE_FALSE(strings->isRinging());
}

TEST_CASE("Unstruck strings stay bounded and die away at every sample rate", "[engine][piano][sympathetic]")
{
    for (double rate : { 44100.0, 96000.0, 192000.0 })
    {
        auto     strings = make(rate);
        uint32_t state   = 1;
        float    peak    = 0.0f;
        for (int i = 0; i < (int) (1.5 * rate); ++i)
        {
            if (i % 512 == 0)
                strings->update(true, {});
            state = state * 1664525u + 1013904223u;
            float left = 0.0f, right = 0.0f;
            strings->process((float) (int32_t) state / 2147483648.0f, left, right);
            peak = std::max(peak, std::abs(left));
        }
        INFO("rate " << rate << " peak " << peak);
        REQUIRE(std::isfinite(peak));
        REQUIRE(peak < 2.0f);
        const float soon = drive(*strings, 0.0, 0.2, true, {}, rate);
        REQUIRE(drive(*strings, 0.0, 1.5, true, {}, rate) < soon);
    }
}

TEST_CASE("A string knows where its own partials are", "[engine][guitar]")
{
    // Checked against the sound itself, on a string stiff enough for its third
    // partial to be well sharp of three times the first.
    constexpr double rate = 48000.0;
    GuitarString     string;
    string.prepare(rate);
    string.setStiffness(1.0f);
    string.setDecaySeconds(8.0);
    string.setFrequency(hertz(76));
    string.pluck(1.0f);

    std::vector<float> signal;
    for (int i = 0; i < (int) rate; ++i)
        signal.push_back(string.process());

    const double predicted = string.partialHz(3);
    REQUIRE(predicted > 3.0 * hertz(76) * 1.002);

    double best = 0.0, loudest = -1.0;
    for (double cents = -30.0; cents <= 30.0; cents += 0.5)
    {
        const double hz = predicted * std::pow(2.0, cents / 1200.0);
        double       re = 0.0, im = 0.0;
        for (size_t i = 0; i < signal.size(); ++i)
        {
            const double window = 0.5 - 0.5 * std::cos(2.0 * kPi * (double) i / (double) signal.size());
            re += window * signal[i] * std::cos(2.0 * kPi * hz * (double) i / rate);
            im += window * signal[i] * std::sin(2.0 * kPi * hz * (double) i / rate);
        }
        if (std::hypot(re, im) > loudest)
        {
            loudest = std::hypot(re, im);
            best    = cents;
        }
    }
    REQUIRE(std::abs(best) <= 1.0);
}
