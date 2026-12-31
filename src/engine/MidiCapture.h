#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "engine/ControlCurve.h"
#include "engine/Pattern.h"

namespace looper::engine
{
/**
    Turns a captured stream of MIDI note events into a Pattern's notes.

    JUCE-free, and deliberately ignorant of both `juce::MidiMessage` and
    TempoMap: AudioEngine translates JUCE messages into PODs on the way in, and
    the caller converts sample times to beats on the way out (see
    MidiRecorder). What is left is a function whose entire contract is "these
    events in, these notes out" — which is why, unlike AudioRecorder, this can
    be unit-tested headless rather than only through the bounce tool. The
    pairing rules below are subtle enough that this matters.
*/

/** What a captured event that is neither a note nor the pedal moved. */
enum class CapturedControl { None, Bend, Volume };

/** One captured note event, timed in samples on the transport's timeline —
    what the audio thread pushes across the ring buffer, so it is a POD and
    trivially copyable by requirement, not just by habit. */
struct RecordedMidiEvent
{
    int64_t timeSamples = 0;
    int     noteNumber  = 60;
    float   velocity    = 0.8f; // 0..1; 0 on a note-on means note-off (see below)
    bool    noteOn      = false;

    /** A sustain-pedal movement rather than a note: pedalDown says which way,
        and the note fields mean nothing. */
    bool    isPedal     = false;
    bool    pedalDown   = false;

    /** A wheel or volume movement, to controlValue: -1..1 for bend, 0..1 for
        volume. The note and pedal fields mean nothing. */
    CapturedControl control      = CapturedControl::None;
    float           controlValue = 0.0f;

    /** Samples since capture began. The same as the distance along the timeline
        until the transport goes round a loop, after which only this says which
        pass the event belongs to. */
    int64_t elapsedSamples = 0;

    bool operator==(const RecordedMidiEvent&) const = default;
};

/** The same event after the caller has converted its time through the tempo
    map — beats from the start of the take. Separate from RecordedMidiEvent
    rather than a mutated field, so it is impossible to pair a stream that
    still holds sample times. */
struct TimedMidiEvent
{
    double beats      = 0.0;
    int    noteNumber = 60;
    float  velocity   = 0.8f;
    bool   noteOn     = false;
    bool   isPedal    = false;
    bool   pedalDown  = false;

    CapturedControl control      = CapturedControl::None;
    float           controlValue = 0.0f;

    bool operator==(const TimedMidiEvent&) const = default;
};

struct MidiCapture
{
    /** Shortest note this will emit, in beats — a 64th note.

        A zero- or negative-length note is silent in the sequencer and
        invisible in the piano roll, so emitting one would look to the user
        like a *dropped* note rather than a very short one. Clamping is the
        honest outcome: the note was played, and it is representable. */
    static constexpr double kMinNoteLengthBeats = 1.0 / 16.0;

    /**
        Pairs @p events into notes.

        @p takeEndBeats bounds a note still held when the take ended — someone
        holding the final chord as they hit Stop keeps it, clamped to the end,
        rather than losing it. Pass the beat the take stopped at; anything at
        or below the note's own start falls back to the minimum length.

        The rules, each of which exists because a real controller produces it:
          - A note-on pairs with the *next* note-off of the same pitch.
          - A note-on with velocity 0 **is** a note-off. Running-status
            convention; plenty of hardware sends only this, and treating it as
            an onset would record every note as held forever.
          - A note-off with no open note-on is ignored — that is simply a key
            that was already down when recording started.
          - The same pitch retriggered before its first note-off closes FIFO:
            the first on pairs with the first off, which keeps note lengths in
            the order they were played.
          - Output is sorted by start beat, since capture order is arrival
            order.
    */
    static std::vector<Note> notesFromEvents(std::vector<TimedMidiEvent> events,
                                             double takeEndBeats)
    {
        // Stable, so that events sharing a timestamp keep their arrival order
        // — which is what makes the FIFO retrigger rule below deterministic.
        std::stable_sort(events.begin(), events.end(),
                         [](const TimedMidiEvent& a, const TimedMidiEvent& b)
                         { return a.beats < b.beats; });

        std::vector<Note> notes;
        notes.reserve(events.size() / 2);

        // Indices into `notes` for pitches whose note-off hasn't arrived yet,
        // oldest first per pitch. Held as indices rather than iterators
        // because `notes` reallocates as it grows.
        struct OpenNote
        {
            int    noteNumber = 0;
            size_t index      = 0;
        };
        std::vector<OpenNote> open;

        for (const auto& event : events)
        {
            if (event.isPedal || event.control != CapturedControl::None)
                continue; // see pedalsFromEvents and curveFromEvents

            const bool isNoteOn = event.noteOn && event.velocity > 0.0f;

            if (isNoteOn)
            {
                Note note;
                note.startBeats  = std::max(0.0, event.beats);
                note.lengthBeats = kMinNoteLengthBeats; // until its note-off arrives
                note.noteNumber  = event.noteNumber;
                note.velocity    = std::clamp(event.velocity, 0.0f, 1.0f);

                open.push_back({ event.noteNumber, notes.size() });
                notes.push_back(note);
                continue;
            }

            // A note-off (including a zero-velocity note-on): close the
            // oldest still-open note of this pitch, if there is one.
            const auto match = std::find_if(open.begin(), open.end(),
                                            [&](const OpenNote& o)
                                            { return o.noteNumber == event.noteNumber; });
            if (match == open.end())
                continue; // key was already down when capture began

            auto& note = notes[match->index];
            note.lengthBeats = std::max(kMinNoteLengthBeats, event.beats - note.startBeats);
            open.erase(match);
        }

        // Whatever is still held when the take ends runs to the end of it.
        for (const auto& stillOpen : open)
        {
            auto& note = notes[stillOpen.index];
            note.lengthBeats = std::max(kMinNoteLengthBeats, takeEndBeats - note.startBeats);
        }

        std::stable_sort(notes.begin(), notes.end(),
                         [](const Note& a, const Note& b)
                         { return a.startBeats < b.startBeats; });

        return notes;
    }

    /**
        The sustain-pedal movements in @p events, for a clip @p clipLengthBeats
        long.

          - Only *changes* are kept. A pedal with a continuous sensor sends a
            stream of values for one press, and all but the first repeat it.
          - A lift before any press is ignored: the pedal was already down when
            recording started, and the clip has nothing to lift.
          - A pedal still down at the end is lifted just before the clip ends.
            Otherwise a looping clip would never damp anything again.
    */
    static std::vector<PedalEvent> pedalsFromEvents(std::vector<TimedMidiEvent> events,
                                                    double clipLengthBeats)
    {
        std::stable_sort(events.begin(), events.end(),
                         [](const TimedMidiEvent& a, const TimedMidiEvent& b)
                         { return a.beats < b.beats; });

        std::vector<PedalEvent> pedals;
        bool down = false;

        for (const auto& event : events)
        {
            if (! event.isPedal || event.control != CapturedControl::None || event.pedalDown == down || event.beats >= clipLengthBeats)
                continue;

            down = event.pedalDown;
            pedals.push_back({ std::max(0.0, event.beats), down });
        }

        if (down)
            pedals.push_back({ std::max(pedals.back().beat, clipLengthBeats - kMinNoteLengthBeats),
                               false });

        return pedals;
    }

    /**
        One control's movements in @p events as a curve, thinned.

        A wheel says nothing while it is still, so a gap means it stayed put
        rather than that it drifted slowly to its next value: the old value is
        held right up to the next movement. It starts at @p neutral, because
        where a control sat before it first moved is not known.

        Except when it moves by the least it can. That is a slow, steady fade,
        and holding would turn it into a staircase.
    */
    static std::vector<ControlPoint> curveFromEvents(std::vector<TimedMidiEvent> events, CapturedControl control,
                                                     double clipLengthBeats, float neutral)
    {
        constexpr double kStillBeats   = 1.0 / 16.0;
        constexpr float  kSmallestStep = 0.01f; // a little over one in 127

        std::stable_sort(events.begin(), events.end(),
                         [](const TimedMidiEvent& a, const TimedMidiEvent& b)
                         { return a.beats < b.beats; });

        std::vector<ControlPoint> points { { 0.0, neutral } };
        for (const auto& event : events)
        {
            if (event.control != control || event.beats >= clipLengthBeats)
                continue;

            const double beat = std::max(0.0, event.beats);
            const auto   last = points.back();
            if (beat - last.beat > kStillBeats && std::abs(event.controlValue - last.value) > kSmallestStep)
                points.push_back({ beat, last.value });
            points.push_back({ beat, event.controlValue });
        }
        return ControlCurve::tidy(std::move(points), neutral);
    }

    /** Rounds @p beats up to the next whole bar, given @p quartersPerBar.

        A take is a musical phrase: ending its clip on the last note's release
        would make a loop of it jarringly short, and would put the downbeat of
        any repeat in the wrong place. Always at least one bar, so a take
        containing a single short note is still a usable clip. */
    static double clipLengthForTake(double beats, double quartersPerBar)
    {
        if (quartersPerBar <= 0.0)
            return std::max(beats, 0.0);

        const double bars = std::ceil(std::max(beats, 0.0) / quartersPerBar);
        return std::max(1.0, bars) * quartersPerBar;
    }
};

} // namespace looper::engine
