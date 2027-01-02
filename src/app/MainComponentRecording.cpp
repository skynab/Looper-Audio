// Part of MainComponent: recording audio, MIDI and loop takes.

#include "app/MainComponentShared.h"

#include "app/Shortcuts.h"
#include "engine/LoopTakeFiles.h"
#include "model/ClipTakes.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace looper
{
/** Toggles between arming/starting a take and stopping it.

    The take streams straight to its file as it is played, so the destination
    and the track it will land on are both decided *here*, at arm time. They
    used to be decided when the take ended — which meant every recording became
    a new track at bar 1, however the project was set up when you hit record. */
app::RecordSource MainComponent::chooseRecordSource(int trackIndex, juce::String& explanation) const
{
    const auto& song = history_.current();

    // Instrument, Drum and Guitar are all driven by MIDI clips, so all three
    // can hold a recorded pattern; only an Audio track cannot.
    const bool trackHoldsMidi = trackIndex >= 0 && trackIndex < (int) song.tracks.size()
                             && song.tracks[(size_t) trackIndex].type != model::TrackType::Audio;

    // The decision itself lives in app/RecordSourceChoice.h, where the whole
    // table is enumerated and tested — this function only gathers the inputs
    // and turns the reason into something worth reading.
    const auto decision = app::chooseRecordSource(trackHoldsMidi,
                                                  engine_.hasMidiInput(),
                                                  engine_.hasAudioInput(),
                                                  engine_.inputOpenError().isNotEmpty());

    switch (decision.reason)
    {
        case app::RecordSourceReason::Ok:
            break;

        case app::RecordSourceReason::FallbackToAudioNoMidi:
            explanation = "No MIDI input connected - recording audio to a new track instead";
            break;

        case app::RecordSourceReason::NoAudioInput:
            explanation = "No audio input to record from - choose one in File > Audio Settings";
            break;

        case app::RecordSourceReason::NoAudioInputPermission:
            explanation = "The audio input could not be opened - choose another in File > Audio "
                          "Settings, or check microphone permission in your system settings";
            break;

        case app::RecordSourceReason::NothingConnected:
            explanation = "Nothing to record from - connect a MIDI controller, or choose an audio "
                          "input in File > Audio Settings (and check microphone permission)";
            break;
    }

    return decision.source;
}

bool MainComponent::ensureMicrophoneAccess()
{
    const auto status = app::microphonePermission();

    if (status == app::MicPermission::NotRequired)
        return true; // no permission model here; a missing device is a different report

    if (status == app::MicPermission::Granted)
    {
        // Granted, but possibly *after* the input was opened at startup — in
        // which case the engine is still running output-only and would report
        // "no audio input" with the microphone switched on. Re-ask once here
        // rather than telling anyone to restart the app.
        if (engine_.hasAudioInput())
            return true;

        if (engine_.reopenAudioInput())
            return true;

        showError("Microphone access is on, but no audio input device could be opened - "
                  "check the input device in Audio Settings");
        return false;
    }

    if (status == app::MicPermission::NotDetermined)
    {
        // The OS has never asked — usually because its one prompt appeared at
        // launch, before anyone had a reason to care, and was dismissed. This
        // is the moment it actually means something, so ask now.
        showStatus("Waiting for microphone permission...");

        app::requestMicrophonePermission(
            [self = juce::Component::SafePointer<MainComponent>(this)](bool granted)
        {
            if (self == nullptr)
                return; // the window went away while the prompt was up

            if (! granted)
            {
                self->showError("Microphone access denied - recording audio is not possible "
                                "until it is enabled in System Settings");
                return;
            }

            // Granted: the device was opened without input at startup, so it
            // has to be re-opened before anything can be captured.
            self->engine_.reopenAudioInput();

            // Pick up exactly where the user left off — they pressed Record,
            // and answering a permission prompt should not mean pressing it
            // again. Guarded so a grant that still yields no input reports
            // that rather than looping back here.
            if (self->retryingAfterMicPermission_)
                return;

            self->retryingAfterMicPermission_ = true;
            self->toggleRecording();
            self->retryingAfterMicPermission_ = false;
        });

        return false; // the prompt owns this press now
    }

    // Denied, or restricted by policy. The OS will not prompt again no matter
    // what this app does, so the only useful thing left is to take the user
    // straight to the setting instead of describing where it lives.
    juce::NativeMessageBox::showOkCancelBox(
        juce::MessageBoxIconType::WarningIcon,
        "Microphone access is off",
        "Looper-Audio needs microphone access to record audio.\n\n"
        "macOS will not ask again, so it has to be switched on in System Settings > "
        "Privacy & Security > Microphone. Recording will work as soon as it is on - "
        "no need to restart.",
        this,
        juce::ModalCallbackFunction::create([](int result)
        {
            if (result == 1) // Open Settings
                app::openMicrophonePrivacySettings();
        }));

    return false;
}

void MainComponent::toggleRecording()
{
    // Stopping always goes back to whichever take is actually running — the
    // sources are re-examined only when starting one.
    if (awaitingMidiTake_)
    {
        toggleMidiRecording();
        return;
    }

    if (! awaitingRecordedTake_)
    {
        // Devices are re-scanned here rather than trusted from startup: a
        // controller plugged in after launch is extremely common, and before
        // this it was invisible to the app for the whole session.
        engine_.refreshMidiInputs();

        juce::String explanation;
        auto         source = chooseRecordSource(selectedTrackIndex_, explanation);

        // A MIDI take needs no microphone, so it is decided before any
        // permission question — prompting a controller user for microphone
        // access would be a non-sequitur.
        if (source == app::RecordSource::Midi)
        {
            toggleMidiRecording();
            return;
        }

        // Everything else wants audio — *including* the "nothing connected"
        // answer, which is exactly what a blocked microphone looks like from
        // here, since a denied permission shows up as a device with no input
        // channels. So permission is settled before that answer is treated as
        // final; otherwise a one-click fix gets reported as missing hardware.
        if (! ensureMicrophoneAccess())
            return; // prompting, or already explained

        // Asked again, because granting access can have just opened an input
        // and turned None into Audio (and because a controller may have been
        // plugged in while a prompt was up).
        explanation.clear();
        source = chooseRecordSource(selectedTrackIndex_, explanation);

        if (source == app::RecordSource::None)
        {
            showError(explanation);
            return;
        }

        if (source == app::RecordSource::Midi)
        {
            toggleMidiRecording();
            return;
        }

        if (explanation.isNotEmpty())
            showStatus(explanation); // audio, but not from the armed track
    }

    if (! awaitingRecordedTake_)
    {
        const auto file = recordingsDirectory().getNonexistentChildFile("Recording", ".wav");

        // The transport runs free for the length of a take. Looping would wrap
        // it at the end of what is already arranged, which is precisely where
        // a recording needs to keep going — you are recording the part that
        // isn't there yet. The button's own state is left alone and restored
        // when the take ends, so the user's setting survives.
        //
        // Before arming: with the transport already rolling, capture can begin
        // on the very next block, and must not begin just as the loop wraps.
        //
        // Unless a section is being looped: then going round it is the point,
        // and each pass becomes a take.
        const int64_t startFrom = startLoopRecording();

        if (! engine_.beginRecording(file, startFrom))
        {
            endLoopRecording();
            post(Cmd::SetLooping, loopButton.getToggleState() ? 1.0 : 0.0);

            // Names microphone permission first when that is what actually
            // happened, rather than making the user guess between three
            // possible causes. No longer says "then restart": the input is
            // re-opened on the next Record press (see ensureMicrophoneAccess),
            // so a restart has stopped being part of the fix.
            if (engine_.inputOpenError().isNotEmpty())
                showError("No audio input - check microphone permission "
                          "(System Settings > Privacy & Security > Microphone)");
            else
                showError("Could not start recording (no audio input device, "
                          "or the file could not be created)");
            return;
        }

        recordingFile_ = file;

        // Onto the selected track if it can hold audio, otherwise a new one.
        // A Guitar or Synth track can't take an audio clip, so recording while
        // one is selected has to mean "somewhere else" rather than fail.
        const auto& song = history_.current();
        const bool  canHoldAudio = selectedTrackIndex_ >= 0
                                && selectedTrackIndex_ < (int) song.tracks.size()
                                && song.tracks[(size_t) selectedTrackIndex_].type == model::TrackType::Audio;
        recordingTargetTrack_ = canHoldAudio ? selectedTrackIndex_ : -1;

        awaitingRecordedTake_ = true;
        recordButton.setToggleState(true, juce::dontSendNotification); // swaps to the stop square
        recordButton.setTooltip(withShortcut("Stop recording", keys::record));

        post(Cmd::SetPlaying, 1.0);
    }
    else
    {
        engine_.stopRecording();
        post(Cmd::SetPlaying, 0.0);
        post(Cmd::SetLooping, loopButton.getToggleState() ? 1.0 : 0.0); // whatever it was before
        recordButton.setToggleState(false, juce::dontSendNotification); // back to the record disc
        recordButton.setTooltip(withShortcut("Record", keys::record));
    }
}

void MainComponent::finishRecordingIfReady()
{
    if (! awaitingRecordedTake_ || ! engine_.isRecordingFinished())
        return;
    awaitingRecordedTake_ = false;
    const auto loop = recordingLoop_;
    endLoopRecording();

    // Every ending passes through here — the stop button, play/pause during a
    // take, or the engine finishing on its own — so this is where looping is
    // put back. Restoring it only in the stop button's handler would leave
    // loop silently off after any other route out, including an empty take
    // that returns just below.
    post(Cmd::SetLooping, loopButton.getToggleState() ? 1.0 : 0.0);

    const int64_t dropped   = engine_.recordedDroppedSamples();
    const int64_t startedAt = engine_.recordedTakeStartSample();

    // Closes the file and hands it over; empty means nothing was captured.
    const auto file = engine_.finishRecordedTake();
    if (file == juce::File{})
    {
        showError("Recording was empty (no input captured)");
        return;
    }

    // Where the take goes on the timeline: where the transport actually was
    // when capture began, which is after any count-in. The recorder has already
    // lined the file up for latency (see engine::RecordingLatency). Falls back
    // to the start only if the engine never reported a position.
    const double startBeats = startedAt >= 0
                                ? juce::jmax(0.0, uiTempoMap_.ppqFromSamples(startedAt))
                                : 0.0;

    // The clip's length, undo, and selection all come from the existing import
    // path — which measures the file's real duration rather than guessing, and
    // appends to the target track rather than always making a new one. This
    // used to be a second, hand-written copy of that logic here.
    if (loop.has_value())
    {
        commitLoopedAudio(*loop, file, startedAt);
    }
    else
    {
        importAudioFileAtBeat(file, startBeats, recordingTargetTrack_, /*isRecordedTake=*/true);
    }

    recordingFile_        = juce::File{};
    recordingTargetTrack_ = -1;

    // Reported after the import, so the take is on the timeline either way —
    // a recording with a gap is still worth keeping, it just must not be
    // presented as a clean one.
    if (dropped > 0)
    {
        showError("Recorded with gaps — the disk could not keep up ("
                  + juce::String((int) dropped) + " samples lost)");
        return;
    }

    // A take of pure digital silence means the input device handed us zeros
    // for its whole length, which is a different failure from "no input
    // device" and used to be reported as a success: the track appeared, the
    // status bar said "Recorded:", and only playing it back revealed nothing
    // was there. On macOS the usual cause is microphone permission — the OS
    // grants none and CoreAudio delivers zeros rather than an error — so the
    // message names that first.
    if (isSilentAudioFile(file))
    {
        showError("Recorded silence — check microphone permission "
                  "(System Settings > Privacy & Security > Microphone) and the input device");
        return;
    }

    if (! loop.has_value()) // which has said how many takes it made
        showStatus("Recorded: " + file.getFileName());
}

/** Starts or stops a MIDI take. The mirror of toggleRecording's audio path,
    and deliberately the same shape — the transport handling, the button state
    and the looping-off rule are identical, because they are the same
    behaviours for the same reasons. What differs is only which recorder is
    armed and that there is no file to open, so this cannot fail: a controller
    that is absent simply sends nothing, which is an empty take rather than an
    error. */
void MainComponent::toggleMidiRecording()
{
    if (! awaitingMidiTake_)
    {
        midiTakeEvents_.clear();
        midiRecordingTargetTrack_ = selectedTrackIndex_;

        // Looping off for the length of a take, restored when it ends — the
        // same reasoning as the audio path: looping would wrap the transport
        // at the end of what is already arranged, which is precisely where a
        // recording needs to keep going. A looped section is the exception,
        // there as here.
        engine_.beginMidiRecording(startLoopRecording());
        awaitingMidiTake_ = true;

        recordButton.setToggleState(true, juce::dontSendNotification);
        recordButton.setTooltip(withShortcut("Stop recording", keys::record));

        post(Cmd::SetPlaying, 1.0);
    }
    else
    {
        engine_.stopMidiRecording();
        post(Cmd::SetPlaying, 0.0);
        post(Cmd::SetLooping, loopButton.getToggleState() ? 1.0 : 0.0);
        recordButton.setToggleState(false, juce::dontSendNotification);
        recordButton.setTooltip(withShortcut("Record", keys::record));
    }
}

void MainComponent::finishMidiRecordingIfReady()
{
    if (! awaitingMidiTake_)
        return;

    // Drained every tick, take finished or not: this is what keeps the
    // engine's ring from having to hold a whole take (see engine::MidiRecorder
    // for why that matters — a fixed ring sized for a take is a silent cap).
    engine_.drainMidiTake(midiTakeEvents_);

    if (! engine_.isMidiRecordingFinished())
        return;
    awaitingMidiTake_ = false;
    const auto loop = recordingLoop_;
    endLoopRecording();

    // Every ending passes through here, so this is where looping is put back
    // — restoring it only in the stop handler would leave it silently off
    // after any other route out, including the empty take that returns below.
    post(Cmd::SetLooping, loopButton.getToggleState() ? 1.0 : 0.0);

    const int64_t dropped   = engine_.midiRecordedDroppedEvents();
    const int64_t startedAt = engine_.midiTakeStartSample();
    const int64_t endedAt   = engine_.midiTakeEndSample();
    const int     target    = midiRecordingTargetTrack_;

    midiRecordingTargetTrack_ = -1;

    if (midiTakeEvents_.empty() || startedAt < 0)
    {
        midiTakeEvents_.clear();
        showError("Recording was empty (no MIDI input captured)");
        return;
    }

    if (loop.has_value())
    {
        commitLoopedMidi(*loop, target, startedAt, engine_.midiTakeLengthSamples());
    }
    else
    {
        commitMidiTake(target, startedAt, endedAt);
    }
    midiTakeEvents_.clear();

    // Reported after the commit, so the take is on the timeline either way —
    // a take missing a note is still worth keeping, it just must not be
    // presented as a clean one.
    if (dropped > 0)
        showError("Recorded with gaps — " + juce::String((int) dropped)
                  + " MIDI event(s) were lost");
}

/** What was played as a pattern @p lengthBeats long. @p takeEndBeats is where a
    note still held is let go. */
engine::Pattern MainComponent::patternFromEvents(model::TrackType type, std::vector<engine::TimedMidiEvent> events,
                                                 double takeEndBeats, double lengthBeats) const
{
    engine::Pattern pattern;
    pattern.lengthBeats = lengthBeats;
    pattern.notes       = engine::MidiCapture::notesFromEvents(events, takeEndBeats);

    // Only for instruments that respond to them: on any other they would sit in
    // the clip unheard, and with no lane to show them.
    const auto lanes = lanesForTrack(type);
    if (std::find(lanes.begin(), lanes.end(), PianoRoll::Lane::Bend) != lanes.end())
    {
        pattern.bend   = engine::MidiCapture::curveFromEvents(events, engine::CapturedControl::Bend, lengthBeats, 0.0f);
        pattern.volume = engine::MidiCapture::curveFromEvents(events, engine::CapturedControl::Volume, lengthBeats, 1.0f);
    }
    pattern.pedals = engine::MidiCapture::pedalsFromEvents(std::move(events), lengthBeats);
    return pattern;
}

/** Sets the transport up for a take. With a section being looped, that is
    looping on and the playhead at its start, less any count-in there is room
    for; otherwise looping off. */
int64_t MainComponent::startLoopRecording()
{
    const auto&  song       = history_.current();
    const double sampleRate = engine_.sampleRate();
    if (! loopButton.getToggleState() || ! song.hasLoopSection() || sampleRate <= 0.0)
    {
        post(Cmd::SetLooping, 0.0);
        return -1;
    }

    updateLoopRegion(); // so the engine's copy is the one remembered here
    RecordingLoop loop;
    loop.startSample = uiTempoMap_.samplesFromPpq(song.loopStartBeats);
    loop.endSample   = uiTempoMap_.samplesFromPpq(song.loopEndBeats);
    loop.startBeats  = song.loopStartBeats;
    loop.lengthBeats = song.loopEndBeats - song.loopStartBeats;
    recordingLoop_   = loop;
    loopButton.setEnabled(false); // the passes are only passes while it loops
    post(Cmd::SetLooping, 1.0);

    if (engine_.isPlaying())
        return -1; // join in from wherever it has got to

    const double countIn = uiTempoMap_.quartersPerBar() * (double) engine_.countInBars();
    const double from    = loop.startBeats >= countIn ? loop.startBeats - countIn : loop.startBeats;
    const auto   sample  = uiTempoMap_.samplesFromPpq(from);
    post(Cmd::Seek, (double) sample);
    return sample;
}

void MainComponent::endLoopRecording()
{
    if (! recordingLoop_.has_value())
        return;

    recordingLoop_.reset();
    loopButton.setEnabled(true);
    updateLoopRegion(); // for anything edited during the take
}

void MainComponent::commitLoopedAudio(const RecordingLoop& loop, const juce::File& recording, int64_t startSample)
{
    juce::AudioFormatManager manager;
    manager.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(manager.createReaderFor(recording));
    if (reader == nullptr)
    {
        showError("Could not read back " + recording.getFileName());
        return;
    }

    const auto passes = engine::LoopTakes::passes(juce::jmax((int64_t) 0, startSample), reader->lengthInSamples,
                                                  loop.startSample, loop.endSample);
    if (passes.empty())
    {
        showError("Recording stopped before the loop began - it is in " + recording.getFileName());
        return;
    }

    showBusy("Saving takes...");
    std::vector<model::ClipTake> takes;
    for (size_t i = 0; i < passes.size(); ++i)
    {
        const auto file = recording.getSiblingFile(recording.getFileNameWithoutExtension() + " take "
                                                   + juce::String((int) i + 1) + ".wav").getNonexistentSibling();
        if (! engine::writeLoopTake(*reader, file, passes[i], loop.length()))
        {
            showError("Could not write the takes - the whole recording is in " + recording.getFileName());
            return;
        }
        takes.push_back({ file.getFullPathName().toStdString(), {} });
    }

    commitTakes(recordingTargetTrack_, model::ClipType::Audio, loop, std::move(takes),
                engine::LoopTakes::preferred(passes, loop.length()));
}

void MainComponent::commitLoopedMidi(const RecordingLoop& loop, int targetTrack, int64_t startSample,
                                     int64_t lengthSamples)
{
    if (targetTrack < 0 || targetTrack >= trackCount())
        return;

    const auto type   = history_.current().tracks[(size_t) targetTrack].type;
    const auto passes = engine::LoopTakes::passes(startSample, lengthSamples, loop.startSample, loop.endSample, 0.0);

    std::vector<model::ClipTake>  takes;
    std::vector<engine::LoopPass> played;
    for (const auto& pass : passes)
    {
        std::vector<engine::TimedMidiEvent> timed;
        for (const auto& event : midiTakeEvents_)
        {
            const int64_t into = event.elapsedSamples - pass.recordingOffset;
            if (into < 0 || into >= pass.length)
                continue;

            engine::TimedMidiEvent converted;
            converted.beats        = uiTempoMap_.ppqFromSamples(loop.startSample + pass.loopOffset + into) - loop.startBeats;
            converted.noteNumber   = event.noteNumber;
            converted.velocity     = event.velocity;
            converted.noteOn       = event.noteOn;
            converted.isPedal      = event.isPedal;
            converted.pedalDown    = event.pedalDown;
            converted.control      = event.control;
            converted.controlValue = event.controlValue;
            timed.push_back(converted);
        }

        const double endBeats = uiTempoMap_.ppqFromSamples(loop.startSample + pass.loopOffset + pass.length)
                              - loop.startBeats;
        auto pattern = patternFromEvents(type, std::move(timed), endBeats, loop.lengthBeats);
        if (pattern.notes.empty())
            continue; // a pass spent listening is not a take

        takes.push_back({ {}, std::move(pattern) });
        played.push_back(pass);
    }

    if (takes.empty())
    {
        showError("Recording was empty (no MIDI input captured)");
        return;
    }

    commitTakes(targetTrack, model::ClipType::Instrument, loop, std::move(takes),
                engine::LoopTakes::preferred(played, loop.length()));
}

/** Puts a loop recording's takes on the timeline as one clip: onto the clip that
    is already there if it covers the same section, so that recording it again
    adds to the choice. */
void MainComponent::commitTakes(int targetTrack, model::ClipType type, const RecordingLoop& loop,
                                std::vector<model::ClipTake> takes, int active)
{
    const bool newTrack = targetTrack < 0 || targetTrack >= trackCount();
    if (newTrack && trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached - the takes are in the recordings folder");
        return;
    }

    const int    count      = (int) takes.size();
    const double bpm        = model::tempoAtBeat(history_.current(), loop.startBeats);
    int          trackIndex = targetTrack, clipIndex = -1;

    history_.edit("Record takes", [&](model::Song& s)
    {
        if (newTrack)
        {
            const auto name = "Audio " + juce::String((int) s.tracks.size() + 1);
            model::addTrack(s, model::TrackType::Audio, name.toStdString());
            trackIndex = (int) s.tracks.size() - 1;
        }

        auto& clips = s.tracks[(size_t) trackIndex].clips;
        const auto overlaps = [&loop](const model::Clip& c)
        {
            return c.startBeats < loop.startBeats + loop.lengthBeats && c.startBeats + c.lengthBeats > loop.startBeats;
        };

        const auto same = std::find_if(clips.begin(), clips.end(), [&](const model::Clip& c)
        {
            return c.type == type && std::abs(c.startBeats - loop.startBeats) < 1.0e-6
                && std::abs(c.lengthBeats - loop.lengthBeats) < 1.0e-6;
        });
        if (same != clips.end())
        {
            clipIndex = (int) (same - clips.begin());
            model::addTakes(*same, std::move(takes), active);
            same->sourceBpm   = type == model::ClipType::Audio ? bpm : 0.0;
            same->warpEnabled = false;
            return;
        }

        // The blank clip a new track starts with would otherwise play its
        // silence over the takes: where clips overlap, the first one wins.
        clips.erase(std::remove_if(clips.begin(), clips.end(), [&](const model::Clip& c)
        {
            return overlaps(c) && c.audioFile.empty() && c.takes.empty() && c.pattern.notes.empty()
                && c.pattern.pedals.empty() && c.pattern.bend.empty() && c.pattern.volume.empty();
        }), clips.end());

        model::Clip clip;
        clip.id          = model::allocateId(s);
        clip.type        = type;
        clip.startBeats  = loop.startBeats;
        clip.lengthBeats = loop.lengthBeats;
        clip.sourceBpm   = type == model::ClipType::Audio ? bpm : 0.0;
        model::addTakes(clip, std::move(takes), active);

        const auto before = std::find_if(clips.begin(), clips.end(), overlaps);
        clipIndex = (int) (before - clips.begin());
        clips.insert(before, std::move(clip));
    });

    selectTrackAndRefreshAll(trackIndex);
    selectTrackAndClip(trackIndex, clipIndex);
    showStatus(count == 1 ? juce::String("Recorded 1 take")
                          : "Recorded " + juce::String(count) + " takes - right-click the clip to choose one");
}

void MainComponent::commitMidiTake(int targetTrack, int64_t startSample, int64_t endSample)
{
    if (targetTrack < 0 || targetTrack >= trackCount())
        return;

    // Samples to beats happens here, on the message thread, through the same
    // tempo map the UI already reads — which is why engine::MidiCapture takes
    // beats and knows nothing about tempo: with a tempo map, a take spanning a
    // tempo change cannot be converted by one scalar, and this is the only
    // place that has the map.
    const double takeStartBeats = juce::jmax(0.0, uiTempoMap_.ppqFromSamples(startSample));
    const double takeEndBeats   = endSample > startSample
                                    ? juce::jmax(takeStartBeats, uiTempoMap_.ppqFromSamples(endSample))
                                    : takeStartBeats;

    std::vector<engine::TimedMidiEvent> timed;
    timed.reserve(midiTakeEvents_.size());
    for (const auto& event : midiTakeEvents_)
    {
        engine::TimedMidiEvent converted;
        // Relative to the take's own start: a clip's notes are positioned from
        // the clip start, and the clip is placed at takeStartBeats below.
        converted.beats      = uiTempoMap_.ppqFromSamples(event.timeSamples) - takeStartBeats;
        converted.noteNumber = event.noteNumber;
        converted.velocity   = event.velocity;
        converted.noteOn     = event.noteOn;
        converted.isPedal    = event.isPedal;
        converted.pedalDown  = event.pedalDown;
        converted.control      = event.control;
        converted.controlValue = event.controlValue;
        timed.push_back(converted);
    }

    auto notes = engine::MidiCapture::notesFromEvents(timed,
                                                      takeEndBeats - takeStartBeats);
    if (notes.empty())
    {
        // Every captured event was an unmatched note-off — keys that were
        // already down when capture began. Nothing was actually played.
        showError("Recording was empty (no MIDI input captured)");
        return;
    }

    // The clip is as long as the take, rounded up to a whole bar: a take is a
    // musical phrase, and ending the clip on the last note's release would
    // make a loop of it jarringly short.
    double contentEnd = takeEndBeats - takeStartBeats;
    for (const auto& note : notes)
        contentEnd = juce::jmax(contentEnd, note.startBeats + note.lengthBeats);

    const double lengthBeats = engine::MidiCapture::clipLengthForTake(
        contentEnd, juce::jmax(1.0, uiTempoMap_.quartersPerBar()));

    auto pattern = patternFromEvents(history_.current().tracks[(size_t) targetTrack].type,
                                     std::move(timed), takeEndBeats - takeStartBeats, lengthBeats);

    const int noteCount = (int) notes.size();
    int       newClipIndex = -1;

    history_.edit("Record MIDI", [&](model::Song& s)
    {
        if (targetTrack < 0 || targetTrack >= (int) s.tracks.size())
            return;
        auto& track = s.tracks[(size_t) targetTrack];

        model::Clip clip;
        clip.id                  = model::allocateId(s);
        clip.type                = model::ClipType::Instrument;
        clip.startBeats          = takeStartBeats;
        clip.lengthBeats         = lengthBeats;
        clip.pattern             = std::move(pattern);

        track.clips.push_back(clip);
        newClipIndex = (int) track.clips.size() - 1;
    });

    if (newClipIndex < 0)
        return;

    // Open the take in the piano roll, the way Add Clip opens the clip it
    // made: the first thing anyone does with a recorded part is look at it.
    selectedTrackIndex_ = targetTrack;
    selectedClipIndex_  = newClipIndex;

    syncEngineTracks();
    refreshPianoRollForSelected();
    refreshSynthEditorForSelected();
    refreshDrumsPaneForSelected();
    refreshEffectChainForSelected();
    refreshFretboardForSelected();
    refreshPianoPaneForSelected();
    refreshThereminPaneForSelected();
    refreshSamplerPaneForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    refreshSessionView();
    arrangementView_.setSong(history_.current());
    arrangementView_.setSelectedClip(selectedTrackIndex_, selectedClipIndex_);
    updateEditingLabel();

    showStatus("Recorded " + juce::String(noteCount) + " note(s)");
}

/** True if every sample in @p file is exactly zero.

    Reads the written file rather than a buffer held in memory, because with
    recording streamed to disk there is no such buffer any more — and reading
    back what was actually written is the stronger check anyway. */
bool MainComponent::isSilentAudioFile(const juce::File& file)
{
    juce::AudioFormatManager manager;
    manager.registerBasicFormats();

    std::unique_ptr<juce::AudioFormatReader> reader(manager.createReaderFor(file));
    if (reader == nullptr || reader->lengthInSamples <= 0)
        return false; // unreadable is a different problem, and not this one to report

    const int numChannels = juce::jmax(1, (int) reader->numChannels);
    std::vector<juce::Range<float>> levels((size_t) numChannels);
    reader->readMaxLevels(0, reader->lengthInSamples, levels.data(), numChannels);

    for (const auto& range : levels)
        if (range.getStart() != 0.0f || range.getEnd() != 0.0f)
            return false;

    return true;
}

juce::File MainComponent::recordingsDirectory() const
{
    auto dir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                  .getChildFile("Looper-Audio Recordings");
    dir.createDirectory();
    return dir;
}

} // namespace looper
