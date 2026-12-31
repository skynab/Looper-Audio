#include <catch2/catch_test_macros.hpp>

#include <engine/ControllerInbox.h>
#include <model/Serialization.h>

#include <vector>

using namespace looper;

namespace
{
    struct Move
    {
        int  channel, controller, value;
        bool operator==(const Move&) const = default;
    };

    std::vector<Move> drained(engine::ControllerInbox& inbox)
    {
        std::vector<Move> moves;
        inbox.drain([&](int channel, int controller, int value) { moves.push_back({ channel, controller, value }); });
        return moves;
    }

    model::MidiMapping mapping(int controller, int trackId, int slot = -1, std::string key = {})
    {
        model::MidiMapping m;
        m.controller = controller;
        m.trackId    = trackId;
        m.slot       = slot;
        m.key        = std::move(key);
        return m;
    }
}

TEST_CASE("Only a knob's latest position is reported, and once", "[engine][midi]")
{
    engine::ControllerInbox inbox;
    CHECK(drained(inbox).empty());

    inbox.push(1, 7, 10);
    inbox.push(1, 7, 90);
    inbox.push(16, 127, 0);
    CHECK(drained(inbox) == std::vector<Move> { { 1, 7, 90 }, { 16, 127, 0 } });
    CHECK(drained(inbox).empty());

    inbox.push(0, 7, 1); // no such channel, or controller
    inbox.push(17, 7, 1);
    inbox.push(1, 128, 1);
    CHECK(drained(inbox).empty());
}

TEST_CASE("A mapped knob is kept from the instrument", "[engine][midi]")
{
    engine::ControllerInbox inbox;
    inbox.setTaken(2, 7, true);
    CHECK(inbox.isTaken(2, 7));
    CHECK_FALSE(inbox.isTaken(1, 7));
    inbox.clearTaken();
    CHECK_FALSE(inbox.isTaken(2, 7));
}

TEST_CASE("Learning again replaces what the knob or the target had", "[model][midi]")
{
    std::vector<model::MidiMapping> all;
    model::learnMapping(all, mapping(20, 1));
    model::learnMapping(all, mapping(21, 2));
    REQUIRE(all.size() == 2);

    model::learnMapping(all, mapping(20, 2)); // knob 20 to where 21 was
    CHECK(all == std::vector<model::MidiMapping> { mapping(20, 2) });

    model::learnMapping(all, mapping(22, 2, 0, "mix")); // the same track's effect is another target
    CHECK(all.size() == 2);
}

TEST_CASE("A mapping stays with its effect as the chain changes", "[model][midi]")
{
    std::vector<model::MidiMapping> all { mapping(1, 5, 0, "a"), mapping(2, 5, 2, "b"), mapping(3, 6, 2, "c"),
                                          mapping(4, 5) };
    model::followEffectSlots(all, 5, [](int old) { return old == 0 ? -1 : old - 1; });
    CHECK(all == std::vector<model::MidiMapping> { mapping(2, 5, 1, "b"), mapping(3, 6, 2, "c"), mapping(4, 5) });
}

TEST_CASE("Controller mappings and effect automation survive saving", "[model][midi][serialization]")
{
    model::Song song;
    auto&       track = model::addTrack(song, model::TrackType::Instrument, "Bass");
    const int   id    = track.id;

    model::EffectSlot filter, plugin;
    filter.kind = model::EffectKind::Filter;
    filter.automation["cutoff"].addPoint(0.0, 0.25f);
    filter.automation["cutoff"].addPoint(8.0, 1.0f);
    plugin.kind   = model::EffectKind::Plugin;
    plugin.plugin = { model::PluginFormat::VST3, "x.vst3", "X", "", true };
    plugin.automation["an id with spaces"].addPoint(1.5, 0.5f);
    track.effectChain = { plugin, filter, filter };

    song.midiMappings = { mapping(7, model::MidiMapping::kMaster), mapping(8, id, 0, "an id with spaces"), mapping(9, id) };

    model::Song restored;
    REQUIRE(model::deserialize(model::serialize(song), restored));
    CHECK(restored == song);

    model::removeTrack(song, id);
    CHECK(song.midiMappings.size() == 1); // the master's
}
