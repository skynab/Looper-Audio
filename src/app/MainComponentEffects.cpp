// Part of MainComponent: effect chains, plugins and MIDI learn.

#include "app/MainComponentShared.h"

#include "app/OfflineRenderJob.h"
#include "app/PluginProbe.h"
#include "engine/EffectSlotFactory.h"

#include <algorithm>
#include <vector>

namespace looper
{
/** Shows the selected track's insert effects. Unlike the Synth and Drums
    panes this applies to *every* track type — an audio track wants a filter
    as much as an instrument one does. */
void MainComponent::refreshEffectChainForSelected()
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
    {
        effectChain_.setNoTrackSelected();
        return;
    }

    // Populated before setChain, so that when setChain selects the stored
    // routing the item it names is already in the list — the other order
    // silently resets every sidechain to "this track" on load.
    const auto& tracks = history_.current().tracks;
    std::vector<std::pair<int, juce::String>> sources;
    sources.reserve(tracks.size());

    for (int i = 0; i < (int) tracks.size(); ++i)
    {
        if (i == selectedTrackIndex_)
            continue; // a track ducking itself is just an ordinary compressor
        sources.emplace_back(tracks[(size_t) i].id, juce::String(tracks[(size_t) i].name));
    }

    effectChain_.setSidechainSources(sources);
    effectChain_.setChain(tracks[(size_t) selectedTrackIndex_].effectChain);
}

/** Live tweak from the Track FX pane — updates the document in place (not a
    separate undo step per knob notch) and mirrors it into the engine, the
    same pattern the mixer faders and the Synth pane use. */
/** One chain slot's parameters in the engine's terms. `enabled` is the
    slot's own bypass, not the per-settings flag — bypass has to mean the same
    thing for a hosted plugin as for a built-in. */

// makeEffectNode and toSlotParams used to live here. They moved to
// engine/EffectSlotFactory.h when a *third* copy of the same mapping turned
// up in the bounce tool: the tool's copy had silently fallen behind the
// engine's, so the tool was measuring a different signal path from the one
// the app plays - which is the one thing it exists not to do.

/** Adds a slot to the end of the selected track's chain. Structural, so it
    goes through history_ — and adding a plugin rebuilds the engine chain,
    which is what instantiates it. */
void MainComponent::addEffectSlot(model::EffectKind kind, const model::PluginRef& plugin)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    const int  index        = selectedTrackIndex_;
    const auto type         = history_.current().tracks[(size_t) index].type;
    const bool isInstrument = kind == model::EffectKind::Plugin && plugin.isInstrument;
    if (isInstrument && (type == model::TrackType::Audio || type == model::TrackType::Bus))
    {
        showError("An instrument needs a track that plays notes - select or add one first");
        return;
    }

    capturePluginSettings();

    history_.edit(isInstrument ? "Choose instrument" : "Add effect", [index, kind, isInstrument, &plugin](model::Song& s)
    {
        model::EffectSlot slot;
        slot.kind    = kind;
        slot.enabled = true; // added because you want to hear it
        slot.delay.tone = 0.3f; // a new one starts a little worn, as real ones are
        slot.plugin  = plugin;

        auto& chain = s.tracks[(size_t) index].effectChain;
        const int trackId = s.tracks[(size_t) index].id;
        if (isInstrument && s.tracks[(size_t) index].hasPluginInstrument())
        {
            chain.front() = std::move(slot); // one at a time
            model::followEffectSlots(s.midiMappings, trackId, [](int old) { return old == 0 ? -1 : old; });
            return;
        }
        if (isInstrument)
            model::followEffectSlots(s.midiMappings, trackId, [](int old) { return old + 1; });
        chain.insert(isInstrument ? chain.begin() : chain.end(), std::move(slot));
    });

    // Any open editor belongs to a node the rebuild is about to delete.
    closePluginEditors();
    syncEngineTracks();
    refreshEffectChainForSelected();
    refreshFretboardForSelected();
    refreshPianoPaneForSelected();
    refreshThereminPaneForSelected();
    refreshSamplerPaneForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();

    // Choosing the sound is the next thing anyone does with a new instrument.
    if (isInstrument)
    {
        refreshSynthEditorForSelected();
        openPluginEditor(0);
    }
}

void MainComponent::removeEffectSlot(int slotIndex)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    capturePluginSettings();

    const int index = selectedTrackIndex_;
    history_.edit("Remove effect", [index, slotIndex](model::Song& s)
    {
        auto& chain = s.tracks[(size_t) index].effectChain;
        if (slotIndex < 0 || slotIndex >= (int) chain.size())
            return;
        chain.erase(chain.begin() + slotIndex);
        model::followEffectSlots(s.midiMappings, s.tracks[(size_t) index].id, [slotIndex](int old)
        {
            return old == slotIndex ? -1 : old > slotIndex ? old - 1 : old;
        });
    });

    closePluginEditors();
    syncEngineTracks();
    refreshSynthEditorForSelected(); // its own again, if that was a plugin instrument
    refreshEffectChainForSelected();
    refreshFretboardForSelected();
    refreshPianoPaneForSelected();
    refreshThereminPaneForSelected();
    refreshSamplerPaneForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
}

/** Moves a slot one place up or down. Order is the whole point of a chain, so
    this is a real document edit rather than a view-only sort. */
void MainComponent::moveEffectSlot(int slotIndex, int delta)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    // An instrument stays first: anything ahead of it would have nothing to work on.
    if (history_.current().tracks[(size_t) selectedTrackIndex_].hasPluginInstrument()
        && (slotIndex == 0 || slotIndex + delta == 0))
        return;

    capturePluginSettings();

    const int index = selectedTrackIndex_;
    history_.edit("Reorder effects", [index, slotIndex, delta](model::Song& s)
    {
        auto&     chain  = s.tracks[(size_t) index].effectChain;
        const int target = slotIndex + delta;
        if (slotIndex < 0 || slotIndex >= (int) chain.size() || target < 0 || target >= (int) chain.size())
            return;
        std::swap(chain[(size_t) slotIndex], chain[(size_t) target]);
        model::followEffectSlots(s.midiMappings, s.tracks[(size_t) index].id, [slotIndex, target](int old)
        {
            return old == slotIndex ? target : old == target ? slotIndex : old;
        });
    });

    closePluginEditors();
    syncEngineTracks();
    refreshEffectChainForSelected();
    refreshFretboardForSelected();
    refreshPianoPaneForSelected();
    refreshThereminPaneForSelected();
    refreshSamplerPaneForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
}

/** Bypass. Not structural — the node stays in the chain — so this is a live
    tweak straight into the document and the engine, with no rebuild and no
    plugin reinstantiation. */
void MainComponent::setEffectSlotBypass(int slotIndex, bool enabled)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    const auto& chain = history_.current().tracks[(size_t) selectedTrackIndex_].effectChain;
    if (slotIndex < 0 || slotIndex >= (int) chain.size())
        return;

    const int index = selectedTrackIndex_;
    history_.edit(enabled ? "Enable effect" : "Bypass effect", [index, slotIndex, enabled](model::Song& s)
    {
        s.tracks[(size_t) index].effectChain[(size_t) slotIndex].enabled = enabled;
    });

    const auto& updatedChain = history_.current().tracks[(size_t) selectedTrackIndex_].effectChain;
    engine_.setTrackEffectSlotParams(selectedTrackIndex_, slotIndex, slotParamsNow(updatedChain[(size_t) slotIndex]));
    refreshEffectChainForSelected();
    refreshFretboardForSelected();
    refreshPianoPaneForSelected();
    refreshThereminPaneForSelected();
    refreshSamplerPaneForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
}

/** A knob turn on a built-in slot: live, non-undoable per notch, same as the
    mixer faders. */
void MainComponent::setEffectSlotParams(const model::EffectSlot& slot, int slotIndex)
{
    changeEffectSlot(selectedTrackIndex_, slotIndex, slot);
}

void MainComponent::changeEffectSlot(int trackIndex, int slotIndex, const model::EffectSlot& slot)
{
    if (trackIndex < 0 || trackIndex >= trackCount())
        return;

    auto& chain = history_.mutableCurrent().tracks[(size_t) trackIndex].effectChain;
    if (slotIndex < 0 || slotIndex >= (int) chain.size())
        return;

    auto&      current = chain[(size_t) slotIndex];
    const auto before  = engine::toSlotParams(current);
    const auto after   = engine::toSlotParams(slot);
    auto       lanes   = std::move(current.automation); // the panel's copy may be behind
    current            = slot;
    current.automation = std::move(lanes);

    // Rec Auto writes down a knob being turned, as it does a fader.
    if (recordAutomation_ && engine_.isPlaying())
    {
        const double beat    = uiTempoMap_.ppqFromSamples(engine_.playheadSamples());
        bool         written = false;
        for (const auto& param : engine::kEffectParams)
            if ((int) param.kind == (int) slot.kind && before.*param.field != after.*param.field)
            {
                current.automation[param.key].addPoint(beat, param.toPosition(after.*param.field));
                written = true;
            }
        if (written)
        {
            engine_.setTrackAutomation(trackIndex, toTrackAutomation(trackIndex));
            if (trackIndex == selectedTrackIndex_)
                refreshAutomationPaneForSelected();
        }
    }

    engine_.setTrackEffectSlotParams(trackIndex, slotIndex, slotParamsNow(current));
}

juce::String MainComponent::mappingTargetName(const model::MidiMapping& mapping) const
{
    if (mapping.trackId == model::MidiMapping::kMaster)
        return "Master volume";

    const int index = trackIndexForId(mapping.trackId);
    if (index < 0)
        return "(deleted track)";

    const auto& track = history_.current().tracks[(size_t) index];
    const auto  name  = track.name.empty() ? "Track " + juce::String(index + 1) : juce::String(track.name);
    if (mapping.slot < 0)
        return name + ": " + AutomationPane::trackControlName(mapping.param);
    if (mapping.slot >= (int) track.effectChain.size())
        return name + ": (removed effect)";

    const auto&  slot    = track.effectChain[(size_t) mapping.slot];
    juce::String setting = mapping.key;
    if (const auto* param = engine::findEffectParam((engine::EffectNodeKind) (int) slot.kind, mapping.key.c_str()))
        setting = param->name;
    return name + ": " + EffectChainPanel::slotLabel(slot) + " " + setting;
}

/** Offers to give @p target to a knob, or to take it back from the one it has. */
void MainComponent::showLearnMenu(const model::MidiMapping& target)
{
    juce::PopupMenu menu;
    menu.addItem(1, "MIDI Learn - " + mappingTargetName(target));
    for (const auto& mapping : history_.current().midiMappings)
        if (mapping.sameTarget(target))
            menu.addItem(2, "Forget controller " + juce::String(mapping.controller) + " (channel "
                                + juce::String(mapping.channel) + ")");

    menu.showMenuAsync(juce::PopupMenu::Options{}.withMousePosition(),
                       [self = juce::Component::SafePointer<MainComponent>(this), target](int result)
    {
        if (self == nullptr)
            return;
        if (result == 1)
            self->startMidiLearn(target);
        else if (result == 2)
        {
            self->history_.edit("Forget MIDI controller", [&target](model::Song& s)
            {
                auto& all = s.midiMappings;
                all.erase(std::remove_if(all.begin(), all.end(),
                                         [&target](const model::MidiMapping& m) { return m.sameTarget(target); }),
                          all.end());
            });
            self->syncEngineTracks();
        }
    });
}

void MainComponent::startMidiLearn(const model::MidiMapping& target)
{
    engine_.refreshMidiInputs();
    if (! engine_.hasMidiInput())
    {
        showError("No MIDI controller is connected");
        return;
    }

    engine_.controllers().drain([](int, int, int) {}); // whatever moved before now
    midiLearnTarget_ = target;
    showStatus("Move a knob or fader for " + mappingTargetName(target) + "   (Esc to cancel)");
}

/** Everything mapped, each of which can be clicked to forget it. */
void MainComponent::showMidiMappings()
{
    const auto&     mappings = history_.current().midiMappings;
    juce::PopupMenu menu;

    {
        juce::PopupMenu learn;
        learn.addItem(1, "Master volume");
        menu.addSubMenu("Learn", learn);
    }
    menu.addSectionHeader(mappings.empty() ? "Nothing mapped - right-click a mixer fader, or use MIDI Learn in the Automation pane"
                                           : "Click one to forget it");
    for (int i = 0; i < (int) mappings.size(); ++i)
        menu.addItem(10 + i, "Controller " + juce::String(mappings[(size_t) i].controller) + ", channel "
                                 + juce::String(mappings[(size_t) i].channel) + "  -  "
                                 + mappingTargetName(mappings[(size_t) i]));

    menu.showMenuAsync(juce::PopupMenu::Options{}.withMousePosition(),
                       [self = juce::Component::SafePointer<MainComponent>(this)](int result)
    {
        if (self == nullptr || result == 0)
            return;
        if (result == 1)
        {
            self->startMidiLearn({});
            return;
        }
        const auto index = (size_t) (result - 10);
        self->history_.edit("Forget MIDI controller", [index](model::Song& s)
        {
            if (index < s.midiMappings.size())
                s.midiMappings.erase(s.midiMappings.begin() + (std::ptrdiff_t) index);
        });
        self->syncEngineTracks();
    });
}

void MainComponent::applyMidiControllers()
{
    engine_.controllers().drain([this](int channel, int controller, int value)
    {
        // The sustain pedal is for playing with, and from 120 up they are
        // messages like "all notes off" rather than controls.
        if (midiLearnTarget_.has_value() && controller != 64 && controller < 120)
        {
            auto mapping       = *midiLearnTarget_;
            mapping.channel    = channel;
            mapping.controller = controller;
            midiLearnTarget_.reset();

            history_.edit("MIDI Learn", [&mapping](model::Song& s) { model::learnMapping(s.midiMappings, mapping); });
            syncEngineTracks();
            showStatus("Controller " + juce::String(controller) + " now moves " + mappingTargetName(mapping));
        }

        // A copy: applying one writes to the document it came from.
        const auto mappings = history_.current().midiMappings;
        for (const auto& mapping : mappings)
            if (mapping.channel == channel && mapping.controller == controller)
                applyMidiMapping(mapping, (float) value / 127.0f);
    });
}

/** Moves what @p mapping names to @p position, 0..1 of its range, through the
    same functions as the mouse does, so that Rec Auto records it too. */
void MainComponent::applyMidiMapping(const model::MidiMapping& mapping, float position)
{
    if (mapping.trackId == model::MidiMapping::kMaster)
    {
        const auto range = masterSlider.getRange();
        masterSlider.setValue(range.getStart() + range.getLength() * (double) position, juce::sendNotificationSync);
        return;
    }

    const int index = trackIndexForId(mapping.trackId);
    if (index < 0 || index >= engine_.maxTracks())
        return;

    if (mapping.slot < 0)
    {
        const auto  range = automationRangeFor(mapping.param);
        const float value = range.minValue + (range.maxValue - range.minValue) * position;
        switch (mapping.param)
        {
            case model::TrackParam::Gain:      setTrackGain(index, value);      trackStrips_[index]->setGainDb(value);    break;
            case model::TrackParam::Pan:       setTrackPan(index, value);       trackStrips_[index]->setPan(value);       break;
            case model::TrackParam::SendLevel: setTrackSendLevel(index, value); trackStrips_[index]->setSendLevel(value); break;
        }
        return;
    }

    const auto& chain = history_.current().tracks[(size_t) index].effectChain;
    if (mapping.slot >= (int) chain.size())
        return;

    auto slot = chain[(size_t) mapping.slot];
    if (slot.kind == model::EffectKind::Plugin)
    {
        auto*     node      = engine_.trackPluginNode(index, mapping.slot);
        const int parameter = node != nullptr ? node->parameterIndex(mapping.key) : -1;
        if (parameter < 0)
            return;
        node->instance()->getParameters()[parameter]->setValueNotifyingHost(position);
        if (recordAutomation_ && engine_.isPlaying())
        {
            history_.mutableCurrent().tracks[(size_t) index].effectChain[(size_t) mapping.slot].automation[mapping.key]
                .addPoint(uiTempoMap_.ppqFromSamples(engine_.playheadSamples()), position);
            engine_.setTrackAutomation(index, toTrackAutomation(index));
            if (index == selectedTrackIndex_)
                refreshAutomationPaneForSelected();
        }
        return;
    }

    const auto* param = engine::findEffectParam((engine::EffectNodeKind) (int) slot.kind, mapping.key.c_str());
    if (param == nullptr)
        return; // the chain was replaced, by a preset say, and this isn't the effect it was
    engine::setSlotValue(slot, *param, param->toValue(position));
    changeEffectSlot(index, mapping.slot, slot);
    if (index == selectedTrackIndex_)
        refreshEffectChainForSelected();
}

/** Looks for plugins that are new or have changed. Each is looked into by a
    process of its own (see PluginProbe.h), one after another, with the app
    usable again on Cancel; what had been found by then is kept. */
void MainComponent::scanForPlugins(bool retryFailed)
{
    if (fileJob_ != nullptr)
        return;

    const auto candidates = engine_.pluginHost().pluginsToProbe(retryFailed);

    using Probed = std::vector<std::pair<engine::PluginCandidate, pluginprobe::Result>>;
    auto       probed    = std::make_shared<Probed>();
    const auto onScanned = [this, probed]
    {
        auto& host = engine_.pluginHost();
        int   bad = 0, notStarted = 0;
        for (const auto& [plugin, result] : *probed)
        {
            switch (result.outcome)
            {
                case pluginprobe::Outcome::Finished:   host.addProbed(plugin, result.found); break;
                case pluginprobe::Outcome::Crashed:    host.addFailure(plugin, "crashed"); ++bad; break;
                case pluginprobe::Outcome::TimedOut:   host.addFailure(plugin, "stopped responding"); ++bad; break;
                case pluginprobe::Outcome::NotStarted: ++notStarted; break;
                case pluginprobe::Outcome::Cancelled:  break;
            }
        }

        settings_.setValue("pluginScanCache", juce::String::fromUTF8(host.saveScanCache().c_str()));
        settings_.saveIfNeeded();
        effectChain_.setAvailablePlugins(host.knownPlugins(), (int) host.failedPlugins().size());

        const auto total = juce::String((int) host.knownPlugins().size()) + " plugin(s) available";
        if (notStarted > 0)
            showError("Could not start looking into " + juce::String(notStarted) + " plugin(s) - " + total);
        else if (bad > 0)
            showError(juce::String(bad) + " plugin(s) crashed or hung and won't be used - " + total);
        else
            showStatus(total);
    };

    if (candidates.empty())
    {
        onScanned(); // some may have been removed
        return;
    }

    fileJob_ = app::OfflineRenderJob::launch("Scanning plugins",
        [candidates, probed](app::OfflineRenderJob& job)
        {
            // Long enough for a big one to check its licence, or for its owner to
            // answer whatever it asks.
            constexpr int kTimeoutMs = 60000;

            for (size_t i = 0; i < candidates.size() && ! job.shouldAbort(); ++i)
            {
                job.report((double) i / (double) candidates.size(),
                           juce::String::fromUTF8(model::fileNameOf(candidates[i].identifier).c_str()));
                probed->emplace_back(candidates[i], pluginprobe::probe(candidates[i], pluginprobe::commandForThisApp,
                                                                       kTimeoutMs, [&job] { return job.shouldAbort(); }));
            }
        },
        [self = juce::Component::SafePointer<MainComponent>(this), onScanned](bool)
        {
            if (self == nullptr)
                return;
            self->fileJob_.reset();
            onScanned();
        });
}

/** Says which plugins were given up on and why, and offers to try them again. */
void MainComponent::showFailedPlugins()
{
    juce::StringArray lines;
    for (const auto& failure : engine_.pluginHost().failedPlugins())
        lines.add(juce::String::fromUTF8(model::fileNameOf(failure.plugin.identifier).c_str()) + "  -  "
                  + juce::String::fromUTF8(failure.reason.c_str()));

    constexpr int kMostShown = 20;
    const int     hidden     = lines.size() - kMostShown;
    if (hidden > 0)
    {
        lines.removeRange(kMostShown, hidden);
        lines.add("and " + juce::String(hidden) + " more");
    }

    const auto options = juce::MessageBoxOptions()
                             .withIconType(juce::MessageBoxIconType::InfoIcon)
                             .withTitle("Plugins that can't be used")
                             .withMessage("These crashed or stopped responding when they were looked into, so they "
                                          "are left alone. A new version is tried by itself.\n\n" + lines.joinIntoString("\n"))
                             .withButton("Try Them Again")
                             .withButton("Close")
                             .withAssociatedComponent(this);
    juce::AlertWindow::showAsync(options, [self = juce::Component::SafePointer<MainComponent>(this)](int result)
    {
        if (self != nullptr && result == 1)
            self->scanForPlugins(true);
    });
}

/** Opens a hosted plugin's own editor. */
void MainComponent::openPluginEditor(int slotIndex)
{
    auto* node = engine_.trackPluginNode(selectedTrackIndex_, slotIndex);
    if (node == nullptr || node->instance() == nullptr)
    {
        showError("That plugin isn't loaded on this machine");
        return;
    }

    // One window per plugin instance; re-opening focuses the existing one.
    for (auto* existing : pluginWindows_)
        if (existing->plugin() == node->instance())
        {
            existing->toFront(true);
            return;
        }

    auto* window = pluginWindows_.add(new PluginEditorWindow(node->instance()->getName(), *node->instance()));
    window->onCloseRequested = [this](PluginEditorWindow* w) { pluginWindows_.removeObject(w); };
}

/** Closes every plugin editor. Called before anything that rebuilds a chain,
    because the rebuild deletes the PluginNodes those editors are drawing —
    an editor outliving its processor is a crash, not a glitch. */
void MainComponent::closePluginEditors()
{
    pluginWindows_.clear();
}

} // namespace looper
