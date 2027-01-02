#include <catch2/catch_test_macros.hpp>

#include <engine/SfzParser.h>

#include <cmath>
#include <string>

using namespace looper::engine;

TEST_CASE("SFZ regions take what their group, master and global say", "[engine][sampler]")
{
    const auto sfz = SfzParser::parse(R"(
// An instrument
<control> default_path=Samples\ note_offset=0
<global> ampeg_release=0.5 volume=-3
<group> lovel=1 hivel=64 /* soft
  ones */
<region> sample=Soft C4.wav lokey=c4 hikey=e4 pitch_keycenter=c4
<region> sample=Soft G4.wav key=67 volume=2
<group> lovel=65
<region> sample=Loud C4.wav  lokey=60 hikey=71 ampeg_release=1
)");

    REQUIRE(sfz.regions.size() == 3);
    const auto& soft = sfz.regions[0];
    REQUIRE(soft.sample == "Samples\\Soft C4.wav"); // spaces and all
    REQUIRE((soft.lowKey == 60 && soft.highKey == 64 && soft.rootKey == 60));
    REQUIRE((soft.lowVelocity == 1 && soft.highVelocity == 64));
    REQUIRE(soft.release == 0.5f);
    REQUIRE(soft.gainDb == -3.0f);

    const auto& one = sfz.regions[1];
    REQUIRE((one.lowKey == 67 && one.highKey == 67 && one.rootKey == 67));
    REQUIRE(one.gainDb == 2.0f);

    const auto& loud = sfz.regions[2];
    REQUIRE((loud.lowVelocity == 65 && loud.highVelocity == 127)); // the last group is over
    REQUIRE(loud.release == 1.0f);
}

TEST_CASE("SFZ note names and numbers", "[engine][sampler]")
{
    REQUIRE(SfzParser::noteFrom("c4") == 60);
    REQUIRE(SfzParser::noteFrom("A4") == 69);
    REQUIRE(SfzParser::noteFrom("f#3") == 54);
    REQUIRE(SfzParser::noteFrom("Db5") == 73);
    REQUIRE(SfzParser::noteFrom("c-1") == 0);
    REQUIRE(SfzParser::noteFrom("61") == 61);
    REQUIRE_FALSE(SfzParser::noteFrom("").has_value());
    REQUIRE_FALSE(SfzParser::noteFrom("sample").has_value());
}

TEST_CASE("SFZ files can be in pieces, with names for numbers", "[engine][sampler]")
{
    const auto sfz = SfzParser::parse("#define $KEY 50\n#define $KEYS 52\n#include \"parts/$KEY.sfz\"\n<region> sample=b.wav key=$KEYS",
        [](const std::string& path) -> std::optional<std::string>
        {
            return path == "parts/50.sfz" ? std::optional<std::string>("<region> sample=a.wav key=$KEY\n") : std::nullopt;
        });
    REQUIRE(sfz.regions.size() == 2);
    REQUIRE((sfz.regions[0].sample == "a.wav" && sfz.regions[0].rootKey == 50));
    REQUIRE(sfz.regions[1].rootKey == 52);

    // One that includes itself comes to an end.
    int asked = 0;
    SfzParser::parse("#include \"me\"", [&](const std::string&) { ++asked; return std::optional<std::string>("#include \"me\"\n"); });
    REQUIRE(asked < 20);
}

TEST_CASE("SFZ regions that a plain note wouldn't start are left out", "[engine][sampler]")
{
    const auto sfz = SfzParser::parse(R"(
<region> sample=yes1.wav
<region> sample=let-go.wav trigger=release
<region> sample=pedal.wav locc64=64
<region> sample=yes2.wav hicc64=63
<region> sample=*sine
<region> sample=off.wav end=-1
<group> sw_last=c1 sw_default=c1
<region> sample=yes3.wav
<group> sw_last=d1
<region> sample=staccato.wav
<region> lokey=10
)");
    REQUIRE(sfz.regions.size() == 3);
    REQUIRE(sfz.regions[0].sample == "yes1.wav");
    REQUIRE(sfz.regions[1].sample == "yes2.wav");
    REQUIRE(sfz.regions[2].sample == "yes3.wav");
    REQUIRE(sfz.skipped == 6);
}

TEST_CASE("Nonsense in an SFZ file does no harm", "[engine][sampler]")
{
    for (const char* text : { "", "<", "<region", "<region>", "=", "a=b", "<region>=", "<region> sample=", "/*", "//", "#define", "#include",
                              "#define $a $a$a\n$a", "<region> sample=a.wav volume=nan pan=1e999 seq_length=0 tune=x end=1e300" })
    {
        INFO(text);
        for (const auto& region : SfzParser::parse(text).regions)
        {
            REQUIRE(std::isfinite(region.gainDb));
            REQUIRE(std::isfinite(region.pan));
            REQUIRE(region.sequenceLength >= 1);
        }
    }
}
