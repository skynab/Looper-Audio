#include <catch2/catch_test_macros.hpp>

#include <engine/LoopTakes.h>
#include <engine/MidiRecorder.h>
#include <engine/Transport.h>
#include <model/ClipTakes.h>
#include <model/Serialization.h>

using namespace looper;
using engine::LoopPass;
using engine::LoopTakes;

TEST_CASE("A recording round a loop is cut into one take per pass", "[engine][takes]")
{
    // Started on the loop's first sample and went round twice, and half again.
    CHECK(LoopTakes::passes(1000, 2500, 1000, 2000)
          == std::vector<LoopPass> { { 0, 0, 1000 }, { 1000, 0, 1000 }, { 2000, 0, 500 } });

    // Joined part way through: the first pass keeps its place in the loop.
    CHECK(LoopTakes::passes(1700, 1300, 1000, 2000)
          == std::vector<LoopPass> { { 0, 700, 300 }, { 300, 0, 1000 } });

    // The run-up to the loop belongs to no pass.
    CHECK(LoopTakes::passes(800, 1200, 1000, 2000) == std::vector<LoopPass> { { 200, 0, 1000 } });
}

TEST_CASE("Reaching for Stop doesn't make a take", "[engine][takes]")
{
    CHECK(LoopTakes::passes(1000, 1100, 1000, 2000).size() == 1);
    CHECK(LoopTakes::passes(1000, 1100, 1000, 2000, 0.0).size() == 2);
    CHECK(LoopTakes::passes(1000, 100, 1000, 2000).size() == 1); // but if it is all there is, it is kept

    CHECK(LoopTakes::passes(1000, 0, 1000, 2000).empty());
    CHECK(LoopTakes::passes(1000, 500, 2000, 2000).empty());
    CHECK(LoopTakes::passes(0, 500, 1000, 2000).empty()); // stopped before the loop
}

TEST_CASE("The take that plays is the last complete one", "[engine][takes]")
{
    CHECK(LoopTakes::preferred(LoopTakes::passes(1000, 2500, 1000, 2000), 1000) == 1);
    CHECK(LoopTakes::preferred(LoopTakes::passes(1500, 400, 1000, 2000), 1000) == 0);
}

TEST_CASE("Blocks stop where the loop does", "[engine][transport]")
{
    engine::Transport t;
    t.prepare(48000.0);
    t.setLoopRegion(1000, 2000);
    t.setPlaying(true);
    t.seek(1900);
    CHECK(t.samplesBeforeWrap(512) == 512); // not looping

    t.setLooping(true);
    CHECK(t.samplesBeforeWrap(512) == 100);
    CHECK(t.samplesBeforeWrap(50) == 50);

    t.advance(100);
    CHECK(t.playhead() == 1000);
    CHECK(t.snapshot(512).jumped);
    CHECK(t.samplesBeforeWrap(512) == 512);

    t.advance(512);
    CHECK_FALSE(t.snapshot(488).jumped);

    t.seek(5000); // past the end: nothing to stop at
    CHECK(t.samplesBeforeWrap(512) == 512);
}

TEST_CASE("Recorded MIDI knows which pass it was played in", "[engine][midirecorder][takes]")
{
    engine::MidiRecorder recorder;
    recorder.arm(100); // a count-in ending inside the first block

    engine::RecordedMidiEvent note { 150, 60, 0.8f, true };
    recorder.process(&note, 1, 500, true, 1500);
    recorder.process(&note, 1, 500, true, 1000); // wrapped

    std::vector<engine::RecordedMidiEvent> take;
    recorder.drain(take);
    REQUIRE(take.size() == 2);
    CHECK(take[0].elapsedSamples == 50);
    CHECK(take[1].elapsedSamples == 400 + 150);
    CHECK(take[1].timeSamples == 1150);
    CHECK(recorder.takeLengthSamples() == 900);

    recorder.disarm();
    recorder.process(nullptr, 0, 500, true, 1500);
    recorder.drain(take);
    recorder.arm();
    CHECK(recorder.takeLengthSamples() == 0);
}

namespace
{
    model::ClipTake take(int noteNumber)
    {
        model::ClipTake t;
        t.pattern.notes.push_back({ 0.0, 1.0, noteNumber, 0.8f });
        return t;
    }
}

TEST_CASE("Choosing a take keeps the edits made to the one before", "[model][takes]")
{
    model::Clip clip;
    model::addTakes(clip, { take(60), take(62), take(64) }, 1);
    REQUIRE(clip.takes.size() == 3); // an empty clip isn't a take
    CHECK(clip.activeTake == 1);
    CHECK(clip.pattern.notes[0].noteNumber == 62);

    clip.pattern.notes[0].noteNumber = 63;
    REQUIRE(model::selectTake(clip, 0));
    CHECK(clip.pattern.notes[0].noteNumber == 60);
    REQUIRE(model::selectTake(clip, 1));
    CHECK(clip.pattern.notes[0].noteNumber == 63);
    CHECK_FALSE(model::selectTake(clip, 3));

    model::addTakes(clip, { take(70) }, 0);
    CHECK(clip.takes.size() == 4);
    CHECK(clip.pattern.notes[0].noteNumber == 70);

    model::dropOtherTakes(clip);
    CHECK(clip.takes.empty());
    CHECK(clip.pattern.notes[0].noteNumber == 70);
}

TEST_CASE("Recording over a clip that was drawn keeps it as the first take", "[model][takes]")
{
    model::Clip clip;
    clip.pattern = take(48).pattern;
    model::addTakes(clip, { take(60) }, 0);
    REQUIRE(clip.takes.size() == 2);
    CHECK(clip.takes[0].pattern.notes[0].noteNumber == 48);
    CHECK(clip.activeTake == 1);
}

TEST_CASE("The loop section and takes survive saving", "[model][serialization][takes]")
{
    model::Song song;
    song.loopStartBeats = 8.0;
    song.loopEndBeats   = 13.5;

    const int   id = model::addTrack(song, model::TrackType::Audio, "Vocals").id;
    model::Clip clip;
    clip.type = model::ClipType::Audio;
    model::addTakes(clip, { { "/a folder/take 1.wav", {} }, { "/a folder/take 2.wav", {} } }, 1);
    model::addClip(song, id, clip);
    model::addClip(song, id, model::Clip {}); // one without any, after one with

    const int synth = model::addTrack(song, model::TrackType::Instrument, "Synth").id;
    model::Clip played;
    model::addTakes(played, { take(60), take(62) }, 0);
    model::addClip(song, synth, played);

    model::Song restored;
    REQUIRE(model::deserialize(model::serialize(song), restored));
    CHECK(restored == song);
}
