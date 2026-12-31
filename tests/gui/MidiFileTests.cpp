#include <catch2/catch_test_macros.hpp>

#include <engine/MidiFileIO.h>

#include <cmath>
#include <vector>

using namespace looper;

namespace
{
    bool near(double a, double b, double within) { return std::abs(a - b) <= within; }

    float bendAt(const engine::Pattern& p, double beat)   { return engine::ControlCurve::valueAt(p.bend, beat, 0.0f); }
    float volumeAt(const engine::Pattern& p, double beat) { return engine::ControlCurve::valueAt(p.volume, beat, 1.0f); }

    model::Clip& addClip(model::Song& song, model::TrackType type, double lengthBeats, double patternBeats)
    {
        auto&       track = model::addTrack(song, type, "Track");
        model::Clip clip;
        clip.id                  = model::allocateId(song);
        clip.type                = model::ClipType::Instrument;
        clip.lengthBeats         = lengthBeats;
        clip.pattern.lengthBeats = patternBeats;
        track.clips.push_back(clip);
        return track.clips.back();
    }

    model::Song roundTrip(const model::Song& song, engine::MidiImportResult* resultOut = nullptr)
    {
        const juce::TemporaryFile file(".mid");
        REQUIRE(engine::exportMidiFile(file.getFile(), song));
        model::Song restored;
        const auto  result = engine::importMidiFile(file.getFile(), restored);
        REQUIRE(result.ok);
        if (resultOut != nullptr)
            *resultOut = result;
        return restored;
    }

    juce::MidiMessage at(double beat, juce::MidiMessage message)
    {
        message.setTimeStamp(beat * 480.0);
        return message;
    }

    /** Imports a file of one track holding @p messages, at 480 ticks a beat. */
    model::Song importTrack(const std::vector<juce::MidiMessage>& messages, engine::MidiImportResult& result)
    {
        juce::MidiMessageSequence sequence;
        for (const auto& message : messages)
            sequence.addEvent(message);
        juce::MidiFile midi;
        midi.setTicksPerQuarterNote(480);
        midi.addTrack(sequence);

        const juce::TemporaryFile file(".mid");
        {
            juce::FileOutputStream stream(file.getFile());
            REQUIRE(midi.writeTo(stream, 0));
        }
        model::Song song;
        result = engine::importMidiFile(file.getFile(), song);
        return song;
    }

    using M = juce::MidiMessage;
}

TEST_CASE("Bends and swells survive a MIDI file", "[engine][midifile]")
{
    model::Song song;
    auto&       clip = addClip(song, model::TrackType::Instrument, 4.0, 4.0);
    clip.pattern.notes.push_back({ 0.0, 4.0, 60, 0.8f });
    clip.pattern.bend   = { { 1.0, 0.0f }, { 2.0, 1.0f }, { 3.0, 1.0f }, { 3.0, -0.5f } };
    clip.pattern.volume = { { 0.0, 0.2f }, { 4.0, 1.0f } };

    const auto  restored = roundTrip(song);
    const auto& got      = restored.tracks.at(0).clips.at(0).pattern;
    for (double beat = 0.0; beat < 3.95; beat += 0.05)
    {
        if (near(beat, 3.0, 0.03))
            continue; // either side of the jump
        INFO("beat " << beat);
        REQUIRE(near(bendAt(got, beat), bendAt(clip.pattern, beat), 0.03));
        REQUIRE(near(volumeAt(got, beat), volumeAt(clip.pattern, beat), 0.02));
    }
    REQUIRE(got.bend.size() < 12); // thinned back to roughly what was drawn
    REQUIRE(got.volume.size() < 12);
    REQUIRE(near(restored.tracks[0].gainDb, 0.0, 1.0e-6));
}

TEST_CASE("A piano comes back as a piano, with its pedalling", "[engine][midifile]")
{
    model::Song song;
    auto&       clip = addClip(song, model::TrackType::Piano, 4.0, 4.0);
    clip.pattern.notes  = { { 0.0, 1.0, 48, 0.8f }, { 2.0, 2.0, 55, 0.8f } };
    clip.pattern.pedals = { { 0.5, true }, { 1.75, false }, { 2.0, true }, { 3.5, false } };

    const auto restored = roundTrip(song);
    REQUIRE(restored.tracks.at(0).type == model::TrackType::Piano);
    REQUIRE(restored.tracks[0].clips.at(0).pattern.pedals == clip.pattern.pedals);
    REQUIRE(restored.tracks[0].clips[0].pattern.notes.size() == 2);
}

TEST_CASE("Exported tracks keep to themselves", "[engine][midifile]")
{
    model::Song song;
    auto&       bent = addClip(song, model::TrackType::Guitar, 4.0, 4.0);
    bent.pattern.notes.push_back({ 0.0, 4.0, 64, 0.8f });
    bent.pattern.bend = { { 0.0, 1.0f } };
    addClip(song, model::TrackType::Theremin, 4.0, 4.0).pattern.notes.push_back({ 0.0, 4.0, 69, 0.8f });

    const auto restored = roundTrip(song);
    REQUIRE(restored.tracks.size() == 2);
    REQUIRE(restored.tracks[0].type == model::TrackType::Guitar);
    REQUIRE(near(bendAt(restored.tracks[0].clips[0].pattern, 2.0), 1.0, 0.001));
    REQUIRE(restored.tracks[1].clips[0].pattern.bend.empty());
}

TEST_CASE("A looping clip is exported for as long as it plays", "[engine][midifile]")
{
    model::Song song;
    auto&       clip = addClip(song, model::TrackType::Instrument, 5.0, 2.0);
    clip.pattern.notes = { { 0.0, 2.0, 60, 0.8f }, { 1.5, 0.25, 64, 0.8f } };
    clip.pattern.bend  = { { 0.0, 0.0f }, { 1.0, 0.0f }, { 1.0, 1.0f } };

    const auto  restored = roundTrip(song);
    const auto& got      = restored.tracks.at(0).clips.at(0).pattern;
    // Two and a half times round: the low note three times, the high one twice.
    REQUIRE(got.notes.size() == 5);
    REQUIRE(near(got.lengthBeats, 5.0, 0.01));
    for (const auto& note : got.notes)
        REQUIRE(note.lengthBeats > 0.2); // no note was ended by its own repeat
    for (const double beat : { 0.5, 2.5, 4.5 })
        REQUIRE(near(bendAt(got, beat), 0.0, 0.001));
    for (const double beat : { 1.5, 3.5 })
        REQUIRE(near(bendAt(got, beat), 1.0, 0.001));
}

TEST_CASE("Parts sharing one track are told apart by channel", "[engine][midifile]")
{
    engine::MidiImportResult result;
    const auto song = importTrack({ at(0, M::noteOn(1, 60, 0.8f)), at(0, M::noteOn(2, 48, 0.8f)),
                                    at(0, M::controllerEvent(2, 11, 127)), at(1, M::controllerEvent(2, 11, 0)),
                                    at(2, M::noteOff(1, 60)), at(2, M::noteOff(2, 48)) }, result);
    REQUIRE(result.tracksImported == 2);
    REQUIRE(song.tracks[0].clips[0].pattern.volume.empty());
    REQUIRE(volumeAt(song.tracks[1].clips[0].pattern, 1.5) < 0.01f);
}

TEST_CASE("A file's own bend range is honoured", "[engine][midifile]")
{
    const auto withRange = [](int semitones, engine::MidiImportResult& result)
    {
        return importTrack({ at(0, M::controllerEvent(1, 101, 0)), at(0, M::controllerEvent(1, 100, 0)),
                             at(0, M::controllerEvent(1, 6, semitones)), at(0, M::noteOn(1, 60, 0.8f)),
                             at(1, M::pitchWheel(1, 8192 + 4096)), at(2, M::noteOff(1, 60)) }, result);
    };

    engine::MidiImportResult result;
    REQUIRE(near(bendAt(withRange(1, result).tracks.at(0).clips[0].pattern, 1.5), 0.25, 0.001));
    REQUIRE(result.tracksWithBendsLimited == 0);

    REQUIRE(near(bendAt(withRange(12, result).tracks.at(0).clips[0].pattern, 1.5), 1.0, 0.001));
    REQUIRE(result.tracksWithBendsLimited == 1);
}

TEST_CASE("Volume set once goes to the fader, and scales what moves", "[engine][midifile]")
{
    engine::MidiImportResult result;
    const auto song = importTrack({ at(0, M::controllerEvent(1, 7, 100)), at(0, M::noteOn(1, 60, 0.8f)),
                                    at(0, M::controllerEvent(1, 11, 127)), at(1, M::controllerEvent(1, 11, 64)),
                                    at(2, M::noteOff(1, 60)) }, result);
    REQUIRE(near(song.tracks.at(0).gainDb, 40.0 * std::log10(100.0 / 127.0), 0.01));
    REQUIRE(near(volumeAt(song.tracks[0].clips[0].pattern, 0.5), 1.0, 0.001));
    REQUIRE(near(volumeAt(song.tracks[0].clips[0].pattern, 1.5), 64.0 / 127.0, 0.001));
}

TEST_CASE("A piano says when it had to leave a control out", "[engine][midifile]")
{
    engine::MidiImportResult result;
    const auto song = importTrack({ at(0, M::programChange(1, 0)), at(0, M::noteOn(1, 60, 0.8f)),
                                    at(0.5, M::controllerEvent(1, 64, 127)), at(1, M::pitchWheel(1, 12000)),
                                    at(2, M::noteOff(1, 60)), at(3, M::controllerEvent(1, 64, 0)) }, result);
    REQUIRE(song.tracks.at(0).type == model::TrackType::Piano);
    REQUIRE(result.tracksWithControlsDropped == 1);

    // The pedal lifts after the last note ends, and the clip waits for it.
    const auto& pattern = song.tracks[0].clips[0].pattern;
    REQUIRE(pattern.bend.empty());
    REQUIRE(pattern.pedals.size() == 2);
    REQUIRE(near(pattern.pedals[1].beat, 3.0, 0.001));
    REQUIRE(pattern.lengthBeats > 3.0);
}
