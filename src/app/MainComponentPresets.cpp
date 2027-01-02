// Part of MainComponent: track presets, factory sounds and the starter song.

#include "app/MainComponentShared.h"

#include "engine/DefaultContent.h"
#include "engine/DrumSynth.h"
#include "engine/OfflineRenderer.h"
#include "model/GuitarTonePresets.h"
#include "model/PianoTonePresets.h"
#include "model/SynthTonePresets.h"

#include <algorithm>
#include <vector>

namespace looper
{
/** Where synth presets live — one file per preset, listed by directory scan
    rather than through any index, the same "no bookkeeping beyond the
    filesystem itself" choice recordingsDirectory() already makes. */
juce::File MainComponent::presetsDirectory() const
{
    auto dir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                  .getChildFile("Looper-Audio Presets");
    dir.createDirectory();
    return dir;
}

/** Rescans presetsDirectory() and pushes the names into the Synth pane's
    list. Called whenever the set of saved presets can have changed (save,
    delete, startup) — the list is never mutated in place, only rebuilt,
    since a directory scan is cheap and a project with a handful of presets
    is the expected case, not hundreds. */
void MainComponent::refreshPresetList()
{
    presetFiles_.clear();
    for (const auto& entry : juce::RangedDirectoryIterator(presetsDirectory(), false, "*.looperpreset",
                                                            juce::File::findFiles))
        presetFiles_.push_back(entry.getFile());

    std::sort(presetFiles_.begin(), presetFiles_.end(),
             [](const juce::File& a, const juce::File& b) { return a.getFileName() < b.getFileName(); });

    juce::StringArray names;
    for (const auto& file : presetFiles_)
    {
        model::SynthPreset preset;
        // An unreadable preset (hand-edited, half-written) is still listed
        // by filename rather than silently vanishing — invisible is worse
        // than ugly for something the user put there on purpose.
        names.add(model::deserializePreset(file.loadFileAsString().toStdString(), preset)
                     ? (preset.name.empty() ? file.getFileNameWithoutExtension() : juce::String(preset.name))
                     : file.getFileNameWithoutExtension());
    }
    synthEditor_.setPresetNames(names);
}

/** Prompts for a name and saves the selected track's synth settings and
    whole effect chain (built-ins and any hosted distortion plugin alike) as
    a new preset file. */
void MainComponent::savePresetDialog()
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;
    const auto& track = history_.current().tracks[(size_t) selectedTrackIndex_];
    if (track.type != model::TrackType::Instrument)
        return;

    auto* window = new juce::AlertWindow("Save Preset", "Name this preset:", juce::MessageBoxIconType::NoIcon, this);
    window->addTextEditor("name", track.name.empty() ? "My Preset" : (juce::String(track.name) + " Preset"));
    window->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

    window->enterModalState(true,
        juce::ModalCallbackFunction::create(
            [self = juce::Component::SafePointer<MainComponent>(this), window,
             trackIndex = selectedTrackIndex_](int result)
            {
                if (self == nullptr || result != 1)
                    return;

                const auto name = window->getTextEditorContents("name").trim();
                if (name.isEmpty())
                    return;

                self->capturePluginSettings();

                const auto& song = self->history_.current();
                if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
                    return;
                const auto& savedTrack = song.tracks[(size_t) trackIndex];

                model::SynthPreset preset;
                preset.name        = name.toStdString();
                preset.synth       = savedTrack.synthSettings;
                preset.effectChain = savedTrack.effectChain;

                const auto file = self->presetsDirectory()
                                      .getNonexistentChildFile(juce::File::createLegalFileName(name), ".looperpreset");
                if (file.replaceWithText(juce::String(model::serializePreset(preset))))
                {
                    self->refreshPresetList();
                    self->showStatus("Saved preset: " + name);
                }
                else
                {
                    self->showError("Could not save preset: " + name);
                }
            }),
        true);
}

/** Loads a preset onto the selected Instrument track, replacing its synth
    settings and whole effect chain as one undo step — a preset is one
    thing, not two separate edits a user would have to undo twice. */
void MainComponent::applyPreset(int index)
{
    if (index < 0 || index >= (int) presetFiles_.size())
        return;
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;
    if (history_.current().tracks[(size_t) selectedTrackIndex_].type != model::TrackType::Instrument)
        return;

    model::SynthPreset preset;
    std::string        error;
    if (! model::deserializePreset(presetFiles_[(size_t) index].loadFileAsString().toStdString(), preset, &error))
    {
        showError("Could not load preset: " + juce::String(error));
        return;
    }

    const int trackIndex = selectedTrackIndex_;
    capturePluginSettings();
    history_.edit("Load preset \"" + preset.name + "\"", [trackIndex, preset](model::Song& s)
    {
        auto& track = s.tracks[(size_t) trackIndex];
        track.synthSettings = preset.synth;
        track.effectChain   = preset.effectChain;
    });

    syncEngineTracks();
    refreshSynthEditorForSelected();
    refreshEffectChainForSelected();
    showStatus("Loaded preset: " + juce::String(preset.name));
}

/** Deletes a preset file and refreshes the list — no confirmation dialog,
    matching how this app treats every other delete (undo is the safety net
    for document edits, but a preset file is outside the document, so this
    one really is final; the list refresh and status message are the
    acknowledgment). */
void MainComponent::deletePresetAt(int index)
{
    if (index < 0 || index >= (int) presetFiles_.size())
        return;

    const auto file = presetFiles_[(size_t) index];
    const auto name = file.getFileNameWithoutExtension();

    if (file.deleteFile())
    {
        refreshPresetList();
        showStatus("Deleted preset: " + name);
    }
    else
    {
        showError("Could not delete preset: " + name);
    }
}

/** Populates an empty presets directory with a handful of starting points on
    first run, so the feature isn't an empty list the first time anyone
    opens it. Never touches a directory that already has anything in it —
    including a user who deleted every factory preset on purpose. */
void MainComponent::seedFactoryPresets()
{
    const auto dir = presetsDirectory();
    if (dir.getNumberOfChildFiles(juce::File::findFiles, "*.looperpreset") > 0)
        return;

    auto drive = [](float amount, float tone, float level, bool hardClip)
    {
        model::EffectSlot slot;
        slot.kind             = model::EffectKind::Drive;
        slot.enabled          = true;
        slot.drive.enabled    = true;
        slot.drive.drive      = amount;
        slot.drive.tone       = tone;
        slot.drive.level      = level;
        slot.drive.hardClip   = hardClip;
        slot.drive.cabinet    = true;
        return slot;
    };

    std::vector<model::SynthPreset> factory;

    {
        model::SynthPreset p;
        p.name             = "Warm Pad";
        p.synth.waveform   = 3; // triangle
        p.synth.attackMs   = 400.0f;
        p.synth.decayMs    = 600.0f;
        p.synth.sustain    = 0.8f;
        p.synth.releaseMs  = 1200.0f;
        p.synth.filterEnabled   = true;
        p.synth.filterMode      = 0;
        p.synth.filterCutoff    = 1800.0f;
        p.synth.filterResonance = 0.6f;

        model::EffectSlot chorus;
        chorus.kind          = model::EffectKind::Chorus;
        chorus.enabled       = true;
        chorus.chorus.enabled = true;
        chorus.chorus.rateHz = 0.4f;
        chorus.chorus.depth  = 0.6f;
        chorus.chorus.mix    = 0.5f;
        p.effectChain = { chorus };
        factory.push_back(std::move(p));
    }
    {
        model::SynthPreset p;
        p.name             = "Aggressive Bass";
        p.synth.waveform   = 1; // saw
        p.synth.attackMs   = 2.0f;
        p.synth.decayMs    = 80.0f;
        p.synth.sustain    = 0.9f;
        p.synth.releaseMs  = 60.0f;
        p.synth.filterEnabled   = true;
        p.synth.filterMode      = 0;
        p.synth.filterCutoff    = 500.0f;
        p.synth.filterResonance = 1.4f;

        model::EffectSlot compressor;
        compressor.kind                    = model::EffectKind::Compressor;
        compressor.enabled                 = true;
        compressor.compressor.enabled      = true;
        compressor.compressor.thresholdDb  = -20.0f;
        compressor.compressor.ratio        = 6.0f;
        p.effectChain = { drive(16.0f, 0.4f, 0.8f, false), compressor };
        factory.push_back(std::move(p));
    }
    {
        model::SynthPreset p;
        p.name             = "Dubstep Wobble Bass";
        p.synth.waveform   = 1; // saw
        p.synth.attackMs   = 1.0f;
        p.synth.decayMs    = 50.0f;
        p.synth.sustain    = 1.0f;
        p.synth.releaseMs  = 40.0f;

        model::EffectSlot wobble;
        wobble.kind                = model::EffectKind::Wobble;
        wobble.enabled             = true;
        wobble.wobble.enabled      = true;
        wobble.wobble.rateBeats    = 0.25f;
        wobble.wobble.depth        = 0.85f;
        wobble.wobble.baseCutoffHz = 150.0f;
        wobble.wobble.resonance    = 1.6f;
        p.effectChain = { drive(20.0f, 0.5f, 0.7f, true), wobble };
        factory.push_back(std::move(p));
    }
    {
        model::SynthPreset p;
        p.name             = "Bright Pluck";
        p.synth.waveform   = 2; // square
        p.synth.attackMs   = 1.0f;
        p.synth.decayMs    = 220.0f;
        p.synth.sustain    = 0.0f;
        p.synth.releaseMs  = 80.0f;

        model::EffectSlot tremolo;
        tremolo.kind            = model::EffectKind::Tremolo;
        tremolo.enabled         = true;
        tremolo.tremolo.enabled = true;
        tremolo.tremolo.rateHz  = 6.0f;
        tremolo.tremolo.depth   = 0.3f;
        p.effectChain = { tremolo };
        factory.push_back(std::move(p));
    }
    {
        // A punchy, filtered-down bass pluck — a low base cutoff swept open
        // by a fast, short filter envelope (the "pluck" is the sweep, not
        // the amp envelope) plus a sub-oscillator for low-end weight, in the
        // spirit of the analog-synth-bass tone Paul Meany plays in Mutemath.
        model::SynthPreset p;
        p.name             = "Analog Pluck Bass";
        p.synth.waveform   = 1; // saw
        p.synth.attackMs   = 1.0f;
        p.synth.decayMs    = 200.0f;
        p.synth.sustain    = 0.3f;
        p.synth.releaseMs  = 100.0f;
        p.synth.filterEnabled   = true;
        p.synth.filterMode      = 0;
        p.synth.filterCutoff    = 300.0f;
        p.synth.filterResonance = 1.2f;
        p.synth.filterEnvAmount    = 4000.0f;
        p.synth.filterEnvAttackMs  = 1.0f;
        p.synth.filterEnvDecayMs   = 180.0f;
        p.synth.filterEnvSustain   = 0.1f;
        p.synth.filterEnvReleaseMs = 60.0f;
        p.synth.subOscEnabled = true;
        p.synth.subOscLevel   = 0.4f;

        p.effectChain = { drive(10.0f, 0.4f, 0.75f, false) };
        factory.push_back(std::move(p));
    }

    for (const auto& preset : factory)
    {
        const auto file = dir.getNonexistentChildFile(juce::File::createLegalFileName(preset.name), ".looperpreset");
        file.replaceWithText(juce::String(model::serializePreset(preset)));
    }
}

/** Where the procedurally-generated starter drum sounds live — same
    "own directory, listed by scanning it" pattern as recordingsDirectory()
    and presetsDirectory(). */
juce::File MainComponent::factoryDrumKitDirectory() const
{
    auto dir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                  .getChildFile("Looper-Audio Factory Kit");
    dir.createDirectory();
    return dir;
}

/** Writes twelve one-shot .wav files (three kicks, three snares, three
    closed hats, three claps — see engine::DrumSynth) into
    factoryDrumKitDirectory(), if it's empty. Never touches a directory that
    already has anything in it, same reasoning as seedFactoryPresets(): a
    user who removed or replaced these on purpose keeps that choice. */
void MainComponent::seedFactoryDrumKit()
{
    const auto dir = factoryDrumKitDirectory();

    // Fixed rather than the live device rate: these are rendered once, to
    // disk, and reused across sessions — re-rendering at whatever rate the
    // audio device happens to be running would make two machines' factory
    // kits differ for no reason, and AudioFilePlayerNode already resamples
    // whatever a file's own rate is.
    const double sampleRate = 48000.0;

    // Seeded per file rather than bailing on the whole directory. The intent
    // was always "a file the user replaced or deleted stays that way", and
    // per-file honours that exactly — while still letting a later version
    // add a sound an existing install would otherwise never receive, which
    // is what the whole-directory check quietly prevented.
    auto writeOneShot = [&](const juce::String& name, std::vector<float> samples)
    {
        const auto file = dir.getChildFile(name + ".wav");
        if (file.existsAsFile())
            return;

        engine::normalizePeak(samples);
        juce::AudioBuffer<float> buffer(1, (int) samples.size());
        std::copy(samples.begin(), samples.end(), buffer.getWritePointer(0));
        engine::OfflineRenderer::writeWav(file, buffer, sampleRate);
    };

    // Three variants each, so "generic" doesn't mean "one option" — a user
    // who doesn't like the default can swap to another via the existing
    // per-pad Load... button without leaving the app.
    writeOneShot("Kick Tight",  engine::synthesizeKick(sampleRate, 180.0f, 55.0f, 15.0f, 150.0f, 2.0f));
    writeOneShot("Kick Punchy", engine::synthesizeKick(sampleRate, 160.0f, 45.0f, 25.0f, 250.0f, 3.0f));
    writeOneShot("Kick Deep",   engine::synthesizeKick(sampleRate, 120.0f, 35.0f, 40.0f, 400.0f, 1.5f));

    writeOneShot("Snare Crisp", engine::synthesizeSnare(sampleRate, 200.0f, 0.25f, 140.0f, 3000.0f, 201u));
    writeOneShot("Snare Fat",   engine::synthesizeSnare(sampleRate, 180.0f, 0.4f,  220.0f, 1800.0f, 202u));
    writeOneShot("Snare Tight", engine::synthesizeSnare(sampleRate, 220.0f, 0.2f,  100.0f, 2500.0f, 203u));

    writeOneShot("Hat Closed", engine::synthesizeHat(sampleRate, 7000.0f, 60.0f, 301u));
    writeOneShot("Hat Tight",  engine::synthesizeHat(sampleRate, 9000.0f, 35.0f, 302u));
    writeOneShot("Hat Bright", engine::synthesizeHat(sampleRate, 11000.0f, 90.0f, 303u));

    writeOneShot("Clap Classic", engine::synthesizeClap(sampleRate, 1500.0f, 120.0f, 401u));
    writeOneShot("Clap Tight",   engine::synthesizeClap(sampleRate, 1800.0f, 80.0f, 402u));
    writeOneShot("Clap Roomy",   engine::synthesizeClap(sampleRate, 1200.0f, 200.0f, 403u));

    // The sounds engine::DrumKitStyle's non-Classic kits are built from.
    // Same four generators, pushed harder: the industrial kick clips into
    // its own drive (which is what makes it read as a machine rather than a
    // drum), the industrial snare trades body for noise, and the sub kick
    // starts and ends low with a long tail so a halftime groove has
    // something to sit on.
    writeOneShot("Kick Industrial",  engine::synthesizeKick(sampleRate, 220.0f, 50.0f, 8.0f, 180.0f, 8.0f));
    writeOneShot("Kick Sub",         engine::synthesizeKick(sampleRate, 90.0f,  30.0f, 60.0f, 600.0f, 2.5f));
    writeOneShot("Snare Industrial", engine::synthesizeSnare(sampleRate, 320.0f, 0.12f, 180.0f, 4500.0f, 204u));
}

/** engine::padsForDrumKitStyle's pads for @p style, with each sample
    stem resolved against factoryDrumKitDirectory(). This resolution step is
    the whole reason the table itself lives in the engine layer and deals in
    stems: a file path is exactly the kind of thing neither that layer nor
    the model layer knows about. */
model::DrumKit MainComponent::kitForDrumKitStyle(engine::DrumKitStyle style) const
{
    const auto dir = factoryDrumKitDirectory();

    model::DrumKit kit;
    for (const auto& spec : engine::padsForDrumKitStyle(style))
    {
        model::DrumPad pad;
        pad.noteNumber     = spec.noteNumber;
        pad.label          = spec.label;
        pad.sound          = spec.sound;
        if (pad.sound.empty())
            pad.samplePath = dir.getChildFile(juce::String(spec.sampleStem) + ".wav")
                                .getFullPathName().toStdString();
        pad.gainDb         = spec.gainDb;
        pad.pan            = spec.pan;
        kit.pads.push_back(pad);
    }
    return kit;
}

/** The kit a new Drum track starts with: the Studio style. One definition
    rather than two, so the starting kit and its button can't drift apart. */
model::DrumKit MainComponent::defaultDrumKitWithFactorySamples() const
{
    return kitForDrumKitStyle(engine::DrumKitStyle::Studio);
}

/** The project that exists the moment the app opens — deliberately not also
    what "New Project" resets to (createEmptyProject() stays a blank synth
    track with an empty clip, on purpose: a user who explicitly asks for a
    new project most likely wants a clean canvas, not a demo). A drum track
    with a programmed loop and real sounds is what makes a *fresh launch*
    audible immediately rather than opening on silence twice over — an
    empty synth clip and a kit with nothing assigned to it. */
model::Song MainComponent::makeStarterSong() const
{
    model::Song song;

    // Everything is keyed off the guitar's lowest open string, because that is
    // the one pitch here that isn't free: the Modern Metal preset is drop
    // tuned, and a riff has to land on a string the guitar actually has (see
    // makeStarterGuitarRiffPattern). Deriving the bass and lead from the same
    // note is what puts every part in one key — the previous starter song
    // had a drop-C guitar riff against a synth clip in no particular key, and
    // they simply clashed.
    const auto guitarTone = model::presetForGuitarTone(engine::GuitarTone::ModernMetal);
    const int  keyRoot    = guitarTone.guitar.tuning[0];

    constexpr double kBar   = engine::kStarterBeatsPerBar;
    constexpr double kCycle = engine::kStarterCycleBeats;

    /** One clip, positioned. Every part below is placed the same way, and the
        arrangement is easier to read as lists of bars than as forty
        lines of struct-filling. */
    auto place = [&song](int trackId, engine::Pattern pattern, double startBeats)
    {
        model::Clip clip;
        clip.type        = model::ClipType::Instrument;
        clip.startBeats  = startBeats;
        clip.lengthBeats = pattern.lengthBeats;
        clip.pattern     = std::move(pattern);
        model::addClip(song, trackId, clip);
    };

    // --- Bass: enters at bar 5, and is the first track so that index 0 stays
    // an Instrument track, as it has always been.
    const auto bassPreset = model::presetForSynthTone(engine::SynthTone::CyberBass);

    const int bassId = model::addTrack(song, model::TrackType::Instrument, "Bass").id;
    song.tracks.back().synthSettings = bassPreset.synth;
    song.tracks.back().effectChain   = bassPreset.effectChain;
    song.tracks.back().gainDb        = engine::kStarterBassDb;
    // An octave above the guitar's low string: a bass under a drop tuning is
    // already at the bottom of what most speakers reproduce.
    const int bassRoot = keyRoot + 12;
    for (int cycle = 1; cycle < 4; ++cycle)
        place(bassId, engine::makeStarterBassPattern(bassRoot), (double) cycle * kCycle);

    // --- Drums: the only part playing from bar 1, so the song starts with
    // something rather than with a count of silence. Four contiguous cycles —
    // a gap between drum clips would be a hole in the song, since a track
    // with more than one clip really is silent between them.
    const int drumId = model::addTrack(song, model::TrackType::Drum, "Drums").id;
    song.tracks.back().drumKit = defaultDrumKitWithFactorySamples();

    place(drumId, engine::makeStarterDrumIntroPattern(), 0.0);
    place(drumId, engine::makeStarterDrumGroovePattern(false), kCycle);
    place(drumId, engine::makeStarterDrumGroovePattern(false), 2.0 * kCycle);
    place(drumId, engine::makeStarterDrumGroovePattern(true),  3.0 * kCycle); // fill to finish

    // --- Guitar: enters at bar 9. Given the Modern Metal tone rather than a
    // bare default so the pedal chain, the gate and the drop tuning are all on
    // screen and audible on first launch instead of being features you have to
    // know to go looking for.
    const int guitarId = model::addTrack(song, model::TrackType::Guitar, "Guitar").id;
    song.tracks.back().guitarSettings = guitarTone.guitar;
    song.tracks.back().effectChain    = guitarTone.effectChain;
    song.tracks.back().gainDb         = engine::kStarterGuitarDb;

    for (int cycle = 2; cycle < 4; ++cycle)
        place(guitarId, engine::makeStarterGuitarRiffPattern(keyRoot), (double) cycle * kCycle);

    // --- Lead: enters last, at bar 13, as two answering phrases. Two clips
    // rather than one four-bar clip on purpose — see makeStarterLeadPattern.
    const auto leadPreset = model::presetForSynthTone(engine::SynthTone::CyberLead);

    const int leadId = model::addTrack(song, model::TrackType::Instrument, "Lead").id;
    song.tracks.back().synthSettings = leadPreset.synth;
    song.tracks.back().effectChain   = leadPreset.effectChain;
    song.tracks.back().gainDb        = engine::kStarterLeadDb;

    const int leadRoot = keyRoot + 24; // two octaves up: melody register
    place(leadId, engine::makeStarterLeadPattern(leadRoot, 0), 3.0 * kCycle);
    place(leadId, engine::makeStarterLeadPattern(leadRoot, 1), 3.0 * kCycle + 2.0 * kBar);

    // --- Piano: enters with the bass at bar 5 and plays for one cycle, before
    // the guitar arrives. That is the one gap where a piano can be heard rather
    // than buried, and it is last in the list so the tracks before it stay put.
    const auto pianoTone = model::presetForPianoTone(engine::PianoTone::ConcertGrand);

    const int pianoId = model::addTrack(song, model::TrackType::Piano, "Piano").id;
    song.tracks.back().pianoSettings = pianoTone.piano;
    song.tracks.back().effectChain   = pianoTone.effectChain;

    place(pianoId, engine::makeStarterPianoPattern(keyRoot + 12), kCycle);

    return song;
}

} // namespace looper
