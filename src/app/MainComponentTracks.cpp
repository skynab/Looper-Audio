// Part of MainComponent: adding, removing and changing tracks, and their instrument settings.

#include "app/MainComponentShared.h"

#include "model/GuitarTonePresets.h"
#include "model/PianoTonePresets.h"
#include "model/SynthTonePresets.h"

#include <algorithm>

namespace looper
{
void MainComponent::addTrack()
{
    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    history_.edit("Add track", [](model::Song& s)
    {
        const auto name = "Synth " + juce::String((int) s.tracks.size() + 1);
        const int  id   = model::addTrack(s, model::TrackType::Instrument, name.toStdString()).id;
        model::Clip clip;
        clip.type                = model::ClipType::Instrument;
        clip.lengthBeats         = 4.0;
        clip.pattern.lengthBeats = 4.0;
        model::addClip(s, id, clip);
    });

    selectedTrackIndex_ = trackCount() - 1;
    selectedClipIndex_  = 0;
    syncEngineTracks();
    engine_.setArmedTrack(selectedTrackIndex_);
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
    updateMixerStrips();
    updateEditingLabel();
}

/** Same as addTrack(), but a Drum-type track (model::addTrack auto-populates
    its default Kick/Snare/Hat/Other pads — see model::makeDefaultDrumKit). */
void MainComponent::addDrumTrack()
{
    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    // Real sounds by default rather than four silent pads — the same reason
    // makeStarterSong() does this for the track a fresh launch begins with.
    // The pattern stays empty, unlike the startup track's: this is a track
    // the user is deliberately adding, so it gets a blank canvas to program
    // rather than a copy of the demo loop.
    const auto kit = defaultDrumKitWithFactorySamples();
    history_.edit("Add drum track", [kit](model::Song& s)
    {
        const auto name = "Drums " + juce::String((int) s.tracks.size() + 1);
        const int  id   = model::addTrack(s, model::TrackType::Drum, name.toStdString()).id;
        s.tracks.back().drumKit = kit;
        model::Clip clip;
        clip.type                = model::ClipType::Instrument;
        clip.lengthBeats         = 4.0;
        clip.pattern.lengthBeats = 4.0;
        model::addClip(s, id, clip);
    });

    selectedTrackIndex_ = trackCount() - 1;
    selectedClipIndex_  = 0;
    syncEngineTracks();
    engine_.setArmedTrack(selectedTrackIndex_);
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
    updateMixerStrips();
    updateEditingLabel();
}

/** Same as addTrack(), but a Guitar-type track — six plucked strings in
    standard tuning (see model::GuitarSettings). */
/** Adds a group bus: a track that receives other tracks' output rather than
    generating any (see model::TrackType::Bus). No clip is created for it —
    a bus has nothing to play, and an empty clip on one would show up in the
    arrangement as something you could open and edit. */
void MainComponent::addBusTrack()
{
    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    history_.edit("Add group bus", [](model::Song& s)
    {
        const auto name = "Bus " + juce::String((int) s.tracks.size() + 1);
        model::addTrack(s, model::TrackType::Bus, name.toStdString());
    });

    selectedTrackIndex_ = trackCount() - 1;
    selectedClipIndex_  = 0;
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
    updateMixerStrips();
    updateEditingLabel();
    showStatus("Added a group bus - route tracks into it from their mixer strip");
}

void MainComponent::addGuitarTrack()
{
    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    history_.edit("Add guitar track", [](model::Song& s)
    {
        const auto name = "Guitar " + juce::String((int) s.tracks.size() + 1);
        const int  id   = model::addTrack(s, model::TrackType::Guitar, name.toStdString()).id;
        model::Clip clip;
        clip.type                = model::ClipType::Instrument;
        clip.lengthBeats         = 4.0;
        clip.pattern.lengthBeats = 4.0;
        model::addClip(s, id, clip);
    });

    selectedTrackIndex_ = trackCount() - 1;
    selectedClipIndex_  = 0;
    syncEngineTracks();
    engine_.setArmedTrack(selectedTrackIndex_);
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
    updateMixerStrips();
    updateEditingLabel();
}

/** Same as addTrack(), but a Piano-type track (see model::PianoSettings). */
void MainComponent::addPianoTrack()
{
    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    history_.edit("Add piano track", [](model::Song& s)
    {
        const auto name = "Piano " + juce::String((int) s.tracks.size() + 1);
        const int  id   = model::addTrack(s, model::TrackType::Piano, name.toStdString()).id;
        model::Clip clip;
        clip.type                = model::ClipType::Instrument;
        clip.lengthBeats         = 4.0;
        clip.pattern.lengthBeats = 4.0;
        model::addClip(s, id, clip);
    });

    selectedTrackIndex_ = trackCount() - 1;
    selectedClipIndex_  = 0;
    syncEngineTracks();
    engine_.setArmedTrack(selectedTrackIndex_);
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
    updateMixerStrips();
    updateEditingLabel();
}

/** Same as addTrack(), but a Theremin-type track (see model::ThereminSettings). */
void MainComponent::addThereminTrack()
{
    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    history_.edit("Add theremin track", [](model::Song& s)
    {
        const auto name = "Theremin " + juce::String((int) s.tracks.size() + 1);
        const int  id   = model::addTrack(s, model::TrackType::Theremin, name.toStdString()).id;
        model::Clip clip;
        clip.type                = model::ClipType::Instrument;
        clip.lengthBeats         = 4.0;
        clip.pattern.lengthBeats = 4.0;
        model::addClip(s, id, clip);
    });

    selectedTrackIndex_ = trackCount() - 1;
    selectedClipIndex_  = 0;
    syncEngineTracks();
    engine_.setArmedTrack(selectedTrackIndex_);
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
    updateMixerStrips();
    updateEditingLabel();
}

/** Same as addTrack(), but a Sampler-type track (see model::SamplerSettings). */
void MainComponent::addSamplerTrack()
{
    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    history_.edit("Add sampler track", [](model::Song& s)
    {
        const auto name = "Sampler " + juce::String((int) s.tracks.size() + 1);
        const int  id   = model::addTrack(s, model::TrackType::Sampler, name.toStdString()).id;
        model::Clip clip;
        clip.type                = model::ClipType::Instrument;
        clip.lengthBeats         = 4.0;
        clip.pattern.lengthBeats = 4.0;
        model::addClip(s, id, clip);
    });

    selectedTrackIndex_ = trackCount() - 1;
    selectedClipIndex_  = 0;
    syncEngineTracks();
    engine_.setArmedTrack(selectedTrackIndex_);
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
    updateMixerStrips();
    updateEditingLabel();
}

/** Shows the fretboard for the selected track, or a placeholder if it isn't a
    Guitar track — the same gating the Synth and Drums panes use. */
void MainComponent::refreshFretboardForSelected()
{
    const bool isGuitar = selectedTrackIndex_ >= 0 && selectedTrackIndex_ < trackCount()
                        && history_.current().tracks[(size_t) selectedTrackIndex_].type == model::TrackType::Guitar;

    if (isGuitar)
    {
        const auto& track = history_.current().tracks[(size_t) selectedTrackIndex_];
        fretboard_.setSettings(track.guitarSettings);
        fretboard_.setTrackInfo(track.name, track.colour);
    }
    else
        fretboard_.setNoGuitarTrackSelected();
}

/** Live tweak from the fretboard — document in place, then the engine, same
    as the mixer faders and the Synth pane. Tuning goes through the same path,
    since retuning a string is just another parameter to the model. */
void MainComponent::setTrackGuitarSettings(const model::GuitarSettings& settings)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    const int index = selectedTrackIndex_;
    history_.mutableCurrent().tracks[(size_t) index].guitarSettings = settings;

    engine_.setTrackGuitarSettings(index, settings);
    engine_.setTrackGuitarTuning(index, settings.tuning);
}

/** Shows the piano pane for the selected track, or a placeholder if it isn't a
    Piano track. */
void MainComponent::refreshPianoPaneForSelected()
{
    const bool isPiano = selectedTrackIndex_ >= 0 && selectedTrackIndex_ < trackCount()
                       && history_.current().tracks[(size_t) selectedTrackIndex_].type == model::TrackType::Piano;

    if (! isPiano)
    {
        pianoPane_.setNoPianoTrackSelected();
        return;
    }

    const auto& track = history_.current().tracks[(size_t) selectedTrackIndex_];
    pianoPane_.setSettings(track.pianoSettings);
    pianoPane_.setTrackInfo(track.name, track.colour);
}

/** Live tweak from the piano pane — see setTrackGuitarSettings. */
void MainComponent::setTrackPianoSettings(const model::PianoSettings& settings)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    history_.mutableCurrent().tracks[(size_t) selectedTrackIndex_].pianoSettings = settings;
    engine_.setTrackPianoSettings(selectedTrackIndex_, settings);
}

/** Shows the theremin pane for the selected track, or a placeholder if it isn't a
    Theremin track. */
void MainComponent::refreshThereminPaneForSelected()
{
    const bool isTheremin = selectedTrackIndex_ >= 0 && selectedTrackIndex_ < trackCount()
                       && history_.current().tracks[(size_t) selectedTrackIndex_].type == model::TrackType::Theremin;

    if (! isTheremin)
    {
        thereminPane_.setNoThereminTrackSelected();
        return;
    }

    const auto& track = history_.current().tracks[(size_t) selectedTrackIndex_];
    thereminPane_.setSettings(track.thereminSettings);
    thereminPane_.setTrackInfo(track.name, track.colour);
}

/** Shows the sampler pane for the selected track, or a placeholder if it isn't a
    Sampler track. */
void MainComponent::refreshSamplerPaneForSelected()
{
    const bool isSampler = selectedTrackIndex_ >= 0 && selectedTrackIndex_ < trackCount()
                        && history_.current().tracks[(size_t) selectedTrackIndex_].type == model::TrackType::Sampler;

    if (! isSampler)
    {
        samplerPane_.setNoSamplerTrackSelected();
        return;
    }

    const auto& track = history_.current().tracks[(size_t) selectedTrackIndex_];
    samplerPane_.setSettings(track.samplerSettings);
    samplerPane_.setTrackInfo(track.name, track.colour);
    showSamplerStatus();
}

/** Instruments are read in the background, so this is asked on the timer. */
void MainComponent::showSamplerStatus()
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount()
        || history_.current().tracks[(size_t) selectedTrackIndex_].type != model::TrackType::Sampler)
        return;

    using State       = engine::SampledInstrument::State;
    const auto status = engine_.trackSamplerStatus(selectedTrackIndex_);
    if (! status)
        samplerPane_.setStatus("No instrument yet. Load an SFZ or SF2 file, or a single recording", false);
    else if (status->state == State::Loading)
        samplerPane_.setStatus("Loading...", false);
    else if (status->state == State::Failed)
        samplerPane_.setStatus(status->problem.isEmpty() ? juce::String("It couldn't be read") : status->problem, true);
    else
    {
        samplerPane_.setPresets(status->instrument->presets, status->instrument->preset);
        samplerPane_.setStatus(juce::String(status->recordings) + (status->recordings == 1 ? " zone" : " zones")
                                   + (status->problem.isEmpty() ? juce::String() : ". " + status->problem),
                               status->problem.isNotEmpty());
    }
}

/** Live tweak from the sampler pane — see setTrackGuitarSettings. */
void MainComponent::setTrackSamplerSettings(const model::SamplerSettings& settings)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    history_.mutableCurrent().tracks[(size_t) selectedTrackIndex_].samplerSettings = settings;
    engine_.setTrackSamplerSettings(selectedTrackIndex_, settings);
}

void MainComponent::chooseSamplerFile()
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    const auto& track   = history_.current().tracks[(size_t) selectedTrackIndex_];
    const int   trackId = track.id;
    const auto  current = juce::String::fromUTF8(track.samplerSettings.file.c_str());
    const auto  startIn = juce::File::isAbsolutePath(current) ? juce::File(current).getParentDirectory()
                                                              : juce::File(settings_.getValue("samplerFolder"));

    chooser_ = std::make_unique<juce::FileChooser>("Load an instrument", startIn, "*.sfz;*.sf2;*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this, trackId](const juce::FileChooser& chosen)
    {
        if (chosen.getResult() != juce::File())
            setSamplerFile(trackId, chosen.getResult());
    });
}

void MainComponent::setSamplerFile(int trackId, const juce::File& file)
{
    settings_.setValue("samplerFolder", file.getParentDirectory().getFullPathName());

    history_.edit("Load " + file.getFileName().toStdString(), [trackId, path = file.getFullPathName().toStdString()](model::Song& s)
    {
        if (auto* track = model::findTrack(s, trackId))
        {
            track->samplerSettings.file   = path;
            track->samplerSettings.preset = -1;
        }
    });
    syncEngineTracks();

    // The same file again, after putting right whatever was wrong with it.
    for (int i = 0; i < trackCount(); ++i)
        if (history_.current().tracks[(size_t) i].id == trackId)
            engine_.retryTrackInstrumentFile(i);
    refreshSamplerPaneForSelected();
}

/** Live tweak from the theremin pane — see setTrackGuitarSettings. */
void MainComponent::setTrackThereminSettings(const model::ThereminSettings& settings)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    history_.mutableCurrent().tracks[(size_t) selectedTrackIndex_].thereminSettings = settings;
    engine_.setTrackThereminSettings(selectedTrackIndex_, settings);
}

/** Assigns @p file to pad @p padIndex of the currently selected track's drum
    kit (called from the drum-kit editor's Sound... menu or a file dropped
    onto one of its rows). A real document edit, so it goes through history_
    like any other content change. */
void MainComponent::assignDrumSample(int padIndex, const juce::File& file)
{
    editDrumPadSound(padIndex, {}, file.getFullPathName().toStdString());
}

/** The same with one of the built-in sounds, from any kit. */
void MainComponent::assignDrumSound(int padIndex, const std::string& id)
{
    editDrumPadSound(padIndex, id, {});
}

void MainComponent::editDrumPadSound(int padIndex, const std::string& sound, const std::string& samplePath)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    const int trackIdx = selectedTrackIndex_;

    history_.edit("Assign drum sample", [trackIdx, padIndex, sound, samplePath](model::Song& s)
    {
        if (trackIdx < 0 || trackIdx >= (int) s.tracks.size())
            return;
        auto& pads = s.tracks[(size_t) trackIdx].drumKit.pads;
        if (padIndex >= 0 && padIndex < (int) pads.size())
        {
            pads[(size_t) padIndex].samplePath = samplePath; // one replaces the other
            pads[(size_t) padIndex].sound      = sound;
        }
    });

    syncEngineTracks();
    refreshPianoRollForSelected();
    refreshSynthEditorForSelected();
    refreshDrumsPaneForSelected(); // redraws the pad's row with its new sample name
}

/** Deletes the selected track and everything on it. Undo covers it, as with
    clips — but the last track isn't deletable, because a song with no tracks
    has no pane that can do anything and no obvious way back. */
void MainComponent::deleteSelectedTrack()
{
    deleteTrackAt(selectedTrackIndex_);
}

/** Deletes one track by index, which is not necessarily the selected one —
    the gear menu acts on the track whose gear was clicked.

    That is why the selection is fixed up through selectionAfterTrackRemoved
    rather than merely clamped: removing a track above the selected one shifts
    it down, and getting that wrong doesn't crash, it quietly leaves a
    different track selected than the one that was highlighted, so the next
    edit lands somewhere the user didn't mean. */
void MainComponent::deleteTrackAt(int trackIndex)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
    {
        showError("No track to delete");
        return;
    }

    if (song.tracks.size() <= 1)
    {
        showError("The last track can't be deleted");
        return;
    }

    const auto& track   = song.tracks[(size_t) trackIndex];
    const int   trackId = track.id;

    // Copied before the edit: committing one move-assigns the document, which
    // leaves any reference into the old one dangling.
    const auto name = track.name.empty() ? ("track " + juce::String(trackIndex + 1))
                                         : ("\"" + juce::String(track.name) + "\"");

    capturePluginSettings();
    history_.edit("Delete track", [trackId](model::Song& s) { model::removeTrack(s, trackId); });

    selectTrackAndRefreshAll(selectionAfterTrackRemoved(selectedTrackIndex_, trackIndex,
                                                        trackCount()));

    // Deleting is reachable by an unmodified key and by one menu click, so it
    // can be hit by accident. Saying what went and that undo will bring it
    // back is the difference between a recoverable slip and a mystery.
    showStatus("Deleted " + name + " - undo to bring it back");
}

/** Renames the selected track. Track names are the only label distinguishing
    one strip, row or tab from the next, and until now they were whatever the
    Add button happened to generate. */
void MainComponent::renameSelectedTrack()
{
    renameTrackAt(selectedTrackIndex_);
}

/** Copies a track and everything on it, putting the copy directly after it.

    The point of duplicating a track here is a second copy of a part to loop
    against the first, so the copy has to be complete — clips, instrument
    settings, effect chain and all — and it has to be genuinely separate,
    which is what model::duplicateTrack's reissuing of every id gives. */
void MainComponent::duplicateTrackAt(int trackIndex)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
    {
        showError("No track to duplicate");
        return;
    }

    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    const auto sourceName = juce::String(song.tracks[(size_t) trackIndex].name);

    capturePluginSettings();
    history_.edit("Duplicate track", [trackIndex](model::Song& s)
    {
        model::duplicateTrack(s, trackIndex);
    });

    selectTrackAndRefreshAll(trackIndex + 1); // the copy, so it can be worked on straight away
    showStatus("Duplicated " + (sourceName.isEmpty() ? juce::String("track") : "\"" + sourceName + "\""));
}

/** Copies the selected track for later pasting. Deliberately its own
    clipboard rather than sharing the clip one: pasting a track when a clip
    was copied, or the reverse, is the kind of guess that loses work. */
void MainComponent::copyTrack()
{
    const auto& song = history_.current();
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) song.tracks.size())
    {
        showError("No track selected");
        return;
    }

    const auto& track = song.tracks[(size_t) selectedTrackIndex_];
    trackClipboard_   = track;

    showStatus("Copied " + (track.name.empty() ? juce::String("track")
                                               : "\"" + juce::String(track.name) + "\""));
}

void MainComponent::pasteTrack()
{
    if (! trackClipboard_.has_value())
    {
        showError("No track copied");
        return;
    }

    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    const auto copied = *trackClipboard_;

    // appendTrackCopy reissues every id, so pasting the same buffer twice
    // gives two genuinely separate tracks rather than two the app can't tell
    // apart.
    history_.edit("Paste track", [&copied](model::Song& s) { model::appendTrackCopy(s, copied); });

    selectTrackAndRefreshAll(trackCount() - 1);
    showStatus("Pasted " + (copied.name.empty() ? juce::String("track")
                                                : "\"" + juce::String(copied.name) + "\""));
}

/** The per-track settings menu, opened from the gear in the tracks pane. */
void MainComponent::showTrackSettingsMenu(int trackIndex)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;

    const auto& track = song.tracks[(size_t) trackIndex];

    juce::PopupMenu colours;
    for (int i = 0; i < kNumTrackColours; ++i)
    {
        const auto& option = kTrackColours[i];
        const bool  chosen = (track.colour == option.argb);

        // Ticked rather than swatched: PopupMenu has no colour-chip item, and
        // a tick at least says which one is in force.
        colours.addItem(kFirstColourMenuId + i, option.name, true, chosen);
    }

    // Audio isn't offered here: it's a different authoring mode (a file-backed
    // clip, not a MIDI pattern) rather than another instrument the same clip
    // content could play through, so it doesn't belong in a "change which
    // instrument plays these notes" picker the way the others do.
    struct TypeOption { model::TrackType type; const char* name; };
    static constexpr TypeOption kTypeOptions[] = {
        { model::TrackType::Instrument, "Instrument (Synth)" },
        { model::TrackType::Drum,       "Drum Kit" },
        { model::TrackType::Guitar,     "Guitar" },
        { model::TrackType::Piano,      "Piano" },
        { model::TrackType::Theremin,   "Theremin" },
        { model::TrackType::Sampler,    "Sampler" },
    };
    juce::PopupMenu instrumentTypes;
    for (const auto& option : kTypeOptions)
        instrumentTypes.addItem(kFirstTrackTypeMenuId + (int) option.type, option.name,
                                true, track.type == option.type);

    juce::PopupMenu menu;
    menu.addSectionHeader(track.name.empty() ? ("Track " + juce::String(trackIndex + 1))
                                             : juce::String(track.name));
    menu.addSubMenu("Colour", colours);
    menu.addSubMenu("Instrument Type", instrumentTypes);
    menu.addItem(1, "Rename...");
    menu.addSeparator();

    // Greyed rather than absent when it's the last track: an item that isn't
    // there reads as a missing feature, where a disabled one says the rule.
    menu.addItem(2, "Delete Track", song.tracks.size() > 1);

    juce::Component::SafePointer<MainComponent> self(this);
    menu.showMenuAsync(juce::PopupMenu::Options(), [self, trackIndex](int result)
    {
        if (self == nullptr || result == 0)
            return;

        if (result == 1)
        {
            self->renameTrackAt(trackIndex);
            return;
        }

        if (result == 2)
        {
            self->deleteTrackAt(trackIndex);
            return;
        }

        if (const int index = result - kFirstColourMenuId; index >= 0 && index < kNumTrackColours)
        {
            self->setTrackColour(trackIndex, kTrackColours[index].argb);
            return;
        }

        if (result >= kFirstTrackTypeMenuId)
            self->setTrackType(trackIndex, (model::TrackType) (result - kFirstTrackTypeMenuId));
    });
}

/** Colour is document state, so it's an undoable edit rather than a live
    tweak — unlike mute, which is a performance control you flip while
    listening and would not want filling the undo stack. */
void MainComponent::setTrackColour(int trackIndex, unsigned int argb)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;

    const int trackId = song.tracks[(size_t) trackIndex].id;

    history_.edit("Recolour track", [trackId, argb](model::Song& s)
    {
        if (auto* track = model::findTrack(s, trackId))
            track->colour = argb;
    });

    arrangementView_.setSong(history_.current());
    updateMixerStrips();
}

/** Changes which instrument a track's MIDI clips play through — Instrument
    (synth), Drum Kit, Guitar, Piano, Theremin, or Sampler. A track's clips already hold the same thing
    regardless of type (a Pattern of notes; see model::Clip) and every
    per-type settings struct (drumKit, guitarSettings, and so on) is kept regardless of
    which type is active, the same "don't lose the others" trade EffectSlot
    already makes for its built-in-vs-plugin choice — so switching type never
    loses anything and is fully reversible.

    The one first-use gap: a track that has never been a Drum track has an
    empty drumKit.pads (see Track.h), which would route its notes to a
    kit with nothing assigned to any pad — silence, not an error, but not
    useful either. Populated with the same starting kit a brand-new Drum
    track gets, and only if it's still empty, so flipping back and forth
    doesn't clobber pads someone already assigned. */
void MainComponent::setTrackType(int trackIndex, model::TrackType newType)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;

    const int trackId = song.tracks[(size_t) trackIndex].id;

    // Computed outside the edit lambda: it's a const member function (needs
    // access to factoryDrumKitDirectory()), which a history_.edit lambda
    // capturing only plain values can't reach. Matches Add Drum and the
    // starter song, which both already use this over the bare
    // model::makeDefaultDrumKit() for exactly this reason — its pads come
    // with real synthesized samples already assigned, so a track switched
    // to Drum Kit is audible immediately instead of silent until someone
    // manually loads four samples.
    const model::DrumKit factoryKit = defaultDrumKitWithFactorySamples();

    history_.edit("Change instrument type", [trackId, newType, factoryKit](model::Song& s)
    {
        auto* track = model::findTrack(s, trackId);
        if (track == nullptr)
            return;

        track->type = newType;
        if (newType == model::TrackType::Drum && track->drumKit.pads.empty())
            track->drumKit = factoryKit;
    });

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
    updateMixerStrips();
    updateEditingLabel();
}

/** One-click tone templates: overwrites the selected Guitar track's
    GuitarSettings and effect chain with the hand-tuned values for @p tone
    (see model::presetForGuitarTone, which is what actually knows them). One
    undo step, same shape as applyPreset/setTrackType. */
void MainComponent::applyGuitarTone(engine::GuitarTone tone)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;
    if (history_.current().tracks[(size_t) selectedTrackIndex_].type != model::TrackType::Guitar)
        return;

    const int trackIndex = selectedTrackIndex_;
    const auto preset     = model::presetForGuitarTone(tone);
    capturePluginSettings();
    history_.edit(std::string(engine::guitarToneName(tone)) + " Tone", [trackIndex, preset](model::Song& s)
    {
        auto& track = s.tracks[(size_t) trackIndex];
        track.guitarSettings = preset.guitar;
        track.effectChain    = preset.effectChain;
    });

    syncEngineTracks();
    refreshEffectChainForSelected();
    refreshFretboardForSelected();
    refreshPianoPaneForSelected();
    refreshThereminPaneForSelected();
    refreshSamplerPaneForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    updateMixerStrips();
    updateEditingLabel();
}

/** One-click piano tones — see applyGuitarTone. */
void MainComponent::applyPianoTone(engine::PianoTone tone)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;
    if (history_.current().tracks[(size_t) selectedTrackIndex_].type != model::TrackType::Piano)
        return;

    const int  trackIndex = selectedTrackIndex_;
    const auto preset     = model::presetForPianoTone(tone);
    capturePluginSettings();
    history_.edit(std::string(engine::pianoToneName(tone)) + " Tone", [trackIndex, preset](model::Song& s)
    {
        auto& track = s.tracks[(size_t) trackIndex];
        track.pianoSettings = preset.piano;
        track.effectChain   = preset.effectChain;
    });

    syncEngineTracks();
    refreshEffectChainForSelected();
    refreshPianoPaneForSelected();
    refreshThereminPaneForSelected();
    refreshSamplerPaneForSelected();
    refreshAutomationPaneForSelected();
    updateMixerStrips();
    updateEditingLabel();
}

/** One-click synth tone templates: overwrites the selected Instrument
    track's SynthSettings and effect chain with the hand-tuned values for
    @p tone (see model::presetForSynthTone). Same body as applyPreset's, but
    read from an in-memory table instead of a file — so unlike a saved
    preset there's nothing to fail to load, and nothing to report. */
void MainComponent::applySynthTone(engine::SynthTone tone)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;
    if (history_.current().tracks[(size_t) selectedTrackIndex_].type != model::TrackType::Instrument)
        return;

    const int  trackIndex = selectedTrackIndex_;
    const auto preset     = model::presetForSynthTone(tone);
    capturePluginSettings();
    history_.edit(preset.name + " Tone", [trackIndex, preset](model::Song& s)
    {
        auto& track = s.tracks[(size_t) trackIndex];
        track.synthSettings = preset.synth;
        track.effectChain   = preset.effectChain;
    });

    syncEngineTracks();
    refreshSynthEditorForSelected();
    refreshEffectChainForSelected();
    updateMixerStrips();
    updateEditingLabel();
    showStatus("Applied synth tone: " + juce::String(preset.name));
}

/** One-click drum kit styles: replaces the selected Drum track's whole kit
    with the samples and per-pad mix for @p style (see
    engine::padsForDrumKitStyle). Every style keeps the same note
    numbers and labels on purpose — clips store raw note numbers, and
    generateDrumLoop looks pads up by label, so a kit that renumbered its
    pads would silently orphan every note already written against it. */
void MainComponent::applyDrumKitStyle(engine::DrumKitStyle style)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;
    if (history_.current().tracks[(size_t) selectedTrackIndex_].type != model::TrackType::Drum)
        return;

    const int  trackIndex = selectedTrackIndex_;
    const auto kit        = kitForDrumKitStyle(style);

    history_.edit(std::string(engine::drumKitStyleName(style)) + " Kit",
        [trackIndex, kit](model::Song& s)
        {
            s.tracks[(size_t) trackIndex].drumKit = kit;
        });

    syncEngineTracks();
    // The piano roll builds its drum rows from drumKit.pads, so it would
    // otherwise keep drawing the old kit's labels.
    refreshPianoRollForSelected();
    refreshDrumsPaneForSelected();
    refreshEffectChainForSelected();
    updateMixerStrips();
    showStatus("Applied drum kit: " + juce::String(engine::drumKitStyleName(style)));
}

void MainComponent::renameTrackAt(int trackIndex)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;

    const auto& track   = song.tracks[(size_t) trackIndex];
    const int   trackId = track.id;

    auto* window = new juce::AlertWindow("Rename Track", {}, juce::MessageBoxIconType::NoIcon, this);
    window->addTextEditor("name", juce::String(track.name), "Name:");
    window->addButton("Rename", 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

    window->enterModalState(true,
        juce::ModalCallbackFunction::create(
            [self = juce::Component::SafePointer<MainComponent>(this), window, trackId](int result)
            {
                if (self == nullptr || result != 1)
                    return;

                const auto name = window->getTextEditorContents("name").trim();
                if (name.isEmpty())
                    return; // an unnamed track is worse than the generated name

                self->history_.edit("Rename track", [trackId, name](model::Song& s)
                {
                    model::renameTrack(s, trackId, name.toStdString());
                });

                self->syncEngineTracks();
                self->updateMixerStrips();
                self->refreshSessionView();
                self->arrangementView_.setSong(self->history_.current());
                self->updateEditingLabel();
            }),
        true);
}

/** The selected track's index if it's a Drum track, or -1 — the one check
    every drum-kit edit below needs before touching the document. */
int MainComponent::selectedDrumTrackIndex() const
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return -1;
    return history_.current().tracks[(size_t) selectedTrackIndex_].type == model::TrackType::Drum
               ? selectedTrackIndex_ : -1;
}

/** Live tweak of one pad's mute/solo/gain/pan/pitch — updates the document in
    place (not a separate undo step), same as a mixer fader. Deliberately does
    not rebuild the kit editor's rows: they hold the very slider being dragged
    (see DrumKitEditor::setPads); only the step grid, which dims muted pads,
    needs refreshing. */
void MainComponent::setDrumPadMix(int padIndex, const model::DrumPad& pad)
{
    const int trackIndex = selectedDrumTrackIndex();
    if (trackIndex < 0)
        return;

    auto& pads = history_.mutableCurrent().tracks[(size_t) trackIndex].drumKit.pads;
    if (padIndex < 0 || padIndex >= (int) pads.size())
        return;

    pads[(size_t) padIndex] = pad;
    syncEngineTracks(); // rebuilds this track's pad map with the new mix settings
    drumsPane_.refreshPadsForMixChange(pads);
}

/** Adds a pad to the selected kit, on the next free MIDI note above the
    highest one it already uses — a structural edit, so it goes through
    history_ like adding a track or clip. */
void MainComponent::addDrumPad()
{
    const int trackIndex = selectedDrumTrackIndex();
    if (trackIndex < 0)
        return;

    history_.edit("Add drum pad", [trackIndex](model::Song& s)
    {
        auto& pads = s.tracks[(size_t) trackIndex].drumKit.pads;

        int highestNote = 35; // one below the usual GM kick, so an empty kit starts at 36
        for (const auto& pad : pads)
            highestNote = juce::jmax(highestNote, pad.noteNumber);

        model::DrumPad pad;
        pad.noteNumber = juce::jmin(127, highestNote + 1);
        pad.label      = "Pad " + std::to_string(pads.size() + 1);
        pads.push_back(pad);
    });

    syncEngineTracks();
    refreshPianoRollForSelected();
    refreshDrumsPaneForSelected();
    refreshEffectChainForSelected();
    refreshFretboardForSelected();
    refreshPianoPaneForSelected();
    refreshThereminPaneForSelected();
    refreshSamplerPaneForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    refreshSessionView();
}

/** Removes a pad, along with any notes that triggered it — leaving orphaned
    hits behind would show up as a silent row nothing can play. Never removes
    the last pad (the editor's Remove button is disabled at one pad). */
void MainComponent::removeDrumPad(int padIndex)
{
    const int trackIndex = selectedDrumTrackIndex();
    if (trackIndex < 0)
        return;

    history_.edit("Remove drum pad", [trackIndex, padIndex](model::Song& s)
    {
        auto& track = s.tracks[(size_t) trackIndex];
        auto& pads  = track.drumKit.pads;
        if (padIndex < 0 || padIndex >= (int) pads.size() || pads.size() <= 1)
            return;

        const int removedNote = pads[(size_t) padIndex].noteNumber;
        pads.erase(pads.begin() + padIndex);

        for (auto& clip : track.clips)
        {
            auto& notes = clip.pattern.notes;
            notes.erase(std::remove_if(notes.begin(), notes.end(),
                                       [removedNote](const engine::Note& n) { return n.noteNumber == removedNote; }),
                        notes.end());
        }
    });

    syncEngineTracks();
    refreshPianoRollForSelected();
    refreshDrumsPaneForSelected();
    refreshEffectChainForSelected();
    refreshFretboardForSelected();
    refreshPianoPaneForSelected();
    refreshThereminPaneForSelected();
    refreshSamplerPaneForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    refreshSessionView();

    // More destructive than the row disappearing suggests: every hit that
    // played this pad, on every clip on the track, went with it.
    showStatus("Removed pad - undo to bring it back");
}

/** Shows the Synth pane's controls for the selected track's timbre, or a
    placeholder if it's not an Instrument track (Drum/Audio tracks have no
    synth to edit) — the same is-it-this-track-type gating
    refreshPianoRollForSelected already does for the drum-kit editor. */
void MainComponent::refreshSynthEditorForSelected()
{
    const bool isInstrument = selectedTrackIndex_ >= 0 && selectedTrackIndex_ < trackCount()
                            && history_.current().tracks[(size_t) selectedTrackIndex_].type == model::TrackType::Instrument;

    if (isInstrument && history_.current().tracks[(size_t) selectedTrackIndex_].hasPluginInstrument())
    {
        synthEditor_.setNoTrackSelected("A plugin plays this track - open it from the Track FX pane");
    }
    else if (isInstrument)
    {
        const auto& track = history_.current().tracks[(size_t) selectedTrackIndex_];
        synthEditor_.setSettings(track.synthSettings);
        synthEditor_.setTrackInfo(track.name, track.colour);
    }
    else
        synthEditor_.setNoTrackSelected();
}

/** Live tweak from the Synth pane (a knob turn) — updates the current
    document in place, same non-undoable-per-notch pattern as setTrackGain,
    and mirrors it into the engine. */
void MainComponent::setTrackSynthSettings(const model::SynthSettings& settings)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    history_.mutableCurrent().tracks[(size_t) selectedTrackIndex_].synthSettings = settings;

    const int index = selectedTrackIndex_;
    engine_.setTrackSynthWaveform(index, settings.waveform);
    engine_.setTrackSynthAttackMs(index, settings.attackMs);
    engine_.setTrackSynthDecayMs(index, settings.decayMs);
    engine_.setTrackSynthSustain(index, settings.sustain);
    engine_.setTrackSynthReleaseMs(index, settings.releaseMs);
    engine_.setTrackSynthFilterEnabled(index, settings.filterEnabled);
    engine_.setTrackSynthFilterMode(index, settings.filterMode);
    engine_.setTrackSynthFilterCutoff(index, settings.filterCutoff);
    engine_.setTrackSynthFilterResonance(index, settings.filterResonance);
    engine_.setTrackSynthGainDb(index, settings.gainDb);
    engine_.setTrackSynthFilterEnvAmount(index, settings.filterEnvAmount);
    engine_.setTrackSynthFilterEnvAttackMs(index, settings.filterEnvAttackMs);
    engine_.setTrackSynthFilterEnvDecayMs(index, settings.filterEnvDecayMs);
    engine_.setTrackSynthFilterEnvSustain(index, settings.filterEnvSustain);
    engine_.setTrackSynthFilterEnvReleaseMs(index, settings.filterEnvReleaseMs);
    engine_.setTrackSynthSubOscEnabled(index, settings.subOscEnabled);
    engine_.setTrackSynthSubOscLevel(index, settings.subOscLevel);
    engine_.setTrackSynthUnisonVoices(index, settings.unisonVoices);
    engine_.setTrackSynthUnisonDetuneCents(index, settings.unisonDetuneCents);
    engine_.setTrackSynthCharacter(index, settings.unisonWidth, settings.analog, settings.filterKeyTrack, settings.filterSteep);
    engine_.setTrackSynthMovement(index, movementOf(settings));
    engine_.setTrackSynthSources(index, sourcesOf(settings));
}

/** Briefly sounds @p noteNumber through whichever track is currently armed —
    the same live-MIDI path the on-screen keyboard already uses (see
    InstrumentTrack::render's receivesLiveMidi routing), so it plays through
    that track's actual instrument: the synth pitch for an Instrument track,
    or the matching pad's sample for a Drum track. Fired when clicking to add
    a note in the piano roll, so pitches (or pads) can be found by ear. */
void MainComponent::previewNote(int noteNumber)
{
    engine_.keyboardState().noteOn(1, noteNumber, 0.8f);

    // Guarded by a SafePointer rather than capturing `this` directly: the
    // note-off fires 150ms later, and quitting the app within that window
    // would otherwise run this lambda against a destroyed MainComponent (and
    // a destroyed engine). A dangling preview is easy to trigger — click a
    // note, close the window — and would crash on the way out.
    juce::Component::SafePointer<MainComponent> safeThis(this);
    juce::Timer::callAfterDelay(150, [safeThis, noteNumber]
    {
        if (auto* self = safeThis.getComponent())
            self->engine_.keyboardState().noteOff(1, noteNumber, 0.8f);
    });
}

} // namespace looper
