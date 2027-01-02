// Part of MainComponent: clips, notes, chords, the session grid and takes.

#include "app/MainComponentShared.h"

#include "engine/DefaultContent.h"
#include "engine/GenerativeLoop.h"
#include "engine/GuitarChords.h"
#include "engine/NoteOps.h"
#include "model/ClipTakes.h"
#include "model/GenrePresets.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <vector>

namespace looper
{
namespace
{
    /** The choices showGenerateLoopDialog's root-note/scale combo boxes
        offer, and what each selected index maps to. Kept together (rather
        than as magic indices scattered through the dialog code) so the
        combo box order and the enum/semitone mapping can't drift apart. */
    constexpr const char* kGenerateLoopRootNoteNames[12] =
        { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    constexpr const char* kGenerateLoopScaleNames[7] =
        { "Major", "Natural Minor", "Major Pentatonic", "Minor Pentatonic", "Dorian", "Mixolydian",
          "Phrygian" };
    constexpr engine::ScaleType kGenerateLoopScaleTypes[7] =
        { engine::ScaleType::Major, engine::ScaleType::NaturalMinor, engine::ScaleType::MajorPentatonic,
          engine::ScaleType::MinorPentatonic, engine::ScaleType::Dorian, engine::ScaleType::Mixolydian,
          engine::ScaleType::Phrygian };

    /** The Genre combo's options, index 0 = "None" (today's exact behaviour:
        Density drives density, no swing, no synth-preset change) followed by
        one entry per engine::Genre. Index 1..N maps to kGenerateLoopGenres
        [index - 1], the same offset-by-one scheme everywhere a combo box has
        a "none of these" option ahead of a fixed enum list. */
    constexpr engine::Genre kGenerateLoopGenres[8] =
        { engine::Genre::House, engine::Genre::Techno, engine::Genre::HipHop,
          engine::Genre::Trap, engine::Genre::Ambient, engine::Genre::LoFi,
          engine::Genre::Synthwave, engine::Genre::Cyberpunk };
}

/** Writes a strummed chord into the open clip at the playhead.

    Real notes at real times, not a "strum" flag: the stagger between strings
    is most of what makes a chord sound like a hand rather than an organ, and
    putting it in the pattern keeps it visible and editable afterwards — the
    same choice §18's swing made, for the same reason. */
/** The selected track, if chords can go on it. Reports why not otherwise:
    every one of these used to be a silent return, which is indistinguishable
    from a broken button. */
const model::Track* MainComponent::guitarTrackForChords()
{
    const auto& song = history_.current();
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) song.tracks.size())
    {
        showError("Select a guitar track first");
        return nullptr;
    }

    const auto& track = song.tracks[(size_t) selectedTrackIndex_];
    if (track.type != model::TrackType::Guitar)
    {
        showError("\"" + juce::String(track.name) + "\" isn't a guitar track — chords need one");
        return nullptr;
    }

    return &track;
}

/** Bar length in beats, as the chord features measure it. */
double MainComponent::beatsPerBar() const
{
    return juce::jmax(1.0, uiTempoMap_.quartersPerBar());
}

/** Writes already-built notes into the selected guitar clip, at the bar the
    playhead is in. @p notes are positioned relative to the start of that bar,
    so callers don't need to know where it lands.

    Shared by the open-shape palette and by clicking the neck: those differ in
    which notes they produce, not in where the notes go or how that's
    reported. */
/** Adds already-placed notes to the selected clip and reports it.

    The notes arrive carrying their final positions — planChordStamp works out
    where the bar is, and this only commits. Splitting it that way is what
    makes the placement testable. */
bool MainComponent::commitStampedNotes(const std::vector<engine::Note>& notes,
                                       const juce::String& what, double atBeats)
{
    const int trackIdx = selectedTrackIndex_;
    const int clipIdx  = selectedClipIndex_;

    int added = 0;
    history_.edit("Add chord", [trackIdx, clipIdx, &notes, &added](model::Song& s)
    {
        if (trackIdx < 0 || trackIdx >= (int) s.tracks.size())
            return;

        auto& clips = s.tracks[(size_t) trackIdx].clips;
        if (clipIdx < 0 || clipIdx >= (int) clips.size())
            return;

        auto& pattern = clips[(size_t) clipIdx].pattern;
        for (const auto& note : notes)
        {
            pattern.notes.push_back(note);
            ++added;
        }
    });

    syncEngineTracks();
    refreshPianoRollForSelected();
    refreshFretboardForSelected();
    refreshPianoPaneForSelected();
    refreshThereminPaneForSelected();
    refreshSamplerPaneForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();

    // Stamping writes notes into the clip; unless the transport happens to be
    // rolling over that bar, nothing moves and nothing sounds. Say what landed
    // and where, or a chord that worked looks exactly like one that didn't.
    if (added > 0)
        showStatus(what + " written at beat " + juce::String(atBeats + 1.0, 2));
    else
        showError("Couldn't write " + what + " — the clip went away");

    return added > 0;
}

/** Stamps one of the open shapes from the chord palette. */
/** Sounds a chord through the selected track's own instrument, struck the way
    it will be written.

    Takes the strummed notes rather than a set of pitches so the preview is
    the same thing that lands in the clip, stagger included. Six notes at one
    instant read as an organ, and the stagger is most of what makes a strum
    sound like a hand — a preview without it would undersell the very control
    the user is reaching for.

    Shared by the palette and by clicking the neck. They had drifted: the neck
    played what it wrote and the palette wrote silently, so with the transport
    stopped the palette buttons looked like they did nothing at all. */
void MainComponent::previewChord(const std::vector<engine::Note>& notes)
{
    const double msPerBeat = 60000.0 / juce::jmax(1.0, history_.current().bpm);

    for (const auto& note : notes)
    {
        const int delayMs = (int) std::lround(juce::jmax(0.0, note.startBeats) * msPerBeat);

        if (delayMs <= 0)
        {
            previewNote(note.noteNumber);
            continue;
        }

        // SafePointer for the same reason previewNote uses one: this fires
        // after the click, and closing the window in between would otherwise
        // run it against a destroyed engine.
        juce::Component::SafePointer<MainComponent> safeThis(this);
        const int noteNumber = note.noteNumber;

        juce::Timer::callAfterDelay(delayMs, [safeThis, noteNumber]
        {
            if (auto* self = safeThis.getComponent())
                self->previewNote(noteNumber);
        });
    }
}

void MainComponent::stampChord(const engine::ChordShape& shape, int fretOffset,
                               const engine::StrumSettings& strum)
{
    // Every guard and the placement arithmetic live in planChordStamp, which
    // is JUCE-free and tested. They were inside this function, where nothing
    // could reach them — which is most of why the reported "the chord buttons
    // don't do anything" took so long to place.
    const auto plan = planChordStamp(history_.current(), selectedTrackIndex_, selectedClipIndex_,
                                     shape, fretOffset, strum,
                                     uiTempoMap_.ppqFromSamples(engine_.playheadSamples()),
                                     beatsPerBar(), chordStampSeed_++ | 1u);

    if (! plan.ok)
    {
        showError(juce::String(plan.problem));
        return;
    }

    // Played as well as written. Stamping puts notes in the clip, which makes
    // no sound unless the transport happens to be rolling over that bar — so
    // without this a button that worked was indistinguishable from one that
    // didn't.
    previewChord(plan.notes);
    commitStampedNotes(plan.notes, juce::String(shape.name) + " chord",
                       plan.atBeats);
}

/** A click on the neck with a chord mode selected: the shape rooted there is
    played, and written into the clip as well if the Write toggle is on.

    Playing is the default because the ask was to *play* chords by clicking the
    neck — a click that silently edited the document instead would be a
    surprising thing for a fretboard to do. Writing is one explicit toggle
    rather than a modifier key, so nothing about it is hidden. */
void MainComponent::playChordAtFret(engine::MovableShape shape, int rootString, int fret,
                                    const engine::StrumSettings& strum, bool writeToClip)
{
    const auto* track = guitarTrackForChords();
    if (track == nullptr)
        return;

    const auto notes = engine::GuitarChords::notesForRoot(shape, track->guitarSettings.tuning.data(),
                                                          rootString, fret);
    if (notes.empty())
    {
        showError(juce::String(engine::movableShapeName(shape)) + " doesn't fit there on the neck");
        return;
    }

    const auto struck = engine::GuitarChords::strumRootedChord(
                            shape, track->guitarSettings.tuning.data(), rootString, fret,
                            0.0, beatsPerBar(), history_.current().bpm, strum,
                            (uint32_t) (chordStampSeed_++ | 1u));

    // Sounded through the same preview path a single fret click uses, so the
    // chord is played by the track's own GuitarNode — including its
    // one-note-per-string cut, which is what stops a chord from sounding like
    // six unrelated strings.
    previewChord(struck);

    const juce::String what = juce::String(engine::movableShapeName(shape)) + " on "
                            + juce::String(engine::midiNoteName(notes.front()));

    if (! writeToClip)
    {
        showStatus(what);
        return;
    }

    commitStampedNotes(struck, what, 0.0);
}

/** Adds a new clip to the currently selected track, positioned 2 beats after
    its last existing clip (or at beat 0 if it has none), and selects it for
    editing. */
void MainComponent::addClipToSelectedTrack()
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    const int trackIdx = selectedTrackIndex_;
    int       newClipIndex = -1;

    history_.edit("Add clip", [trackIdx, &newClipIndex](model::Song& s)
    {
        if (trackIdx < 0 || trackIdx >= (int) s.tracks.size())
            return;
        auto& track = s.tracks[(size_t) trackIdx];

        double nextStart = 0.0;
        for (const auto& c : track.clips)
            nextStart = juce::jmax(nextStart, c.startBeats + c.lengthBeats);
        if (! track.clips.empty())
            nextStart += 2.0; // a small gap after the last clip

        model::Clip clip;
        clip.id                  = model::allocateId(s);
        clip.type                = model::ClipType::Instrument;
        clip.startBeats          = nextStart;
        clip.lengthBeats         = 4.0;
        clip.pattern.lengthBeats = 4.0;
        track.clips.push_back(clip);
        newClipIndex = (int) track.clips.size() - 1;
    });

    if (newClipIndex < 0)
        return;

    selectedClipIndex_ = newClipIndex;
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
}

/** Opens a small dialog and, on confirmation, adds a new algorithmically
    generated loop to the selected track (see engine/GenerativeLoop.h): a
    scale-constrained melody for Instrument/Guitar tracks, a Euclidean-rhythm
    drum pattern — using the track's own assigned pad notes, not the factory
    defaults — for Drum tracks. Audio tracks have no MIDI pattern to generate
    into, so this is unreachable for one (generateLoopButton_ is disabled;
    see timerCallback).

    No seed field: a fresh random seed is picked on every "Generate" click.
    Getting a different take is Undo + click again, the same candidate
    workflow "Add Clip" already gives for a blank clip — building a
    multi-candidate preview here would be real scope on its own for a first
    slice. */
void MainComponent::showGenerateLoopDialog()
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    const auto& track = history_.current().tracks[(size_t) selectedTrackIndex_];
    if (track.type == model::TrackType::Audio)
        return;

    const bool isDrum = track.type == model::TrackType::Drum;

    auto* window = new juce::AlertWindow(isDrum ? "Generate Drum Loop" : "Generate Melodic Loop", {},
                                         juce::MessageBoxIconType::NoIcon, this);

    if (! isDrum)
    {
        juce::StringArray roots;
        for (const char* name : kGenerateLoopRootNoteNames)
            roots.add(name);
        window->addComboBox("root", roots, "Root note:");
        window->getComboBoxComponent("root")->setSelectedItemIndex(0);

        juce::StringArray scales;
        for (const char* name : kGenerateLoopScaleNames)
            scales.add(name);
        window->addComboBox("scale", scales, "Scale:");
        window->getComboBoxComponent("scale")->setSelectedItemIndex(0);

        // Melodic only: there's no such thing as harmonising a drum onset.
        // Defaulted to "Some" rather than "None" so a generated part has
        // some vertical interest without having to be asked for it.
        window->addComboBox("harmony", { "None", "Some", "Lots" }, "Harmony:");
        window->getComboBoxComponent("harmony")->setSelectedItemIndex(1);
    }

    window->addComboBox("density", { "Low", "Medium", "High" }, "Density:");
    window->getComboBoxComponent("density")->setSelectedItemIndex(1);

    juce::StringArray genres { "None (use Density)" };
    for (engine::Genre genre : kGenerateLoopGenres)
        genres.add(engine::genreName(genre));
    window->addComboBox("genre", genres,
                        isDrum ? "Genre (overrides Density):"
                               : "Genre (overrides Density; also sets the synth sound):");
    window->getComboBoxComponent("genre")->setSelectedItemIndex(0);

    window->addButton("Generate", 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

    window->enterModalState(true,
        juce::ModalCallbackFunction::create(
            [self = juce::Component::SafePointer<MainComponent>(this), window,
             trackIdx = selectedTrackIndex_, isDrum](int result)
            {
                if (self == nullptr || result != 1)
                    return;

                static const double kDensities[] = { 0.2, 0.5, 0.8 };
                const int    densityIndex = window->getComboBoxComponent("density")->getSelectedItemIndex();
                const auto   seed         = (unsigned) juce::Random::getSystemRandom().nextInt();

                // Index 0 is "None": density comes from the Density combo and
                // swing/preset stay off, i.e. exactly today's behaviour. Any
                // other index selects a genre, whose rhythm profile replaces
                // the Density combo's value outright rather than blending
                // with it - simplest correct behaviour, and it's what the
                // combo's own label says it does.
                const int  genreIndex = window->getComboBoxComponent("genre")->getSelectedItemIndex();
                const bool hasGenre   = genreIndex > 0;
                const engine::Genre genre = hasGenre
                    ? kGenerateLoopGenres[(size_t) juce::jlimit(1, (int) std::size(kGenerateLoopGenres), genreIndex) - 1]
                    : engine::Genre::House; // unused when hasGenre is false

                double density = kDensities[(size_t) juce::jlimit(0, 2, densityIndex)];
                double swing   = 0.0;
                if (hasGenre)
                {
                    const auto profile = engine::rhythmProfileForGenre(genre);
                    density = profile.density;
                    swing   = profile.swing;
                }

                engine::Pattern generated;
                if (isDrum)
                {
                    const auto& s = self->history_.current();
                    if (trackIdx < 0 || trackIdx >= (int) s.tracks.size())
                        return;
                    const auto& pads = s.tracks[(size_t) trackIdx].drumKit.pads;

                    // Named pads win; a kit whose pads were reordered but not
                    // renamed falls back to the default Kick/Snare/Hat slots.
                    auto noteForLabel = [&](const char* label, size_t fallbackIndex, int fallbackNote)
                    {
                        for (const auto& pad : pads)
                            if (pad.label == label)
                                return pad.noteNumber;
                        return fallbackIndex < pads.size() ? pads[fallbackIndex].noteNumber : fallbackNote;
                    };

                    engine::DrumLoopParams params;
                    params.density   = density;
                    params.swing     = swing;
                    params.seed      = seed;
                    params.kickNote  = noteForLabel("Kick", 0, engine::kDefaultKickNote);
                    params.snareNote = noteForLabel("Snare", 1, engine::kDefaultSnareNote);
                    params.hatNote   = noteForLabel("Hat", 2, engine::kDefaultHatNote);
                    generated        = engine::generateDrumLoop(params);
                }
                else
                {
                    const int rootIndex  = window->getComboBoxComponent("root")->getSelectedItemIndex();
                    const int scaleIndex = window->getComboBoxComponent("scale")->getSelectedItemIndex();

                    static const double kHarmonies[] = { 0.0, 0.3, 0.7 };
                    const int harmonyIndex = window->getComboBoxComponent("harmony")->getSelectedItemIndex();

                    engine::MelodicLoopParams params;
                    params.density     = density;
                    params.swing       = swing;
                    params.harmony     = kHarmonies[(size_t) juce::jlimit(0, 2, harmonyIndex)];
                    params.seed        = seed;
                    params.scale.type  = kGenerateLoopScaleTypes[(size_t) juce::jlimit(
                                             0, (int) std::size(kGenerateLoopScaleTypes) - 1, scaleIndex)];
                    params.scale.rootNote = 60 + juce::jlimit(0, 11, rootIndex); // octave 4, this project's convention
                    generated          = engine::generateMelodicLoop(params);
                }

                // Computed once, outside the edit lambda: applying it is
                // free (a struct copy), so there's no reason to build it
                // twice or defer it into the lambda body.
                const model::SynthPreset genrePreset = hasGenre ? model::presetForGenre(genre) : model::SynthPreset {};

                int newClipIndex = -1;
                self->history_.edit(isDrum ? "Generate drum loop" : "Generate melodic loop",
                    [trackIdx, &newClipIndex, &generated, hasGenre, &genrePreset](model::Song& s)
                    {
                        if (trackIdx < 0 || trackIdx >= (int) s.tracks.size())
                            return;
                        auto& targetTrack = s.tracks[(size_t) trackIdx];

                        double nextStart = 0.0;
                        for (const auto& c : targetTrack.clips)
                            nextStart = juce::jmax(nextStart, c.startBeats + c.lengthBeats);
                        if (! targetTrack.clips.empty())
                            nextStart += 2.0; // a small gap after the last clip, matching Add Clip

                        model::Clip clip;
                        clip.id          = model::allocateId(s);
                        clip.type        = model::ClipType::Instrument;
                        clip.startBeats  = nextStart;
                        clip.lengthBeats = generated.lengthBeats;
                        clip.pattern     = generated;
                        targetTrack.clips.push_back(clip);
                        newClipIndex = (int) targetTrack.clips.size() - 1;

                        // The genre's synth sound is Instrument-only: Guitar
                        // tracks are driven by GuitarSettings, not
                        // SynthSettings, at all (see §21), and Drum tracks
                        // have no synth voice to retune. One undo step covers
                        // both the new clip and this, matching how loading a
                        // saved preset is already "one thing, not two" (see
                        // applyPreset).
                        if (hasGenre && targetTrack.type == model::TrackType::Instrument)
                        {
                            targetTrack.synthSettings = genrePreset.synth;
                            targetTrack.effectChain   = genrePreset.effectChain;
                        }
                    });

                if (newClipIndex < 0)
                    return;

                self->selectedClipIndex_ = newClipIndex;
                self->syncEngineTracks();
                self->refreshPianoRollForSelected();
                self->refreshSynthEditorForSelected();
                self->refreshDrumsPaneForSelected();
                self->refreshEffectChainForSelected();
                self->refreshFretboardForSelected();
                self->refreshPianoPaneForSelected();
                self->refreshThereminPaneForSelected();
                self->refreshSamplerPaneForSelected();
                self->refreshAudioEditorForSelected();
                self->refreshSessionView();
                self->arrangementView_.setSong(self->history_.current());
                self->arrangementView_.setSelectedClip(self->selectedTrackIndex_, self->selectedClipIndex_);
                self->updateEditingLabel();
            }),
        true);
}

/** Redraws the session grid from the document. Which cells are *playing* is
    pushed separately from the engine each timer tick — see timerCallback —
    because a launch stays pending until the next bar line and the grid would
    otherwise light the wrong cell. */
void MainComponent::refreshSessionView()
{
    sessionView_.setSong(history_.current());
}

/** Adds a scene (a grid row), giving every track an empty slot in it. */
/** Removes a session row and every clip in it. Stops playback first: the
    slots the engine is holding are addressed by index, and the row below
    would inherit the index of the one that just went away. */
void MainComponent::deleteSessionScene(int sceneIndex)
{
    const auto& song = history_.current();
    if (sceneIndex < 0 || sceneIndex >= (int) song.scenes.size())
        return;

    const auto name = song.scenes[(size_t) sceneIndex].name;

    engine_.stopAllSessionSlots();

    history_.edit("Delete scene", [sceneIndex](model::Song& s) { model::removeScene(s, sceneIndex); });

    syncEngineTracks();
    refreshSessionView();

    // Bigger blast radius than a track deletion — every clip on every track
    // in the row — so it earns the same reassurance, not less.
    showStatus("Deleted \"" + juce::String(name) + "\" - undo to bring it back");
}

void MainComponent::addSessionScene()
{
    std::string name;
    history_.edit("Add scene", [&name](model::Song& s)
    {
        name = "Scene " + std::to_string(s.scenes.size() + 1);
        model::addScene(s, name);
    });

    syncEngineTracks();
    refreshSessionView();
    showStatus("Added \"" + juce::String(name) + "\"");
}

/** Clicking an empty cell fills it with a copy of the track's currently open
    clip — the quickest way to get material into the grid without a separate
    "new session clip" flow. Declines if there's nothing to copy. */
void MainComponent::captureClipIntoSession(int trackIndex, int sceneIndex)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;

    const auto& clips = song.tracks[(size_t) trackIndex].clips;
    if (clips.empty())
    {
        showError("Nothing to capture - this track has no clips");
        return;
    }

    const int  sourceIndex = juce::jlimit(0, (int) clips.size() - 1,
                                          trackIndex == selectedTrackIndex_ ? selectedClipIndex_ : 0);
    const auto source      = clips[(size_t) sourceIndex];

    history_.edit("Add session clip", [trackIndex, sceneIndex, &source](model::Song& s)
    {
        model::setSessionClip(s, trackIndex, sceneIndex, source);
    });

    syncEngineTracks();
    refreshSessionView();
}
/** Copies the piano roll's selected notes, or the whole pattern if nothing
    is selected — the same "no selection means everything" rule quantize
    uses, so both commands are useful before the selection gesture is
    discovered. */
void MainComponent::copyNotes()
{
    const auto& pattern   = currentPattern();
    const auto& selection = pianoRoll_.selectedNoteIndices();

    noteClipboard_.clear();
    if (selection.empty())
    {
        noteClipboard_ = pattern.notes;
    }
    else
    {
        for (int index : selection)
            if (index >= 0 && index < (int) pattern.notes.size())
                noteClipboard_.push_back(pattern.notes[(size_t) index]);
    }

    showStatus("Copied " + juce::String((int) noteClipboard_.size()) + " note(s)");
}

/** Pastes notes into the open clip at the positions they were copied from,
    which is what makes "copy this part into that clip" work. Anything past
    the destination pattern's end is dropped rather than pasted somewhere it
    can't be seen or heard. */
void MainComponent::pasteNotes()
{
    if (noteClipboard_.empty() || selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    const int trackIdx = selectedTrackIndex_;
    const int clipIdx  = selectedClipIndex_;
    const auto notes   = noteClipboard_;

    history_.edit("Paste notes", [trackIdx, clipIdx, &notes](model::Song& s)
    {
        if (trackIdx < 0 || trackIdx >= (int) s.tracks.size())
            return;
        auto& clips = s.tracks[(size_t) trackIdx].clips;
        if (clipIdx < 0 || clipIdx >= (int) clips.size())
            return;

        auto& pattern = clips[(size_t) clipIdx].pattern;
        for (const auto& note : notes)
            if (note.startBeats < pattern.lengthBeats)
                pattern.notes.push_back(note);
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

/** Copies the selected clip whole — pattern, length and all. */
void MainComponent::copyClip()
{
    const auto& song = history_.current();
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) song.tracks.size())
        return;

    const auto& clips = song.tracks[(size_t) selectedTrackIndex_].clips;
    if (selectedClipIndex_ < 0 || selectedClipIndex_ >= (int) clips.size())
        return;

    clipClipboard_.assign(1, clips[(size_t) selectedClipIndex_]);
    showStatus("Copied clip");
}

/** Pastes onto the selected track at the playhead, snapped to a beat — the
    playhead is the one position the user can see, which makes where it lands
    predictable. */
void MainComponent::pasteClip()
{
    if (clipClipboard_.empty() || selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    const double dropBeat = std::round(uiTempoMap_.ppqFromSamples(engine_.playheadSamples()));
    const int    trackIdx = selectedTrackIndex_;
    auto         pasted   = clipClipboard_.front();
    int          newIndex = -1;

    history_.edit("Paste clip", [trackIdx, dropBeat, &pasted, &newIndex](model::Song& s)
    {
        if (trackIdx < 0 || trackIdx >= (int) s.tracks.size())
            return;
        auto& track  = s.tracks[(size_t) trackIdx];

        auto clip       = pasted;
        clip.id         = model::allocateId(s); // a paste is a new clip, not the same one twice
        clip.startBeats = juce::jmax(0.0, dropBeat);
        track.clips.push_back(std::move(clip));
        newIndex = (int) track.clips.size() - 1;
    });

    if (newIndex >= 0)
        selectedClipIndex_ = newIndex;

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
    arrangementView_.setSong(history_.current());
    arrangementView_.setSelectedClip(selectedTrackIndex_, selectedClipIndex_);
    updateEditingLabel();
}

/** Copy + paste in one step, landing the copy immediately after the original
    — the usual way to extend a part by a bar. */
/** Whether selectedClipIndex_ currently names a real clip on the selected
    track — the same bounds check deleteSelectedClip() itself needs, pulled
    out so the bare-delete-key dispatcher (see keyPressed) can ask "is there
    a clip to act on" without duplicating it. */
bool MainComponent::hasSelectedClip() const
{
    const auto& song = history_.current();
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) song.tracks.size())
        return false;

    const auto& track = song.tracks[(size_t) selectedTrackIndex_];
    return selectedClipIndex_ >= 0 && selectedClipIndex_ < (int) track.clips.size();
}

/** Deletes the selected arrangement clip. No confirmation: undo is the safety
    net for editing actions, and a prompt on every delete is friction the user
    pays for on the many times they meant it. */
void MainComponent::deleteSelectedClip()
{
    const auto& song = history_.current();
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) song.tracks.size())
        return;

    const auto& track = song.tracks[(size_t) selectedTrackIndex_];
    if (selectedClipIndex_ < 0 || selectedClipIndex_ >= (int) track.clips.size())
        return;

    const int trackId   = track.id;
    const int clipIndex = selectedClipIndex_;

    history_.edit("Delete clip", [trackId, clipIndex](model::Song& s)
    {
        model::removeClip(s, trackId, clipIndex);
    });

    // The clip after the deleted one shuffles down into its index; selecting
    // it keeps the selection somewhere real, and clamps at the end.
    const auto& clips = history_.current().tracks[(size_t) selectedTrackIndex_].clips;
    selectedClipIndex_ = clips.empty() ? 0 : juce::jmin(clipIndex, (int) clips.size() - 1);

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
    arrangementView_.setSong(history_.current());
    arrangementView_.setSelectedClip(selectedTrackIndex_, selectedClipIndex_);
    updateEditingLabel();

    // Reachable by a bare key and the most-used delete in the app, so it's
    // the one most likely to be hit by accident — same reasoning as track
    // deletion below.
    showStatus("Deleted clip - undo to bring it back");
}

/** Moves an arrangement clip from one track to another, in place of a
    same-track reposition (see ArrangementView::onClipMovedToTrack — this
    only ever fires when the drop landed on a track the view already
    confirmed is compatible, but the check is repeated here rather than
    trusted, since the model layer shouldn't rely on a UI-side gate alone).

    Composed from the same two model primitives every other clip edit uses —
    erase from the source track's clips, model::addClip into the
    destination (which reissues the id) — as one history_.edit, so a
    cross-track drag is one undo step just like a same-track one. */
void MainComponent::moveClipToTrack(int srcTrackIndex, int clipIndex, int destTrackIndex, double newStartBeats)
{
    const auto& song = history_.current();
    if (srcTrackIndex < 0 || srcTrackIndex >= (int) song.tracks.size())
        return;
    if (destTrackIndex < 0 || destTrackIndex >= (int) song.tracks.size())
        return;

    const auto& srcTrack = song.tracks[(size_t) srcTrackIndex];
    if (clipIndex < 0 || clipIndex >= (int) srcTrack.clips.size())
        return;

    const auto& destTrack = song.tracks[(size_t) destTrackIndex];
    if (srcTrack.type != destTrack.type || srcTrack.type == model::TrackType::Audio)
        return;

    const int srcTrackId  = srcTrack.id;
    const int destTrackId = destTrack.id;
    int       newClipIndex = -1;

    history_.edit("Move clip to track", [srcTrackId, destTrackId, clipIndex, newStartBeats, &newClipIndex](model::Song& s)
    {
        auto* source = model::findTrack(s, srcTrackId);
        if (source == nullptr || clipIndex < 0 || clipIndex >= (int) source->clips.size())
            return;

        model::Clip clip = source->clips[(size_t) clipIndex]; // copied before erase invalidates the reference
        source->clips.erase(source->clips.begin() + clipIndex);
        clip.startBeats = juce::jmax(0.0, newStartBeats);

        if (model::addClip(s, destTrackId, clip) != nullptr)
        {
            if (auto* dest = model::findTrack(s, destTrackId))
                newClipIndex = (int) dest->clips.size() - 1;
        }
    });

    if (newClipIndex < 0)
        return; // the edit above bailed out (a stale index) - nothing to select or refresh

    selectedTrackIndex_ = destTrackIndex;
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
}

void MainComponent::duplicateClip()
{
    const auto& song = history_.current();
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) song.tracks.size())
        return;

    const auto& clips = song.tracks[(size_t) selectedTrackIndex_].clips;
    if (selectedClipIndex_ < 0 || selectedClipIndex_ >= (int) clips.size())
        return;

    const auto source   = clips[(size_t) selectedClipIndex_];
    const int  trackIdx = selectedTrackIndex_;
    int        newIndex = -1;

    history_.edit("Duplicate clip", [trackIdx, &source, &newIndex](model::Song& s)
    {
        auto& track = s.tracks[(size_t) trackIdx];

        auto clip       = source;
        clip.id         = model::allocateId(s);
        clip.startBeats = source.startBeats + source.lengthBeats;
        track.clips.push_back(std::move(clip));
        newIndex = (int) track.clips.size() - 1;
    });

    if (newIndex >= 0)
        selectedClipIndex_ = newIndex;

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
    arrangementView_.setSong(history_.current());
    arrangementView_.setSelectedClip(selectedTrackIndex_, selectedClipIndex_);
    updateEditingLabel();
}

/** Snaps the open clip's notes onto the grid, optionally swung. Acts on the
    piano roll's selection, or the whole pattern when nothing is selected. */
void MainComponent::quantizeNotes(double swingAmount)
{
    // The grid the editor draws is 16ths, so that's what notes snap to.
    const bool swing = swingAmount > 0.0;
    editOpenNotes(swing ? "Swing" : "Quantize", swing ? "Swung" : "Quantized",
                  [swingAmount](engine::Pattern& pattern, const std::vector<int>& selection)
                  { engine::NoteOps::quantizeNotes(pattern.notes, 0.25, swingAmount, selection); });
}

/** Loosens the open clip's notes, as a player would. Different every time, so
    that two copies of a bar don't end up loose in the same way. */
void MainComponent::humanizeNotes(const engine::HumanizeAmount& amount)
{
    const auto*  clip = selectedClip();
    const double bpm  = uiTempoMap_.tempoAtBeat(clip != nullptr ? clip->startBeats : 0.0);
    const auto   seed = (std::uint32_t) juce::Random::getSystemRandom().nextInt();

    editOpenNotes("Humanize", "Humanized",
                  [&amount, bpm, seed](engine::Pattern& pattern, const std::vector<int>& selection)
                  { engine::NoteOps::humanizeNotes(pattern, amount, bpm, selection, seed); });
}

/** Runs a command that moves the open clip's notes, as one undo step, on the
    piano roll's selection or on everything if there is none. @p edit must not
    add, remove or reorder notes. */
void MainComponent::editOpenNotes(const juce::String& command, const juce::String& done,
                                  const std::function<void(engine::Pattern&, const std::vector<int>&)>& edit)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    const auto& song = history_.current();
    if (selectedTrackIndex_ >= (int) song.tracks.size())
        return;
    const auto& clips = song.tracks[(size_t) selectedTrackIndex_].clips;
    if (selectedClipIndex_ < 0 || selectedClipIndex_ >= (int) clips.size())
        return;

    const int  trackIdx  = selectedTrackIndex_;
    const int  clipIdx   = selectedClipIndex_;
    const auto selection = pianoRoll_.selectedNoteIndices();
    const int  affected  = selection.empty()
                              ? (int) clips[(size_t) clipIdx].pattern.notes.size()
                              : (int) selection.size();

    if (affected == 0)
    {
        showStatus("Nothing to " + command.toLowerCase() + " - this clip has no notes");
        return;
    }

    history_.edit(command.toStdString(), [trackIdx, clipIdx, &edit, &selection](model::Song& s)
    {
        if (trackIdx < 0 || trackIdx >= (int) s.tracks.size())
            return;
        auto& trackClips = s.tracks[(size_t) trackIdx].clips;
        if (clipIdx < 0 || clipIdx >= (int) trackClips.size())
            return;

        edit(trackClips[(size_t) clipIdx].pattern, selection);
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

    // Reloading the pattern clears the selection, which would silently widen
    // a follow-up Swing to the whole part. These commands never add, remove
    // or reorder notes, so the same indices still mean the same notes.
    pianoRoll_.setSelectedNoteIndices(selection);

    showStatus(done + " " + juce::String(affected)
               + (affected == 1 ? " note" : " notes"));
}

/** Sets a clip's window on the timeline (from the arrangement's resize
    handle). Note this is the window, not the pattern's loop length — see
    setPatternBars. A track holding a *single* clip is still given an
    unbounded window by syncEngineTracks (the long-standing "one clip plays
    until Stop" rule), so resizing a lone clip changes what you see and what
    gets exported, but not when it stops sounding; that only bites once the
    track has more than one clip. */
void MainComponent::setClipLength(int trackIndex, int clipIndex, double newLengthBeats)
{
    history_.edit("Resize clip", [trackIndex, clipIndex, newLengthBeats](model::Song& s)
    {
        if (trackIndex < 0 || trackIndex >= (int) s.tracks.size())
            return;
        auto& clips = s.tracks[(size_t) trackIndex].clips;
        if (clipIndex >= 0 && clipIndex < (int) clips.size())
            clips[(size_t) clipIndex].lengthBeats = juce::jmax(1.0, newLengthBeats);
    });

    syncEngineTracks();
    arrangementView_.setSong(history_.current());
    updateEditingLabel();
}

/** Sets how many bars the open clip's pattern loops over. Growing the pattern
    also grows the clip's window if the window would otherwise be too short to
    contain it — keeping a clip able to hold its own content isn't the same as
    silently re-looping it, which is why the window is only ever grown here,
    never shrunk. */
void MainComponent::setPatternBars(int bars)
{
    if (bars <= 0 || selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    const double beatsPerBar = juce::jmax(1.0, uiTempoMap_.quartersPerBar());
    const double lengthBeats = beatsPerBar * bars;
    const int    trackIdx    = selectedTrackIndex_;
    const int    clipIdx     = selectedClipIndex_;

    history_.edit("Set pattern length", [trackIdx, clipIdx, lengthBeats](model::Song& s)
    {
        if (trackIdx < 0 || trackIdx >= (int) s.tracks.size())
            return;
        auto& clips = s.tracks[(size_t) trackIdx].clips;
        if (clipIdx < 0 || clipIdx >= (int) clips.size())
            return;

        auto& clip = clips[(size_t) clipIdx];
        clip.pattern.lengthBeats = lengthBeats;
        clip.lengthBeats         = juce::jmax(clip.lengthBeats, lengthBeats);

        // Notes now past the end would be unreachable in the editor and
        // silent in the sequencer, so drop them rather than leave them
        // invisibly attached to the clip.
        auto& notes = clip.pattern.notes;
        notes.erase(std::remove_if(notes.begin(), notes.end(),
                                   [lengthBeats](const engine::Note& n) { return n.startBeats >= lengthBeats; }),
                    notes.end());

        // The pedal too, and it must end up lifted or the loop never damps.
        clip.pattern.pedals = engine::ControlCurve::tidyPedals(clip.pattern.pedals, lengthBeats);
        clip.pattern.bend   = engine::ControlCurve::trimmed(clip.pattern.bend, lengthBeats, 0.0f);
        clip.pattern.volume = engine::ControlCurve::trimmed(clip.pattern.volume, lengthBeats, 1.0f);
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
    arrangementView_.setSong(history_.current());
    updateEditingLabel();
}

/** Mirrors the open clip's pattern length into the Bars box. */
void MainComponent::updateBarsControl()
{
    const double beatsPerBar = juce::jmax(1.0, uiTempoMap_.quartersPerBar());
    const auto&  pattern     = currentPattern();
    const int    bars        = juce::jmax(1, (int) std::llround(pattern.lengthBeats / beatsPerBar));

    // Only reflects lengths the box actually offers; an odd length set
    // elsewhere leaves it blank rather than silently rounding the clip.
    barsBox_.setSelectedId(bars == 1 || bars == 2 || bars == 4 ? bars : 0, juce::dontSendNotification);
}

const model::Clip* MainComponent::selectedClip() const
{
    const auto& tracks = history_.current().tracks;
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) tracks.size())
        return nullptr;
    const auto& clips = tracks[(size_t) selectedTrackIndex_].clips;
    return selectedClipIndex_ >= 0 && selectedClipIndex_ < (int) clips.size() ? &clips[(size_t) selectedClipIndex_]
                                                                               : nullptr;
}

void MainComponent::addTakeItems(juce::PopupMenu& menu, const model::Clip& clip) const
{
    const int count = juce::jmin((int) clip.takes.size(), kMaxTakesListed);
    for (int i = 0; i < count; ++i)
        menu.addItem(kFirstTakeMenuId + i, "Take " + juce::String(i + 1), true, i == clip.activeTake);
    menu.addSeparator();
    menu.addItem(63, "Remove Other Takes", clip.takes.size() > 1);
}

void MainComponent::showClipMenu(int trackIndex, int clipIndex)
{
    if (trackIndex != selectedTrackIndex_ || clipIndex != selectedClipIndex_)
        return;
    const auto* clip = selectedClip();
    if (clip == nullptr)
        return;

    juce::PopupMenu menu;
    if (! clip->takes.empty())
    {
        addTakeItems(menu, *clip);
        menu.addSeparator();
    }
    menu.addItem(64, "Loop This Clip");
    menu.addItem(19, "Duplicate Clip");
    menu.addItem(25, "Delete Clip");
    menu.showMenuAsync(juce::PopupMenu::Options{}.withMousePosition(),
                       [self = juce::Component::SafePointer<MainComponent>(this)](int id)
    {
        if (self != nullptr && id != 0)
            self->menuItemSelected(id, 0);
    });
}

void MainComponent::chooseTake(int takeIndex)
{
    const auto* clip = selectedClip();
    if (clip == nullptr || clip->takes.empty() || takeIndex == clip->activeTake)
        return;

    const int track = selectedTrackIndex_, index = selectedClipIndex_;
    history_.edit(takeIndex < 0 ? "Remove other takes" : "Choose take", [track, index, takeIndex](model::Song& s)
    {
        auto& target = s.tracks[(size_t) track].clips[(size_t) index];
        if (takeIndex < 0)
            model::dropOtherTakes(target);
        else
            model::selectTake(target, takeIndex);
    });

    syncEngineTracks();
    selectTrackAndClip(track, index);
    arrangementView_.setSong(history_.current());
    showStatus(takeIndex < 0 ? juce::String("Other takes removed - their files are still in the recordings folder")
                             : "Take " + juce::String(takeIndex + 1));
}

} // namespace looper
