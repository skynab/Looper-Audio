#include <catch2/catch_test_macros.hpp>

#include <app/PluginSettingsCapture.h>

using namespace looper;

namespace
{
model::History<model::Song> songWithPlugin()
{
    model::Song song;
    model::addTrack(song, model::TrackType::Instrument, "Lead");
    model::EffectSlot slot;
    slot.kind         = model::EffectKind::Plugin;
    slot.plugin.state = "old";
    song.tracks[0].effectChain = { slot };
    return model::History<model::Song>(song);
}

std::string stateIn(const model::History<model::Song>& history)
{
    return history.current().tracks[0].effectChain[0].plugin.state;
}
}

TEST_CASE("Capturing no plugin changes leaves the document saved", "[plugin]")
{
    auto       history = songWithPlugin();
    const auto id      = history.stateId();
    REQUIRE_FALSE(commitPluginSettings(history, {}));
    REQUIRE(history.stateId() == id);
    REQUIRE_FALSE(history.canUndo());
}

TEST_CASE("A run of plugin changes is unsaved work, and one undo step", "[plugin]")
{
    auto       history = songWithPlugin();
    const auto saved   = history.stateId();

    REQUIRE(commitPluginSettings(history, { { 0, 0, "newer" } }));
    const auto first = history.stateId();
    REQUIRE(first != saved);

    REQUIRE(commitPluginSettings(history, { { 0, 0, "newest" } }));
    REQUIRE(history.stateId() != first);
    REQUIRE(stateIn(history) == "newest");

    history.undo();
    REQUIRE(stateIn(history) == "old");
    REQUIRE(history.stateId() == saved);
    REQUIRE_FALSE(history.canUndo());
}

TEST_CASE("Undoing an edit made after a plugin change keeps the change", "[plugin]")
{
    auto history = songWithPlugin();
    commitPluginSettings(history, { { 0, 0, "new" } });
    history.edit("Tempo", [](model::Song& s) { s.bpm = 90.0; });
    history.undo();
    REQUIRE(stateIn(history) == "new");
}

TEST_CASE("A plugin change after an undo doesn't take redo away", "[plugin]")
{
    auto history = songWithPlugin();
    history.edit("Tempo", [](model::Song& s) { s.bpm = 90.0; });
    history.undo();

    REQUIRE(commitPluginSettings(history, { { 0, 0, "new" } }));
    REQUIRE(stateIn(history) == "new");
    REQUIRE(history.canRedo());
}
