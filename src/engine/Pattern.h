#pragma once

#include <vector>

namespace looper::engine
{
/** One note in a pattern. Times are in quarter-note beats from the pattern start. */
/** How a note is played, as distinct from how hard.

    Velocity could have carried this - quiet notes treated as muted - and that
    would have cost nothing to build. It was rejected because it conflates two
    independent things: a riff wants loud palm mutes and quiet open notes, and
    a threshold makes both impossible.

    Guitar tracks are the only instrument that acts on this today; everything
    else ignores it, which is why the default has to be the behaviour that
    already existed. */
enum class Articulation : int
{
    Normal = 0,

    /** Palm muted: the picking hand rests on the strings at the bridge, so the
        note is short and dark rather than merely quiet. See engine::GuitarNode
        for what that means in the string model, and model::GuitarSettings for
        the two values that shape it. */
    PalmMute = 1,

    /** Reached by sliding the fretting hand along the string from the note
        before, without picking again. */
    Slide = 2,

    /** The fretting finger rocks the string, once the note has settled. */
    Vibrato = 3,

    /** A chime: the string is touched, not pressed, where it divides evenly.
        The note written is the one heard. */
    Harmonic = 4,

    /** The fretting hand lies on the string, leaving a click and next to no
        pitch. */
    DeadNote = 5,

    /** Fretted a whole step low and pushed up to the note, on its own string
        only, so that others held with it stay where they are. */
    Bend = 6
};

inline constexpr int kNumArticulations = 7;

/** @p value as an articulation, or Normal if this build has no such thing. */
inline Articulation articulationFrom(int value) noexcept
{
    return value >= 0 && value < kNumArticulations ? (Articulation) value : Articulation::Normal;
}

struct Note
{
    double       startBeats   = 0.0;
    double       lengthBeats  = 0.25;
    int          noteNumber   = 60;
    float        velocity     = 0.8f; // 0..1
    Articulation articulation = Articulation::Normal;

    bool operator==(const Note&) const = default;
};

/**
    A sustain-pedal movement.

    The first thing in this engine that is a performance event but *not* a
    note. It lives on the pattern rather than being inferred from note lengths
    because it genuinely is independent: a pianist holds the pedal across
    phrases whose notes have long since been released, and that is the entire
    point of it — the notes keep ringing after the keys come up.

    Down and up rather than a continuous position: half-pedalling is real and
    deliberately out of scope (see docs/PLAN.md §34), and a bool cannot be
    mistaken for supporting it.
*/
struct PedalEvent
{
    double beat = 0.0;
    bool   down = false;

    bool operator==(const PedalEvent&) const = default;
};

/** One point on a bend or volume curve; see ControlCurve for how they join. */
struct ControlPoint
{
    double beat  = 0.0;
    float  value = 0.0f;

    bool operator==(const ControlPoint&) const = default;
};

/** A looping bar of notes. JUCE-free so it can be copied and snapshotted freely. */
struct Pattern
{
    std::vector<Note> notes;

    /** Sustain-pedal movements, in beats from the pattern start. Empty on
        every pattern that does not use one, which is all of them until a piano
        part is written — so nothing that existed before this pays for it. */
    std::vector<PedalEvent> pedals;

    /** Pitch bend, -1..1 of the wheel's travel; 0 is no bend. Empty if unused. */
    std::vector<ControlPoint> bend;

    /** Volume within the part, 0..1; 1 is full. Empty if unused. */
    std::vector<ControlPoint> volume;

    double            lengthBeats = 4.0; // one 4/4 bar

    bool operator==(const Pattern&) const = default;
};

} // namespace looper::engine
