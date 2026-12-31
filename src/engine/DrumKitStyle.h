#pragma once

#include <array>

namespace looper::engine
{
/** A small, fixed set of one-click kit characters for a Drum track — the
    drum counterpart to GuitarTone and SynthTone. */
enum class DrumKitStyle
{
    Studio,     // the starting kit: modelled acoustic drums
    Classic,    // the original one-shot kick/snare/hat/clap, unchanged
    Industrial, // harder and dirtier - the cyberpunk end
    Midtempo    // deep and slow-decaying, for halftime grooves
};

constexpr int kNumDrumKitStyles = 4;

/** Display name for @p style, as shown on the drums pane's kit buttons. */
inline const char* drumKitStyleName(DrumKitStyle style)
{
    switch (style)
    {
        case DrumKitStyle::Studio:     return "Studio";
        case DrumKitStyle::Classic:    return "Classic";
        case DrumKitStyle::Industrial: return "Industrial";
        case DrumKitStyle::Midtempo:   return "Midtempo";
    }
    return "Studio";
}

/** One pad of a kit style: either a modelled sound (an engine::DrumModelSpec
    id, or "" for none) or one of the factory .wav files.

    For the latter it carries a sample *stem* rather than a path: a file path
    is exactly the kind of thing neither this layer nor the model layer knows
    about (see MainComponent::factoryDrumKitDirectory, which resolves these).
    That keeps the table JUCE-free and headlessly testable, which matters
    because the invariant below is not one you'd notice breaking by ear. */
struct DrumKitStylePad
{
    int         noteNumber;
    const char* label;
    const char* sound;
    const char* sampleStem;
    float       gainDb;
    float       pan;
};

inline constexpr int kDrumKitStylePads = 10;

/**
    The pads for @p style.

    Every style deliberately uses the *same* note numbers and labels, in the
    same order, and varies only what each pad plays and how it's trimmed. That
    isn't a coincidence worth preserving loosely — it's load-bearing:

      - Clips store raw MIDI note numbers, so a kit that renumbered its pads
        would silently orphan every note already written against the track.
        The notes would still be in the clip; nothing would play them.
      - engine::generateDrumLoop finds its kick/snare/hat by pad *label*
        (see MainComponent's noteForLabel), so renaming them would quietly
        send generated patterns to the wrong pad.

    Both failures are silent, which is why this is pinned by a test rather
    than left to whoever adds the next style.
*/
inline std::array<DrumKitStylePad, kDrumKitStylePads> padsForDrumKitStyle(DrumKitStyle style)
{
    // Panned as an audience sees a right-handed kit: hats to the right, toms
    // running right to left as they get lower, crash and ride at the sides.
    switch (style)
    {
        case DrumKitStyle::Studio:
            return { {
                { 36, "Kick",     "studio-kick",           "",             0.0f, 0.00f },
                { 38, "Snare",    "studio-snare",          "",             0.0f, 0.00f },
                { 42, "Hat",      "studio-hat",            "",             0.0f, 0.25f },
                { 45, "Other",    "studio-clap",           "",             0.0f, -0.10f },
                { 46, "Open Hat", "studio-open-hat",       "",             0.0f, 0.25f },
                { 41, "Low Tom",  "studio-low-tom",        "",             0.0f, -0.30f },
                { 47, "Mid Tom",  "studio-mid-tom",        "",             0.0f, 0.00f },
                { 50, "High Tom", "studio-high-tom",       "",             0.0f, 0.20f },
                { 49, "Crash",    "studio-crash",          "",             0.0f, 0.35f },
                { 51, "Ride",     "studio-ride",           "",             0.0f, -0.40f },
            } };

        case DrumKitStyle::Classic:
            // The first four are the sounds every kit had before the drums were
            // modelled, exactly as they were. The rest had no original.
            return { {
                { 36, "Kick",     "",                      "Kick Tight",   0.0f, 0.00f },
                { 38, "Snare",    "",                      "Snare Crisp",  0.0f, 0.00f },
                { 42, "Hat",      "",                      "Hat Closed",   0.0f, 0.00f },
                { 45, "Other",    "",                      "Clap Classic", 0.0f, 0.00f },
                { 46, "Open Hat", "studio-open-hat",       "",             0.0f, 0.25f },
                { 41, "Low Tom",  "studio-low-tom",        "",             0.0f, -0.30f },
                { 47, "Mid Tom",  "studio-mid-tom",        "",             0.0f, 0.00f },
                { 50, "High Tom", "studio-high-tom",       "",             0.0f, 0.20f },
                { 49, "Crash",    "studio-crash",          "",             0.0f, 0.35f },
                { 51, "Ride",     "studio-ride",           "",             0.0f, -0.40f },
            } };

        case DrumKitStyle::Industrial:
            return { {
                { 36, "Kick",     "industrial-kick",       "",             0.0f, 0.00f },
                { 38, "Snare",    "industrial-snare",      "",             0.0f, 0.00f },
                { 42, "Hat",      "industrial-hat",        "",             0.0f, 0.25f },
                { 45, "Other",    "industrial-clap",       "",             0.0f, -0.10f },
                { 46, "Open Hat", "industrial-open-hat",   "",             0.0f, 0.25f },
                { 41, "Low Tom",  "industrial-low-tom",    "",             0.0f, -0.30f },
                { 47, "Mid Tom",  "industrial-mid-tom",    "",             0.0f, 0.00f },
                { 50, "High Tom", "industrial-high-tom",   "",             0.0f, 0.20f },
                { 49, "Crash",    "industrial-crash",      "",             0.0f, 0.35f },
                { 51, "Ride",     "industrial-ride",       "",             0.0f, -0.40f },
            } };

        case DrumKitStyle::Midtempo:
            return { {
                { 36, "Kick",     "midtempo-kick",         "",             0.0f, 0.00f },
                { 38, "Snare",    "midtempo-snare",        "",             0.0f, 0.00f },
                { 42, "Hat",      "midtempo-hat",          "",             0.0f, 0.25f },
                { 45, "Other",    "midtempo-clap",         "",             0.0f, -0.10f },
                { 46, "Open Hat", "midtempo-open-hat",     "",             0.0f, 0.25f },
                { 41, "Low Tom",  "midtempo-low-tom",      "",             0.0f, -0.30f },
                { 47, "Mid Tom",  "midtempo-mid-tom",      "",             0.0f, 0.00f },
                { 50, "High Tom", "midtempo-high-tom",     "",             0.0f, 0.20f },
                { 49, "Crash",    "midtempo-crash",        "",             0.0f, 0.35f },
                { 51, "Ride",     "midtempo-ride",         "",             0.0f, -0.40f },
            } };
    }

    return padsForDrumKitStyle(DrumKitStyle::Studio);
}

} // namespace looper::engine
