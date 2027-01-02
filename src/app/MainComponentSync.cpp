// Part of MainComponent: turning the song into what the engine plays, and automation lanes.

#include "app/MainComponentShared.h"

#include "engine/ClipSlot.h"
#include "engine/EffectSlotFactory.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace looper
{
/** model::PluginFormat -> the name JUCE's format manager uses. The document
    stores an enum so the file format doesn't depend on JUCE's spelling; this
    is the one place the two meet. */
static std::string pluginFormatName(model::PluginFormat format)
{
    switch (format)
    {
        case model::PluginFormat::VST3:      return "VST3";
        case model::PluginFormat::AudioUnit: return "AudioUnit";
        case model::PluginFormat::Unknown:   break;
    }
    return {};
}

/** Converts a track's model automation lanes into the engine's curve form.
    The engine can't use model::AutomationLane directly — `model` already
    depends on `engine`, so the dependency can't run both ways — and this is
    the single place the two representations meet, used by both live playback
    and the offline exporter. */
engine::TrackAutomation MainComponent::toTrackAutomation(int trackIndex)
{
    const auto&             track = history_.current().tracks[(size_t) trackIndex];
    engine::TrackAutomation curves;

    auto copyLane = [&track](model::TrackParam param, engine::AutomationCurve& into)
    {
        if (const auto* lane = track.lane(param))
        {
            for (const auto& point : lane->points())
                into.addPoint(point.beat, point.value);
            into.sortPoints();
        }
    };

    copyLane(model::TrackParam::Gain, curves.gain);
    copyLane(model::TrackParam::Pan, curves.pan);
    copyLane(model::TrackParam::SendLevel, curves.sendLevel);

    for (int s = 0; s < (int) track.effectChain.size(); ++s)
    {
        const auto& slot = track.effectChain[(size_t) s];

        const auto add = [&](const engine::EffectParam* param, int pluginParameter,
                             const model::AutomationLane* lane, float restingValue)
        {
            engine::EffectAutomation effect;
            effect.slot            = s;
            effect.param           = param;
            effect.pluginParameter = pluginParameter;
            effect.restingValue    = restingValue;
            if (lane != nullptr)
                for (const auto& point : lane->points())
                    effect.curve.addPoint(point.beat, point.value);
            curves.effects.push_back(std::move(effect));
        };

        if (slot.kind == model::EffectKind::Plugin)
        {
            if (slot.automation.empty())
                continue;
            if (const auto* node = engine_.trackPluginNode(trackIndex, s))
                for (const auto& [id, lane] : slot.automation)
                    if (const int parameter = node->parameterIndex(id); parameter >= 0 && ! lane.empty())
                        add(nullptr, parameter, &lane, 0.0f);
            continue;
        }

        // Every setting, automated or not: the engine puts back the ones that
        // were until now.
        const auto params = engine::toSlotParams(slot);
        for (const auto& param : engine::kEffectParams)
            if ((int) param.kind == (int) slot.kind)
            {
                const auto lane = slot.automation.find(param.key);
                add(&param, -1, lane != slot.automation.end() ? &lane->second : nullptr, params.*param.field);
            }
    }
    return curves;
}

/** A slot's settings for the engine, with those being automated where their
    curves have them at the playhead rather than where the knobs were left. */
engine::EffectSlotParams MainComponent::slotParamsNow(const model::EffectSlot& slot) const
{
    auto params = engine::toSlotParams(slot);
    if (! slot.automation.empty())
    {
        const double beat = uiTempoMap_.ppqFromSamples(engine_.playheadSamples());
        for (const auto& param : engine::kEffectParams)
            if ((int) param.kind == (int) slot.kind)
                if (const auto lane = slot.automation.find(param.key); lane != slot.automation.end() && ! lane->second.empty())
                    params.*param.field = param.toValue(lane->second.valueAt(beat));
    }
    return params;
}

/** The selected track's effect settings, for the automation pane's picker. */
std::vector<AutomationPane::Choice> MainComponent::automationChoices()
{
    std::vector<AutomationPane::Choice> choices;
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return choices;

    const auto& chain = history_.current().tracks[(size_t) selectedTrackIndex_].effectChain;
    for (int s = 0; s < (int) chain.size(); ++s)
    {
        const auto& slot  = chain[(size_t) s];
        const auto  group = juce::String(s + 1) + ". " + EffectChainPanel::slotLabel(slot);

        if (slot.kind == model::EffectKind::Plugin)
        {
            const auto* node = engine_.trackPluginNode(selectedTrackIndex_, s);
            if (node != nullptr && node->instance() != nullptr)
                for (auto* parameter : node->instance()->getParameters())
                    if (parameter->isAutomatable())
                        choices.push_back({ { {}, s, engine::PluginNode::parameterId(*parameter) },
                                            group, parameter->getName(64) });
        }
        else
        {
            for (const auto& param : engine::kEffectParams)
                if ((int) param.kind == (int) slot.kind)
                    choices.push_back({ { {}, s, param.key }, group, param.name });
        }
    }
    return choices;
}

void MainComponent::syncEngineTracks()
{
    const auto& song = history_.current();
    const int   n    = juce::jmin((int) song.tracks.size(), engine_.maxTracks());

    for (int i = 0; i < n; ++i)
    {
        const auto& track = song.tracks[(size_t) i];

        std::vector<engine::ClipSlot> slots;
        for (const auto& clip : track.clips)
        {
            if (clip.type != model::ClipType::Instrument)
                continue; // audio clips aren't sequenced

            engine::ClipSlot slot;
            slot.pattern     = clip.pattern;
            slot.startBeats  = clip.startBeats;
            slot.lengthBeats = clip.lengthBeats;
            slots.push_back(slot);
        }
        engine_.setTrackClips(i, slots);

        // Audio clips -> the track's own audio-clip player. Each Audio-type
        // clip becomes one AudioClipSlot, gated to its own
        // [startBeats, startBeats+lengthBeats) window exactly like the
        // instrument clips above. Unconditionally resubmitted every sync,
        // same as instrument clips — cheap, since AudioEngine caches decoded
        // audio by file path (see AudioEngine::setTrackAudioClips), so this
        // never re-decodes a file it's already loaded, even across tracks
        // that share one.
        std::vector<engine::AudioClipSpec> audioSpecs;
        for (const auto& clip : track.clips)
        {
            if (clip.type != model::ClipType::Audio || clip.audioFile.empty())
                continue;

            engine::AudioClipSpec spec;
            spec.file        = juce::File(clip.audioFile);
            spec.startBeats  = clip.startBeats;
            spec.lengthBeats = clip.lengthBeats;
            spec.gainDb      = clip.gainDb;
            spec.stretchFactor = warpFactorFor(clip);
            audioSpecs.push_back(spec);
        }
        // Submitted even when empty, which the guard here used to skip: the
        // engine holds the last list it was given, so deleting a track's only
        // audio clip left that clip still loaded and still playing, with
        // nothing on screen to explain it. "Unconditionally resubmitted" in
        // the comment above is only true if it's also submitted when there's
        // nothing to submit.
        engine_.setTrackAudioClips(i, audioSpecs);

        // Drum kit -> routes this track's notes to the drum sampler instead
        // of the synth (see InstrumentTrack::instrument — unlike audio
        // clips, the synth doesn't naturally stay silent without content, so
        // this has to be explicit). Unconditionally resubmitted every sync
        // for the same reason as the clip lists above: cheap, since
        // AudioEngine caches decoded samples by path.
        engine_.setTrackInstrument(i, track.type == model::TrackType::Drum   ? engine::TrackInstrument::Drum
                                    : track.type == model::TrackType::Guitar ? engine::TrackInstrument::Guitar
                                    : track.type == model::TrackType::Piano  ? engine::TrackInstrument::Piano
                                    : track.type == model::TrackType::Theremin ? engine::TrackInstrument::Theremin
                                    : track.type == model::TrackType::Sampler ? engine::TrackInstrument::Sampler
                                                                             : engine::TrackInstrument::Synth);

        if (track.type == model::TrackType::Guitar)
        {
            const auto& guitar = track.guitarSettings;
            engine_.setTrackGuitarSettings(i, guitar);
            engine_.setTrackGuitarTuning(i, guitar.tuning);
        }
        if (track.type == model::TrackType::Piano)
            engine_.setTrackPianoSettings(i, track.pianoSettings);
        if (track.type == model::TrackType::Theremin)
            engine_.setTrackThereminSettings(i, track.thereminSettings);
        // Given nothing by a track of another kind, so that it doesn't keep
        // hundreds of megabytes it isn't playing.
        engine_.setTrackSamplerSettings(i, track.type == model::TrackType::Sampler ? track.samplerSettings
                                                                                   : model::SamplerSettings {});
        if (track.type == model::TrackType::Drum)
        {
            // Pad solo is resolved here rather than on the audio thread: the
            // whole pad map is rebuilt and swapped on any kit change anyway,
            // so the engine only ever needs the effective mute. Same
            // "solo overrides, mute always wins" rule as track solo.
            const bool anyPadSoloed = std::any_of(track.drumKit.pads.begin(), track.drumKit.pads.end(),
                                                  [](const model::DrumPad& p) { return p.solo; });

            std::vector<engine::DrumPadSpec> padSpecs;
            for (const auto& pad : track.drumKit.pads)
            {
                engine::DrumPadSpec spec;
                spec.noteNumber     = pad.noteNumber;
                spec.file           = pad.samplePath.empty() ? juce::File() : juce::File(pad.samplePath);
                spec.sound          = pad.sound;
                spec.gainDb         = pad.gainDb;
                spec.pan            = pad.pan;
                spec.pitchSemitones = pad.pitchSemitones;
                spec.muted          = pad.muted || (anyPadSoloed && ! pad.solo);
                padSpecs.push_back(spec);
            }
            engine_.setTrackDrumKit(i, padSpecs);
        }

        engine_.setTrackMuted(i, track.muted);
        engine_.setTrackSolo(i, track.solo);
        engine_.setTrackGainDb(i, track.gainDb);
        engine_.setTrackPan(i, track.pan);

        // The session grid's column for this track. Empty slots are submitted
        // too — the index is the scene, so the list has to stay aligned with
        // Song::scenes even where there's nothing to play.
        std::vector<engine::SessionSlotData> sessionSlots;
        sessionSlots.reserve(track.sessionSlots.size());
        for (const auto& slot : track.sessionSlots)
        {
            engine::SessionSlotData data;
            data.hasClip = slot.hasClip && slot.clip.type == model::ClipType::Instrument;
            if (data.hasClip)
                data.pattern = slot.clip.pattern;
            sessionSlots.push_back(std::move(data));
        }
        engine_.setTrackSessionSlots(i, sessionSlots);
        engine_.setTrackSendLevel(i, track.sendLevel);

        const auto& synth = track.synthSettings;
        engine_.setTrackSynthWaveform(i, synth.waveform);
        engine_.setTrackSynthAttackMs(i, synth.attackMs);
        engine_.setTrackSynthDecayMs(i, synth.decayMs);
        engine_.setTrackSynthSustain(i, synth.sustain);
        engine_.setTrackSynthReleaseMs(i, synth.releaseMs);
        engine_.setTrackSynthFilterEnabled(i, synth.filterEnabled);
        engine_.setTrackSynthFilterMode(i, synth.filterMode);
        engine_.setTrackSynthFilterCutoff(i, synth.filterCutoff);
        engine_.setTrackSynthFilterResonance(i, synth.filterResonance);
        engine_.setTrackSynthGainDb(i, synth.gainDb);
        engine_.setTrackSynthFilterEnvAmount(i, synth.filterEnvAmount);
        engine_.setTrackSynthFilterEnvAttackMs(i, synth.filterEnvAttackMs);
        engine_.setTrackSynthFilterEnvDecayMs(i, synth.filterEnvDecayMs);
        engine_.setTrackSynthFilterEnvSustain(i, synth.filterEnvSustain);
        engine_.setTrackSynthFilterEnvReleaseMs(i, synth.filterEnvReleaseMs);
        engine_.setTrackSynthSubOscEnabled(i, synth.subOscEnabled);
        engine_.setTrackSynthSubOscLevel(i, synth.subOscLevel);
        engine_.setTrackSynthUnisonVoices(i, synth.unisonVoices);
        engine_.setTrackSynthUnisonDetuneCents(i, synth.unisonDetuneCents);
        engine_.setTrackSynthCharacter(i, synth.unisonWidth, synth.analog, synth.filterKeyTrack, synth.filterSteep);
        engine_.setTrackSynthMovement(i, movementOf(synth));
        engine_.setTrackSynthSources(i, sourcesOf(synth));

        // Sidechain routing: the document names the source by track *id*, the
        // engine addresses its pool by index, and this is the only place that
        // knows both. Resolving here (rather than storing an index) is what
        // stops deleting or reordering a track from silently re-pointing a
        // sidechain at whatever instrument inherited that slot.
        //
        // The last compressor with a source set wins if a chain somehow holds
        // two: the engine routes one detector per track, and picking the last
        // is at least a rule rather than an accident of iteration order.
        int sidechainSourceIndex = -1;
        for (const auto& slot : track.effectChain)
        {
            if (slot.kind != model::EffectKind::Compressor || slot.compressor.sidechainTrackId < 0)
                continue;

            const int sourceIndex = trackIndexForId(slot.compressor.sidechainTrackId);
            if (sourceIndex >= 0 && sourceIndex != i)
                sidechainSourceIndex = sourceIndex;
        }
        engine_.setTrackSidechainSource(i, sidechainSourceIndex);

        // Group-bus routing. Both sides go through the id->index bridge for
        // the same reason the sidechain does: the document names tracks by id
        // so that deleting or reordering one cannot silently re-route audio
        // into whatever inherited its slot.
        engine_.setTrackIsBus(i, track.type == model::TrackType::Bus);
        engine_.setTrackOutputBus(i, trackIndexForId(track.outputBusId));

        // The chain's shape, in order. Only pushed when it actually changed —
        // rebuilding resets every tail in the chain, so an unrelated edit must
        // not glitch a delay (see AudioEngine::setTrackEffectChain).
        std::vector<engine::EffectSlotSpec> chainSpecs;
        chainSpecs.reserve(track.effectChain.size());
        for (const auto& slot : track.effectChain)
        {
            engine::EffectSlotSpec spec;
            switch (slot.kind)
            {
                case model::EffectKind::Filter: spec.kind = engine::EffectNodeKind::Filter; break;
                case model::EffectKind::Delay:  spec.kind = engine::EffectNodeKind::Delay;  break;
                case model::EffectKind::Reverb: spec.kind = engine::EffectNodeKind::Reverb; break;
                case model::EffectKind::Drive:  spec.kind = engine::EffectNodeKind::Drive;  break;
                case model::EffectKind::Compressor: spec.kind = engine::EffectNodeKind::Compressor; break;
                case model::EffectKind::Tremolo:    spec.kind = engine::EffectNodeKind::Tremolo;    break;
                case model::EffectKind::Chorus:     spec.kind = engine::EffectNodeKind::Chorus;     break;
                case model::EffectKind::Wobble:     spec.kind = engine::EffectNodeKind::Wobble;     break;
                case model::EffectKind::Gate:       spec.kind = engine::EffectNodeKind::Gate;       break;
                case model::EffectKind::Eq:         spec.kind = engine::EffectNodeKind::Eq;         break;
                case model::EffectKind::Plugin:
                    spec.kind             = engine::EffectNodeKind::Plugin;
                    spec.pluginFormat     = pluginFormatName(slot.plugin.format);
                    spec.pluginIdentifier = slot.plugin.identifier;
                    spec.pluginState      = slot.plugin.state;
                    spec.pluginIsInstrument = slot.plugin.isInstrument;
                    break;
            }
            chainSpecs.push_back(std::move(spec));
        }
        // A rebuild destroys this track's nodes, hosted plugins included, so
        // any editor drawing one has to go first. Only on an actual rebuild —
        // closing plugin windows on every unrelated edit would be maddening.
        if (engine_.setTrackEffectChain(i, chainSpecs))
            closePluginEditors();

        // Parameters, one call per slot, addressed by position — a chain may
        // hold two filters, and "the filter" stops meaning anything then.
        for (size_t s = 0; s < track.effectChain.size(); ++s)
            engine_.setTrackEffectSlotParams(i, (int) s, slotParamsNow(track.effectChain[s]));

        // After the chain, whose plugins it has to look parameters up in.
        engine_.setTrackAutomation(i, toTrackAutomation(i));
    }
    engine_.setActiveTrackCount(n);

    // A mapped knob moves its target and nothing else.
    engine_.controllers().clearTaken();
    for (const auto& mapping : song.midiMappings)
        engine_.controllers().setTaken(mapping.channel, mapping.controller, true);

    // The arrangement just changed, so the loop it runs over has too. This is
    // the one place every clip edit passes through, which is why it lives
    // here rather than in each of them.
    updateLoopRegion();
}

/** The selected clip if it's an Audio clip that actually references a file,
    or nullptr. Everything the audio editor does needs all three of those to
    hold, so they're checked once here rather than at each call site. */
/** The time-stretch this clip needs to sit at the project's tempo.

    The tempo is taken *at the clip's start* rather than as one project-wide
    number, because with a tempo map there is no such single number. That is
    also this feature's honest v1 limit: a clip spanning a tempo change warps
    to the tempo it begins at and then drifts, which is a deliberate deferral
    (see docs/PLAN.md §29) rather than an oversight — warping across a ramp
    means a time-varying ratio and a different rendering strategy entirely. */
int MainComponent::trackIndexForId(int trackId) const
{
    if (trackId < 0)
        return -1;

    const auto& tracks = history_.current().tracks;
    for (int i = 0; i < (int) tracks.size(); ++i)
        if (tracks[(size_t) i].id == trackId)
            return i;

    // A source track that has since been deleted. Reported as "no sidechain"
    // rather than clamped to some other track — the routing is gone, and the
    // compressor falling back to its own input is the least surprising thing
    // that can happen.
    return -1;
}

/** Shows the selected audio clip in the editor, or a placeholder if the
    selection isn't one — the same is-it-this-kind gating the Synth, Drums
    and Guitar panes use. */
/** Hands the automation pane the selected track's lane for whichever
    parameter it is showing. */
void MainComponent::refreshAutomationPaneForSelected()
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
    {
        automationPane_.setNoTrackSelected();
        return;
    }

    const auto& track = history_.current().tracks[(size_t) selectedTrackIndex_];
    auto        target = automationPane_.target();

    const model::AutomationLane* lane = nullptr;
    if (target.isEffect())
    {
        // What the pane was showing may be gone: another track, or the effect
        // removed or moved.
        juce::String    name;
        AutomationRange range;
        range.topLabel    = "100%";
        range.bottomLabel = "0%";

        if (target.slot < (int) track.effectChain.size())
        {
            const auto& slot  = track.effectChain[(size_t) target.slot];
            const auto  label = EffectChainPanel::slotLabel(slot) + ": ";
            if (const auto found = slot.automation.find(target.key); found != slot.automation.end())
                lane = &found->second;

            if (slot.kind == model::EffectKind::Plugin)
            {
                const auto* node  = engine_.trackPluginNode(selectedTrackIndex_, target.slot);
                const int   index = node != nullptr ? node->parameterIndex(target.key) : -1;
                if (index >= 0)
                {
                    const auto* parameter = node->instance()->getParameters()[index];
                    name               = label + parameter->getName(64);
                    range.defaultValue = parameter->getValue();
                }
            }
            else if (const auto* param = engine::findEffectParam((engine::EffectNodeKind) (int) slot.kind,
                                                                 target.key.c_str()))
            {
                const auto shown = [param](float value)
                {
                    const float v = value * param->shownAs;
                    return (juce::String(v, std::abs(v) < 10.0f && v != std::round(v) ? 2 : 0) + param->unit).toStdString();
                };
                name               = label + param->name;
                range.topLabel     = shown(param->high);
                range.bottomLabel  = shown(param->low);
                range.defaultValue = param->toPosition(engine::toSlotParams(slot).*param->field);
            }
        }

        if (name.isEmpty())
        {
            target = {};
            lane   = nullptr;
        }
        automationPane_.setTarget(target, name, range);
    }

    // A track with no lane for this parameter gets an empty one rather than
    // nothing: an empty lane is a real state (no automation, sitting at the
    // static value) and is the one you start drawing into.
    if (! target.isEffect())
        lane = track.lane(target.param);

    automationPane_.setLane(track.name.empty()
                                ? ("Track " + juce::String(selectedTrackIndex_ + 1))
                                : juce::String(track.name),
                            track.type,
                            lane != nullptr ? *lane : model::AutomationLane {},
                            juce::jmax(16.0, songEndBeats()));
}

/** Commits a lane edited in the automation pane.

    One undo step per gesture, not per breakpoint: the pane reports the whole
    lane when a drag ends, which is the same "a drag is one edit" rule the
    mixer faders follow. */
void MainComponent::applyEditedAutomationLane(const AutomationTarget& target,
                                              const model::AutomationLane& lane)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    const int index = selectedTrackIndex_;

    history_.edit("Edit automation", [index, &target, &lane](model::Song& s)
    {
        if (index < 0 || index >= (int) s.tracks.size())
            return;

        auto& track = s.tracks[(size_t) index];

        if (target.isEffect())
        {
            if (target.slot >= (int) track.effectChain.size())
                return;
            auto& lanes = track.effectChain[(size_t) target.slot].automation;
            if (lane.empty())
                lanes.erase(target.key);
            else
                lanes[target.key] = lane;
            return;
        }

        // An emptied lane is erased rather than stored empty, so a track with
        // no automation carries no lanes at all — the state every serialization
        // and playback path already treats as "use the static value".
        if (lane.empty())
            track.automation.erase((int) target.param);
        else
            track.laneFor(target.param) = lane;
    });

    syncEngineTracks();
    arrangementView_.setSong(history_.current());
}

} // namespace looper
