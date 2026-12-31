#include <catch2/catch_test_macros.hpp>

#include <engine/Soundboard.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

using looper::engine::Soundboard;

namespace
{
constexpr double kRate = 48000.0;
constexpr double kPi   = 3.14159265358979323846;

using Stereo = std::pair<std::vector<float>, std::vector<float>>;

Stereo run(const std::vector<float>& input, float amount, float width = 0.5f, double rate = kRate)
{
    Soundboard board;
    board.prepare(rate);
    board.setAmount(amount);
    board.setWidth(width);

    Stereo out;
    for (float x : input)
    {
        float left = x, right = x;
        board.process(left, right);
        out.first.push_back(left);
        out.second.push_back(right);
    }
    return out;
}

std::vector<float> impulse(int length)
{
    std::vector<float> signal((size_t) length, 0.0f);
    signal[0] = 1.0f;
    return signal;
}

double rms(const std::vector<float>& signal, size_t from = 0, size_t to = 0)
{
    if (to == 0)
        to = signal.size();
    double sum = 0.0;
    for (size_t i = from; i < to; ++i)
        sum += (double) signal[i] * (double) signal[i];
    return std::sqrt(sum / (double) (to - from));
}

/** Magnitude of @p signal's response at one frequency. */
double magnitudeAt(const std::vector<float>& signal, double hz)
{
    double re = 0.0, im = 0.0;
    for (size_t i = 0; i < signal.size(); ++i)
    {
        const double phase = 2.0 * kPi * hz * (double) i / kRate;
        re += (double) signal[i] * std::cos(phase);
        im -= (double) signal[i] * std::sin(phase);
    }
    return std::sqrt(re * re + im * im);
}
}

TEST_CASE("At zero the soundboard passes the strings through untouched", "[engine][piano][soundboard]")
{
    std::vector<float> input;
    for (int i = 0; i < 2000; ++i)
        input.push_back((float) (0.3 * std::sin(0.05 * i)));

    const auto out = run(input, 0.0f);
    REQUIRE(out.first == input);
    REQUIRE(out.second == input);
}

TEST_CASE("The soundboard rings on after the blow and then stops", "[engine][piano][soundboard]")
{
    const auto out = run(impulse(96000), 1.0f).first;

    const double early = rms(out, 480, 2400);     // 10..50ms
    const double late  = rms(out, 72000, 96000);  // 1.5..2s

    // An impulse with no board leaves exactly nothing here.
    REQUIRE(early > 1.0e-5);
    REQUIRE(late < early * 0.001);
}

TEST_CASE("The soundboard colours the strings unevenly", "[engine][piano][soundboard]")
{
    // The point of a board over a tone control: neighbouring partials come out
    // at noticeably different strengths.
    const auto out = run(impulse(48000), 0.6f).first;

    double lowest = 1.0e9, highest = 0.0;
    for (double hz = 80.0; hz < 1200.0; hz *= 1.02)
    {
        const double magnitude = magnitudeAt(out, hz);
        lowest  = std::min(lowest, magnitude);
        highest = std::max(highest, magnitude);
    }

    const double spreadDb = 20.0 * std::log10(highest / lowest);
    INFO("spread " << spreadDb << " dB");
    REQUIRE(spreadDb > 3.0);
    REQUIRE(spreadDb < 30.0); // ...but no single note vanishes or leaps out
}

TEST_CASE("Turning the soundboard up changes the tone, not the volume", "[engine][piano][soundboard]")
{
    // Averaged over many pitches, because any one pitch is *meant* to change.
    for (float amount : { 0.3f, 0.6f, 1.0f })
    {
        const auto out = run(impulse(48000), amount).first;

        double power = 0.0;
        int    count = 0;
        for (double hz = 60.0; hz < 2400.0; hz *= 1.03, ++count)
            power += std::pow(magnitudeAt(out, hz), 2.0);

        const double changeDb = 10.0 * std::log10(power / count);
        INFO("amount " << amount << " changes level by " << changeDb << " dB");
        REQUIRE(std::abs(changeDb) < 1.5);
    }
}

TEST_CASE("The soundboard's width is real and folds down safely", "[engine][piano][soundboard]")
{
    const auto narrow = run(impulse(24000), 1.0f, 0.0f);
    REQUIRE(narrow.first == narrow.second);

    const auto wide = run(impulse(24000), 1.0f, 1.0f);
    REQUIRE(wide.first != wide.second);

    // Mono is the same whatever the width: nothing cancels.
    for (size_t i = 0; i < wide.first.size(); ++i)
        REQUIRE(std::abs((wide.first[i] + wide.second[i]) - 2.0f * narrow.first[i]) < 1.0e-5f);
}

TEST_CASE("The soundboard stays bounded and settles at every sample rate", "[engine][piano][soundboard]")
{
    for (double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        Soundboard board;
        board.prepare(rate);
        board.setAmount(1.0f);
        board.setWidth(1.0f);
        REQUIRE(board.modeCount() > 20);
        REQUIRE_FALSE(board.isRinging());

        // Loud noise for two seconds: every mode driven at once.
        uint32_t state = 1;
        float    peak  = 0.0f;
        for (int i = 0; i < (int) (2.0 * rate); ++i)
        {
            state = state * 1664525u + 1013904223u;
            float left  = (float) ((int32_t) state) / 2147483648.0f;
            float right = left;
            board.process(left, right);
            peak = std::max({ peak, std::abs(left), std::abs(right) });
        }

        INFO("rate " << rate << " peak " << peak);
        REQUIRE(std::isfinite(peak));
        REQUIRE(peak < 4.0f);
        REQUIRE(board.isRinging());

        for (int i = 0; i < (int) (2.0 * rate); ++i)
        {
            float left = 0.0f, right = 0.0f;
            board.process(left, right);
        }
        REQUIRE_FALSE(board.isRinging());
    }
}
