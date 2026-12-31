#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <engine/Reverb.h>
#include <engine/SpaceReverb.h>

#include <algorithm>
#include <cmath>
#include <vector>

using Catch::Approx;
using looper::engine::Reverb;

TEST_CASE("Reverb produces a decaying tail from an impulse", "[engine][reverb]")
{
    Reverb r;
    r.prepare(44100.0);
    r.setDry(0.0f);
    r.setWet(1.0f);
    r.setRoomSize(0.5f);
    r.setDamping(0.5f);
    r.setWidth(1.0f);

    // Feed a single impulse, then silence.
    float l = 1.0f, rr = 1.0f;
    r.processStereo(l, rr);

    double early = 0.0, late = 0.0;
    const int n = 44100;
    for (int i = 0; i < n; ++i)
    {
        float a = 0.0f, b = 0.0f;
        r.processStereo(a, b);
        const double e = (double) a * a + (double) b * b;
        if (i < 5000)
            early += e;
        else if (i >= n - 5000)
            late += e;
    }

    REQUIRE(early > 0.0);  // a tail was produced
    REQUIRE(late < early);  // and it decays over one second
}

TEST_CASE("Reverb dry path passes audio through untouched", "[engine][reverb]")
{
    Reverb r;
    r.prepare(44100.0);
    r.setDry(1.0f);
    r.setWet(0.0f);

    float l = 0.5f, rr = -0.3f;
    r.processStereo(l, rr);

    REQUIRE(l == Approx(0.5f));
    REQUIRE(rr == Approx(-0.3f));
}

namespace
{
    using looper::engine::SpaceReverb;
    constexpr double kRate = 44100.0;

    SpaceReverb make(SpaceReverb::Space space, float size, float damping = 0.4f)
    {
        SpaceReverb r;
        r.configure(space, size, damping);
        r.prepare(kRate);
        return r;
    }

    std::vector<float> click(SpaceReverb r, double seconds)
    {
        std::vector<float> out((size_t) (seconds * kRate));
        for (size_t i = 0; i < out.size(); ++i)
        {
            float left = i == 0 ? 1.0f : 0.0f, right = left;
            r.process(left, right);
            out[i] = left;
        }
        return out;
    }

    /** Seconds to fall 60dB, from the slope between -5 and -35. */
    double decayTime(const std::vector<float>& tail)
    {
        double total = 0.0, heard = 0.0, from = 0.0;
        for (float x : tail)
            total += (double) x * x;
        for (size_t i = 0; i < tail.size(); ++i)
        {
            heard += (double) tail[i] * tail[i];
            const double level = 10.0 * std::log10(std::max(1.0e-12, 1.0 - heard / total));
            if (level > -5.0)
                from = (double) i;
            if (level < -35.0)
                return ((double) i - from) / kRate * 2.0;
        }
        return 1.0e9;
    }

    /** How lumpy the tail's spectrum is: 2 for smooth noise, higher for a ring. */
    double lumpiness(const std::vector<float>& tail)
    {
        const size_t start = (size_t) (0.3 * kRate), count = (size_t) (0.6 * kRate);
        double       sum = 0.0, squares = 0.0;
        int          bins = 0;
        for (double hz = 300.0; hz < 1500.0; hz += 2.0, ++bins)
        {
            const double step = 2.0 * 3.14159265358979 * hz / kRate, c = 2.0 * std::cos(step);
            double       s1 = 0.0, s2 = 0.0; // Goertzel
            for (size_t i = 0; i < count; ++i)
            {
                const double window = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979 * (double) i / (double) count);
                const double s0     = tail[start + i] * window + c * s1 - s2;
                s2 = s1;
                s1 = s0;
            }
            const double power = s1 * s1 + s2 * s2 - c * s1 * s2;
            sum += power;
            squares += power * power;
        }
        return squares * bins / (sum * sum);
    }
}

TEST_CASE("Rooms and halls ring for about as long as they say", "[engine][reverb]")
{
    for (const auto space : { SpaceReverb::Space::Room, SpaceReverb::Space::Hall })
        for (const float size : { 0.2f, 0.8f })
        {
            const double wanted = SpaceReverb::decaySeconds(space, size);
            const double found  = decayTime(click(make(space, size, 0.0f), wanted * 2.0 + 0.2));
            INFO("wanted " << wanted << " found " << found);
            REQUIRE(found > 0.75 * wanted);
            REQUIRE(found < 1.25 * wanted);
        }
}

TEST_CASE("A hall is smoother than the classic reverb", "[engine][reverb]")
{
    Reverb classic;
    classic.prepare(kRate);
    classic.setDry(0.0f);
    classic.setWet(1.0f);
    classic.setRoomSize(0.5f);
    classic.setDamping(0.4f);
    std::vector<float> old((size_t) kRate);
    for (size_t i = 0; i < old.size(); ++i)
    {
        float left = i == 0 ? 1.0f : 0.0f, right = left;
        classic.processStereo(left, right);
        old[i] = left;
    }

    const double before = lumpiness(old), after = lumpiness(click(make(SpaceReverb::Space::Hall, 0.5f), 1.0));
    INFO("classic " << before << " hall " << after);
    REQUIRE(after < 2.8);
    REQUIRE(after < 0.8 * before);
}

TEST_CASE("A sound on the left is answered from the left, then all round", "[engine][reverb]")
{
    auto   r = make(SpaceReverb::Space::Hall, 0.5f);
    double early[2] {}, late[2] {};
    for (int i = 0; i < 44100; ++i)
    {
        float left = i == 0 ? 1.0f : 0.0f, right = 0.0f;
        r.process(left, right);
        auto& part = i < 5300 ? early : late;
        part[0] += (double) left * left;
        part[1] += (double) right * right;
    }
    REQUIRE(early[0] > 1.8 * early[1]);
    REQUIRE(std::abs(10.0 * std::log10(late[0] / late[1])) < 2.0);
}

TEST_CASE("Halls stay about level whatever their size, and leave out deep bass", "[engine][reverb]")
{
    const auto loudness = [](float size)
    {
        double energy = 0.0;
        for (float x : click(make(SpaceReverb::Space::Hall, size), 5.0))
            energy += (double) x * x;
        return 10.0 * std::log10(energy);
    };
    REQUIRE(std::abs(loudness(0.1f) - loudness(0.9f)) < 3.0);

    const auto tone = [](double hz)
    {
        auto   r = make(SpaceReverb::Space::Hall, 0.3f);
        double energy = 0.0;
        for (int i = 0; i < 88200; ++i)
        {
            float left = (float) std::sin(2.0 * 3.14159265358979 * hz * i / kRate), right = left;
            r.process(left, right);
            energy += (double) left * left;
        }
        return energy;
    };
    REQUIRE(tone(31.0) + tone(35.0) + tone(39.0) < 0.2 * (tone(620.0) + tone(700.0) + tone(780.0)));
}

TEST_CASE("Rooms and halls are safe at any setting and any rate", "[engine][reverb]")
{
    for (const double rate : { 22050.0, 48000.0, 192000.0 })
    {
        SpaceReverb r;
        r.prepare(rate);
        float  worst = 0.0f;
        double state = 0.3;
        for (int i = 0; i < 120000; ++i)
        {
            if (i % 512 == 0)
                r.configure((i / 512) % 7 < 3 ? SpaceReverb::Space::Room : SpaceReverb::Space::Hall,
                            (float) ((i / 512) % 5) * 0.4f - 0.2f, (float) ((i / 512) % 3) * 0.6f - 0.1f);
            state = 3.99 * state * (1.0 - state); // chaotic, so broadband
            float left = (float) (2.0 * state - 1.0), right = -left;
            r.process(left, right);
            worst = std::max({ worst, std::abs(left), std::abs(right) });
        }
        INFO("rate " << rate << " worst " << worst);
        REQUIRE(std::isfinite(worst));
        REQUIRE(worst < 8.0f);

        r.reset();
        float left = 0.0f, right = 0.0f;
        r.process(left, right);
        REQUIRE(left == 0.0f);
    }
}
