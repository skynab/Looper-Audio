// Part of MainComponent: new, open, save, import, crash recovery and missing files.

#include "app/MainComponentShared.h"

#include "app/OfflineRenderJob.h"
#include "engine/MidiFileIO.h"
#include "model/Serialization.h"

#include <cmath>
#include <vector>

namespace looper
{
/** Discards the current document for an empty one, asking first. */
void MainComponent::newProject()
{
    confirmDiscardChanges([this] { createEmptyProject(); });
}

void MainComponent::createEmptyProject()
{
    model::Song song;
    const int id = model::addTrack(song, model::TrackType::Instrument, "Synth 1").id;
    model::Clip clip;
    clip.type                = model::ClipType::Instrument;
    clip.lengthBeats         = 4.0;
    clip.pattern.lengthBeats = 4.0;
    model::addClip(song, id, clip);

    history_.reset(song);
    selectedTrackIndex_ = 0;
    tempoSlider.setValue(song.bpm, juce::dontSendNotification);

    // The whole map, not just the starting tempo: a project that carries tempo
    // changes has to arrive in the engine with them, or it plays back at one
    // tempo while the document says otherwise.
    const auto tempoMap = model::tempoMapFor(song);
    uiTempoMap_.setTempoChanges(tempoMap);
    engine_.setTempoChanges(tempoMap);
    post(Cmd::SetTempo, song.bpm);
    refreshFromModel();
    clipLabel.setText("No clip loaded", juce::dontSendNotification);

    // A brand-new project has nothing worth saving yet, so it starts clean —
    // quitting straight after New shouldn't ask about it.
    projectFile_  = juce::File{};
    savedStateId_ = history_.stateId();
    updateWindowTitle();
}

void MainComponent::chooseFile()
{
    chooser_ = std::make_unique<juce::FileChooser>("Load an audio file", juce::File{},
                                                   audiofiles::wildcards());

    const auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;

    chooser_->launchAsync(flags, [this](const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        if (file != juce::File{})
            previewAudioFile(file);
    });
}

/** Loads a file into the global preview player (not tied to any track) — used
    by the "Preview Audio File..." menu item and by double-clicking a file in
    the file-browser pane.

    Named "Preview" rather than "Import" because that is what it does: the
    file plays once and never becomes a clip. While both menu items said
    "Import Audio", picking this one looked like importing and produced a
    project with nothing in it. */
void MainComponent::previewAudioFile(const juce::File& file)
{
    if (engine_.loadAudioFile(file))
        clipLabel.setText(engine_.loadedClipName()
                              + juce::String::formatted("   (%.2f s)", engine_.loadedClipSeconds()),
                          juce::dontSendNotification);
    else
        showError("Could not load: " + file.getFileName());
}

void MainComponent::importMidiFileDialog()
{
    chooser_ = std::make_unique<juce::FileChooser>("Import MIDI file", juce::File{}, "*.mid;*.midi");
    const auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;

    chooser_->launchAsync(flags, [this](const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        if (file == juce::File{})
            return;

        engine::MidiImportResult result;
        history_.edit("Import MIDI", [this, &file, &result](model::Song& s)
        {
            result = engine::importMidiFile(file, s, engine_.maxTracks());
        });

        if (! result.ok)
        {
            showError(result.tracksLeftOut > 0 ? juce::String("Track limit reached")
                                               : "Could not import: " + file.getFileName());
            return;
        }

        syncEngineTracks();
        arrangementView_.setSong(history_.current());
        updateMixerStrips();
        updateEditingLabel();

        auto msg = "Imported " + juce::String(result.tracksImported) + " track(s) at "
                 + juce::String(history_.current().bpm, 1) + " BPM";
        if (result.tracksLeftOut > 0)
            msg += " (" + juce::String(result.tracksLeftOut) + " more left out: a song can have "
                 + juce::String(engine_.maxTracks()) + " tracks)";
        if (result.extraTempoEventsIgnored > 0)
            msg += " (" + juce::String(result.extraTempoEventsIgnored) + " further tempo change(s) not imported)";
        if (result.tracksWithBendsLimited > 0)
            msg += " (bends limited to 2 semitones on " + juce::String(result.tracksWithBendsLimited) + " track(s))";
        if (result.tracksWithControlsDropped > 0)
            msg += " (bend and volume moves left out on " + juce::String(result.tracksWithControlsDropped)
                 + " track(s) that can't play them)";
        if (! result.drumsWithoutSounds.empty())
        {
            juce::StringArray names;
            for (const auto& name : result.drumsWithoutSounds)
                names.add(name);
            msg += " (load a sample to hear: " + names.joinIntoString(", ") + ")";
        }
        showStatus(msg);
    });
}

void MainComponent::exportMidiFileDialog()
{
    chooser_ = std::make_unique<juce::FileChooser>("Export MIDI file", juce::File{}, "*.mid");
    const auto flags = juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                      | juce::FileBrowserComponent::warnAboutOverwriting;

    chooser_->launchAsync(flags, [this](const juce::FileChooser& fc)
    {
        auto file = fc.getResult();
        if (file == juce::File{})
            return;
        file = file.withFileExtension("mid");

        const bool ok = engine::exportMidiFile(file, history_.current());
        if (ok)
            showStatus("Exported: " + file.getFileName());
        else
            showError("MIDI export failed (no track has any notes)");
    });
}

void MainComponent::setProjectRootFolderDialog()
{
    chooser_ = std::make_unique<juce::FileChooser>("Set project root folder", juce::File{});
    const auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories;

    chooser_->launchAsync(flags, [this](const juce::FileChooser& fc)
    {
        const auto dir = fc.getResult();
        if (dir == juce::File{} || ! dir.isDirectory())
            return;

        const auto path = dir.getFullPathName().toStdString();
        history_.edit("Set project root folder", [path](model::Song& s) { s.projectRootFolder = path; });

        fileBrowser_.setProjectRootFolder(dir);
        showStatus("Project root folder set to: " + dir.getFullPathName());
    });
}

/** One-time fix-up for projects saved while recorded takes were always given
    a flat four beats regardless of how long the take actually ran (see
    finishRecordingIfReady). Re-measures every audio clip against its file and
    corrects any that disagree — see ClipLengthRepair.h for why "disagrees
    with its file" rather than "is exactly four beats" is the right test. */
void MainComponent::repairRecordedClipLengths()
{
    auto probe = [this](const std::string& path) -> double
    {
        const juce::File file(path);
        return file.existsAsFile() ? engine_.probeDurationSeconds(file) : 0.0;
    };

    // A dry run on a copy first, so nothing is added to the undo stack when
    // there is nothing to fix.
    auto        dryRun = history_.current();
    const auto  fixes  = repairAudioClipLengths(dryRun, probe);

    if (fixes.empty())
    {
        showStatus("No recorded clips needed a length fix");
        return;
    }

    history_.edit("Repair recorded clip lengths", [probe](model::Song& s)
    {
        repairAudioClipLengths(s, probe);
    });

    refreshFromModel();
    showStatus(juce::String((int) fixes.size())
               + (fixes.size() == 1 ? " clip length was fixed" : " clip lengths were fixed"));
}

/** Imports an audio file onto a brand-new Audio track (as its one clip, at
    beat 0), so it actually plays back as part of the mix — unlike "Import
    Audio..." above, which only feeds the disconnected global preview player. */
void MainComponent::importAudioToNewTrack()
{
    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    chooser_ = std::make_unique<juce::FileChooser>("Import audio to a new track", juce::File{},
                                                   audiofiles::wildcards());
    const auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;

    chooser_->launchAsync(flags, [this](const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        if (file != juce::File{})
            importAudioFileAtBeat(file, 0.0);
    });
}

/** Imports a file as an audio clip starting at @p startBeats — the shared
    machinery behind "Import Audio to Track..." (always beat 0, always a new
    track), and dragging a file from the file-browser pane onto the
    arrangement (beat = wherever it was dropped; @p targetTrackIndex = the
    track lane it landed on, or -1 for empty space below the tracks).

    Dropping onto an existing Audio-type track adds a clip there instead of
    creating a new track — the track keeps its single-clip unbounded window
    if it still only has one clip, or gets real per-clip length gating (see
    AudioFilePlayerNode) the moment it has more than one, exactly like
    instrument clips. Any other drop target (empty space, or a non-Audio
    track) creates a brand-new Audio track instead, as it always has. */
void MainComponent::importAudioFileAtBeat(const juce::File& file, double startBeats,
                                          int targetTrackIndex, bool isRecordedTake)
{
    const auto& song = history_.current();
    const bool  addToExistingTrack = targetTrackIndex >= 0 && targetTrackIndex < (int) song.tracks.size()
                                   && song.tracks[(size_t) targetTrackIndex].type == model::TrackType::Audio;

    // Size the clip to the file's real duration rather than a fixed guess —
    // display-only for a track's sole clip (unbounded window regardless), but
    // functionally gates playback the moment a track has more than one clip,
    // so guessing wrong there would audibly truncate the clip.
    const double durationSeconds = engine_.probeDurationSeconds(file);
    if (durationSeconds <= 0.0)
    {
        // The file couldn't be decoded at all — corrupt, truncated, or an
        // unsupported format. Falling through to a fabricated 4-beat clip
        // pointing at a file the engine can't play would create a track (or
        // clip) that just sits there silent with nothing to say why.
        showError("Could not import: " + file.getFileName());
        return;
    }
    const double measured        = engine::beatsForSeconds(durationSeconds, song.bpm);
    const double lengthBeats     = measured > 0.0 ? measured : 4.0;
    const auto   path            = file.getFullPathName().toStdString();

    // Tempo detection, which is what makes a dropped loop actually usable:
    // without it every import plays at whatever tempo it was recorded at,
    // against everything else in the project.
    //
    // Warping is switched on only when the detector is confident *and* the
    // tempo genuinely differs. A low-confidence result is still stored - it
    // costs nothing, and it means "Warp Clip to Project Tempo" is available to
    // accept by hand - but it is not acted on, because a sustained pad that
    // happens to correlate at 91 BPM must not be silently stretched. Either
    // way the status line says what happened, so warping is never a mystery.
    const double projectBpm = model::tempoAtBeat(song, juce::jmax(0.0, startBeats));

    // A recorded take is at the project tempo by definition — it was just
    // played against this project's click. Its tempo is recorded as such
    // (which makes it usable later, e.g. if the project tempo changes) but it
    // is never analysed and never warped on arrival.
    if (isRecordedTake)
    {
        const double takeBpm = projectBpm;

        if (addToExistingTrack)
        {
            int newClipIndex = -1;
            history_.edit("Add audio clip", [targetTrackIndex, &path, startBeats, lengthBeats,
                                             takeBpm, &newClipIndex](model::Song& s)
            {
                auto& track = s.tracks[(size_t) targetTrackIndex];

                model::Clip clip;
                clip.id          = model::allocateId(s);
                clip.type        = model::ClipType::Audio;
                clip.startBeats  = juce::jmax(0.0, startBeats);
                clip.lengthBeats = lengthBeats;
                clip.audioFile   = path;
                clip.sourceBpm   = takeBpm;
                track.clips.push_back(clip);

                newClipIndex = (int) track.clips.size() - 1;
            });

            syncEngineTracks();
            selectTrackAndClip(targetTrackIndex, newClipIndex);
            arrangementView_.setSong(history_.current());
            return;
        }

        if (trackCount() >= engine_.maxTracks())
        {
            showError("Track limit reached");
            return;
        }

        int newTrackIndex = -1;
        history_.edit("Import audio track", [&path, &newTrackIndex, startBeats, lengthBeats,
                                             takeBpm](model::Song& s)
        {
            const auto name = "Audio " + juce::String((int) s.tracks.size() + 1);
            model::addTrack(s, model::TrackType::Audio, name.toStdString());

            model::Clip clip;
            clip.id          = model::allocateId(s);
            clip.type        = model::ClipType::Audio;
            clip.startBeats  = juce::jmax(0.0, startBeats);
            clip.lengthBeats = lengthBeats;
            clip.audioFile   = path;
            clip.sourceBpm   = takeBpm;
            s.tracks.back().clips.push_back(clip);

            newTrackIndex = (int) s.tracks.size() - 1;
        });

        selectTrackAndRefreshAll(newTrackIndex);
        return;
    }

    // Decoding the whole file to analyse it is not instant, and this is
    // reached by a drag-and-drop, where an unexplained pause reads as a hang.
    showBusy("Analysing tempo...");
    const auto estimate = engine_.detectFileTempo(file);

    const bool tempoDiffers = estimate.isUsable() && projectBpm > 0.0
                           && std::abs(estimate.bpm - projectBpm) > 0.5;
    const bool autoWarp     = tempoDiffers && estimate.confidence >= 0.5;

    const double detectedBpm = estimate.isUsable() ? estimate.bpm : 0.0;

    juce::String tempoNote;
    if (autoWarp)
        tempoNote = "  (" + juce::String(detectedBpm, 1) + " BPM, warped to "
                  + juce::String(projectBpm, 1) + ")";
    else if (estimate.isUsable() && tempoDiffers)
        tempoNote = "  (" + juce::String(detectedBpm, 1) + " BPM? - low confidence, not warped)";
    else if (estimate.isUsable())
        tempoNote = "  (" + juce::String(detectedBpm, 1) + " BPM)";

    if (addToExistingTrack)
    {
        int newClipIndex = -1;
        history_.edit("Add audio clip", [targetTrackIndex, &path, startBeats, lengthBeats,
                                         detectedBpm, autoWarp, &newClipIndex](model::Song& s)
        {
            auto& track = s.tracks[(size_t) targetTrackIndex];

            model::Clip clip;
            clip.id          = model::allocateId(s);
            clip.type        = model::ClipType::Audio;
            clip.startBeats  = juce::jmax(0.0, startBeats);
            clip.lengthBeats = lengthBeats;
            clip.audioFile   = path;
            clip.sourceBpm   = detectedBpm;
            clip.warpEnabled = autoWarp;
            track.clips.push_back(clip);

            newClipIndex = (int) track.clips.size() - 1;
        });

        syncEngineTracks();
        selectTrackAndClip(targetTrackIndex, newClipIndex);
        arrangementView_.setSong(history_.current());
        showStatus("Imported: " + file.getFileName() + "  (added clip)" + tempoNote);
        return;
    }

    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    int newTrackIndex = -1;
    history_.edit("Import audio track", [&path, &newTrackIndex, startBeats, lengthBeats,
                                        detectedBpm, autoWarp](model::Song& s)
    {
        const auto name = "Audio " + juce::String((int) s.tracks.size() + 1);
        model::addTrack(s, model::TrackType::Audio, name.toStdString());

        model::Clip clip;
        clip.id          = model::allocateId(s);
        clip.type        = model::ClipType::Audio;
        clip.startBeats  = juce::jmax(0.0, startBeats);
        clip.lengthBeats = lengthBeats;
        clip.audioFile   = path;
        clip.sourceBpm   = detectedBpm;
        clip.warpEnabled = autoWarp;
        s.tracks.back().clips.push_back(clip);

        newTrackIndex = (int) s.tracks.size() - 1;
    });

    selectTrackAndRefreshAll(newTrackIndex);
    showStatus("Imported: " + file.getFileName() + "  (new track)" + tempoNote);
}

/** True while the document differs from what's on disk. Asks the history for
    the identity of the state it's holding rather than tracking a modified
    flag, so undoing back to the saved state reads as saved again — see
    History::stateId. */
bool MainComponent::hasUnsavedChanges() const
{
    return history_.stateId() != savedStateId_;
}

/** Puts the project's name and an unsaved marker in the title bar, which is
    the only place either is visible. Called every timer tick, so it compares
    before setting: DocumentWindow::setName repaints the frame. */
void MainComponent::updateWindowTitle()
{
    const juce::String name = (projectFile_ == juce::File{})
                                  ? juce::String("Untitled")
                                  : projectFile_.getFileNameWithoutExtension();

    const juce::String title = name + (hasUnsavedChanges() ? " *" : "") + " - Looper-Audio";
    if (title == windowTitle_)
        return;

    windowTitle_ = title;
    if (auto* window = findParentComponentOfClass<juce::DocumentWindow>())
        window->setName(title);
}

/** The actual write, shared by Save and Save As. Marks the document clean
    against the state that was written — not whatever it becomes later — so an
    edit made while the file chooser was up still counts as unsaved. */
bool MainComponent::writeProjectTo(const juce::File& file)
{
    capturePluginSettings();

    const auto stateWritten = history_.stateId();
    auto portable = history_.current();
    projectfiles::makePortable(portable, file.getParentDirectory());
    const std::string text = model::serialize(portable);

    if (! file.replaceWithText(juce::String::fromUTF8(text.c_str())))
    {
        showError("Could not save " + file.getFileName());
        return false;
    }

    projectFile_   = file;
    savedStateId_  = stateWritten;
    updateWindowTitle();
    return true;
}

/** Saves over the project's own file, falling back to Save As the first time.
    @p onDone reports whether the document actually reached disk — the
    discard prompt needs to know, since a cancelled save must cancel whatever
    it was clearing the way for. */
void MainComponent::saveProject(std::function<void(bool)> onDone)
{
    if (projectFile_ == juce::File{})
    {
        saveProjectAs(std::move(onDone));
        return;
    }

    const bool saved = writeProjectTo(projectFile_);
    if (onDone)
        onDone(saved);
}

void MainComponent::saveProjectAs(std::function<void(bool)> onDone)
{
    chooser_ = std::make_unique<juce::FileChooser>("Save project", projectFile_, "*.looper");
    const auto flags = juce::FileBrowserComponent::saveMode
                     | juce::FileBrowserComponent::canSelectFiles
                     | juce::FileBrowserComponent::warnAboutOverwriting;

    chooser_->launchAsync(flags, [this, onDone](const juce::FileChooser& fc)
    {
        auto file = fc.getResult();
        if (file == juce::File{})
        {
            if (onDone)
                onDone(false); // dismissed the chooser: nothing was saved
            return;
        }

        const bool saved = writeProjectTo(file.withFileExtension("looper"));
        if (onDone)
            onDone(saved);
    });
}

/** Runs @p onProceed once it's safe to throw the current document away,
    asking first if there's anything to lose. Everything that discards the
    document goes through here — New, Open, and quitting — so there is one
    place the question is asked and one place it can be got wrong.

    Cancel, and a Save the user backs out of, both simply drop @p onProceed:
    the destructive action doesn't happen. */
void MainComponent::confirmDiscardChanges(std::function<void()> onProceed)
{
    capturePluginSettings(); // a change there is something to lose too

    if (! hasUnsavedChanges())
    {
        if (onProceed)
            onProceed();
        return;
    }

    const juce::String name = (projectFile_ == juce::File{})
                                  ? juce::String("this project")
                                  : projectFile_.getFileName();

    juce::NativeMessageBox::showYesNoCancelBox(
        juce::MessageBoxIconType::WarningIcon,
        "Unsaved changes",
        "Save changes to " + name + " before closing it?",
        this,
        juce::ModalCallbackFunction::create([self = juce::Component::SafePointer<MainComponent>(this),
                                             onProceed](int result)
        {
            if (self == nullptr)
                return; // the window went away while the box was up

            if (result == 1) // Yes: save first, and only then go ahead
            {
                self->saveProject([onProceed](bool saved) { if (saved && onProceed) onProceed(); });
            }
            else if (result == 2) // No: discard
            {
                if (onProceed)
                    onProceed();
            }
            // Cancel (0): stay exactly where we are.
        }));
}

void MainComponent::openProject()
{
    confirmDiscardChanges([this] { chooseProjectToOpen(); });
}

void MainComponent::chooseProjectToOpen()
{
    chooser_ = std::make_unique<juce::FileChooser>("Open project", projectFile_, "*.looper");
    const auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;

    chooser_->launchAsync(flags, [this](const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        if (file == juce::File{})
            return;

        model::Song song;
        std::string error;
        if (! model::deserialize(file.loadFileAsString().toStdString(), song, &error))
        {
            showError("Could not open " + file.getFileName() + ": " + error);
            return;
        }

        projectfiles::makeAbsolute(song, file.getParentDirectory());
        showLoadedSong(song);

        projectFile_  = file;
        savedStateId_ = history_.stateId(); // what's on screen is what's on disk
        updateWindowTitle();
    });
}

/** Replaces the document with one read from disk, tempo changes included. */
void MainComponent::showLoadedSong(const model::Song& song)
{
    history_.reset(song);
    selectedTrackIndex_ = 0;

    tempoSlider.setValue(song.bpm, juce::dontSendNotification);
    post(Cmd::SetTempo, song.bpm);
    refreshFromModel();
    pushTempoMap();

    if (trackCount() > engine_.maxTracks())
        showError("Only the first " + juce::String(engine_.maxTracks()) + " of this project's "
                  + juce::String(trackCount()) + " tracks will play");

    // Asked at once: a clip that has gone silent is otherwise first noticed in
    // the finished mix.
    if (! missingFiles_.empty())
        showMissingFiles();
}

/** Brings the document up to date with changes made in plugins' own windows.

    Called before anything that writes the document out, and before any edit that
    rebuilds a chain or moves one to another track, since both take plugins'
    settings from the document. @p onlyIfReported asks only the plugins that have
    said something changed, which is cheap enough for the timer. */
void MainComponent::capturePluginSettings(bool onlyIfReported)
{
    // The render may be rebuilding chains on its own thread. The plugins keep
    // their settings, so the next capture finds them.
    if (offlineRenderInProgress_)
        return;

    std::vector<CapturedPluginSettings> captured;

    const auto& tracks = history_.current().tracks;
    for (size_t t = 0; t < tracks.size(); ++t)
    {
        const auto& chain = tracks[t].effectChain;
        for (size_t s = 0; s < chain.size(); ++s)
        {
            if (chain[s].kind != model::EffectKind::Plugin)
                continue;

            auto* node = engine_.trackPluginNode((int) t, (int) s);
            if (node == nullptr || (onlyIfReported && ! node->settingsMayHaveChanged()))
                continue;

            // One being automated differs from the document just by having been
            // played, so there only what it reports itself counts as a change.
            if (! chain[s].automation.empty() && ! node->settingsMayHaveChanged())
                continue;

            auto state = node->captureSettings(chain[s].plugin.state);
            if (state != chain[s].plugin.state)
                captured.push_back({ (int) t, (int) s, std::move(state) });
        }
    }

    commitPluginSettings(history_, captured);
}

/** Keeps the recovery snapshot in step with the document. Called every timer
    tick; RecoverySchedule decides when there is anything to do. */
void MainComponent::updateRecoverySnapshot()
{
    if (recoveryEnded_)
        return;

    const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    switch (recoverySchedule_.next(history_.stateId(), hasUnsavedChanges(), now))
    {
        case RecoveryAction::None:
            break;

        case RecoveryAction::Write:
            writeRecoverySnapshot();
            break;

        case RecoveryAction::Clear:
            recovery_.clear();
            recoverySchedule_.cleared();
            break;
    }
}

void MainComponent::writeRecoverySnapshot()
{
    recoverySchedule_.writeStarted(history_.stateId(), juce::Time::getMillisecondCounterHiRes() * 0.001);

    recovery_.write({ projectFile_.getFullPathName().toStdString(), model::serialize(history_.current()) },
                    [self = juce::Component::SafePointer<MainComponent>(this)](bool ok)
    {
        if (self == nullptr || ok)
            return;

        self->recoverySchedule_.writeFailed();

        // Once: it is retried every few seconds, and a full disk would
        // otherwise put this up for the rest of the session.
        if (! self->recoveryFailureShown_)
        {
            self->recoveryFailureShown_ = true;
            self->showError("Could not autosave - save your project to keep your changes");
        }
    });
}

void MainComponent::endRecovery()
{
    recoveryEnded_ = true;
    recovery_.clear();
    recovery_.flush();
}

/** Asks about the newest of @p orphans, and then the next if that one is
    deleted. Any not dealt with are offered again at the next launch. */
void MainComponent::offerRecovery(std::vector<RecoveryStore::Orphan> orphans)
{
    if (orphans.empty())
        return;

    const auto&        newest = orphans.front();
    const juce::String path   = juce::String::fromUTF8(newest.snapshot.projectPath.c_str());
    const juce::String name   = path.isEmpty() ? juce::String("an untitled project")
                                               : "\"" + juce::File(path).getFileNameWithoutExtension() + "\"";

    const auto options = juce::MessageBoxOptions()
                             .withIconType(juce::MessageBoxIconType::QuestionIcon)
                             .withTitle("Recover unsaved work?")
                             .withMessage("Looper-Audio closed unexpectedly with unsaved changes to " + name
                                          + ".\n\nThey were last autosaved on "
                                          + newest.taken.toString(true, true, false) + ".")
                             .withButton("Restore")
                             .withButton("Delete")
                             .withButton("Not Now")
                             .withAssociatedComponent(this);

    juce::AlertWindow::showAsync(options,
        [self = juce::Component::SafePointer<MainComponent>(this), orphans](int result) mutable
    {
        if (self == nullptr)
            return;

        // JUCE numbers three buttons 1, 2, 0 — the last being Escape too.
        if (result == 1)
        {
            self->confirmDiscardChanges([self, orphan = orphans.front()]
            {
                if (self != nullptr)
                    self->restoreRecovered(orphan);
            });
        }
        else if (result == 2)
        {
            orphans.front().file.deleteFile();
            orphans.erase(orphans.begin());
            self->offerRecovery(std::move(orphans));
        }
    });
}

void MainComponent::restoreRecovered(const RecoveryStore::Orphan& orphan)
{
    model::Song song;
    std::string error;
    if (! model::deserialize(orphan.snapshot.document, song, &error))
    {
        showError("Could not recover the project: " + juce::String(error));
        return; // left on disk: a newer version may be able to read it
    }

    showLoadedSong(song);

    const juce::String path    = juce::String::fromUTF8(orphan.snapshot.projectPath.c_str());
    const juce::File   project = path.isEmpty() ? juce::File{} : juce::File(path);
    const bool         keeps   = recoveryKeepsProjectFile(project.existsAsFile(),
                                                          project.getLastModificationTime().toMilliseconds(),
                                                          orphan.taken.toMilliseconds());

    projectFile_  = keeps ? project : juce::File{};
    savedStateId_ = 0; // no state has this id, so it reads as unsaved
    updateWindowTitle();

    // Into this session's own snapshot before the old one goes, so there is
    // always a copy on disk.
    recoverySchedule_.writeStarted(history_.stateId(), juce::Time::getMillisecondCounterHiRes() * 0.001);
    recovery_.write({ projectFile_.getFullPathName().toStdString(), orphan.snapshot.document },
                    [self = juce::Component::SafePointer<MainComponent>(this), orphan](bool ok)
    {
        if (ok)
            orphan.file.deleteFile();
        else if (self != nullptr)
            self->recoverySchedule_.writeFailed();
    });

    showStatus(keeps ? "Recovered your unsaved work - save it to keep it"
                     : "Recovered as a new project, because the original was saved more recently");
}

/** Asks what kind of file to write, then where to put it, then writes it.

    Two dialogs in sequence rather than one: the format decides the file
    extension, so the save dialog can't filter correctly until the format is
    known. Asking for the location first would mean either an unfiltered
    chooser or one that lies about what it is about to write.

    This replaced a WAV-only "Bounce" that hardcoded both the extension and
    24-bit depth. */
/** Brings the list up to date with the document and the disk. */
void MainComponent::updateMissingFiles()
{
    missingFiles_ = projectfiles::missingFiles(history_.current());

    std::set<std::string> paths;
    for (const auto& file : missingFiles_)
        paths.insert(file.path);
    arrangementView_.setMissingFiles(std::move(paths));

    if (missingFilesPanel_ != nullptr)
        missingFilesPanel_->setFiles(missingFiles_);
}

void MainComponent::showMissingFiles()
{
    if (missingFilesPanel_ != nullptr)
    {
        missingFilesPanel_->getTopLevelComponent()->toFront(true);
        return;
    }

    auto panel = std::make_unique<MissingFilesPanel>();
    panel->setFiles(missingFiles_);
    panel->onFindInFolder = [this] { searchForMissingFiles(); };
    panel->onLocate       = [this](const std::string& path) { locateMissingFile(path); };
    missingFilesPanel_    = panel.get();

    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(panel.release());
    options.dialogTitle                  = "Missing Files";
    options.dialogBackgroundColour       = getLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId);
    options.componentToCentreAround      = this;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar            = true;
    options.resizable                    = true;
    options.launchAsync();
}

void MainComponent::searchForMissingFiles()
{
    chooser_ = std::make_unique<juce::FileChooser>("Search which folder?", projectFile_ != juce::File{}
                                                       ? projectFile_.getParentDirectory()
                                                       : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory));
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this](const juce::FileChooser& fc)
    {
        const auto folder = fc.getResult();
        if (folder == juce::File{} || fileJob_ != nullptr)
            return;

        std::vector<std::string> wanted;
        for (const auto& file : missingFiles_)
            wanted.push_back(file.path);

        // On a thread of its own: the folder may be a whole disk.
        auto found = std::make_shared<projectfiles::Moves>();
        fileJob_   = app::OfflineRenderJob::launch("Searching " + folder.getFileName(),
            [folder, wanted, found](app::OfflineRenderJob& job)
            {
                job.report(0.0, "Looking for " + juce::String((int) wanted.size()) + " file(s)...");
                *found = projectfiles::findIn(folder, wanted, [&job] { return job.shouldAbort(); });
            },
            [self = juce::Component::SafePointer<MainComponent>(this), found](bool cancelled)
            {
                if (self == nullptr)
                    return;
                self->fileJob_.reset();
                if (! cancelled && found->empty())
                    self->showError("None of them are in that folder, or there is more than one of the same name - "
                                    "locate those one at a time");
                else if (! cancelled)
                    self->relinkFiles(*found);
            });
    });
}

void MainComponent::locateMissingFile(const std::string& path)
{
    const auto name = juce::String::fromUTF8(model::fileNameOf(path).c_str());
    chooser_ = std::make_unique<juce::FileChooser>("Where is " + name + "?",
                                                   (projectFile_ != juce::File{} ? projectFile_.getParentDirectory()
                                                                                 : recordingsDirectory()).getChildFile(name));
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this, path](const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        if (file == juce::File{})
            return;
        if (engine_.probeDurationSeconds(file) <= 0.0)
        {
            showError(file.getFileName() + " isn't an audio file this app can read");
            return;
        }

        std::vector<std::string> missing;
        for (const auto& other : missingFiles_)
            missing.push_back(other.path);
        relinkFiles(projectfiles::alongside(path, file, missing));
    });
}

void MainComponent::relinkFiles(const projectfiles::Moves& moves)
{
    if (moves.empty())
        return;

    history_.edit("Relink files", [&moves](model::Song& s) { projectfiles::applyMoves(s, moves); });
    refreshFromModel(); // which looks again at what is missing

    const int left = (int) missingFiles_.size();
    showStatus("Found " + juce::String((int) moves.size()) + " file(s)"
               + (left > 0 ? ", " + juce::String(left) + " still missing" : juce::String()));
}

/** Copies every file the project uses from elsewhere into a folder beside it,
    and saves it using those: the project's folder is then all there is to move,
    back up or send. The originals are left where they are. */
void MainComponent::collectAllAndSave()
{
    if (fileJob_ != nullptr)
        return;

    if (projectFile_ == juce::File{}) // there is nowhere to collect them to yet
    {
        saveProjectAs([self = juce::Component::SafePointer<MainComponent>(this)](bool saved)
        {
            if (self != nullptr && saved)
                self->collectAllAndSave();
        });
        return;
    }

    updateMissingFiles();
    const auto folder = projectFile_.getParentDirectory();
    const auto into   = folder.getChildFile(projectFile_.getFileNameWithoutExtension() + " Files");
    const auto moves  = projectfiles::planCollection(history_.current(), folder, into);

    const auto stillMissing = [this]
    {
        return missingFiles_.empty() ? juce::String()
                                     : " - " + juce::String((int) missingFiles_.size()) + " missing file(s) left out";
    };

    if (moves.empty())
    {
        if (writeProjectTo(projectFile_))
            showStatus("Saved: every file is already in the project's folder" + stillMissing());
        return;
    }

    auto problem = std::make_shared<juce::String>();
    fileJob_     = app::OfflineRenderJob::launch("Collecting files",
        [moves, problem](app::OfflineRenderJob& job)
        {
            *problem = projectfiles::copyAll(moves, [&](int done, const juce::String& name)
            {
                job.report((double) done / (double) moves.size(), "Copying " + name);
                return ! job.shouldAbort();
            });
        },
        [self = juce::Component::SafePointer<MainComponent>(this), moves, problem, into, stillMissing](bool)
        {
            if (self == nullptr)
                return;
            self->fileJob_.reset();
            if (problem->isNotEmpty())
            {
                self->showError(*problem + " - nothing was collected, and the project is as it was");
                return;
            }

            for (const auto& [from, to] : moves)
                self->engine_.fileCopied(projectfiles::fileAt(from), projectfiles::fileAt(to));
            self->history_.edit("Collect files", [&moves](model::Song& s) { projectfiles::applyMoves(s, moves); });
            self->refreshFromModel();

            if (self->writeProjectTo(self->projectFile_))
                self->showStatus("Saved, with " + juce::String((int) moves.size()) + " file(s) copied to \""
                                 + into.getFileName() + "\"" + stillMissing());
        });
}

} // namespace looper
