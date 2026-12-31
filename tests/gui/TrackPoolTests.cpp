#include <catch2/catch_test_macros.hpp>

#include <app/SessionView.h>
#include <engine/InstrumentTrack.h>
#include <engine/MidiFileIO.h>

#include <memory>

using namespace looper;

// What has to hold for a song to have many tracks.

namespace
{
    model::Song songWithTracks(int count)
    {
        model::Song song;
        for (int i = 0; i < count; ++i)
        {
            const int   id = model::addTrack(song, model::TrackType::Instrument, "Track").id;
            model::Clip clip;
            clip.type                = model::ClipType::Instrument;
            clip.lengthBeats         = 4.0;
            clip.pattern.lengthBeats = 4.0;
            clip.pattern.notes.push_back({ 0.0, 1.0, 60, 0.8f });
            model::addClip(song, id, clip);
        }
        return song;
    }

    juce::MouseEvent clickAt(juce::Component& c, float x, float y)
    {
        return { juce::Desktop::getInstance().getMainMouseSource(), { x, y },
                 juce::ModifierKeys::leftButtonModifier, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                 &c, &c, juce::Time(), { x, y }, juce::Time(), 1, false };
    }
}

TEST_CASE("A track slot knows whether it is ready for the current rate", "[gui][tracks]")
{
    auto track = std::make_unique<engine::InstrumentTrack>();
    CHECK_FALSE(track->isPrepared());

    track->prepare(48000.0, 256);
    CHECK(track->isPrepared());

    track->forgetPreparation();
    CHECK_FALSE(track->isPrepared());
}

TEST_CASE("Importing MIDI stops at the track limit and says how much was left out", "[gui][tracks][midi]")
{
    const juce::TemporaryFile file(".mid");
    REQUIRE(engine::exportMidiFile(file.getFile(), songWithTracks(5)));

    auto       song   = songWithTracks(2);
    const auto result = engine::importMidiFile(file.getFile(), song, 4);

    CHECK(result.ok);
    CHECK(song.tracks.size() == 4);
    CHECK(result.tracksImported == 2);
    CHECK(result.tracksLeftOut == 3);
}

TEST_CASE("The session grid scrolls to tracks that don't fit, and keeps its scene buttons", "[gui][tracks]")
{
    const juce::ScopedJuceInitialiser_GUI juce;

    auto song = songWithTracks(20);
    model::addScene(song, "Intro");
    for (int i = 0; i < 20; ++i)
        model::setSessionClip(song, i, 0, song.tracks[(size_t) i].clips.front());

    SessionView view;
    view.setSize(600, 200);
    view.setSong(song);

    int launchedTrack = -1, launchedScene = -1;
    view.onLaunchClip  = [&](int track, int) { launchedTrack = track; };
    view.onLaunchScene = [&](int scene) { launchedScene = scene; };

    view.mouseDown(clickAt(view, 590.0f, 40.0f)); // the scene column, pinned at the right
    CHECK(launchedScene == 0);

    view.mouseDown(clickAt(view, 10.0f, 40.0f));
    CHECK(launchedTrack == 0);

    auto* bar = dynamic_cast<juce::ScrollBar*>(view.getChildComponent(0));
    REQUIRE(bar != nullptr);
    REQUIRE(bar->isVisible());
    bar->scrollToBottom(juce::sendNotificationSync);

    view.mouseDown(clickAt(view, 500.0f, 40.0f));
    CHECK(launchedTrack == 19);

    // With room for everything there is nothing to scroll, and it is back at the start.
    view.setSize(20 * 110 + 96, 200);
    CHECK_FALSE(bar->isVisible());
    view.mouseDown(clickAt(view, 10.0f, 40.0f));
    CHECK(launchedTrack == 0);
}
