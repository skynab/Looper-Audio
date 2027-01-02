#pragma once

#include "app/MainComponent.h"

#include <vector>

/** Small helpers and constants used by more than one of the MainComponent*.cpp
    files. Anything only one of them needs lives in that file instead. */
namespace looper
{
/** View-menu ids for panels start well clear of the fixed commands, so adding
    a pane can never collide with one. */
inline constexpr int kFirstPanelMenuId = 100;

/** Layout entries in the View menu. Between the fixed commands (1..32) and
    the panel toggles (kFirstPanelMenuId upward), which is the only free
    range — the panel list is unbounded above, so this can't sit past it. */
inline constexpr int kFirstLayoutMenuId = 40;

/** One per engine::kHumanizeAmounts, in the gap below the layouts. */
inline constexpr int kFirstHumanizeMenuId = 34;

/** The selected clip's takes, up to the panel toggles. */
inline constexpr int kFirstTakeMenuId = 70;
inline constexpr int kMaxTakesListed  = kFirstPanelMenuId - kFirstTakeMenuId;

/** Colour entries in the per-track gear menu, clear of that menu's own
    fixed items. */
inline constexpr int kFirstColourMenuId = 200;

/** Instrument-type entries in the per-track gear menu, clear of both the
    fixed items and the colour range above (8 colours today, comfortable
    headroom either way). Encoded as kFirstTrackTypeMenuId + the
    model::TrackType enum value, so the callback needs no separate lookup
    table to get back from a menu id to a type. */
inline constexpr int kFirstTrackTypeMenuId = 300;

/** The time signatures offered. A fixed list because these are the ones
    people write in; a free numerator and denominator invites 4/7, which the
    rest of the app would have to have an opinion about. */
struct TimeSignatureOption { int numerator, denominator; };

inline constexpr TimeSignatureOption kTimeSignatures[] = {
    { 4, 4 }, { 3, 4 }, { 2, 4 }, { 5, 4 }, { 6, 8 }, { 7, 8 }, { 12, 8 },
};

inline constexpr int kNumTimeSignatures = (int) (sizeof(kTimeSignatures) / sizeof(kTimeSignatures[0]));

using Cmd = engine::EngineCommand::Type;

/** The engine's half of a synth's settings for velocity, vibrato, wobble and slide. */
inline engine::SynthMovement movementOf(const model::SynthSettings& s)
{
    return { s.filterVelocity, s.vibratoCents, s.vibratoHz, s.wobble, s.wobbleHz, s.slideMs };
}

/** And for its pulse width, noise, second oscillator and FM. */
inline engine::SynthSources sourcesOf(const model::SynthSettings& s)
{
    return { s.pulseWidth, s.noise, (engine::Waveform) s.osc2Waveform, s.osc2Level, s.osc2Semitones, s.osc2Cents,
             s.fmAmount, s.fmRatio, s.fmDecayMs };
}

/** Which of the piano roll's lanes do anything on a track of @p type. */
inline std::vector<PianoRoll::Lane> lanesForTrack(model::TrackType type)
{
    using Lane = PianoRoll::Lane;
    switch (type)
    {
        case model::TrackType::Sampler:
        case model::TrackType::Instrument: return { Lane::Velocity, Lane::Volume, Lane::Bend, Lane::Pedal };
        case model::TrackType::Guitar:
        case model::TrackType::Theremin: return { Lane::Velocity, Lane::Volume, Lane::Bend };
        case model::TrackType::Piano:    return { Lane::Velocity, Lane::Pedal };
        default:                         return { Lane::Velocity };
    }
}

/** How long the blend back to the unprocessed audio takes at each edge of a
    rendered selection. Long enough to remove the step an effect's level
    change leaves, far too short to hear as a fade. */
inline constexpr double kEffectEdgeFadeSeconds = 0.005;

/** Adds a menu item that advertises its shortcut. PopupMenu's plain
    addItem overload has nowhere to put one, and an undiscoverable
    shortcut may as well not exist. */
inline void addItem(juce::PopupMenu& menu, int id, const juce::String& text,
                    const juce::KeyPress& shortcut, bool enabled = true)
{
    juce::PopupMenu::Item item(text);
    item.itemID                = id;
    item.isEnabled             = enabled;
    item.shortcutKeyDescription = shortcut.getTextDescriptionWithIcons();
    menu.addItem(std::move(item));
}

/** "Play / pause  (space)" — a control with no menu entry has nowhere
    else to say what its shortcut is. */
inline juce::String withShortcut(const juce::String& text, const juce::KeyPress& key)
{
    return text + "  (" + key.getTextDescriptionWithIcons() + ")";
}
} // namespace looper
