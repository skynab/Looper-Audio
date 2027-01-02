#include "PaneAudit.h"

#include <vector>

#include <algorithm>

#include <app/AnalyserPane.h>
#include <app/ApplyEffectsDialog.h>
#include <app/AudioEditorPane.h>
#include <app/DelayOptionsRow.h>
#include <app/MasteringPane.h>
#include <app/DrumsPane.h>
#include <engine/NoteOps.h>
#include <engine/PatternPlayback.h>
#include <app/EffectChainPanel.h>
#include <app/FileBrowserPanel.h>
#include <app/FretboardPane.h>
#include <app/MixerStrip.h>
#include <app/PianoPane.h>
#include <app/SessionView.h>
#include <app/SynthEditor.h>
#include <app/SamplerPane.h>
#include <app/ThereminPane.h>

using namespace looper;

namespace
{
    struct JuceFixture
    {
        juce::ScopedJuceInitialiser_GUI juce;
    };

    /** Button::triggerClick posts a message rather than calling back directly,
        so the queue has to be pumped before the callback has run. */
    void pump(int ms = 60)
    {
        juce::MessageManager::getInstance()->runDispatchLoopUntil(ms);
    }
}

TEST_CASE("Every pane's controls have something listening to them", "[gui][wiring]")
{
    // The other half of the layout audit. A control can be parented, sized and
    // hit-testable and still do nothing, because whoever added it never
    // assigned its callback — which is how the drive pedal's controls existed
    // for a commit while being unreachable.
    //
    // Read-on-demand controls are assigned an empty handler explicitly, so
    // "deliberately not reacted to" stays distinguishable from "nobody ever
    // wired this".
    JuceFixture fixture;

    DrumsPane drums;
    drums.connectCallbacks();
    paneaudit::requireWired(drums, "DrumsPane");

    SessionView session;
    paneaudit::requireWired(session, "SessionView");

    MixerStrip strip;
    paneaudit::requireWired(strip, "MixerStrip");

    EffectChainPanel fx;
    paneaudit::requireWired(fx, "EffectChainPanel");

    FileBrowserPanel files;
    paneaudit::requireWired(files, "FileBrowserPanel");

    FretboardPane fret;
    paneaudit::requireWired(fret, "FretboardPane");

    PianoPane piano;
    paneaudit::requireWired(piano, "PianoPane");

    ThereminPane theremin;
    paneaudit::requireWired(theremin, "ThereminPane");

    SamplerPane sampler;
    paneaudit::requireWired(sampler, "SamplerPane");

    SynthEditor synth;
    paneaudit::requireWired(synth, "SynthEditor");

    AudioEditorPane audio;
    // Shown against a file that doesn't exist: the pane must still parent and
    // wire everything, since that's exactly the state it's in for the frames
    // before a thumbnail loads (and permanently, for a clip whose file has
    // been moved).
    audio.setClip(juce::File("/nonexistent/take.wav"), 12.0, 0.0f, "Audio 1", 0xff3080ff);
    paneaudit::requireWired(audio, "AudioEditorPane");

    MasteringPane mastering;
    paneaudit::requireWired(mastering, "MasteringPane");

    ApplyEffectsDialog effects;
    paneaudit::requireWired(effects, "ApplyEffectsDialog");

    AnalyserPane analyser;
    paneaudit::requireWired(analyser, "AnalyserPane");
}

TEST_CASE("A mixer strip reports every move the user makes", "[gui][wiring]")
{
    // Five separate callbacks, and the strip is the only way to reach any of
    // them. One left unwired is a fader that moves and changes nothing.
    JuceFixture fixture;

    MixerStrip strip;
    strip.setVisible(true);
    strip.setBounds(0, 0, 120, 320);
    strip.resized();

    float gain = 0.0f,  send = -1.0f, pan = -99.0f;
    bool  muted = false, soloed = false;
    int   gains = 0, sends = 0, pans = 0, mutes = 0, solos = 0, routes = 0;
    int   routedTo = -99;

    strip.onGainChange = [&](float v) { gain = v;   ++gains; };
    strip.onSendChange = [&](float v) { send = v;   ++sends; };
    strip.onPanChange  = [&](float v) { pan  = v;   ++pans;  };
    strip.onMuteChange = [&](bool  v) { muted = v;  ++mutes; };
    strip.onSoloChange = [&](bool  v) { soloed = v; ++solos; };
    strip.onOutputBusChange = [&](int busId) { routedTo = busId; ++routes; };

    // The output picker only appears once there is a bus to pick, so it has to
    // be given one here — otherwise this test would silently stop covering it.
    strip.setOutputOptions({ { 7, "Drum Bus" } }, -1);
    strip.resized();

    std::vector<juce::Component*> controls;
    paneaudit::collectControls(strip, controls);

    // Each control on its own, and each must report something: five callbacks
    // checked together would let a dead fader hide behind a live one.
    int reportsBefore = 0;
    for (auto* control : controls)
    {
        reportsBefore = gains + sends + pans + mutes + solos + routes;

        if (auto* slider = dynamic_cast<juce::Slider*>(control))
            slider->setValue(slider->getMinimum()
                             + (slider->getMaximum() - slider->getMinimum()) * 0.25);
        else if (auto* button = dynamic_cast<juce::Button*>(control))
            button->triggerClick();
        else if (auto* box = dynamic_cast<juce::ComboBox*>(control))
            box->setSelectedItemIndex(box->getSelectedItemIndex() == 0 ? 1 : 0);

        pump();

        INFO("control " << (control->getName().isEmpty() ? juce::String("(unnamed)")
                                                         : control->getName())
             << " reported nothing");
        REQUIRE(gains + sends + pans + mutes + solos + routes > reportsBefore);
    }

    INFO("gain " << gains << " send " << sends << " pan " << pans
         << " mute " << mutes << " solo " << solos << " route " << routes);
    REQUIRE(gains > 0);
    REQUIRE(sends > 0);
    REQUIRE(pans > 0);
    REQUIRE(mutes > 0);
    REQUIRE(solos > 0);
    REQUIRE(routes > 0);

    // The values reported are the ones the controls were set to, not defaults.
    REQUIRE(muted);
    REQUIRE(soloed);
    REQUIRE(pan != -99.0f);
    REQUIRE(send >= 0.0f);
    // The bus's id, not its position in the list — the encoding the picker
    // uses is exactly where a routing silently points at the wrong track.
    REQUIRE(routedTo == 7);
}

TEST_CASE("The effect panel reports a parameter change for every kind", "[gui][wiring]")
{
    // Each kind shows its own controls. A kind whose controls were never
    // hooked to pushParams would be an effect whose knobs move and do nothing
    // — and each kind has to be checked, since they are wired separately.
    JuceFixture fixture;

    std::vector<model::EffectSlot> chain;
    for (auto kind : { model::EffectKind::Filter, model::EffectKind::Delay,
                       model::EffectKind::Reverb, model::EffectKind::Drive,
                       model::EffectKind::Compressor, model::EffectKind::Tremolo,
                       model::EffectKind::Chorus, model::EffectKind::Wobble })
    {
        model::EffectSlot slot;
        slot.kind    = kind;
        slot.enabled = true;
        chain.push_back(slot);
    }

    for (int selected = 0; selected < (int) chain.size(); ++selected)
    {
        EffectChainPanel panel;
        panel.setVisible(true);
        panel.setBounds(0, 0, 700, 420);
        panel.setChain(chain);
        panel.selectSlotForTesting(selected);
        panel.resized();

        int reports = 0;
        panel.onSlotParamsChanged = [&reports](const model::EffectSlot&, int) { ++reports; };

        std::vector<juce::Component*> controls;
        paneaudit::collectControls(panel, controls);

        // One control at a time. Nudging them all together and asking for any
        // report at all is too weak: a kind with five controls would pass with
        // four of them wired, which is exactly the bug being looked for.
        int checked = 0;
        for (auto* control : controls)
        {
            if (! paneaudit::effectivelyVisible(panel, control))
                continue;

            auto* slider = dynamic_cast<juce::Slider*>(control);
            if (slider == nullptr)
                continue;

            const int before = reports;
            slider->setValue(slider->getMinimum()
                             + (slider->getMaximum() - slider->getMinimum()) * 0.4);
            pump();

            INFO("effect kind index " << selected << ", slider "
                 << (slider->getName().isEmpty() ? juce::String("(unnamed)") : slider->getName())
                 << " reported " << (reports - before) << " change(s)");
            REQUIRE(reports > before);
            ++checked;
        }

        INFO("effect kind index " << selected << " showed " << checked << " slider(s)");
        REQUIRE(checked > 0); // a kind showing no controls would pass vacuously
    }
}

TEST_CASE("The effect panel brackets every slider drag, for every kind", "[gui][wiring]")
{
    // A slider that fires onSlotParamsChanged (checked above) but never
    // reports onSlotParamsDragStart/End would still commit live values while
    // dragging and simply never become undoable — the same class of gap
    // "wired to move the value" and "wired to be undoable" leaves open.
    // juce::Slider's onDragStart/onDragEnd are ordinary std::function
    // members, so they're called directly here rather than needing a real
    // simulated mouse drag.
    JuceFixture fixture;

    std::vector<model::EffectSlot> chain;
    for (auto kind : { model::EffectKind::Filter, model::EffectKind::Delay,
                       model::EffectKind::Reverb, model::EffectKind::Drive,
                       model::EffectKind::Compressor, model::EffectKind::Tremolo,
                       model::EffectKind::Chorus, model::EffectKind::Wobble })
    {
        model::EffectSlot slot;
        slot.kind    = kind;
        slot.enabled = true;
        chain.push_back(slot);
    }

    for (int selected = 0; selected < (int) chain.size(); ++selected)
    {
        EffectChainPanel panel;
        panel.setVisible(true);
        panel.setBounds(0, 0, 700, 420);
        panel.setChain(chain);
        panel.selectSlotForTesting(selected);
        panel.resized();

        int starts = 0, ends = 0;
        int startedSlot = -1, endedSlot = -1;
        panel.onSlotParamsDragStart = [&](int i) { ++starts; startedSlot = i; };
        panel.onSlotParamsDragEnd   = [&](int i) { ++ends; endedSlot = i; };

        std::vector<juce::Component*> controls;
        paneaudit::collectControls(panel, controls);

        int checked = 0;
        for (auto* control : controls)
        {
            if (! paneaudit::effectivelyVisible(panel, control))
                continue;

            auto* slider = dynamic_cast<juce::Slider*>(control);
            if (slider == nullptr)
                continue;

            REQUIRE(slider->onDragStart);
            REQUIRE(slider->onDragEnd);

            const int startsBefore = starts, endsBefore = ends;
            slider->onDragStart();
            slider->onDragEnd();

            INFO("effect kind index " << selected << ", slider "
                 << (slider->getName().isEmpty() ? juce::String("(unnamed)") : slider->getName()));
            REQUIRE(starts == startsBefore + 1);
            REQUIRE(ends == endsBefore + 1);
            REQUIRE(startedSlot == selected);
            REQUIRE(endedSlot == selected);
            ++checked;
        }

        INFO("effect kind index " << selected << " showed " << checked << " slider(s)");
        REQUIRE(checked > 0);
    }
}

TEST_CASE("The synth editor reports its parameter changes", "[gui][wiring]")
{
    JuceFixture fixture;

    SynthEditor editor;
    editor.setVisible(true);
    editor.setBounds(0, 0, 700, 420);

    // setSettings is what reveals the controls — without it the editor shows
    // its placeholder and the sweep below finds nothing to check. The
    // checked > 0 assertion is there so that state fails loudly rather than
    // passing vacuously, which is what it did on the first run of this test.
    editor.setSettings(model::SynthSettings {});
    editor.resized();

    int reports = 0;
    editor.onSettingsChanged = [&reports](const model::SynthSettings&) { ++reports; };

    std::vector<juce::Component*> controls;
    paneaudit::collectControls(editor, controls);

    // Per control, for the same reason as the effect panel: any-of-them is
    // satisfied by a single wired slider among a dozen dead ones.
    int checked = 0;
    for (auto* control : controls)
    {
        auto* slider = dynamic_cast<juce::Slider*>(control);
        if (slider == nullptr || ! paneaudit::effectivelyVisible(editor, control))
            continue;

        const int before = reports;
        slider->setValue(slider->getMinimum()
                         + (slider->getMaximum() - slider->getMinimum()) * 0.6);
        pump();

        INFO("synth slider " << (slider->getName().isEmpty() ? juce::String("(unnamed)")
                                                             : slider->getName())
             << " reported " << (reports - before) << " change(s)");
        REQUIRE(reports > before);
        ++checked;
    }

    REQUIRE(checked > 0);
}

TEST_CASE("The synth editor brackets every slider drag", "[gui][wiring]")
{
    // Same gap as the effect panel's equivalent test: onSettingsChanged
    // firing (checked above) doesn't prove onSettingsDragStart/End also
    // fire, and those are what make a drag undoable rather than merely live.
    JuceFixture fixture;

    SynthEditor editor;
    editor.setVisible(true);
    editor.setBounds(0, 0, 700, 420);
    editor.setSettings(model::SynthSettings {});
    editor.resized();

    int starts = 0, ends = 0;
    editor.onSettingsDragStart = [&] { ++starts; };
    editor.onSettingsDragEnd   = [&] { ++ends; };

    std::vector<juce::Component*> controls;
    paneaudit::collectControls(editor, controls);

    int checked = 0;
    for (auto* control : controls)
    {
        auto* slider = dynamic_cast<juce::Slider*>(control);
        if (slider == nullptr || ! paneaudit::effectivelyVisible(editor, control))
            continue;

        REQUIRE(slider->onDragStart);
        REQUIRE(slider->onDragEnd);

        const int startsBefore = starts, endsBefore = ends;
        slider->onDragStart();
        slider->onDragEnd();

        INFO("synth slider " << (slider->getName().isEmpty() ? juce::String("(unnamed)")
                                                             : slider->getName()));
        REQUIRE(starts == startsBefore + 1);
        REQUIRE(ends == endsBefore + 1);
        ++checked;
    }

    REQUIRE(checked > 0);
}

TEST_CASE("The fretboard brackets every slider drag", "[gui][wiring]")
{
    // Same gap as the synth editor's and effect panel's equivalent tests:
    // onSettingsChanged firing doesn't prove onSettingsDragStart/End also
    // fire, and those are what make a drag undoable rather than merely live.
    JuceFixture fixture;

    FretboardPane pane;
    pane.setVisible(true);
    pane.setBounds(0, 0, 900, 600);
    pane.setSettings(model::GuitarSettings {});
    pane.resized();

    int starts = 0, ends = 0;
    pane.onSettingsDragStart = [&] { ++starts; };
    pane.onSettingsDragEnd   = [&] { ++ends; };

    std::vector<juce::Component*> controls;
    paneaudit::collectControls(pane, controls);

    int checked = 0;
    for (auto* control : controls)
    {
        auto* slider = dynamic_cast<juce::Slider*>(control);
        if (slider == nullptr || ! paneaudit::effectivelyVisible(pane, control))
            continue;

        REQUIRE(slider->onDragStart);
        REQUIRE(slider->onDragEnd);

        const int startsBefore = starts, endsBefore = ends;
        slider->onDragStart();
        slider->onDragEnd();

        INFO("fretboard slider " << (slider->getName().isEmpty() ? juce::String("(unnamed)")
                                                                  : slider->getName()));
        REQUIRE(starts == startsBefore + 1);
        REQUIRE(ends == endsBefore + 1);
        ++checked;
    }

    REQUIRE(checked > 0);
}

TEST_CASE("The drums pane reports adding and removing a pad", "[gui][wiring]")
{
    // connectCallbacks() wires the two halves through to the pane's own
    // outputs. If it missed one, the button would work internally and the app
    // would never hear about it.
    JuceFixture fixture;

    DrumsPane pane;
    pane.setVisible(true);
    pane.setBounds(0, 0, 900, 500);
    pane.connectCallbacks();

    engine::Pattern pattern;
    pattern.lengthBeats = 4.0;
    pane.setKit(model::makeDefaultDrumKit().pads, pattern);
    pane.resized();

    int added = 0, removed = 0;
    pane.onPadAdded   = [&added] { ++added; };
    pane.onPadRemoved = [&removed](int) { ++removed; };

    std::vector<juce::Component*> controls;
    paneaudit::collectControls(pane, controls);

    for (auto* control : controls)
    {
        const auto name = control->getName();
        if (name == "Add Pad" || name == "Remove Pad")
            if (auto* button = dynamic_cast<juce::Button*>(control))
                button->triggerClick();
    }

    pump();

    INFO("added " << added << " removed " << removed);
    REQUIRE(added > 0);
    REQUIRE(removed > 0);
}

TEST_CASE("Any built-in drum sound can be chosen for any pad", "[gui][wiring]")
{
    JuceFixture fixture;

    // In the menu once each, under the kit it is named for.
    size_t listed = 0;
    for (const auto& group : DrumKitEditor::soundGroups())
    {
        INFO(group.name);
        REQUIRE(group.sounds.size() >= 5);
        listed += group.sounds.size();
    }
    REQUIRE(listed == engine::drumModelSpecs().size());
    REQUIRE(DrumKitEditor::soundGroups().size() == 4);

    DrumKitEditor editor;
    editor.setBounds(0, 0, 320, 500);
    editor.setPads(model::makeDefaultDrumKit().pads);

    std::vector<std::pair<int, std::string>> chosen;
    editor.onSoundChosen = [&](int pad, const std::string& id) { chosen.push_back({ pad, id }); };
    editor.chooseSound(2, "brush-hat");
    editor.chooseSound(99, "brush-hat"); // a pad removed while the menu was open
    REQUIRE(chosen == std::vector<std::pair<int, std::string>> { { 2, "brush-hat" } });
}

TEST_CASE("Each piano slider changes one setting, inside one undo bracket", "[gui][wiring]")
{
    JuceFixture fixture;

    PianoPane pane;
    pane.setVisible(true);
    pane.setBounds(0, 0, 900, 600);

    int starts = 0, ends = 0, changes = 0;
    model::PianoSettings latest;
    pane.onSettingsDragStart = [&] { ++starts; };
    pane.onSettingsDragEnd   = [&] { ++ends; };
    pane.onSettingsChanged   = [&](const model::PianoSettings& s) { latest = s; ++changes; };

    const model::PianoSettings original;
    pane.setSettings(original);
    REQUIRE(changes == 0); // showing a track is not an edit

    std::vector<juce::Component*> controls;
    paneaudit::collectControls(pane, controls);

    std::vector<model::PianoSettings> results;
    for (auto* control : controls)
    {
        auto* slider = dynamic_cast<juce::Slider*>(control);
        if (slider == nullptr)
            continue;

        INFO("slider " << slider->getName());
        pane.setSettings(original);

        const int startsBefore = starts, endsBefore = ends, changesBefore = changes;
        slider->onDragStart();
        slider->setValue(slider->getMinimum(), juce::sendNotificationSync);
        slider->onDragEnd();

        REQUIRE(starts == startsBefore + 1);
        REQUIRE(ends == endsBefore + 1);
        REQUIRE(changes == changesBefore + 1);
        REQUIRE_FALSE(latest == original);

        // Two sliders producing the same result would mean both drive the
        // same setting and another is unreachable.
        for (const auto& other : results)
            REQUIRE_FALSE(latest == other);
        results.push_back(latest);
    }
    REQUIRE(results.size() == 11);
}

TEST_CASE("Every piano tone button asks for its own tone", "[gui][wiring]")
{
    JuceFixture fixture;

    PianoPane pane;
    pane.setVisible(true);
    pane.setBounds(0, 0, 900, 600);
    pane.setSettings(model::PianoSettings {});

    std::vector<engine::PianoTone> requested;
    pane.onPianoToneRequested = [&](engine::PianoTone tone) { requested.push_back(tone); };

    std::vector<juce::Component*> controls;
    paneaudit::collectControls(pane, controls);
    for (auto* control : controls)
        if (auto* button = dynamic_cast<juce::TextButton*>(control))
            if (button->onClick)
                button->onClick();

    REQUIRE((int) requested.size() == engine::kNumPianoTones);
    for (int i = 0; i < engine::kNumPianoTones; ++i)
        REQUIRE(requested[(size_t) i] == (engine::PianoTone) i);
}

TEST_CASE("Each theremin slider changes one setting, inside one undo bracket", "[gui][wiring]")
{
    JuceFixture fixture;

    ThereminPane pane;
    pane.setVisible(true);
    pane.setBounds(0, 0, 900, 600);

    int starts = 0, ends = 0, changes = 0;
    model::ThereminSettings latest;
    pane.onSettingsDragStart = [&] { ++starts; };
    pane.onSettingsDragEnd   = [&] { ++ends; };
    pane.onSettingsChanged   = [&](const model::ThereminSettings& s) { latest = s; ++changes; };

    const model::ThereminSettings original;
    pane.setSettings(original);
    REQUIRE(changes == 0); // showing a track is not an edit

    std::vector<juce::Component*> controls;
    paneaudit::collectControls(pane, controls);

    std::vector<model::ThereminSettings> results;
    for (auto* control : controls)
    {
        auto* slider = dynamic_cast<juce::Slider*>(control);
        if (slider == nullptr)
            continue;

        INFO("slider " << slider->getName());
        pane.setSettings(original);

        const int startsBefore = starts, endsBefore = ends, changesBefore = changes;
        slider->onDragStart();
        slider->setValue(slider->getMinimum(), juce::sendNotificationSync);
        slider->onDragEnd();

        REQUIRE(starts == startsBefore + 1);
        REQUIRE(ends == endsBefore + 1);
        REQUIRE(changes == changesBefore + 1);
        REQUIRE_FALSE(latest == original);

        // Two sliders producing the same result would mean both drive the
        // same setting and another is unreachable.
        for (const auto& other : results)
            REQUIRE_FALSE(latest == other);
        results.push_back(latest);
    }
    REQUIRE(results.size() == 6);
}

TEST_CASE("Each synth slider changes one setting of its own", "[gui][wiring]")
{
    JuceFixture fixture;

    SynthEditor editor;
    editor.setVisible(true);
    editor.setBounds(0, 0, 900, 600);

    model::SynthSettings latest;
    editor.onSettingsChanged = [&](const model::SynthSettings& s) { latest = s; };

    std::vector<juce::Component*> controls;
    paneaudit::collectControls(editor, controls);

    const model::SynthSettings        original;
    std::vector<model::SynthSettings> results;
    for (auto* control : controls)
    {
        auto* slider = dynamic_cast<juce::Slider*>(control);
        if (slider == nullptr)
            continue;

        INFO("slider " << slider->getName());
        editor.setSettings(original);
        latest = original;
        slider->setValue(slider->getMaximum(), juce::sendNotificationSync);
        if (latest == original) // already at the top
            slider->setValue(slider->getMinimum(), juce::sendNotificationSync);
        REQUIRE_FALSE(latest == original);
        for (const auto& other : results)
            REQUIRE_FALSE(latest == other);
        results.push_back(latest);

        // And shows what it set.
        const double shown = slider->getValue();
        editor.setSettings(latest);
        REQUIRE(std::abs(slider->getValue() - shown) < 0.02);
    }
    REQUIRE(results.size() == 32);
}

TEST_CASE("The mastering pane shows and changes which reverb it uses", "[gui][wiring]")
{
    JuceFixture fixture;

    MasteringPane pane;
    pane.setVisible(true);
    pane.setBounds(0, 0, 700, 600);
    model::MasteringSettings settings;
    settings.reverbStyle = model::ReverbStyle::Classic;
    pane.setSettings(settings);

    std::vector<juce::Component*> controls;
    paneaudit::collectControls(pane, controls);
    juce::ComboBox* box = nullptr;
    for (auto* control : controls)
        if (auto* found = dynamic_cast<juce::ComboBox*>(control))
            box = found;
    REQUIRE(box != nullptr);
    REQUIRE(box->getText() == "Classic");

    int                      starts = 0, ends = 0;
    model::MasteringSettings reported = settings;
    pane.onSettingsDragStart = [&] { ++starts; };
    pane.onSettingsDragEnd   = [&] { ++ends; };
    pane.onSettingsChanged   = [&](const model::MasteringSettings& s) { reported = s; };
    box->setSelectedId((int) model::ReverbStyle::Room + 1, juce::sendNotificationSync);
    REQUIRE(reported.reverbStyle == model::ReverbStyle::Room);
    REQUIRE((starts == 1 && ends == 1)); // one undo step
}

TEST_CASE("The delay options row shows what it is given, without reporting it", "[gui][wiring]")
{
    JuceFixture fixture;

    DelayOptionsRow row;
    row.setVisible(true);
    int reports = 0;
    row.length.onChange    = [&] { ++reports; };
    row.tone.onValueChange = [&] { ++reports; };
    row.pingPong.onClick   = [&] { ++reports; };

    for (const auto& length : delaytimes::kLengths)
    {
        row.show(length.beats, 0.4f, true);
        REQUIRE(row.length.getText() == length.name);
        REQUIRE(std::abs(row.beats() - length.beats) < 1.0e-6f);
        REQUIRE(std::abs(row.toneAmount() - 0.4f) < 1.0e-6f);
        REQUIRE(row.pingPong.getToggleState());
    }
    REQUIRE(reports == 0);

    for (const int width : { 240, 420, 900 })
    {
        row.setBounds(0, 0, width, 26);
        paneaudit::requireUsable(row, "DelayOptionsRow");
    }
}

TEST_CASE("Every effect slider has a name on screen", "[gui][wiring]")
{
    JuceFixture fixture;

    EffectChainPanel panel;
    panel.setVisible(true);
    panel.setBounds(0, 0, 700, 600);

    for (int kind = 0; kind <= (int) model::EffectKind::Eq; ++kind)
    {
        if ((model::EffectKind) kind == model::EffectKind::Plugin)
            continue;
        model::EffectSlot slot;
        slot.kind = (model::EffectKind) kind;
        panel.setChain({ slot });

        std::vector<juce::Component*> controls;
        paneaudit::collectControls(panel, controls);
        std::vector<juce::String> names;
        for (auto* control : controls)
            if (auto* slider = dynamic_cast<juce::Slider*>(control);
                slider != nullptr && paneaudit::effectivelyVisible(panel, slider))
            {
                INFO("effect " << kind << " slider " << slider->getName());
                REQUIRE(slider->getName().isNotEmpty());
                REQUIRE(slider->getX() >= 60); // room for it
                REQUIRE(std::find(names.begin(), names.end(), slider->getName()) == names.end());
                names.push_back(slider->getName());
            }
        REQUIRE_FALSE(names.empty());
    }
}

TEST_CASE("Every fretboard control has room, and the pick can be chosen", "[gui][wiring]")
{
    JuceFixture fixture;

    for (const auto& size : { juce::Rectangle<int>(0, 0, 900, 600), juce::Rectangle<int>(0, 0, 440, 480) })
    {
        FretboardPane pane;
        pane.setVisible(true);
        pane.setBounds(size);
        pane.setSettings(model::GuitarSettings {});
        paneaudit::requireUsable(pane, "FretboardPane at " + size.toString());

        std::vector<juce::Component*> controls;
        paneaudit::collectControls(pane, controls);
        juce::ToggleButton* pick = nullptr;
        for (auto* control : controls)
        {
            // Four sliders used to be laid out with no height at all.
            INFO(control->getBounds().toString() << " in " << size.toString());
            REQUIRE(control->getHeight() >= 16);
            if (auto* toggle = dynamic_cast<juce::ToggleButton*>(control);
                toggle != nullptr && toggle->getButtonText() == "Natural pick")
                pick = toggle;
        }
        REQUIRE(pick != nullptr);
        REQUIRE(pick->getToggleState());

        int  starts = 0, ends = 0;
        auto reported = model::GuitarSettings {};
        pane.onSettingsDragStart = [&] { ++starts; };
        pane.onSettingsDragEnd   = [&] { ++ends; };
        pane.onSettingsChanged   = [&](const model::GuitarSettings& s) { reported = s; };
        pick->setToggleState(false, juce::dontSendNotification);
        pick->onClick();
        REQUIRE_FALSE(reported.naturalPick);
        REQUIRE((starts == 1 && ends == 1));

        // Shown as saved, and sent back when changed.
        auto acoustic           = model::GuitarSettings {};
        acoustic.body           = 0.4f;
        acoustic.bodyKind       = 1;
        acoustic.slap           = 0.3f;
        acoustic.magneticPickup = false;
        pane.setSettings(acoustic);
        juce::ToggleButton* magnetic = nullptr;
        juce::ComboBox*     body     = nullptr;
        for (auto* control : controls)
        {
            if (auto* toggle = dynamic_cast<juce::ToggleButton*>(control);
                toggle != nullptr && toggle->getButtonText() == "Magnetic pickup")
                magnetic = toggle;
            if (auto* box = dynamic_cast<juce::ComboBox*>(control); box != nullptr && box->getText() == "Double bass")
                body = box;
        }
        REQUIRE(magnetic != nullptr);
        REQUIRE(body != nullptr);
        REQUIRE_FALSE(magnetic->getToggleState());
        magnetic->setToggleState(true, juce::dontSendNotification);
        magnetic->onClick();
        acoustic.magneticPickup = true;
        REQUIRE(std::abs(reported.body - acoustic.body) < 1.0e-4f);
        REQUIRE(std::abs(reported.slap - acoustic.slap) < 1.0e-4f);
        REQUIRE(reported.magneticPickup);
        REQUIRE(reported.bodyKind == 1);
        body->setSelectedId(1, juce::sendNotificationSync);
        REQUIRE(reported.bodyKind == 0);
    }
}

TEST_CASE("The drive's stages and speaker can be seen and chosen", "[gui][wiring]")
{
    JuceFixture fixture;

    model::EffectSlot slot;
    slot.kind            = model::EffectKind::Drive;
    slot.drive.stages    = 3;
    slot.drive.cabinetIr = true;

    EffectChainPanel panel;
    panel.setVisible(true);
    panel.setBounds(0, 0, 700, 420);
    panel.setChain({ slot });

    std::vector<juce::Component*> controls;
    paneaudit::collectControls(panel, controls);
    juce::ComboBox *stages = nullptr, *speaker = nullptr;
    for (auto* control : controls)
        if (auto* box = dynamic_cast<juce::ComboBox*>(control);
            box != nullptr && paneaudit::effectivelyVisible(panel, box))
        {
            if (box->getText() == "High-gain amp, 3 stages") stages = box;
            if (box->getText() == "Speaker with a mic")      speaker = box;
        }
    REQUIRE(stages != nullptr);
    REQUIRE(speaker != nullptr);

    auto reported = slot;
    panel.onSlotParamsChanged = [&](const model::EffectSlot& s, int) { reported = s; };
    stages->setSelectedId(2, juce::sendNotificationSync);
    REQUIRE(reported.drive.stages == 2);
    REQUIRE((reported.drive.cabinet && reported.drive.cabinetIr)); // the rest is left alone
    speaker->setSelectedId(2, juce::sendNotificationSync);
    REQUIRE((reported.drive.cabinet && ! reported.drive.cabinetIr));
    speaker->setSelectedId(1, juce::sendNotificationSync);
    REQUIRE_FALSE(reported.drive.cabinet);
}

TEST_CASE("Clicking a drum hit that is off the step removes it", "[gui][wiring]")
{
    // Played in, swung or humanized. It is drawn in the cell, so clicking the
    // cell has to take it away and not put a second one on top.
    JuceFixture fixture;

    DrumStepGrid grid;
    grid.setSize(800, 400);
    const auto kit = model::makeDefaultDrumKit();
    grid.setPads(kit.pads);

    const int       pad = kit.pads.front().noteNumber;
    engine::Pattern pattern;
    pattern.notes = { { 0.02, 0.25, pad, 0.8f }, { 0.48, 0.25, pad, 0.8f } };
    grid.setPattern(pattern);

    int changes = 0;
    grid.onChange = [&](const engine::Pattern& changed) { pattern = changed; ++changes; };

    const auto click = [&grid](float x, float y)
    {
        const juce::Point<float> at(x, y);
        const auto now = juce::Time::getCurrentTime();
        grid.mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at,
                                        juce::ModifierKeys::leftButtonModifier, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                        &grid, &grid, now, at, now, 1, false));
    };

    click(45.0f, 5.0f); // the first pad's first step
    REQUIRE(changes == 1);
    REQUIRE(pattern.notes.size() == 1);
    REQUIRE(pattern.notes.front().startBeats == 0.48);

    click(45.0f, 5.0f); // and adds one again, on the step
    REQUIRE(pattern.notes.size() == 2);
    REQUIRE(pattern.notes.back().startBeats == 0.0);
}

TEST_CASE("Every note of a humanized part is played, and none is cut short", "[gui][wiring]")
{
    // Through the sequencer's own player, since a release sent a moment after
    // the next note starts would end that one instead.
    for (std::uint32_t seed = 1; seed <= 20; ++seed)
    {
        engine::Pattern pattern;
        pattern.lengthBeats = 4.0;
        for (int i = 0; i < 16; ++i)
            pattern.notes.push_back({ i * 0.25, 0.25, 60, 0.8f });
        engine::NoteOps::humanizeNotes(pattern, engine::kHumanizeAmounts[2], 120.0, {}, seed);

        constexpr int    kBlock = 480; // a whole number to the loop, so that it is played just once
        constexpr double kBeatsPerSample = 120.0 / 60.0 / 48000.0;
        engine::ActiveNotes active;
        int  started = 0, shortest = 1 << 30, startedAt = -1;

        for (int at = 0; at < (int) (4.0 / kBeatsPerSample); at += kBlock)
        {
            juce::MidiBuffer midi;
            engine::PatternPlayback::emitBlock(midi, pattern, at * kBeatsPerSample, kBlock * kBeatsPerSample, kBlock, active);
            for (const auto event : midi)
            {
                const auto message = event.getMessage();
                if (message.isNoteOn())
                {
                    REQUIRE(startedAt < 0); // the last one has been let go
                    startedAt = at + event.samplePosition;
                    ++started;
                }
                else if (message.isNoteOff() && startedAt >= 0)
                {
                    shortest  = std::min(shortest, at + event.samplePosition - startedAt);
                    startedAt = -1;
                }
            }
        }

        REQUIRE(started == 16);
        REQUIRE(shortest > 3000); // a 16th is 6000 samples
    }
}

TEST_CASE("Every swung drum hit is drawn in its own step, and a click there removes it", "[gui][wiring]")
{
    JuceFixture fixture;
    const auto  kit = model::makeDefaultDrumKit();

    for (double swing : { 0.25, 0.5, 0.66 })
        for (int step = 0; step < 16; ++step)
        {
            INFO("swing " << swing << ", step " << step);
            DrumStepGrid grid;
            grid.setSize(840, 400);
            grid.setPads(kit.pads);

            engine::Pattern pattern;
            pattern.notes = { { step * 0.25, 0.25, kit.pads.front().noteNumber, 0.8f } };
            engine::NoteOps::quantizeNotes(pattern.notes, 0.25, swing);
            grid.setPattern(pattern);
            grid.onChange = [&](const engine::Pattern& changed) { pattern = changed; };

            constexpr float gutter = 40.0f, column = 800.0f / 16.0f, y = 12.0f;
            const auto picture = grid.createComponentSnapshot(grid.getLocalBounds(), true, 1.0f);
            const auto isHit   = [&](int col, float across)
            {
                const auto colour = picture.getPixelAt((int) (gutter + ((float) col + across) * column), (int) y);
                return colour.getGreen() > 150 && colour.getRed() < 120;
            };
            REQUIRE(isHit(step, 0.85f));
            if (step < 15)
                REQUIRE_FALSE(isHit(step + 1, 0.5f));

            const juce::Point<float> at(gutter + ((float) step + 0.85f) * column, y);
            const auto now = juce::Time::getCurrentTime();
            grid.mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at,
                                            juce::ModifierKeys::leftButtonModifier, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                            &grid, &grid, now, at, now, 1, false));
            REQUIRE(pattern.notes.empty());
        }
}

TEST_CASE("The sampler pane offers the instruments in a file that has many", "[gui][wiring]")
{
    JuceFixture fixture;
    SamplerPane pane;
    pane.setVisible(true);
    pane.setBounds(0, 0, 500, 220);
    model::SamplerSettings settings;
    settings.file = "C:/Sounds/Bank.sf2";
    pane.setSettings(settings);

    const auto list = [&]() -> juce::ComboBox*
    {
        for (auto* child : pane.getChildren())
            if (auto* box = dynamic_cast<juce::ComboBox*>(child); box != nullptr && box->isVisible())
                return box;
        return nullptr;
    };
    REQUIRE(list() == nullptr); // not until it has been read

    pane.setPresets({ { 0, "Piano" }, { 48, "Strings" }, { 128 * 128, "Kit" } }, 48);
    REQUIRE(list() != nullptr);
    REQUIRE(list()->getText() == "0:048  Strings");
    paneaudit::requireUsable(pane, "SamplerPane with presets");

    int  starts = 0, ends = 0;
    auto reported            = model::SamplerSettings {};
    pane.onSettingsDragStart = [&] { ++starts; };
    pane.onSettingsDragEnd   = [&] { ++ends; };
    pane.onSettingsChanged   = [&](const model::SamplerSettings& s) { reported = s; };
    list()->setSelectedItemIndex(2, juce::sendNotificationSync);
    REQUIRE(reported.preset == 128 * 128);
    REQUIRE(reported.file == settings.file);
    REQUIRE((starts == 1 && ends == 1));

    settings.file = "C:/Sounds/One.wav";
    pane.setSettings(settings);
    REQUIRE(list() == nullptr);
}
