// Part of MainComponent: mastering, mixer strips, faders and undoable drags.

#include "app/MainComponentShared.h"

#include "model/MasteringPresets.h"

#include <vector>

namespace looper
{
/** Pushes the document's mastering rack into the pane and the engine. The
    one place both are refreshed from the model, so undo, load and a preset
    click all land the same way. */
void MainComponent::updateMasteringControls()
{
    const auto& mastering = history_.current().mastering;
    masteringPane_.setSettings(mastering);
    engine_.setMastering(mastering);
}

/** Live tweak from the mastering pane — document in place, then the engine,
    same path as the master EQ sliders. The undo step is bracketed by the
    drag pair below rather than taken per move. */
void MainComponent::setMasteringSettings(const model::MasteringSettings& settings)
{
    history_.mutableCurrent().mastering = settings;
    engine_.setMastering(settings);
}

void MainComponent::beginMasteringDrag()
{
    masteringDragging_ = true;
    masteringDragFrom_ = history_.current().mastering;
}

void MainComponent::endMasteringDrag()
{
    if (! masteringDragging_)
        return;

    masteringDragging_ = false;

    commitStructDrag(history_, "Set mastering", masteringDragFrom_,
                     history_.current().mastering,
                     [](model::Song& s, const model::MasteringSettings& value)
    {
        s.mastering = value;
    });
}

/** One-click mastering starting points — see model::presetForMastering,
    which is what knows the values. One undo step, same shape as every other
    preset application here. */
void MainComponent::applyMasteringPreset(engine::MasteringPreset preset)
{
    const auto settings = model::presetForMastering(preset);
    history_.edit(std::string(engine::masteringPresetName(preset)) + " mastering",
                  [settings](model::Song& s) { s.mastering = settings; });

    updateMasteringControls();
    showStatus("Mastering: " + juce::String(engine::masteringPresetName(preset)));
}

void MainComponent::updateEditingLabel()
{
    const auto& song = history_.current();

    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) song.tracks.size())
    {
        editingLabel_.setText("No track selected", juce::dontSendNotification);
        return;
    }

    const auto& track = song.tracks[(size_t) selectedTrackIndex_];
    const auto  name  = track.name.empty() ? ("Track " + juce::String(selectedTrackIndex_ + 1))
                                           : juce::String(track.name);

    juce::String text = "Editing: " + name;
    if (! track.clips.empty())
    {
        text << "   |   Clip " << (selectedClipIndex_ + 1) << " of " << (int) track.clips.size();

        if (selectedClipIndex_ >= 0 && selectedClipIndex_ < (int) track.clips.size()
            && track.clips[(size_t) selectedClipIndex_].type == model::ClipType::Audio)
            text << "  (audio clip — not MIDI-editable)";
    }
    editingLabel_.setText(text, juce::dontSendNotification);
}

void MainComponent::updateMixerStrips()
{
    const auto& song = history_.current();

    // The buses anything may feed. Built once rather than per strip, and a bus
    // is excluded from its own list below — a bus feeding itself is a loop,
    // and a bus feeding another bus is not supported in this pass.
    std::vector<std::pair<int, juce::String>> buses;
    for (const auto& track : song.tracks)
        if (track.type == model::TrackType::Bus)
            buses.emplace_back(track.id, juce::String(track.name));

    for (int i = 0; i < engine_.maxTracks(); ++i)
    {
        auto* strip  = trackStrips_[i];
        const bool active = i < (int) song.tracks.size();
        strip->setVisible(active);

        if (active)
        {
            const auto& track = song.tracks[(size_t) i];
            strip->setTrackName(track.name.empty() ? ("Track " + juce::String(i + 1)) : juce::String(track.name));
            strip->setGainDb(track.gainDb);
            strip->setMuted(track.muted);
            strip->setSoloed(track.solo);
            strip->setSendLevel(track.sendLevel);
            strip->setPan(track.pan);

            if (track.type == model::TrackType::Bus)
            {
                // A bus always goes to the master here, so it gets no picker
                // rather than one offering a routing it cannot take.
                strip->setOutputOptions({}, -1);
            }
            else
            {
                strip->setOutputOptions(buses, track.outputBusId);
            }
        }
        strip->setSelected(i == selectedTrackIndex_);
    }

    layoutMixerView();

    // Only when the selection moves, so a refresh for any other reason doesn't
    // undo the user's own scrolling.
    if (selectedTrackIndex_ != mixerScrolledTo_)
    {
        mixerScrolledTo_ = selectedTrackIndex_;
        if (selectedTrackIndex_ >= 0 && selectedTrackIndex_ < trackCount())
            if (auto* strip = trackStrips_[selectedTrackIndex_])
            {
                const auto view = mixerViewport_.getViewArea();
                const auto want = strip->getBounds();
                if (want.getX() < view.getX())
                    mixerViewport_.setViewPosition(want.getX(), 0);
                else if (want.getRight() > view.getRight())
                    mixerViewport_.setViewPosition(want.getRight() - view.getWidth(), 0);
            }
    }
}

void MainComponent::updateDelayControls()
{
    const auto& d = history_.current().delay;
    delayButton.setToggleState(d.enabled, juce::dontSendNotification);
    delayTimeSlider.setValue(d.timeMs, juce::dontSendNotification);
    delayFbSlider.setValue(d.feedback * 100.0, juce::dontSendNotification);
    delayMixSlider.setValue(d.mix * 100.0, juce::dontSendNotification);
    delayOptions_.show(d.timeBeats, d.tone, d.pingPong);
    delayTimeSlider.setEnabled(d.timeBeats <= 0.0f);

    engine_.setMasterDelayEnabled(d.enabled);
    engine_.setMasterDelayTimeMs(d.timeMs);
    engine_.setMasterDelayFeedback(d.feedback);
    engine_.setMasterDelayMix(d.mix);
    engine_.setMasterDelayTone(d.tone);
    engine_.setMasterDelayPingPong(d.pingPong);
    engine_.setMasterDelayTimeBeats(d.timeBeats);
}

void MainComponent::updateFilterControls()
{
    const auto& f = history_.current().filter;
    filterButton.setToggleState(f.enabled, juce::dontSendNotification);
    filterModeBox_.setSelectedId(f.mode + 1, juce::dontSendNotification);
    filterCutoffSlider.setValue(f.cutoff, juce::dontSendNotification);
    filterResoSlider.setValue(f.resonance, juce::dontSendNotification);

    engine_.setMasterFilterEnabled(f.enabled);
    engine_.setMasterFilterMode(f.mode);
    engine_.setMasterFilterCutoff(f.cutoff);
    engine_.setMasterFilterResonance(f.resonance);
}

void MainComponent::updateReverbControls()
{
    const auto& rv = history_.current().reverb;
    reverbButton.setToggleState(rv.enabled, juce::dontSendNotification);
    reverbStyleBox_.setSelectedId((int) rv.style + 1, juce::dontSendNotification);
    reverbRoomSlider.setValue(rv.roomSize * 100.0, juce::dontSendNotification);
    reverbDampSlider.setValue(rv.damping * 100.0, juce::dontSendNotification);
    reverbMixSlider.setValue(rv.mix * 100.0, juce::dontSendNotification);

    engine_.setMasterReverbEnabled(rv.enabled);
    engine_.setMasterReverbRoomSize(rv.roomSize);
    engine_.setMasterReverbDamping(rv.damping);
    engine_.setMasterReverbMix(rv.mix);
    engine_.setMasterReverbStyle((int) rv.style);
}

void MainComponent::updateEqControls()
{
    const auto& eq = history_.current().eq;
    eqButton.setToggleState(eq.enabled, juce::dontSendNotification);
    eqBassSlider.setValue(eq.bassDb, juce::dontSendNotification);
    eqMidSlider.setValue(eq.midDb, juce::dontSendNotification);
    eqTrebleSlider.setValue(eq.trebleDb, juce::dontSendNotification);

    engine_.setMasterEqEnabled(eq.enabled);
    engine_.setMasterEqBassDb(eq.bassDb);
    engine_.setMasterEqMidDb(eq.midDb);
    engine_.setMasterEqTrebleDb(eq.trebleDb);

    eqCurveView_.setSettings(eq);
}

void MainComponent::updateSendBusControls()
{
    const auto& sb = history_.current().sendBus;
    sendBusButton.setToggleState(sb.enabled, juce::dontSendNotification);
    sendEffectTypeBox_.setSelectedId(sb.effectType == model::SendBusEffectType::Delay ? kSendDelayId : (int) sb.reverbStyle + 1,
                                     juce::dontSendNotification);
    sendRoomSlider.setValue(sb.roomSize * 100.0, juce::dontSendNotification);
    sendDampSlider.setValue(sb.damping * 100.0, juce::dontSendNotification);
    sendDelayTimeSlider.setValue(sb.delayTimeMs, juce::dontSendNotification);
    sendDelayFbSlider.setValue(sb.delayFeedback * 100.0, juce::dontSendNotification);
    sendDelayOptions_.show(sb.delayTimeBeats, sb.delayTone, sb.delayPingPong);
    sendDelayTimeSlider.setEnabled(sb.delayTimeBeats <= 0.0f);
    sendReturnSlider.setValue(sb.returnLevel * 100.0, juce::dontSendNotification);
    updateSendBusEffectVisibility();

    engine_.setSendBusEnabled(sb.enabled);
    engine_.setSendBusEffectType((int) sb.effectType);
    engine_.setSendBusReverbStyle((int) sb.reverbStyle);
    engine_.setSendBusRoomSize(sb.roomSize);
    engine_.setSendBusDamping(sb.damping);
    engine_.setSendBusDelayTimeMs(sb.delayTimeMs);
    engine_.setSendBusDelayFeedback(sb.delayFeedback);
    engine_.setSendBusDelayTone(sb.delayTone);
    engine_.setSendBusDelayPingPong(sb.delayPingPong);
    engine_.setSendBusDelayTimeBeats(sb.delayTimeBeats);
    engine_.setSendBusReturnLevel(sb.returnLevel);
}

void MainComponent::updateSendBusEffectVisibility()
{
    const bool isDelay = history_.current().sendBus.effectType == model::SendBusEffectType::Delay;
    sendRoomSlider.setVisible(! isDelay);
    sendDampSlider.setVisible(! isDelay);
    sendDelayTimeSlider.setVisible(isDelay);
    sendDelayFbSlider.setVisible(isDelay);
    sendDelayOptions_.setVisible(isDelay);
}

void MainComponent::setTrackGain(int index, float gainDb)
{
    // Live tweak: update the current document in place (not a separate undo step).
    auto& song = history_.mutableCurrent();
    if (index >= 0 && index < (int) song.tracks.size())
    {
        auto& track = song.tracks[(size_t) index];
        track.gainDb = gainDb;

        // The same global "Rec Auto" toggle arms every automatable per-track
        // parameter — touch whichever control you want to automate while it's
        // on (see also setTrackPan and setTrackSendLevel).
        if (recordAutomation_ && engine_.isPlaying())
            track.laneFor(model::TrackParam::Gain)
                 .addPoint(uiTempoMap_.ppqFromSamples(engine_.playheadSamples()), gainDb);
    }
    engine_.setTrackGainDb(index, gainDb);
}

/** Reads the value a fader controls, straight from the document. */
static float readFader(const model::Song& song, int index, MixerStrip::Fader fader)
{
    if (index < 0 || index >= (int) song.tracks.size())
        return 0.0f;

    const auto& track = song.tracks[(size_t) index];
    switch (fader)
    {
        case MixerStrip::Fader::Gain: return track.gainDb;
        case MixerStrip::Fader::Pan:  return track.pan;
        case MixerStrip::Fader::Send: return track.sendLevel;
    }
    return 0.0f;
}

static void writeFader(model::Song& song, int index, MixerStrip::Fader fader, float value)
{
    if (index < 0 || index >= (int) song.tracks.size())
        return;

    auto& track = song.tracks[(size_t) index];
    switch (fader)
    {
        case MixerStrip::Fader::Gain: track.gainDb    = value; break;
        case MixerStrip::Fader::Pan:  track.pan       = value; break;
        case MixerStrip::Fader::Send: track.sendLevel = value; break;
    }
}

static const char* faderName(MixerStrip::Fader fader)
{
    switch (fader)
    {
        case MixerStrip::Fader::Gain: return "Set track gain";
        case MixerStrip::Fader::Pan:  return "Set track pan";
        case MixerStrip::Fader::Send: return "Set track send";
    }
    return "Set track level";
}

/** Remembers where a fader was when it was grabbed. */
void MainComponent::beginFaderDrag(int trackIndex, MixerStrip::Fader fader)
{
    faderDragTrack_ = trackIndex;
    faderDragWhich_ = fader;
    faderDragFrom_  = readFader(history_.current(), trackIndex, fader);
    faderDragging_  = true;
}

/** Turns a whole fader drag into one undo step.

    The live changes during the drag go through mutableCurrent, so the audio
    follows the fader without hundreds of snapshots. On release the document is
    rewound to where the drag started and the final value committed as a single
    edit — which is what leaves exactly one step on the stack for the whole
    gesture.

    Mute and solo don't need this: a click is already one edit. A fader is
    hundreds of values, and one step each would bury the last real edit under a
    drag. */
void MainComponent::endFaderDrag(int trackIndex, MixerStrip::Fader fader)
{
    if (! faderDragging_ || faderDragTrack_ != trackIndex || faderDragWhich_ != fader)
        return;

    faderDragging_ = false;

    const float landedOn = readFader(history_.current(), trackIndex, fader);
    commitDrag(history_, faderName(fader), faderDragFrom_, landedOn,
               [trackIndex, fader](model::Song& s, float v) { writeFader(s, trackIndex, fader, v); });
}

/** Remembers an effect slot's parameters before a drag on one of its controls
    started — see EffectChainPanel::onSlotParamsDragStart. */
void MainComponent::beginEffectSlotParamsDrag(int slotIndex)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    const auto& chain = history_.current().tracks[(size_t) selectedTrackIndex_].effectChain;
    if (slotIndex < 0 || slotIndex >= (int) chain.size())
        return;

    effectSlotDragging_  = true;
    effectSlotDragTrack_ = selectedTrackIndex_;
    effectSlotDragIndex_ = slotIndex;
    effectSlotDragFrom_  = chain[(size_t) slotIndex];
}

/** Commits a whole effect-slot-parameters drag as one undo step, the
    commitStructDrag equivalent of endFaderDrag above — a slot's parameters
    are a struct of several fields changed together, not one number, so
    there's no meaningful tolerance to check against: any real change
    commits, equality is the whole test. */
void MainComponent::endEffectSlotParamsDrag(int slotIndex)
{
    if (! effectSlotDragging_ || effectSlotDragTrack_ != selectedTrackIndex_ || effectSlotDragIndex_ != slotIndex)
        return;

    effectSlotDragging_ = false;

    const auto& chain = history_.current().tracks[(size_t) selectedTrackIndex_].effectChain;
    if (slotIndex < 0 || slotIndex >= (int) chain.size())
        return;

    const auto landedOn   = chain[(size_t) slotIndex];
    const int  trackIndex = selectedTrackIndex_;

    commitStructDrag(history_, "Set effect parameters", effectSlotDragFrom_, landedOn,
                     [trackIndex, slotIndex](model::Song& s, const model::EffectSlot& value)
    {
        auto& c = s.tracks[(size_t) trackIndex].effectChain;
        if (slotIndex >= 0 && slotIndex < (int) c.size())
            c[(size_t) slotIndex] = value;
    });
}

/** Remembers a track's synth settings before a drag on one of the Synth
    pane's controls started — see SynthEditor::onSettingsDragStart. */
void MainComponent::beginSynthSettingsDrag()
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    synthSettingsDragging_  = true;
    synthSettingsDragTrack_ = selectedTrackIndex_;
    synthSettingsDragFrom_  = history_.current().tracks[(size_t) selectedTrackIndex_].synthSettings;
}

/** Commits a whole synth-settings drag as one undo step — the
    commitStructDrag equivalent of endEffectSlotParamsDrag above. */
void MainComponent::endSynthSettingsDrag()
{
    if (! synthSettingsDragging_ || synthSettingsDragTrack_ != selectedTrackIndex_)
        return;

    synthSettingsDragging_ = false;

    const int  trackIndex = selectedTrackIndex_;
    const auto landedOn   = history_.current().tracks[(size_t) trackIndex].synthSettings;

    commitStructDrag(history_, "Set synth settings", synthSettingsDragFrom_, landedOn,
                     [trackIndex](model::Song& s, const model::SynthSettings& value)
    {
        s.tracks[(size_t) trackIndex].synthSettings = value;
    });
}

/** Remembers the selected clip's gain before a drag on the audio editor's
    gain slider started, so the whole drag lands as one undo step rather than
    one per mouse-move — the same pair, for the same reason, as the synth and
    guitar settings drags. */
void MainComponent::beginClipGainDrag()
{
    const auto* clip = selectedAudioClip();
    if (clip == nullptr)
        return;

    clipGainDragging_   = true;
    clipGainDragTrack_  = selectedTrackIndex_;
    clipGainDragClip_   = selectedClipIndex_;
    clipGainDragFrom_   = clip->gainDb;
}

void MainComponent::endClipGainDrag()
{
    if (! clipGainDragging_
        || clipGainDragTrack_ != selectedTrackIndex_
        || clipGainDragClip_ != selectedClipIndex_)
        return;

    clipGainDragging_ = false;

    const auto* clip = selectedAudioClip();
    if (clip == nullptr)
        return;

    const int   trackIndex = clipGainDragTrack_;
    const int   clipIndex  = clipGainDragClip_;
    const float landedOn   = clip->gainDb;

    commitStructDrag(history_, "Set clip gain", clipGainDragFrom_, landedOn,
                     [trackIndex, clipIndex](model::Song& s, const float& value)
    {
        s.tracks[(size_t) trackIndex].clips[(size_t) clipIndex].gainDb = value;
    });
}

/** Remembers a track's guitar settings before a drag on one of the
    fretboard's controls started — see FretboardPane::onSettingsDragStart. */
void MainComponent::beginGuitarSettingsDrag()
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    guitarSettingsDragging_  = true;
    guitarSettingsDragTrack_ = selectedTrackIndex_;
    guitarSettingsDragFrom_  = history_.current().tracks[(size_t) selectedTrackIndex_].guitarSettings;
}

/** Commits a whole guitar-settings drag as one undo step — the
    commitStructDrag equivalent of endSynthSettingsDrag above. */
void MainComponent::endGuitarSettingsDrag()
{
    if (! guitarSettingsDragging_ || guitarSettingsDragTrack_ != selectedTrackIndex_)
        return;

    guitarSettingsDragging_ = false;

    const int  trackIndex = selectedTrackIndex_;
    const auto landedOn   = history_.current().tracks[(size_t) trackIndex].guitarSettings;

    commitStructDrag(history_, "Set guitar settings", guitarSettingsDragFrom_, landedOn,
                     [trackIndex](model::Song& s, const model::GuitarSettings& value)
    {
        s.tracks[(size_t) trackIndex].guitarSettings = value;
    });
}

/** Remembers a track's piano settings before a drag on one of the
    piano pane's controls started — see PianoPane::onSettingsDragStart. */
void MainComponent::beginPianoSettingsDrag()
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    pianoSettingsDragging_  = true;
    pianoSettingsDragTrack_ = selectedTrackIndex_;
    pianoSettingsDragFrom_  = history_.current().tracks[(size_t) selectedTrackIndex_].pianoSettings;
}

/** Commits a whole piano-settings drag as one undo step — the
    commitStructDrag equivalent of endSynthSettingsDrag above. */
void MainComponent::endPianoSettingsDrag()
{
    if (! pianoSettingsDragging_ || pianoSettingsDragTrack_ != selectedTrackIndex_)
        return;

    pianoSettingsDragging_ = false;

    const int  trackIndex = selectedTrackIndex_;
    const auto landedOn   = history_.current().tracks[(size_t) trackIndex].pianoSettings;

    commitStructDrag(history_, "Set piano settings", pianoSettingsDragFrom_, landedOn,
                     [trackIndex](model::Song& s, const model::PianoSettings& value)
    {
        s.tracks[(size_t) trackIndex].pianoSettings = value;
    });
}

/** Remembers a track's theremin settings before a drag on one of the
    theremin pane's controls started — see ThereminPane::onSettingsDragStart. */
void MainComponent::beginThereminSettingsDrag()
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    thereminSettingsDragging_  = true;
    thereminSettingsDragTrack_ = selectedTrackIndex_;
    thereminSettingsDragFrom_  = history_.current().tracks[(size_t) selectedTrackIndex_].thereminSettings;
}

/** Commits a whole theremin-settings drag as one undo step — the
    commitStructDrag equivalent of endSynthSettingsDrag above. */
void MainComponent::endThereminSettingsDrag()
{
    if (! thereminSettingsDragging_ || thereminSettingsDragTrack_ != selectedTrackIndex_)
        return;

    thereminSettingsDragging_ = false;

    const int  trackIndex = selectedTrackIndex_;
    const auto landedOn   = history_.current().tracks[(size_t) trackIndex].thereminSettings;

    commitStructDrag(history_, "Set theremin settings", thereminSettingsDragFrom_, landedOn,
                     [trackIndex](model::Song& s, const model::ThereminSettings& value)
    {
        s.tracks[(size_t) trackIndex].thereminSettings = value;
    });
}

/** Remembers a track's sampler settings before a drag on one of the
    sampler pane's controls started — see SamplerPane::onSettingsDragStart. */
void MainComponent::beginSamplerSettingsDrag()
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    samplerSettingsDragging_  = true;
    samplerSettingsDragTrack_ = selectedTrackIndex_;
    samplerSettingsDragFrom_  = history_.current().tracks[(size_t) selectedTrackIndex_].samplerSettings;
}

/** Commits a whole sampler-settings drag as one undo step — the
    commitStructDrag equivalent of endSynthSettingsDrag above. */
void MainComponent::endSamplerSettingsDrag()
{
    if (! samplerSettingsDragging_ || samplerSettingsDragTrack_ != selectedTrackIndex_)
        return;

    samplerSettingsDragging_ = false;

    const int  trackIndex = selectedTrackIndex_;
    const auto landedOn   = history_.current().tracks[(size_t) trackIndex].samplerSettings;

    commitStructDrag(history_, "Set sampler settings", samplerSettingsDragFrom_, landedOn,
                     [trackIndex](model::Song& s, const model::SamplerSettings& value)
    {
        s.tracks[(size_t) trackIndex].samplerSettings = value;
    });
}

/** Mutes or unmutes a track, as an undoable edit.

    Mute and solo go through the history where gain, pan and send level do
    not, and the difference is that these two are discrete. A click is one
    edit, so it makes one undo step. A fader is a drag of hundreds of values,
    and putting each on the stack would bury the last real edit under a
    hundred nudges — those stay live tweaks until there is somewhere to
    coalesce a whole drag into a single step.

    Undo reaches the audio as well as the document: refreshFromModel runs
    syncEngineTracks, which pushes every track's mute and solo back to the
    engine. Without that an undone mute would restore the checkbox and leave
    the track silent. */
void MainComponent::setTrackMuted(int index, bool muted)
{
    const auto& song = history_.current();
    if (index < 0 || index >= (int) song.tracks.size())
        return;

    if (song.tracks[(size_t) index].muted == muted)
        return; // nothing changed, so nothing worth an undo step

    history_.edit(muted ? "Mute track" : "Unmute track", [index, muted](model::Song& s)
    {
        s.tracks[(size_t) index].muted = muted;
    });

    engine_.setTrackMuted(index, muted);

    // Both views show mute, and either can set it, so both are refreshed from
    // the document here rather than by whichever one happened to be clicked.
    // Without this the tracks pane muted the audio and left its own icon
    // unchanged — indistinguishable from a button that does nothing.
    // MixerStrip::setMuted uses dontSendNotification, so this can't echo back.
    arrangementView_.setSong(history_.current());
    updateMixerStrips();
}

/** Solos or unsolos a track. Undoable for the same reason as mute — see
    setTrackMuted, which explains why the continuous controls are not. */
void MainComponent::setTrackSolo(int index, bool solo)
{
    const auto& song = history_.current();
    if (index < 0 || index >= (int) song.tracks.size())
        return;

    if (song.tracks[(size_t) index].solo == solo)
        return;

    history_.edit(solo ? "Solo track" : "Unsolo track", [index, solo](model::Song& s)
    {
        s.tracks[(size_t) index].solo = solo;
    });

    engine_.setTrackSolo(index, solo);
    updateMixerStrips();
}

/** Routes a track into a group bus, or back to the master (@p busTrackId -1).

    A real undo step rather than an in-place edit like the faders: this is a
    structural change to the mix, not a continuous control being dragged, and
    it is the kind of thing you want to be able to take back. */
void MainComponent::setTrackOutputBus(int index, int busTrackId)
{
    if (index < 0 || index >= trackCount())
        return;

    if (history_.current().tracks[(size_t) index].outputBusId == busTrackId)
        return; // repopulating the picker must not manufacture an undo step

    history_.edit("Route track", [index, busTrackId](model::Song& s)
    {
        if (index >= 0 && index < (int) s.tracks.size())
            s.tracks[(size_t) index].outputBusId = busTrackId;
    });

    syncEngineTracks();
    updateMixerStrips();
}

void MainComponent::setTrackPan(int index, float pan)
{
    auto& song = history_.mutableCurrent();
    if (index >= 0 && index < (int) song.tracks.size())
    {
        auto& track = song.tracks[(size_t) index];
        track.pan = pan;
        if (recordAutomation_ && engine_.isPlaying())
            track.laneFor(model::TrackParam::Pan)
                 .addPoint(uiTempoMap_.ppqFromSamples(engine_.playheadSamples()), pan);
    }
    engine_.setTrackPan(index, pan);
}

void MainComponent::setTrackSendLevel(int index, float level)
{
    auto& song = history_.mutableCurrent();
    if (index >= 0 && index < (int) song.tracks.size())
    {
        auto& track = song.tracks[(size_t) index];
        track.sendLevel = level;
        if (recordAutomation_ && engine_.isPlaying())
            track.laneFor(model::TrackParam::SendLevel)
                 .addPoint(uiTempoMap_.ppqFromSamples(engine_.playheadSamples()), level);
    }
    engine_.setTrackSendLevel(index, level);
}

} // namespace looper
