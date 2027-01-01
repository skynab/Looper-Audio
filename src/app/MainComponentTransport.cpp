// Part of MainComponent: tempo, time signature, looping and the playhead.

#include "app/MainComponentShared.h"

#include <algorithm>
#include <cmath>

namespace looper
{
/** Changes the bar length. Structural document state, so it goes through the
    history like a track's colour rather than being a live tweak like tempo —
    a bar length is part of the piece, not a knob you ride while listening.

    Everything that measures bars has to follow: the engine's metronome and
    count-in, the loop region, and the grids in the tracks and keys panes. */
void MainComponent::setTimeSignature(int numerator, int denominator)
{
    if (numerator <= 0 || denominator <= 0)
        return;

    const auto& song = history_.current();
    if (song.timeSigNumerator == numerator && song.timeSigDenominator == denominator)
        return;

    history_.edit("Change time signature", [numerator, denominator](model::Song& s)
    {
        s.timeSigNumerator   = numerator;
        s.timeSigDenominator = denominator;
    });

    uiTempoMap_.setTimeSignature(numerator, denominator);
    post(Cmd::SetTimeSignature, (double) numerator, (double) denominator);

    updateTimeSignatureControls();
    updateLoopRegion();               // bars just changed length, so the loop did too
    pianoRoll_.setBeatsPerBar(beatsPerBar());
    arrangementView_.setSong(history_.current());

    showStatus("Time signature: " + juce::String(numerator) + "/" + juce::String(denominator));
}

/** Points the control at whatever the document says, without reporting it
    straight back as a user edit. */
void MainComponent::updateTimeSignatureControls()
{
    const auto& song = history_.current();

    for (int i = 0; i < kNumTimeSignatures; ++i)
    {
        if (kTimeSignatures[i].numerator == song.timeSigNumerator
            && kTimeSignatures[i].denominator == song.timeSigDenominator)
        {
            timeSigBox_.setSelectedId(i + 1, juce::dontSendNotification);
            return;
        }
    }

    // A signature loaded from a project that isn't in the list — show nothing
    // rather than a wrong one.
    timeSigBox_.setSelectedId(0, juce::dontSendNotification);
}

/** Loops @p startBeats to @p endBeats, or the whole arrangement if that is empty. */
void MainComponent::setLoopSection(double startBeats, double endBeats)
{
    const bool   section = endBeats > startBeats;
    const double start   = section ? juce::jmax(0.0, startBeats) : 0.0;
    const double end     = section ? endBeats : 0.0;

    const auto& song = history_.current();
    if (song.loopStartBeats != start || song.loopEndBeats != end)
        history_.edit(section ? "Set loop section" : "Loop whole arrangement", [start, end](model::Song& s)
        {
            s.loopStartBeats = start;
            s.loopEndBeats   = end;
        });

    arrangementView_.setSong(history_.current());
    updateLoopRegion();

    // Drawing a section means wanting to hear it go round.
    if (section && ! loopButton.getToggleState() && loopButton.isEnabled())
        loopButton.setToggleState(true, juce::sendNotificationSync);
}

/** The beat the playhead is on, for the tempo controls. */
double MainComponent::playheadBeat() const
{
    return juce::jmax(0.0, uiTempoMap_.ppqFromSamples(engine_.playheadSamples()));
}

/** Applies @p bpm to whichever tempo is in force at the playhead.

    At the start of the song that is the song's tempo; inside a section with a
    tempo change it is that change. Both go through history_, so a tempo edit
    undoes like any other. */
void MainComponent::setTempoAtPlayhead(double bpm)
{
    const double beat = playheadBeat();

    history_.edit("Tempo", [beat, bpm](model::Song& s)
    {
        // Which entry the playhead is inside: the last change at or before it,
        // or the song's own tempo when it is before them all.
        int index = -1;
        for (int i = 0; i < (int) s.tempoChanges.size(); ++i)
            if (beat >= s.tempoChanges[(size_t) i].beat)
                index = i;

        if (index >= 0)
            s.tempoChanges[(size_t) index].bpm = bpm;
        else
            s.bpm = bpm;
    });

    pushTempoMap();
}

/** Adds a tempo change at @p beat, or edits the one already there. */
void MainComponent::editTempoChangeAt(double beat)
{
    const auto& song = history_.current();
    double      current = model::tempoAtBeat(song, beat);

    for (const auto& change : song.tempoChanges)
        if (std::abs(change.beat - beat) < 1.0e-9)
            current = change.bpm;

    auto* window = new juce::AlertWindow("Tempo change", {},
                                         juce::MessageBoxIconType::NoIcon, this);

    const double qpb = juce::jmax(1.0, uiTempoMap_.quartersPerBar());
    window->addTextEditor("bpm", juce::String(current, 2),
                          "Tempo at bar " + juce::String((int) std::round(beat / qpb) + 1) + ":");
    window->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

    window->enterModalState(true, juce::ModalCallbackFunction::create(
        [self = juce::Component::SafePointer<MainComponent>(this), window, beat](int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(window);
            if (self == nullptr || result != 1)
                return;

            const double bpm = window->getTextEditorContents("bpm").getDoubleValue();

            // Refused rather than clamped: a tempo someone mistyped is worth
            // saying no to, and a silently corrected 0 would be a mystery.
            if (bpm < 20.0 || bpm > 400.0)
            {
                self->showError("Tempo must be between 20 and 400 bpm");
                return;
            }

            self->applyTempoChange(beat, bpm);
        }));
}

void MainComponent::applyTempoChange(double beat, double bpm)
{
    history_.edit("Tempo change", [beat, bpm](model::Song& s)
    {
        // Beat 0 is the song's own tempo rather than an entry in the list —
        // see model::tempoMapFor for why the two are kept apart.
        if (beat <= 0.0)
        {
            s.bpm = bpm;
            return;
        }

        for (auto& change : s.tempoChanges)
        {
            if (std::abs(change.beat - beat) < 1.0e-9)
            {
                change.bpm = bpm;
                return;
            }
        }

        s.tempoChanges.push_back({ beat, bpm });
        std::sort(s.tempoChanges.begin(), s.tempoChanges.end(),
                  [](const engine::TempoChange& a, const engine::TempoChange& b)
                  { return a.beat < b.beat; });
    });

    pushTempoMap();
}

/** Moves the tempo change at @p fromBeat to @p toBeat.

    Dropping one onto another merges rather than leaving two changes at the
    same position: only one of them could ever be in force, and a hidden
    duplicate is worse than a visible replacement. */
void MainComponent::moveTempoChange(double fromBeat, double toBeat)
{
    if (toBeat <= 0.0)
        return; // beat 0 is the song's own tempo, not a change — see model::tempoMapFor

    history_.edit("Move tempo change", [fromBeat, toBeat](model::Song& s)
    {
        double bpm = 0.0;
        for (const auto& change : s.tempoChanges)
            if (std::abs(change.beat - fromBeat) < 1.0e-9)
                bpm = change.bpm;

        if (bpm <= 0.0)
            return; // it went away underneath the drag

        s.tempoChanges.erase(std::remove_if(s.tempoChanges.begin(), s.tempoChanges.end(),
                                            [fromBeat, toBeat](const engine::TempoChange& c)
                                            {
                                                return std::abs(c.beat - fromBeat) < 1.0e-9
                                                    || std::abs(c.beat - toBeat) < 1.0e-9;
                                            }),
                             s.tempoChanges.end());

        s.tempoChanges.push_back({ toBeat, bpm });
        std::sort(s.tempoChanges.begin(), s.tempoChanges.end(),
                  [](const engine::TempoChange& a, const engine::TempoChange& b)
                  { return a.beat < b.beat; });
    });

    pushTempoMap();
}

/** Switches the change at @p beat between jumping to its tempo and sliding to
    it from the one before. */
void MainComponent::toggleTempoRamp(double beat)
{
    history_.edit("Tempo ramp", [beat](model::Song& s)
    {
        for (auto& change : s.tempoChanges)
            if (std::abs(change.beat - beat) < 1.0e-9)
                change.ramp = ! change.ramp;
    });

    pushTempoMap();
}

void MainComponent::removeTempoChangeAt(double beat)
{
    history_.edit("Remove tempo change", [beat](model::Song& s)
    {
        s.tempoChanges.erase(std::remove_if(s.tempoChanges.begin(), s.tempoChanges.end(),
                                            [beat](const engine::TempoChange& c)
                                            { return std::abs(c.beat - beat) < 1.0e-9; }),
                             s.tempoChanges.end());
    });

    pushTempoMap();
}

/** Hands the current map to the engine and the UI's own copy, and refreshes
    everything that depends on where beats fall. */
void MainComponent::pushTempoMap()
{
    const auto& song = history_.current();
    const auto  map  = model::tempoMapFor(song);

    uiTempoMap_.setTempoChanges(map);
    engine_.setTempoChanges(map);

    // The loop region is a musical position, so where it lands in samples
    // changed with the map.
    updateLoopRegion();

    arrangementView_.setSong(song);
    updateEditingLabel();
}

/** Moves the playhead to @p beat, clamped at zero. */
void MainComponent::seekToBeat(double beat)
{
    const double sampleRate = engine_.sampleRate() > 0.0 ? engine_.sampleRate() : 48000.0;
    uiTempoMap_.setSampleRate(sampleRate);
    post(Cmd::Seek, (double) uiTempoMap_.samplesFromPpq(juce::jmax(0.0, beat)));
}

/** Steps the playhead by whole bars — what "previous/next frame" means in a
    DAW, where the musical unit is a bar rather than a video frame. */
void MainComponent::stepByBars(int bars)
{
    const double sampleRate = engine_.sampleRate() > 0.0 ? engine_.sampleRate() : 48000.0;
    uiTempoMap_.setSampleRate(sampleRate);

    const double current = uiTempoMap_.ppqFromSamples(engine_.playheadSamples());
    const double perBar  = juce::jmax(1.0, uiTempoMap_.quartersPerBar());

    // Snap to the bar line first, so stepping from mid-bar lands on a bar
    // rather than carrying the offset along.
    const double currentBar = std::floor(current / perBar + 1.0e-9);
    seekToBeat((currentBar + bars) * perBar);
}

/** The end of the song's content — the furthest point any clip reaches. Zero
    for an empty project, so "go to end" is simply "go to start" there. */
/** Stops the transport once it has played everything that was arranged.

    Without this the playhead runs on for ever past the last clip, playing
    silence — the arrangement has an end, so the transport should have one
    too. Looping is left alone: that is the case where running past the last
    clip is the whole point, and the engine wraps it in the audio thread.

    Checked on the UI timer rather than in the engine: 30Hz is a thirtieth of
    a second of overshoot on a transport that is playing silence by then, and
    it costs the audio thread nothing. */
void MainComponent::stopAtEndOfArrangement()
{
    if (! engine_.isPlaying() || loopButton.getToggleState() || awaitingRecordedTake_ || awaitingMidiTake_)
        return;

    const double end = songEndBeats();
    if (end <= 0.0)
        return; // nothing arranged: there is no end to stop at

    const double playhead = uiTempoMap_.ppqFromSamples(engine_.playheadSamples());
    if (playhead < end)
        return;

    post(Cmd::SetPlaying, 0.0);
    showStatus("Reached the end of the arrangement");
}

double MainComponent::songEndBeats() const
{
    double end = 0.0;
    for (const auto& track : history_.current().tracks)
        for (const auto& clip : track.clips)
            end = juce::jmax(end, clip.startBeats + clip.lengthBeats);
    return end;
}

/** The loop runs over what has actually been arranged, rounded up to a bar.

    It used to be a hardcoded four bars whatever the song contained, so
    arranging anything longer than that silently looped only its opening —
    and arranging less looped several bars of nothing. */
void MainComponent::updateLoopRegion()
{
    const double sampleRate = engine_.sampleRate();
    if (sampleRate <= 0.0 || recordingLoop_.has_value())
        return; // a take is going round it: moving it now would misplace every pass

    uiTempoMap_.setSampleRate(sampleRate);

    // Through the map, not a multiplication: the loop end is a musical
    // position, and where it falls in samples depends on every tempo before it.
    const auto& song       = history_.current();
    const bool  section    = song.hasLoopSection();
    const auto  start      = section ? uiTempoMap_.samplesFromPpq(song.loopStartBeats) : 0;
    const auto  endSamples = uiTempoMap_.samplesFromPpq(section ? song.loopEndBeats : loopEndBeats());
    post(Cmd::SetLoopRegion, (double) start, (double) endSamples);
}

/** Where the arrangement ends, rounded up to a whole bar — an empty song
    still gets one bar, so the loop is never zero-length. */
double MainComponent::loopEndBeats() const
{
    return engine::loopEndForContent(songEndBeats(), juce::jmax(1.0, uiTempoMap_.quartersPerBar()));
}

} // namespace looper
