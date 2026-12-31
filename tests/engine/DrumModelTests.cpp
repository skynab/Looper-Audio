#include <catch2/catch_test_macros.hpp>

#include <engine/DrumModel.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <vector>

using namespace looper::engine;

namespace
{
    std::vector<float> mono(const DrumModelHit& hit)
    {
        std::vector<float> out(hit.left.size());
        for (size_t i = 0; i < out.size(); ++i)
            out[i] = 0.5f * (hit.left[i] + hit.right[i]);
        return out;
    }

    /** Share of a sound's energy above @p hz, through a one-pole high-pass. */
    double shareAbove(const std::vector<float>& x, double hz)
    {
        const double a = std::exp(-6.283185307179586 * hz / (double) kDrumModelSampleRate);
        double low = 0.0, high = 0.0, all = 0.0;
        for (float s : x)
        {
            low = a * low + (1.0 - a) * (double) s;
            high += ((double) s - low) * ((double) s - low);
            all += (double) s * (double) s;
        }
        return all > 0.0 ? high / all : 0.0;
    }

    double correlation(const std::vector<float>& a, const std::vector<float>& b)
    {
        double ab = 0.0, aa = 0.0, bb = 0.0;
        for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
        {
            ab += (double) a[i] * b[i];
            aa += (double) a[i] * a[i];
            bb += (double) b[i] * b[i];
        }
        return ab / std::sqrt(aa * bb);
    }

    double energyOf(const DrumModelHit& hit)
    {
        return drum_model_detail::energy(hit);
    }

    /** Seconds until only a hundredth of the energy is left. */
    double ringSeconds(const std::vector<float>& x)
    {
        double all = 0.0;
        for (float s : x)
            all += (double) s * s;
        double left = all;
        for (size_t i = 0; i < x.size(); ++i)
        {
            left -= (double) x[i] * x[i];
            if (left < 0.01 * all)
                return (double) i / (double) kDrumModelSampleRate;
        }
        return 0.0;
    }

    /** Rendered once: a crash takes most of a second. */
    const DrumModelSet& sound(const char* id)
    {
        static std::vector<std::pair<std::string, DrumModelSet>> cache;
        for (const auto& entry : cache)
            if (entry.first == id)
                return entry.second;
        cache.reserve(64); // references handed out must stay valid
        const auto* spec = findDrumModelSpec(id);
        REQUIRE(spec != nullptr);
        cache.emplace_back(id, renderDrumModel(*spec));
        return cache.back().second;
    }

    constexpr const char* kStudio[] = { "studio-kick", "studio-snare", "studio-hat", "studio-open-hat", "studio-clap",
                                        "studio-low-tom", "studio-mid-tom", "studio-high-tom", "studio-crash",
                                        "studio-ride" };
}

TEST_CASE("Drum model ids are unique and safe to save", "[engine][drummodel]")
{
    std::set<std::string> ids, names;
    for (const auto& spec : drumModelSpecs())
    {
        const std::string id = spec.id;
        INFO(id);
        REQUIRE_FALSE(id.empty());
        REQUIRE(id != "-"); // what a pad with no built-in sound saves
        REQUIRE(id.find(' ') == std::string::npos);
        REQUIRE(ids.insert(id).second);
        REQUIRE(names.insert(spec.name).second);
        REQUIRE(findDrumModelSpec(spec.id) == &spec);
    }
    REQUIRE(findDrumModelSpec("") == nullptr);
    REQUIRE(findDrumModelSpec(nullptr) == nullptr);
    REQUIRE(findDrumModelSpec("from-a-newer-version") == nullptr);
}

TEST_CASE("Every studio drum is finite, in range, and ends in silence", "[engine][drummodel]")
{
    for (const char* id : kStudio)
    {
        INFO(id);
        const auto& set = sound(id);
        REQUIRE(set.strengths > 1);
        REQUIRE(set.takes > 2);
        REQUIRE(set.hits.size() == (size_t) (set.strengths * set.takes));

        for (const auto& hit : set.hits)
        {
            REQUIRE(hit.left.size() == hit.right.size());
            REQUIRE(std::isfinite(energyOf(hit)));
            REQUIRE(drum_model_detail::peak(hit) > 0.1f);
            REQUIRE(drum_model_detail::peak(hit) <= 0.9001f);
            REQUIRE(hit.left.back() == 0.0f);
            REQUIRE(hit.right.back() == 0.0f);
        }
    }
}

TEST_CASE("Hitting a drum harder makes it brighter, not louder", "[engine][drummodel]")
{
    // Loudness is velocity's own gain, applied when the hit plays. If the
    // recordings differed in level too, velocity would count twice.
    for (const char* id : kStudio)
    {
        INFO(id);
        const auto& set  = sound(id);
        const auto& soft = set.hit(0, 0);
        const auto& hard = set.hit(set.strengths - 1, 0);

        REQUIRE(std::abs(energyOf(hard) / energyOf(soft) - 1.0) < 0.01);

        const double softTop = shareAbove(mono(soft), 1000.0);
        const double hardTop = shareAbove(mono(hard), 1000.0);
        INFO("above 1kHz: soft " << softTop << " hard " << hardTop);
        REQUIRE(hardTop > softTop * 1.02);
    }
}

TEST_CASE("Two takes of a drum are different but recognisably the same drum", "[engine][drummodel]")
{
    for (const char* id : kStudio)
    {
        INFO(id);
        const auto& set = sound(id);
        const auto  a   = mono(set.hit(set.strengths - 1, 0));
        const auto  b   = mono(set.hit(set.strengths - 1, 1));

        REQUIRE(correlation(a, b) < 0.999);

        const double ringA = ringSeconds(a), ringB = ringSeconds(b);
        INFO("rings " << ringA << " and " << ringB);
        REQUIRE(std::abs(ringA - ringB) < 0.25 * ringA);
        REQUIRE(std::abs(shareAbove(a, 1000.0) - shareAbove(b, 1000.0)) < 0.15);
    }
}

TEST_CASE("The right side of a cymbal is a new take too", "[engine][drummodel]")
{
    // It once drew its noise from the sound's own seed, so half of every
    // "different" hit was the same recording.
    const auto& hat = sound("studio-hat");
    REQUIRE(std::abs(correlation(hat.hit(3, 0).right, hat.hit(3, 1).right)) < 0.6);
}

TEST_CASE("Cymbals ring in the right order", "[engine][drummodel]")
{
    const double closed = ringSeconds(mono(sound("studio-hat").hit(3, 0)));
    const double open   = ringSeconds(mono(sound("studio-open-hat").hit(3, 0)));
    const double crash  = ringSeconds(mono(sound("studio-crash").hit(3, 0)));
    INFO("closed " << closed << " open " << open << " crash " << crash);
    REQUIRE(closed < 0.12);
    REQUIRE(open > closed * 4.0);
    REQUIRE(crash > open * 2.0);
}

TEST_CASE("Drums survive being summed to mono", "[engine][drummodel]")
{
    for (const char* id : kStudio)
    {
        INFO(id);
        const auto& hit = sound(id).hit(1, 0);
        double both = 0.0;
        for (float s : mono(hit))
            both += (double) s * s;
        REQUIRE(both > 0.35 * energyOf(hit)); // half would be no loss at all
    }
}

TEST_CASE("A drum renders the same every time", "[engine][drummodel]")
{
    const auto& first  = sound("studio-snare");
    const auto  second = renderDrumModel(*findDrumModelSpec("studio-snare"));
    for (size_t i = 0; i < first.hits.size(); ++i)
        REQUIRE(first.hits[i].left == second.hits[i].left);
}

TEST_CASE("Velocity picks a strength across its whole range", "[engine][drummodel]")
{
    REQUIRE(drumStrengthForVelocity(0.0f, 5) == 0);
    REQUIRE(drumStrengthForVelocity(0.5f, 5) == 2);
    REQUIRE(drumStrengthForVelocity(1.0f, 5) == 4);
    REQUIRE(drumStrengthForVelocity(-1.0f, 5) == 0);
    REQUIRE(drumStrengthForVelocity(9.0f, 5) == 4);
    REQUIRE(drumStrengthForVelocity(1.0f, 1) == 0);

    for (int v = 1; v <= 127; ++v)
        REQUIRE(drumStrengthForVelocity((float) v / 127.0f, 5) >= drumStrengthForVelocity((float) (v - 1) / 127.0f, 5));
}
