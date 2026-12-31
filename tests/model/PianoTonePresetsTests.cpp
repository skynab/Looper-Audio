#include <catch2/catch_test_macros.hpp>

#include <iterator>
#include <set>
#include <string>
#include <vector>

#include <model/PianoTonePresets.h>

using namespace looper;

namespace
{
    constexpr engine::PianoTone kAllTones[] = { engine::PianoTone::ConcertGrand,
                                                engine::PianoTone::BrightPop,
                                                engine::PianoTone::SoftFelt,
                                                engine::PianoTone::HonkyTonk };
}

TEST_CASE("kNumPianoTones covers every tone, each with its own name", "[model][pianotone]")
{
    // PianoPane builds its buttons by counting to kNumPianoTones and casting.
    REQUIRE((size_t) engine::kNumPianoTones == std::size(kAllTones));

    std::set<std::string> names;
    for (auto tone : kAllTones)
        names.insert(engine::pianoToneName(tone));
    REQUIRE(names.size() == std::size(kAllTones));
    REQUIRE(names.count("") == 0);
}

TEST_CASE("Every piano tone is a playable, distinct sound", "[model][pianotone]")
{
    std::vector<model::PianoSettings> seen;
    for (auto tone : kAllTones)
    {
        const auto preset = model::presetForPianoTone(tone);
        const auto& p     = preset.piano;
        INFO("tone " << engine::pianoToneName(tone));

        for (float zeroToOne : { p.brightness, p.hammerHardness, p.coupling, p.stiffness,
                                 p.soundboard, p.stereoWidth, p.damperStrength, p.resonance })
        {
            REQUIRE(zeroToOne >= 0.0f);
            REQUIRE(zeroToOne <= 1.0f);
        }
        REQUIRE(p.decaySeconds >= 2.0f);
        REQUIRE(p.decaySeconds <= 40.0f);
        REQUIRE(p.detuneCents >= 0.0f);
        REQUIRE(p.detuneCents <= 25.0f);

        // A piano whose dampers don't stop a note is broken, not characterful.
        REQUIRE(p.damperStrength >= 0.5f);

        for (const auto& slot : preset.effectChain)
            REQUIRE(slot.enabled);

        for (const auto& other : seen)
            REQUIRE_FALSE(p == other);
        seen.push_back(p);
    }
}
