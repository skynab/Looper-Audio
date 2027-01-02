#include <catch2/catch_test_macros.hpp>

#include <engine/GuitarBody.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

using looper::engine::GuitarBody;
using looper::engine::GuitarBodyKind;

namespace
{
constexpr double kPi = 3.14159265358979323846;

/** What comes out of the left for a single click in. */
std::vector<float> click(GuitarBodyKind kind, float amount, double rate = 48000.0)
{
    GuitarBody body(kind);
    body.prepare(rate);
    body.setAmount(amount);
    body.setWidth(0.0f);
    std::vector<float> out;
    for (int i = 0; i < (int) rate; ++i)
    {
        float left = i == 0 ? 1.0f : 0.0f, right = left;
        body.process(left, right);
        out.push_back(left);
    }
    return out;
}

double magnitudeAt(const std::vector<float>& signal, double hz, double rate = 48000.0)
{
    double re = 0.0, im = 0.0;
    for (size_t i = 0; i < signal.size(); ++i)
    {
        re += (double) signal[i] * std::cos(2.0 * kPi * hz * (double) i / rate);
        im -= (double) signal[i] * std::sin(2.0 * kPi * hz * (double) i / rate);
    }
    return std::sqrt(re * re + im * im);
}

double averageDb(const std::vector<float>& signal, double low, double high)
{
    double power = 0.0;
    int    count = 0;
    for (double hz = low; hz < high; hz *= 1.03, ++count)
        power += std::pow(magnitudeAt(signal, hz), 2.0);
    return 10.0 * std::log10(power / count);
}
}

TEST_CASE("Without a body the strings pass through untouched", "[engine][guitar][body]")
{
    const auto out = click(GuitarBodyKind::Guitar, 0.0f);
    REQUIRE(out[0] == 1.0f);
    REQUIRE(std::all_of(out.begin() + 1, out.end(), [](float x) { return x == 0.0f; }));
}

TEST_CASE("Each body booms where its air and top do", "[engine][guitar][body]")
{
    const auto guitar = click(GuitarBodyKind::Guitar, 1.0f);
    const auto bass   = click(GuitarBodyKind::DoubleBass, 1.0f);

    INFO(magnitudeAt(guitar, 101.0) << " " << magnitudeAt(guitar, 193.0) << " " << magnitudeAt(guitar, 55.0));
    REQUIRE(magnitudeAt(guitar, 101.0) > 1.3 * magnitudeAt(guitar, 55.0));
    REQUIRE(magnitudeAt(guitar, 193.0) > 1.3 * magnitudeAt(guitar, 55.0));

    INFO(magnitudeAt(bass, 61.0) << " " << magnitudeAt(bass, 30.0));
    REQUIRE(magnitudeAt(bass, 61.0) > 1.3 * magnitudeAt(bass, 30.0));
    REQUIRE(magnitudeAt(bass, 61.0) > magnitudeAt(guitar, 61.0));
}

TEST_CASE("Turning a guitar's body up changes the tone, not the volume", "[engine][guitar][body]")
{
    for (float amount : { 0.3f, 0.6f, 1.0f })
    {
        const double guitar = averageDb(click(GuitarBodyKind::Guitar, amount), 80.0, 2500.0);
        const double bass   = averageDb(click(GuitarBodyKind::DoubleBass, amount), 35.0, 1200.0);
        INFO("amount " << amount << ": guitar " << guitar << " dB, bass " << bass << " dB");
        REQUIRE(std::abs(guitar) < 1.5);
        REQUIRE(std::abs(bass) < 1.5);
    }
}

TEST_CASE("A guitar's body stays bounded and falls silent at every sample rate", "[engine][guitar][body]")
{
    for (const auto kind : { GuitarBodyKind::Guitar, GuitarBodyKind::DoubleBass })
        for (double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
        {
            GuitarBody body(kind);
            body.prepare(rate);
            body.setAmount(1.0f);
            body.setWidth(1.0f);

            uint32_t state = 1;
            float    peak  = 0.0f;
            for (int i = 0; i < (int) rate; ++i)
            {
                state = state * 1664525u + 1013904223u;
                float left = (float) ((int32_t) state) / 2147483648.0f, right = left;
                body.process(left, right);
                peak = std::max({ peak, std::abs(left), std::abs(right) });
            }
            INFO("rate " << rate << " peak " << peak);
            REQUIRE(std::isfinite(peak));
            REQUIRE(peak < 4.0f);
            REQUIRE(body.isRinging());

            for (int i = 0; i < (int) rate; ++i)
            {
                float left = 0.0f, right = 0.0f;
                body.process(left, right);
            }
            REQUIRE_FALSE(body.isRinging());
        }
}
