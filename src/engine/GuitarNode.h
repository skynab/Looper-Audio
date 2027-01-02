#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "engine/GuitarBody.h"
#include "engine/TwoPlaneString.h"
#include "engine/Pickup.h"
#include "engine/MidiNote.h"
#include "engine/Node.h"
#include "engine/PatternPlayback.h"
#include "engine/PerformanceControls.h"

namespace looper::engine
{
/** How many strings the instrument has. Six is the guitar; the code is written
    against this constant rather than a literal so a seven-string is a one-line
    change later. */
inline constexpr int kNumGuitarStrings = 6;

/** Which note-driven instrument a track's notes go to. Replaces the old
    isDrumTrack boolean, which stopped being able to express the choice as soon
    as there were more than two of them. */
enum class TrackInstrument
{
    Synth  = 0,
    Drum   = 1,
    Guitar = 2,
    Piano  = 3,
    Theremin = 4,
    Sampler  = 5
};

/** Standard tuning, low to high (E2 A2 D3 G3 B3 E4), as MIDI note numbers.
    Stored as notes rather than frequencies so alternate tunings are expressed
    the way a player would say them ("drop D"). */
inline constexpr int kStandardTuning[kNumGuitarStrings] = { 40, 45, 50, 55, 59, 64 };

/** The highest fret any string can reach. Beyond this a note simply can't be
    played on that string, which is what stops the allocator putting a high
    lead line on the low E. */
inline constexpr int kMaxFret = 24;

/**
    Six strings played like a guitar rather than six voices played like a synth.

    The difference is entirely in the allocation: a guitar can sound at most one
    note per string, and a new note on a string *cuts the one already ringing
    there*. That single rule is the most audible thing separating this from a
    polyphonic synth with a plucked patch — more than any amount of DSP
    refinement — which is why it's the part the bounce checks pin down.

    Note-offs are deliberately ignored by default. A guitar string rings until
    it's replucked or damped; stopping every note when the MIDI says so would
    make held chords behave like an organ. `setMuteOnNoteOff` exists for
    callers that want the other behaviour, and is what a palm-mute articulation
    will drive later.

    The pitch wheel bends only strings that are holding a note. One left ringing
    after its note ended can be let back to pitch but not bent further, so a
    lead can bend over a chord that stays in tune. Volume acts on the guitar's
    output, ahead of the track's effects: as on a real one, turning down also
    cleans up a drive after it.

    A note can also say how it is played: see engine::Articulation, which
    arrives as the MIDI channel. Slides, bends and vibrato move one string
    alone, on top of whatever the wheel is doing to all of them.
*/
class GuitarNode final : public Node
{
public:
    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        for (auto& string : strings_)
            string.prepare(sampleRate);
        pickup_.prepare(sampleRate);
        pickupRight_.prepare(sampleRate);
        for (auto& body : bodies_)
            body.prepare(sampleRate);

        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        wheel_      = 0.0;
        stringBend_.fill(0.0);
        playing_.fill({});
        volume_ = targetVolume_ = 1.0f;
        volumeCoeff_ = (float) (1.0 - std::exp(-1.0 / (kVolumeSmoothSeconds * sampleRate_)));
        applySettings();
    }

    // ---- message thread (atomics, read once per block) ----
    void setDecaySeconds(float seconds) { decaySeconds_.store(seconds, std::memory_order_relaxed); }
    void setBrightness(float value)     { brightness_.store(value, std::memory_order_relaxed); }
    void setPickPosition(float value)   { pickPosition_.store(value, std::memory_order_relaxed); }
    void setPickHardness(float value)   { pickHardness_.store(value, std::memory_order_relaxed); }
    void setMuteOnNoteOff(float value)  { muteOnNoteOff_.store(value, std::memory_order_relaxed); }

    /** How much a note's velocity brightens it - see
        GuitarString::setVelocitySensitivity. */
    void setVelocitySensitivity(float value) { velocitySensitivity_.store(value, std::memory_order_relaxed); }

    /**
        How much energy crosses between strings at the bridge, 0..1.

        Each string trades with its neighbours (see GuitarString::trade), which
        cannot add energy at any setting. It used to be added to every string
        from the sum of them all, its own movement included, and even the
        default was enough to make one held note grow without end.
    */
    void setCoupling(float value) { couplingAmount_.store(value, std::memory_order_relaxed); }

    /** String stiffness — see GuitarString::setStiffness. Applied *scaled by
        string*: a wound low E is far stiffer than a plain high E, and giving
        all six the same value makes the top strings sound detuned rather than
        stiff. */
    void setStiffness(float value) { stiffness_.store(value, std::memory_order_relaxed); }

    /** How far the strings are spread across the stereo field, 0..1. Mono at
        0, and mono-compatible at any setting: the strings are distinct
        signals, not delayed copies, so folding down cannot comb-filter. */
    void setWidth(float value) { widthAmount_.store(value, std::memory_order_relaxed); }

    /** How much each string also swings sideways - see engine::TwoPlaneString. */
    void setBloom(float value) { bloom_.store(value, std::memory_order_relaxed); }

    /** A pick's release rather than a noise burst - see GuitarString::setNaturalPick. */
    void setNaturalPick(bool natural) { naturalPick_.store(natural, std::memory_order_relaxed); }

    /** The pickup's resonant peak - see engine::Pickup. */
    void setPickupResonanceHz(float hz) { pickupResonanceHz_.store(hz, std::memory_order_relaxed); }
    void setPickupQ(float q)            { pickupQ_.store(q, std::memory_order_relaxed); }

    /** Whether the strings are heard through a magnetic pickup at all. An
        acoustic has none: what is heard is its body, through the air. */
    void setMagneticPickup(bool on) { magneticPickup_.store(on, std::memory_order_relaxed); }

    /** The wooden body: which, and how much of it - see engine::GuitarBody. */
    void setBody(GuitarBodyKind kind, float amount)
    {
        bodyKind_.store((int) kind, std::memory_order_relaxed);
        bodyAmount_.store(amount, std::memory_order_relaxed);
    }

    /** Strings thrown against the frets - see GuitarString::setSlap. */
    void setSlap(float amount) { slap_.store(amount, std::memory_order_relaxed); }

    /** What a palm-muted note sounds like - see model::GuitarSettings. */
    void setPalmMuteDecaySeconds(float seconds) { palmMuteDecay_.store(seconds, std::memory_order_relaxed); }
    void setPalmMuteBrightness(float value)     { palmMuteBrightness_.store(value, std::memory_order_relaxed); }

    /** Open-string pitch of one string, as a MIDI note. Drop-D is
        setOpenNote(0, 38). */
    void setOpenNote(int stringIndex, int midiNote)
    {
        if (stringIndex >= 0 && stringIndex < kNumGuitarStrings)
            openNotes_[(size_t) stringIndex].store(midiNote, std::memory_order_relaxed);
    }

    void process(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi, const ProcessContext& context) override
    {
        applySettings();

        // Stopping the transport damps every string.
        //
        // Note-offs cannot do this job: this node ignores them on purpose,
        // because a guitar string rings until it is replucked or damped, and
        // muteOnNoteOff is 0 in the tones where that matters most. But "let a
        // note ring past its note-off" is a musical choice *within* playback,
        // while "keep ringing after the user pressed stop" is not - so the two
        // are separate events and only one of them is an articulation.
        //
        // Damped rather than cut: mute() drops the loop gain so the strings
        // decay away over a few milliseconds, which is a hand landing on them.
        // Zeroing the buffers instead would put a click on the end of every
        // take.
        if (wasPlaying_ && ! context.transport.playing)
            for (int s = 0; s < kNumGuitarStrings; ++s)
            {
                strings_[(size_t) s].mute(1.0f);
                sounding_[(size_t) s].store(-1, std::memory_order_relaxed);
                playing_[(size_t) s].how = Articulation::Normal;
            }

        wasPlaying_ = context.transport.playing;

        const int numSamples = buffer.getNumSamples();
        int       position   = 0;

        // Rendered in spans between MIDI events, so a pluck lands on the
        // sample it was scheduled for rather than at the top of the block.
        for (const auto metadata : midi)
        {
            const int eventTime = juce::jlimit(0, numSamples, metadata.samplePosition);
            renderSpan(buffer, position, eventTime - position);
            position = eventTime;

            const auto message = metadata.getMessage();
            if (message.isNoteOn())
                pluckNote(message.getNoteNumber(), message.getFloatVelocity(),
                          PatternPlayback::articulationForChannel(message.getChannel()));
            else if (message.isNoteOff())
                releaseNote(message.getNoteNumber());
            else if (message.isPitchWheel())
                wheel_ = (double) (PerformanceControls::bendFromWheel(message.getPitchWheelValue())
                                   * PerformanceControls::kBendSemitones);
            else if (PerformanceControls::isVolume(message))
            {
                const float value = PerformanceControls::volumeFromCc(message.getControllerValue());
                targetVolume_     = value * value; // the MIDI standard's curve
            }
        }

        renderSpan(buffer, position, numSamples - position);
    }

    /** Which note each string is currently sounding, or -1. Atomic because the
        fretboard pane reads it from the UI thread every frame to show what's
        ringing — which is what makes the cut-on-retrigger behaviour visible
        rather than mysterious. */
    int noteOnString(int stringIndex) const
    {
        return (stringIndex >= 0 && stringIndex < kNumGuitarStrings)
                   ? sounding_[(size_t) stringIndex].load(std::memory_order_relaxed) : -1;
    }

private:
    /** Renders @p count samples, in short pieces while any string is bending. */
    void renderSpan(juce::AudioBuffer<float>& buffer, int start, int count)
    {
        while (count > 0)
        {
            const int piece = std::min(count, kBendStepSamples);
            const int n     = advanceBends(piece) ? piece : count;
            renderPiece(buffer, start, n);
            clock_ += n;
            start += n;
            count -= n;
        }
    }

    /** Where the wheel lets string @p s go: all the way if a hand is on it,
        otherwise only back towards its own pitch. */
    double bendTargetFor(int s) const noexcept
    {
        if (sounding_[(size_t) s].load(std::memory_order_relaxed) >= 0)
            return wheel_;
        const double now = stringBend_[(size_t) s];
        return now >= 0.0 ? std::clamp(wheel_, 0.0, now) : std::clamp(wheel_, now, 0.0);
    }

    /** Eases every string towards its bend over the next @p samples. False if
        they were all there already. */
    bool advanceBends(int samples) noexcept
    {
        bool moving = false;
        for (int s = 0; s < kNumGuitarStrings; ++s)
        {
            double&      bend   = stringBend_[(size_t) s];
            const double target = bendTargetFor(s);
            const bool   still  = bend == target;
            if (! still)
            {
                bend += (target - bend) * (1.0 - std::exp(-samples / (kBendSmoothSeconds * sampleRate_)));
                if (std::abs(target - bend) < 0.0005) // a twentieth of a cent
                    bend = target;
            }

            if (! advanceHand(s, samples) && still)
                continue;
            strings_[(size_t) s].setBend(std::exp2((bend + playing_[(size_t) s].offset) / 12.0), samples);
            moving = true;
        }
        return moving;
    }

    /** Moves the fretting hand on string @p s: a slide, bend or vibrato. False
        if it is still, and was. */
    bool advanceHand(int s, int samples) noexcept
    {
        auto&        hand   = playing_[(size_t) s];
        const double before = hand.offset;
        hand.seconds += samples / sampleRate_;
        bool moving = false;

        switch (hand.how)
        {
            case Articulation::Slide:
            case Articulation::Bend:
            {
                // A bend waits for the note to be heard before pushing.
                const bool   bend = hand.how == Articulation::Bend;
                const double wait = bend ? 0.05 : 0.0;
                const double take = bend ? 0.16 : std::min(0.18, 0.05 + 0.012 * std::abs(hand.from));
                const double left = 1.0 - eased((hand.seconds - wait) / take);
                hand.offset       = hand.from * left;
                moving            = left > 0.0;
                break;
            }
            case Articulation::Vibrato:
            {
                const bool   held = sounding_[(size_t) s].load(std::memory_order_relaxed) >= 0;
                const double want = held ? eased((hand.seconds - kVibratoWait) / 0.3) : 0.0;
                hand.depth += (want - hand.depth) * (1.0 - std::exp(-samples / (0.05 * sampleRate_)));
                moving = held || hand.depth > 0.001;

                // Upwards only. Pushing a string sideways can't lower it.
                const double swing = 0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * kVibratoHz
                                                          * (hand.seconds - kVibratoWait));
                hand.offset = moving ? kVibratoSemitones * hand.depth * swing : 0.0;
                break;
            }
            default:
                hand.offset = 0.0;
                break;
        }
        return moving || hand.offset != before;
    }

    /** 0..1 with no corner at either end. */
    static double eased(double t) noexcept
    {
        t = std::clamp(t, 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    }

    /** A picked note starts where the wheel already is, a pre-bend, and where
        the hand is. */
    void startAtWheel(int s) noexcept
    {
        stringBend_[(size_t) s] = wheel_;
        strings_[(size_t) s].setBend(std::exp2((wheel_ + playing_[(size_t) s].offset) / 12.0), 0);
    }

    void renderPiece(juce::AudioBuffer<float>& buffer, int start, int count)
    {

        const int   channels = buffer.getNumChannels();
        const bool  coupled  = coupling_ > 0.0f;
        const float sine     = std::sin(coupling_);
        const float cosine   = std::cos(coupling_);
        const float width    = width_;

        for (int i = 0; i < count; ++i)
        {
            // Panned sums rather than one. Because a linear filter distributes
            // over a weighted sum, filtering these two with identical pickups
            // is *exactly* equivalent to filtering each string and then
            // panning - so width costs one extra filter instance and no
            // correctness.
            float left  = 0.0f;
            float right = 0.0f;

            for (int s = 0; s < kNumGuitarStrings; ++s)
            {
                // With coupling on, a silent string still has to run: it can
                // only start ringing sympathetically if its loop is turning.
                // That is the entire effect, so the skip-silent-strings
                // optimisation is conditional rather than removed.
                if (! coupled && ! strings_[(size_t) s].isRinging())
                    continue;

                const float value = strings_[(size_t) s].process();

                left   += value * stringGainLeft_[(size_t) s];
                right  += value * stringGainRight_[(size_t) s];
            }

            // Neighbour to neighbour, and the last to the first, so that what
            // one string gives off can reach them all.
            if (coupled)
                for (size_t s = 0; s < strings_.size(); ++s)
                    strings_[s].trade(strings_[(s + 1) % strings_.size()], cosine, sine);

            // Six strings can sum well past unity, so scale to keep a full
            // strum inside range without needing a limiter downstream.
            left  *= 0.4f;
            right *= 0.4f;

            // The bridge drives the body before anything else hears it. Both
            // pass their input straight through when they are not in use.
            for (auto& body : bodies_)
                body.process(left, right);

            // One pickup senses the whole instrument, so this is on the sum
            // rather than per string - and it is the last thing in the
            // instrument, so whatever the track's chain does to the guitar it
            // is working on a signal that already has a pickup's shape.
            left  = pickup_.processSample(left);
            right = pickupRight_.processSample(right);

            if (volume_ != targetVolume_)
            {
                volume_ += (targetVolume_ - volume_) * volumeCoeff_;
                if (std::abs(targetVolume_ - volume_) < 1.0e-5f)
                    volume_ = targetVolume_;
            }
            left  *= volume_;
            right *= volume_;

            if (channels <= 1 || width <= 0.0f)
            {
                // Mono output, or no width asked for: the two sums are equal
                // by construction at width 0, so either one is the answer.
                const float mono = width <= 0.0f ? left : 0.5f * (left + right);
                for (int ch = 0; ch < channels; ++ch)
                    buffer.addSample(ch, start + i, mono);
            }
            else
            {
                buffer.addSample(0, start + i, left);
                buffer.addSample(1, start + i, right);

                for (int ch = 2; ch < channels; ++ch)
                    buffer.addSample(ch, start + i, 0.5f * (left + right));
            }
        }
    }

    /**
        Chooses a string and sounds the note on it.

        Prefers a string that isn't already holding a note, and among those the
        one needing the lowest fret — roughly what a player reaching for the
        note would do.

        When every reachable string is *already held*, the note becomes a
        **hammer-on or pull-off**: the string is re-fretted without being struck
        again, so it keeps the energy it has and simply rings at the new pitch.
        That is what a guitarist does when their hand is already on the string,
        and it's why those notes are softer than picked ones — the softness
        falls out of the model rather than being simulated.

        Only when no held string can reach the note is one taken from the
        oldest. That isn't voice stealing to save CPU; it's the hand having to
        leave one note to play another.

        Techniques that are in the picking, or need the string struck to be
        heard at all, always pick.
    */
    void pluckNote(int midiNote, float velocity, Articulation how)
    {
        if (how == Articulation::Slide && slideNote(midiNote, velocity))
            return;

        // A bend needs room below it on the neck. A harmonic is touched at least
        // an octave up, which also puts it on a longer, rounder string.
        const int leastFret = how == Articulation::Bend ? 2 : how == Articulation::Harmonic ? 12 : 0;

        int best       = -1;
        int bestFret   = 1000;
        int hammerOn   = -1;
        int hammerMove = kMaxFret + 1;
        int oldest     = -1;
        int oldestAge  = -1;

        for (int s = 0; s < kNumGuitarStrings; ++s)
        {
            const int open = openNotes_[(size_t) s].load(std::memory_order_relaxed);
            const int fret = midiNote - open;
            if (fret < 0 || fret > kMaxFret)
                continue; // this string can't reach the note at all

            if (sounding_[(size_t) s].load(std::memory_order_relaxed) < 0)
            {
                const int cost = fret < leastFret ? fret + 100 : fret; // if it must
                if (cost < bestFret)
                {
                    bestFret = cost;
                    best     = s;
                }
            }
            else
            {
                // Held. The nearest hand movement wins the hammer-on: a player
                // re-frets whichever string is already closest to the new note.
                const int move = std::abs(midiNote - sounding_[(size_t) s].load(std::memory_order_relaxed));
                if (move < hammerMove)
                {
                    hammerMove = move;
                    hammerOn   = s;
                }

                const int age = pluckCounter_ - pluckedAt_[(size_t) s];
                if (age > oldestAge)
                {
                    oldestAge = age;
                    oldest    = s;
                }
            }
        }

        if (best >= 0)
        {
            pick(best, midiNote, velocity, how);
            return;
        }

        const bool picks = how == Articulation::Vibrato || how == Articulation::Harmonic
                        || how == Articulation::DeadNote || how == Articulation::Bend;

        if (hammerOn >= 0 && ! picks)
        {
            // Hand already on the string: re-fret without picking it again.
            // The picking hand decides palm muting, and it hasn't moved, so a
            // hammer-on inherits whatever the string was already doing. What
            // the fretting hand was doing ends with the note it did it to.
            auto& string = strings_[(size_t) hammerOn];
            string.refret(midiNoteToHertz(midiNote), velocity);

            if (playing_[(size_t) hammerOn].how != Articulation::PalmMute)
                playing_[(size_t) hammerOn].how = Articulation::Normal;
            nowHolding(hammerOn, midiNote);
            return;
        }

        if (picks && hammerOn >= 0)
            oldest = hammerOn;
        if (oldest >= 0) // no string can reach this note at all; better silent than wrong
            pick(oldest, midiNote, velocity, how);
    }

    /** Strikes string @p s, playing @p midiNote on it the way @p how says.
        @p slideFrom is how far off the hand starts, for a slide. */
    void pick(int s, int midiNote, float velocity, Articulation how, double slideFrom = 0.0)
    {
        auto& hand = playing_[(size_t) s];
        hand       = {};
        hand.how   = how;
        hand.from = hand.offset = how == Articulation::Bend ? -kBendSemitones : slideFrom;

        // Applied here, not only from applySettings at the top of the
        // block: the block's settings were pushed before this note-on was
        // read, so a note plucked mid-block would otherwise chug from the
        // *next* block - about 10ms late, on the one articulation whose
        // whole character is its attack.
        applyStringSettings(s);

        auto& string = strings_[(size_t) s];
        string.mute(0.0f); // a fresh pluck lifts any damping the last note left
        startAtWheel(s);
        string.setFrequency(midiNoteToHertz(midiNote));
        string.pluck(velocity);
        nowHolding(s, midiNote);
    }

    void nowHolding(int s, int midiNote) noexcept
    {
        sounding_[(size_t) s].store(midiNote, std::memory_order_relaxed);
        lastNote_[(size_t) s]  = midiNote;
        pluckedAt_[(size_t) s] = ++pluckCounter_;
        startedAt_[(size_t) s] = clock_;
    }

    /**
        Slides to @p midiNote along the string the last note was on. False if
        there is nothing to slide from.

        Where that was a chord, each note takes the nearest of its strings, so
        that a whole shape moves together. A string that has all but stopped is
        picked at the old note first, or the slide would not be heard.
    */
    bool slideNote(int midiNote, float velocity)
    {
        const auto    together = (int64_t) (0.03 * sampleRate_);
        const auto    usable   = [&](int s)
        {
            const int fret = midiNote - openNotes_[(size_t) s].load(std::memory_order_relaxed);
            return lastNote_[(size_t) s] >= 0 && fret >= 0 && fret <= kMaxFret
                && (clock_ - startedAt_[(size_t) s] >= together) // not one that has just been slid
                && strings_[(size_t) s].isRinging();
        };

        int64_t latest = -1;
        for (int s = 0; s < kNumGuitarStrings; ++s)
            if (usable(s))
                latest = std::max(latest, startedAt_[(size_t) s]);

        int found = -1, nearest = 1000;
        for (int s = 0; s < kNumGuitarStrings; ++s)
        {
            if (! usable(s) || latest - startedAt_[(size_t) s] > together)
                continue;
            const int move = std::abs(midiNote - lastNote_[(size_t) s]);
            if (move < nearest)
            {
                nearest = move;
                found   = s;
            }
        }
        if (found < 0)
            return false;

        auto&        string = strings_[(size_t) found];
        auto&        hand   = playing_[(size_t) found];
        const double from   = hand.offset + lastNote_[(size_t) found] - midiNote;

        if (string.level() < kSlideNeedsLevel || hand.how == Articulation::DeadNote)
        {
            pick(found, midiNote, velocity, Articulation::Slide, from);
            return true;
        }

        hand     = {};
        hand.how = Articulation::Slide;
        hand.from = hand.offset = from;
        string.mute(0.0f); // its note may have just ended
        string.slideTo(midiNoteToHertz(midiNote));
        applyStringSettings(found);
        nowHolding(found, midiNote);
        return true;
    }

    /** A note-off frees the string for reuse, and damps it only if the caller
        asked for that — see the class comment on why ringing on is the
        default. */
    void releaseNote(int midiNote)
    {
        const float damping = muteOnNoteOff_.load(std::memory_order_relaxed);

        for (int s = 0; s < kNumGuitarStrings; ++s)
        {
            if (sounding_[(size_t) s].load(std::memory_order_relaxed) != midiNote)
                continue;

            if (damping > 0.0f)
                strings_[(size_t) s].mute(damping);

            // Freed either way: the string is no longer holding that note, so
            // the allocator may reach for it before it has finished ringing.
            sounding_[(size_t) s].store(-1, std::memory_order_relaxed);
            return;
        }
    }

    void applySettings()
    {
        pickup_.setResonanceHz(pickupResonanceHz_.load(std::memory_order_relaxed));
        pickup_.setQ(pickupQ_.load(std::memory_order_relaxed));
        pickupRight_.setResonanceHz(pickupResonanceHz_.load(std::memory_order_relaxed));
        pickupRight_.setQ(pickupQ_.load(std::memory_order_relaxed));

        const bool magnetic = magneticPickup_.load(std::memory_order_relaxed);
        if (magnetic && ! pickupWasOn_)
        {
            pickup_.reset(); // it has not been listening
            pickupRight_.reset();
        }
        pickupWasOn_ = magnetic;
        pickup_.setEnabled(magnetic);
        pickupRight_.setEnabled(magnetic);

        const int   bodyKind   = bodyKind_.load(std::memory_order_relaxed);
        const float bodyAmount = bodyAmount_.load(std::memory_order_relaxed);
        for (int b = 0; b < kNumGuitarBodyKinds; ++b)
        {
            bodies_[(size_t) b].setAmount(b == bodyKind ? bodyAmount : 0.0f);
            bodies_[(size_t) b].setWidth(widthAmount_.load(std::memory_order_relaxed));
        }

        const float slap = slap_.load(std::memory_order_relaxed);

        const float velocitySensitivity = velocitySensitivity_.load(std::memory_order_relaxed);
        const float stiffness           = stiffness_.load(std::memory_order_relaxed);
        const float bloom               = bloom_.load(std::memory_order_relaxed);
        const bool  naturalPick         = naturalPick_.load(std::memory_order_relaxed);

        for (int i = 0; i < kNumGuitarStrings; ++i)
        {
            strings_[(size_t) i].setVelocitySensitivity(velocitySensitivity);
            strings_[(size_t) i].setNaturalPick(naturalPick);
            strings_[(size_t) i].setBloom(bloom);
            strings_[(size_t) i].setSlap(slap);

            // Thickest string gets the full amount, thinnest a third of it.
            const float thickness = 1.0f - 0.67f * (float) i / (float) (kNumGuitarStrings - 1);
            strings_[(size_t) i].setStiffness(stiffness * thickness);
        }

        // Resolved once per block into plain audio-thread floats: the render
        // loop reads them per sample, and re-loading an atomic six times a
        // sample buys nothing when the value cannot change mid-block anyway.
        coupling_ = kMaxCoupling * std::clamp(couplingAmount_.load(std::memory_order_relaxed), 0.0f, 1.0f);
        width_    = std::clamp(widthAmount_.load(std::memory_order_relaxed), 0.0f, 1.0f);

        updateStringPans();

        // Per string rather than uniform, because a palm-muted string wants a
        // different decay and brightness from an open one and this is the
        // once-per-block place those atomics reach the strings.
        for (int s = 0; s < kNumGuitarStrings; ++s)
            applyStringSettings(s);
    }

    /** Pushes the current settings to one string, choosing the palm-muted
        values if that string is currently holding a muted note. */
    void applyStringSettings(int stringIndex)
    {
        if (stringIndex < 0 || stringIndex >= kNumGuitarStrings)
            return;

        const auto how      = playing_[(size_t) stringIndex].how;
        const bool muted    = how == Articulation::PalmMute;
        const bool dead     = how == Articulation::DeadNote;
        const bool harmonic = how == Articulation::Harmonic;

        const float palmBright = palmMuteBrightness_.load(std::memory_order_relaxed);

        const float decay  = muted ? palmMuteDecay_.load(std::memory_order_relaxed)
                                   : decaySeconds_.load(std::memory_order_relaxed);
        const float bright = muted ? palmBright
                                   : brightness_.load(std::memory_order_relaxed);

        // The excitation is damped too, not just the loop - and this is the
        // part that actually makes a chug dark.
        //
        // Measured: setting only the loop's brightness made a muted note come
        // out *brighter* than an open one. The loop filter darkens the tone a
        // little on each round trip, so a short decay means fewer trips and
        // less darkening; the note dies before it can get dark. That is a real
        // property of the string model, not a bug in it.
        //
        // A palm mute is dark because the hand is resting on the string when it
        // is struck, so the strike itself is muffled. pickHardness is exactly
        // that control ("a soft pluck excites fewer partials"), so scaling it
        // by the palm-mute brightness damps the burst the same way the hand
        // does.
        const float hardness = pickHardness_.load(std::memory_order_relaxed);

        auto& string = strings_[(size_t) stringIndex];
        string.setDecaySeconds(dead ? 0.05f : harmonic ? 1.3f * decay : decay, muted || dead);
        string.setBrightness(dead ? palmBright : bright);

        // Touching the string where it divides leaves only what has a still
        // point there, and little of that up high: nearly a pure tone.
        string.setPickPosition(harmonic ? 0.5f : pickPosition_.load(std::memory_order_relaxed));
        string.setPickHardness(muted ? hardness * palmBright : harmonic ? 0.3f * hardness : hardness);

        // With hardly any note to hear, the pick's own scrape is most of it.
        // A thumb thrown at the string brings more of its own, too.
        const float slap = std::clamp(slap_.load(std::memory_order_relaxed), 0.0f, 1.0f);
        string.setPickNoise(dead ? 6.0f : 1.0f + 2.0f * slap);
    }

    std::array<TwoPlaneString, kNumGuitarStrings> strings_;
    Pickup                                     pickup_;

    /** The right channel's pickup. Identical settings to pickup_ — see the
        render loop for why two instances are exactly equivalent to one. */
    Pickup                                     pickupRight_;

    /** One of each kind, so that changing between them builds nothing on the
        audio thread. Only the one in use does any work. */
    std::array<GuitarBody, kNumGuitarBodyKinds> bodies_ { GuitarBody(GuitarBodyKind::Guitar),
                                                          GuitarBody(GuitarBodyKind::DoubleBass) };
    bool pickupWasOn_ = true;

    /** The most of a string's movement a neighbour receives each time it comes
        back to the bridge. Small, because a real bridge hardly moves. */
    static constexpr float kMaxCoupling = 0.03f;

    std::array<float, kNumGuitarStrings> stringGainLeft_  { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    std::array<float, kNumGuitarStrings> stringGainRight_ { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };

    /** Spreads the strings across the field, low to high.

        A linear pan law with a unity centre, the same one tracks and drum pads
        use — so at width 0 both gains are exactly 1 and the two sums are
        bit-identical, which is what lets the render loop treat width 0 as
        plain mono rather than as a special case that merely sounds like it. */
    void updateStringPans() noexcept
    {
        for (int i = 0; i < kNumGuitarStrings; ++i)
        {
            // -1 for the lowest string, +1 for the highest.
            const float position = kNumGuitarStrings > 1
                ? (2.0f * (float) i / (float) (kNumGuitarStrings - 1) - 1.0f)
                : 0.0f;

            const float pan = position * width_;

            stringGainLeft_[(size_t) i]  = pan <= 0.0f ? 1.0f : 1.0f - pan;
            stringGainRight_[(size_t) i] = pan >= 0.0f ? 1.0f : 1.0f + pan;
        }
    }

    // Audio-thread state: which note each string holds, and when it was struck.
    std::array<std::atomic<int>, kNumGuitarStrings> sounding_ { -1, -1, -1, -1, -1, -1 };
    std::array<int, kNumGuitarStrings> pluckedAt_ {};

    /** How a string's note is being played, and where the fretting hand is. */
    struct Playing
    {
        Articulation how     = Articulation::Normal;
        double       seconds = 0.0; // since it began
        double       from    = 0.0; // semitones away that a slide or bend starts
        double       offset  = 0.0; // semitones away now
        double       depth   = 0.0; // of vibrato, 0..1
    };

    // Audio thread only, as are the next three.
    std::array<Playing, kNumGuitarStrings> playing_ {};
    std::array<int, kNumGuitarStrings>     lastNote_ { -1, -1, -1, -1, -1, -1 }; // even once let go
    std::array<int64_t, kNumGuitarStrings> startedAt_ {};
    int64_t                                clock_ = 0; // samples rendered

    static constexpr double kBendSemitones    = 2.0;
    static constexpr double kVibratoSemitones = 0.4;
    static constexpr double kVibratoHz        = 5.5;
    static constexpr double kVibratoWait      = 0.12;
    static constexpr float  kSlideNeedsLevel  = 0.01f;

    // The pitch wheel, in semitones, and how far each string has followed it.
    // Slower than the synth's: a finger pushing a string takes a moment, and
    // moving the loop's length faster than this smears the note's attack.
    static constexpr int    kBendStepSamples     = 16;
    static constexpr double kBendSmoothSeconds   = 0.012;
    static constexpr double kVolumeSmoothSeconds = 0.004;
    std::array<double, kNumGuitarStrings> stringBend_ {};
    double sampleRate_   = 48000.0;
    double wheel_        = 0.0;
    float  volume_       = 1.0f;
    float  targetVolume_ = 1.0f;
    float  volumeCoeff_  = 1.0f;

    // Audio thread only: used to notice the transport stopping — see process().
    bool wasPlaying_ = false;
    int                                pluckCounter_ = 0;

    std::array<std::atomic<int>, kNumGuitarStrings> openNotes_ {
        kStandardTuning[0], kStandardTuning[1], kStandardTuning[2],
        kStandardTuning[3], kStandardTuning[4], kStandardTuning[5]
    };

    std::atomic<float> decaySeconds_  { 3.0f };
    std::atomic<float> brightness_    { 0.7f };
    std::atomic<float> pickPosition_  { 0.22f };
    std::atomic<float> pickHardness_  { 0.6f };
    std::atomic<float> muteOnNoteOff_ { 0.0f };

    std::atomic<float> pickupResonanceHz_ { 3000.0f };
    std::atomic<float> pickupQ_           { 1.4f };
    std::atomic<float> velocitySensitivity_ { 0.0f };
    std::atomic<float> couplingAmount_       { 0.0f };
    std::atomic<float> stiffness_            { 0.0f };
    std::atomic<float> widthAmount_          { 0.0f };
    std::atomic<bool>  naturalPick_          { false };
    std::atomic<float> bloom_                { 0.0f };
    std::atomic<bool>  magneticPickup_       { true };
    std::atomic<int>   bodyKind_             { 0 };
    std::atomic<float> bodyAmount_           { 0.0f };
    std::atomic<float> slap_                 { 0.0f };

    // Resolved from the atomics above once per block; audio thread only.
    float coupling_ = 0.0f;
    float width_    = 0.0f;

    std::atomic<float> palmMuteDecay_      { 0.18f };
    std::atomic<float> palmMuteBrightness_ { 0.25f };
};

} // namespace looper::engine
