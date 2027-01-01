#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include <juce_audio_basics/juce_audio_basics.h>

#include "engine/MidiNote.h"
#include "engine/Oscillator.h"
#include "engine/StateVariableFilter.h"

namespace looper::engine
{
/** The sound every SynthVoice can play. */
struct SynthSound final : juce::SynthesiserSound
{
    bool appliesToNote(int) override    { return true; }
    bool appliesToChannel(int) override { return true; }
};

/** Oscillator waveform choices. At namespace scope (not nested in SynthVoice)
    so SynthVoiceSettings below can reference it before SynthVoice itself is
    declared; SynthVoice::Waveform stays valid via the alias in that class,
    so every existing call site spelling it that way keeps compiling. */
enum class Waveform { Sine, Saw, Square, Triangle };

/** Unison voices live in a fixed array, never a vector — no allocation on
    the audio thread, the rule every other per-voice DSP in this engine
    already follows. */
inline constexpr int kMaxUnisonVoices = 7;

/** What moves while a note plays, and how hard playing it changes the tone. See
    model::SynthSettings. With everything at zero the sound is as it was. */
struct SynthMovement
{
    float filterVelocity = 0.0f; // 0..1
    float vibratoCents   = 0.0f; // either way
    float vibratoHz      = 5.5f;
    float wobble         = 0.0f; // 0..1
    float wobbleHz       = 2.0f;
    float slideMs        = 0.0f;
};

/** What a note is made of besides its main oscillator. See model::SynthSettings.
    With these values, nothing. */
struct SynthSources
{
    float    pulseWidth    = 0.5f; // of a square main oscillator
    float    noise         = 0.0f; // 0..1
    Waveform osc2Waveform  = Waveform::Sine;
    float    osc2Level     = 0.0f; // 0..1
    float    osc2Semitones = 0.0f;
    float    osc2Cents     = 0.0f;
    float    fmAmount      = 0.0f; // 0..1
    float    fmRatio       = 1.0f;
    float    fmDecayMs     = 0.0f; // 0 = held
};

/**
    Everything SynthInstrumentNode pushes into a SynthVoice once per block.

    A plain aggregate rather than applySettings' previous 7 positional
    parameters, which was already cramped before the filter-envelope,
    sub-oscillator and unison fields below needed to join it — a call site
    with a dozen same-typed positional arguments is exactly the "which bool
    was that again" mistake a named struct avoids.
*/
struct SynthVoiceSettings
{
    Waveform                waveform = Waveform::Sine;
    juce::ADSR::Parameters  adsr;

    bool  filterEnabled   = false;
    int   filterMode      = 0;
    float filterCutoff    = 1000.0f;
    float filterResonance = 0.707f;

    // Filter envelope: sweeps the filter's cutoff over the note by
    // filterEnvAmount (Hz, bipolar) scaled by a *second*, independent ADSR —
    // real analog synths run one envelope per destination, and reusing the
    // amp envelope for both would tie "how long the note is loud" to "how
    // bright it is," which is only true by coincidence. Amount 0 (the
    // default) means the cutoff never moves, whatever this ADSR is doing.
    float                   filterEnvAmount = 0.0f;
    juce::ADSR::Parameters  filterEnvAdsr;

    // A sub-oscillator: a plain sine one octave down, mixed in for low-end
    // weight. Not a second selectable waveform — a sine adds no harmonic
    // content of its own to alias or clash against the main oscillator,
    // which is why analog bass subs are almost always exactly this.
    bool  subOscEnabled = false;
    float subOscLevel   = 0.3f;

    // unisonVoices copies of the main oscillator, detuned symmetrically
    // across unisonDetuneCents and summed. <= 1 means "off," and takes
    // SynthVoice's original single-oscillator code path unchanged (see
    // renderNextBlock's fast path).
    int   unisonVoices      = 1;
    float unisonDetuneCents = 12.0f;

    // See model::SynthSettings. At zero each leaves the sound as it was.
    float unisonWidth    = 0.0f;
    float analog         = 0.0f;
    float filterKeyTrack = 0.0f;
    bool  filterSteep    = false;

    SynthMovement movement;
    SynthSources  sources;

    float outputGain = 1.0f;
};

/**
    juce::ADSR, given new settings only when they really are new.

    Setting them recalculates the release as though it started from the sustain
    level. Doing that every block, as the voices are refreshed, cut a note with
    no sustain dead the moment it was let go, and dragged one with a little
    sustain out far beyond its release time.
*/
class NoteEnvelope
{
public:
    /** Settings that arrive during a release wait for the next note. */
    void setParameters(const juce::ADSR::Parameters& p) noexcept
    {
        if (p.attack == wanted_.attack && p.decay == wanted_.decay
            && p.sustain == wanted_.sustain && p.release == wanted_.release)
            return;
        wanted_  = p;
        changed_ = true;
        if (! releasing_)
            apply();
    }

    void setSampleRate(double rate) noexcept
    {
        adsr_.setSampleRate(rate);
        adsr_.reset();
        releasing_ = false;
        changed_   = true; // the rates depend on it
        apply();
    }

    void noteOn() noexcept
    {
        releasing_ = false;
        apply();
        adsr_.noteOn();
    }

    void noteOff() noexcept { adsr_.noteOff(); releasing_ = true; }
    void reset() noexcept   { adsr_.reset(); releasing_ = false; }

    float getNextSample() noexcept     { return adsr_.getNextSample(); }
    bool  isActive() const noexcept    { return adsr_.isActive(); }
    bool  stopsAtOnce() const noexcept { return adsr_.getParameters().release <= 0.0f; }

private:
    void apply() noexcept
    {
        if (changed_)
            adsr_.setParameters(wanted_);
        changed_ = false;
    }

    juce::ADSR             adsr_;
    juce::ADSR::Parameters wanted_;
    bool                   changed_   = true;
    bool                   releasing_ = false;
};

/** What every voice of a synth shares: where the pitch wheel and the volume
    are, and the note a new one slides from. Audio thread only. */
struct SynthPerformance
{
    double bendRatio = 1.0; // multiplies every oscillator's frequency
    float  gain      = 1.0f;
    int    slideFromNote = -1; // none
};

/**
    A single polyphonic voice: an oscillator (selectable waveform, optional
    unison stack and sub-oscillator) shaped by an ADSR envelope, optionally
    through its own state-variable filter whose cutoff can itself be swept by
    a second, independent ADSR — the per-track timbre a SynthInstrumentNode's
    voices all share (see SynthInstrumentNode::refreshVoiceSettings, which
    pushes the owning track's model::SynthSettings into every voice once per
    block, the same "refreshed once per block" convention FilterEffect uses
    for the master filter). juce::Synthesiser owns a pool of these and
    handles note allocation, voice stealing, and sample-accurate MIDI
    dispatch.

    renderNextBlock takes one of two paths. The **fast path** — no unison, no
    sub-oscillator, no filter-envelope amount, i.e. every existing project's
    settings — is the exact code this class always had, kept verbatim so
    those settings' output can't drift by so much as a rounding bit (this
    project treats several bounce-tool renders, e.g. rmsDry, as exact
    regression sentinels). The **general path** is only reached once a preset
    actually asks for one of the new capabilities.
*/
class SynthVoice final : public juce::SynthesiserVoice
{
public:
    using Waveform = engine::Waveform; // keeps "SynthVoice::Waveform" spellings valid

    /** @p performance must outlive the voice. */
    void setPerformance(const SynthPerformance* performance) noexcept { performance_ = performance; }

    /** Makes this voice's oscillators wander differently from the others'. */
    void setSeed(uint32_t seed) noexcept
    {
        randomState_ = seed * 2654435761u + 1u;
        noiseState_  = seed * 747796405u + 1u;
        for (int u = 0; u < kMaxUnisonVoices; ++u)
        {
            driftPhases_[u] = random();
            driftHz_[u]     = 0.08 + 0.4 * random();
        }
    }

    void setADSR(const juce::ADSR::Parameters& params) { adsr_.setParameters(params); }

    /** Pushes this track's current timbre into the voice. Cheap (a handful of
        field copies, no allocation) — called every block regardless of
        whether anything changed, same as FilterEffect::process. */
    void applySettings(const SynthVoiceSettings& settings) noexcept
    {
        waveform_          = settings.waveform;
        adsr_.setParameters(settings.adsr);

        filterKeyTrack_    = settings.filterKeyTrack;
        filterSteep_       = settings.filterSteep;
        unisonWidth_       = juce::jlimit(0.0f, 1.0f, settings.unisonWidth);
        analog_            = juce::jlimit(0.0f, 1.0f, settings.analog);
        movement_          = settings.movement;
        sources_           = settings.sources;

        filterEnabled_     = settings.filterEnabled;
        filter_.setMode((StateVariableFilter::Mode) settings.filterMode);
        baseFilterCutoff_  = settings.filterCutoff;
        filter_.setCutoff(baseFilterCutoff_ * noteCutoffRatio()); // the fast path's only cutoff write unless
                                               // it wobbles; the general path overwrites this every sample
        filter_.setResonance(settings.filterResonance);
        filterRight_.setMode((StateVariableFilter::Mode) settings.filterMode);
        filterRight_.setResonance(settings.filterResonance);
        for (auto* second : { &secondFilter_, &secondFilterRight_ })
        {
            second->setMode((StateVariableFilter::Mode) settings.filterMode);
            second->setResonance(kSecondStageResonance);
        }

        filterEnvAmount_   = settings.filterEnvAmount;
        filterEnv_.setParameters(settings.filterEnvAdsr);

        subOscEnabled_     = settings.subOscEnabled;
        subOscLevel_       = settings.subOscLevel;

        unisonVoices_      = juce::jlimit(1, kMaxUnisonVoices, settings.unisonVoices);
        unisonDetuneCents_ = settings.unisonDetuneCents;

        outputGain_        = settings.outputGain;
    }

    bool canPlaySound(juce::SynthesiserSound* sound) override
    {
        return dynamic_cast<SynthSound*>(sound) != nullptr;
    }

    void startNote(int midiNote, float velocity, juce::SynthesiserSound*, int /*pitchWheel*/) override
    {
        phase_     = 0.0;
        level_     = velocity;
        frequency_ = midiNoteToHertz(midiNote);
        midiNote_  = midiNote;
        filter_.setCutoff(baseFilterCutoff_ * noteCutoffRatio());
        adsr_.noteOn();
        filterEnv_.noteOn();

        subPhase_ = 0.0;
        // Starting every copy together makes each note open with the same hard
        // edge, before the detune has had time to pull them apart. Real
        // oscillators never stop, so a note finds them wherever they are.
        for (auto& p : unisonPhases_)
            p = analog_ > 0.0f ? std::min(1.0, 4.0 * (double) analog_) * random() : 0.0;

        // Only drawn when it is heard, so that it doesn't change which random
        // numbers the notes of a sound without it get.
        osc2Phase_    = analog_ > 0.0f && sources_.osc2Level > 0.0f ? random() : 0.0;
        fmPhase_      = 0.0;
        fmEnvelope_   = 1.0;
        lastFmOffset_ = 0.0;

        vibratoPhase_ = wobblePhase_ = vibratoDepth_ = 0.0;
        slideSemitones_ = slideStep_ = 0.0;
        controlTick_ = ~0u; // so the first sample works everything out
        const int slideSamples = (int) (movement_.slideMs * 0.001 * getSampleRate());
        if (performance_ != nullptr && performance_->slideFromNote >= 0 && slideSamples > 0)
        {
            slideSemitones_ = performance_->slideFromNote - midiNote;
            slideStep_      = -slideSemitones_ / slideSamples;
        }

        // A new note starts where the wheel already is, rather than sliding there.
        if (performance_ != nullptr)
        {
            bendRatio_       = performance_->bendRatio;
            performanceGain_ = performance_->gain;
        }
    }

    void stopNote(float /*velocity*/, bool allowTailOff) override
    {
        if (allowTailOff && ! adsr_.stopsAtOnce())
        {
            adsr_.noteOff();
            filterEnv_.noteOff();
            return;
        }

        // Stopping dead leaves a step in the sound, which is a click. The voice
        // may be needed for another note this instant, so the last few
        // milliseconds are played out now and mixed in as they fall due.
        captureTail();
        adsr_.reset();
        filterEnv_.reset();
        for (auto* filter : { &filter_, &filterRight_, &secondFilter_, &secondFilterRight_ })
            filter->reset();
        clearCurrentNote();
    }

    void pitchWheelMoved(int) override {}
    void controllerMoved(int, int) override {}

    void setCurrentPlaybackSampleRate(double newRate) override
    {
        juce::SynthesiserVoice::setCurrentPlaybackSampleRate(newRate);
        if (newRate > 0.0)
        {
            adsr_.setSampleRate(newRate);
            filterEnv_.setSampleRate(newRate);
            for (auto* filter : { &filter_, &filterRight_, &secondFilter_, &secondFilterRight_ })
                filter->prepare(newRate);
            tailLength_ = tailPosition_ = 0;
        }
    }

    void renderNextBlock(juce::AudioBuffer<float>& output, int startSample, int numSamples) override
    {
        playTail(output, startSample, numSamples);
        if (! adsr_.isActive())
            return;

        // Held as a member so renderWaveform() can see it: PolyBLEP needs to
        // know how far one sample advances the phase to size its correction.
        const double unbentIncrement = juce::MathConstants<double>::twoPi * frequency_ / getSampleRate();
        performanceCoeff_ = 1.0 - std::exp(-1.0 / (kPerformanceSmoothSeconds * getSampleRate()));

        secondsPerSample_ = 1.0 / getSampleRate();

        const float cutoffRatio = noteCutoffRatio();

        const bool useGeneralPath = unisonVoices_ > 1 || subOscEnabled_ || filterEnvAmount_ != 0.0f
                                 || analog_ > 0.0f || (filterEnabled_ && filterSteep_)
                                 || sources_.noise > 0.0f || sources_.osc2Level > 0.0f || sources_.fmAmount > 0.0f
                                 || isPulse();

        if (! useGeneralPath)
        {
            for (int i = 0; i < numSamples; ++i)
            {
                // Exactly 1 with the wheel and volume at rest, which leaves the
                // output bit for bit what it was before they existed.
                advancePerformance();
                ++controlTick_;
                increment_ = unbentIncrement * (bendRatio_ * nextPitchRatio());

                const float env = adsr_.getNextSample();
                float       sample = renderWaveform() * env * level_ * 0.3f * outputGain_ * performanceGain_;
                if (filterEnabled_)
                {
                    if (movement_.wobble > 0.0f)
                        filter_.setCutoff(std::clamp(baseFilterCutoff_ * cutoffRatio * nextWobbleRatio(), 20.0f, 20000.0f));
                    sample = filter_.processSample(sample);
                }

                phase_ += increment_;
                if (phase_ >= juce::MathConstants<double>::twoPi)
                    phase_ -= juce::MathConstants<double>::twoPi;

                for (int ch = output.getNumChannels(); --ch >= 0;)
                    output.addSample(ch, startSample + i, sample);

                if (! adsr_.isActive())
                {
                    clearCurrentNote();
                    break;
                }
            }
            return;
        }

        refreshGeneralPathIncrements(numSamples);
        const bool stereo = unisonWidth_ > 0.0f && unisonVoices_ > 1 && output.getNumChannels() >= 2;

        for (int i = 0; i < numSamples; ++i)
        {
            advancePerformance();
            ++controlTick_;
            const double pitchRatio = bendRatio_ * nextPitchRatio();

            const float env       = adsr_.getNextSample();
            const float filterEnv = filterEnv_.getNextSample();

            // The left side doubles as the only one when there is no width.
            float oscSum = 0.0f, oscRight = 0.0f;
            const double fmOffset = nextFmOffset(pitchRatio);
            for (int u = 0; u < unisonVoices_; ++u)
            {
                const float value = mainOscillator(unisonPhases_[u], unisonIncrements_[u] * pitchRatio, fmOffset);
                if (stereo)
                {
                    oscSum   += value * unisonGainLeft_[u];
                    oscRight += value * unisonGainRight_[u];
                }
                else
                {
                    oscSum += value;
                }
            }
            oscSum   /= (float) unisonVoices_;
            oscRight /= (float) unisonVoices_;

            // In the middle whatever the width: bass from one side is weak bass.
            if (subOscEnabled_)
            {
                const float sub = subOscLevel_ * Oscillator::sample(Oscillator::Waveform::Sine, subPhase_, subIncrement_ * pitchRatio);
                oscSum   += sub;
                oscRight += sub;
            }

            if (sources_.osc2Level > 0.0f && osc2Increment_ * pitchRatio < 0.5)
            {
                const float second = sources_.osc2Level
                                   * Oscillator::sample(oscillatorWaveformFor(sources_.osc2Waveform), osc2Phase_,
                                                        osc2Increment_ * pitchRatio);
                oscSum   += second;
                oscRight += second;
                osc2Phase_ = wrap(osc2Phase_ + osc2Increment_ * pitchRatio);
            }
            if (sources_.noise > 0.0f)
            {
                const float hiss = sources_.noise * nextNoise();
                oscSum   += hiss;
                oscRight += hiss;
            }
            lastFmOffset_ = fmOffset;

            float sample = oscSum * env * level_ * 0.3f * outputGain_ * performanceGain_;
            float right  = oscRight * env * level_ * 0.3f * outputGain_ * performanceGain_;

            if (filterEnabled_)
            {
                const float modulatedCutoff =
                    std::clamp((baseFilterCutoff_ + filterEnvAmount_ * filterEnv) * cutoffRatio * nextWobbleRatio(),
                               20.0f, 20000.0f);
                filter_.setCutoff(modulatedCutoff);
                sample = filter_.processSample(sample);
                if (filterSteep_)
                {
                    secondFilter_.matchCutoff(filter_);
                    sample = secondFilter_.processSample(sample);
                }
                if (stereo)
                {
                    filterRight_.matchCutoff(filter_);
                    right = filterRight_.processSample(right);
                    if (filterSteep_)
                    {
                        secondFilterRight_.matchCutoff(filter_);
                        right = secondFilterRight_.processSample(right);
                    }
                }
            }

            for (int u = 0; u < unisonVoices_; ++u)
            {
                unisonPhases_[u] += unisonIncrements_[u] * pitchRatio;
                if (unisonPhases_[u] >= 1.0)
                    unisonPhases_[u] -= 1.0;
            }
            subPhase_ += subIncrement_ * pitchRatio;
            if (subPhase_ >= 1.0)
                subPhase_ -= 1.0;

            for (int ch = output.getNumChannels(); --ch >= 0;)
                output.addSample(ch, startSample + i, stereo && ch == 1 ? right : sample);

            if (! adsr_.isActive())
            {
                clearCurrentNote();
                break;
            }
        }
    }

private:
    /** Plays the note on for a few milliseconds, fading out, into tail_. Any
        earlier tail still playing is folded in. No allocation: AudioBuffer only
        points at the arrays. */
    void captureTail() noexcept
    {
        if (! adsr_.isActive())
            return;

        const int length = std::min((int) (kTailSeconds * getSampleRate()), kMaxTailSamples);

        std::array<std::array<float, kMaxTailSamples>, 2> captured {};
        float* const channels[] = { captured[0].data(), captured[1].data() };
        juce::AudioBuffer<float> buffer(channels, 2, length);
        renderNextBlock(buffer, 0, length);

        for (int i = 0; i < length; ++i)
        {
            const float fade = 1.0f - (float) (i + 1) / (float) length;
            captured[0][(size_t) i] *= fade;
            captured[1][(size_t) i] *= fade;
        }
        tail_         = captured;
        tailLength_   = length;
        tailPosition_ = 0;
    }

    void playTail(juce::AudioBuffer<float>& output, int startSample, int numSamples) noexcept
    {
        const int count = std::min(numSamples, tailLength_ - tailPosition_);
        if (count <= 0)
            return;
        for (int ch = 0; ch < output.getNumChannels(); ++ch)
            output.addFrom(ch, startSample, tail_[(size_t) std::min(ch, 1)].data() + tailPosition_, count);
        tailPosition_ += count;
    }

    /** How far this note moves the filter, by its pitch and how hard it was
        played. 1 at middle C and ordinary velocity, or with neither in use. */
    float noteCutoffRatio() const noexcept
    {
        float octaves = 0.0f;
        if (filterKeyTrack_ > 0.0f)
            octaves += (float) (midiNote_ - 60) / 12.0f * filterKeyTrack_;
        if (movement_.filterVelocity > 0.0f)
            octaves += (level_ - kReferenceVelocity) * kVelocityOctaves * movement_.filterVelocity;
        return octaves != 0.0f ? std::exp2(octaves) : 1.0f;
    }

    /** One sample of slide and vibrato. Exactly 1 when there is neither. */
    double nextPitchRatio() noexcept
    {
        double semitones = slideSemitones_;
        if (slideSemitones_ != 0.0)
        {
            const double next = slideSemitones_ + slideStep_;
            slideSemitones_ = next * slideSemitones_ > 0.0 ? next : 0.0; // there, and no further
        }

        // Eased in, as a player would: a note that wobbles from the first instant
        // sounds out of tune rather than sung.
        vibratoDepth_ = std::min(1.0, vibratoDepth_ + secondsPerSample_ / kVibratoEaseSeconds);
        if (movement_.vibratoCents > 0.0f)
        {
            if (controlTick_ % kControlSamples == 0)
                semitones += movement_.vibratoCents / 100.0 * vibratoDepth_ * swing(vibratoPhase_);
            vibratoPhase_ = wrap(vibratoPhase_ + movement_.vibratoHz * secondsPerSample_);
        }
        if (semitones == 0.0 && movement_.vibratoCents <= 0.0f)
            return heldPitchRatio_ = 1.0;
        if (controlTick_ % kControlSamples == 0)
            heldPitchRatio_ = std::exp2(semitones / 12.0);
        return heldPitchRatio_;
    }

    float nextWobbleRatio() noexcept
    {
        if (movement_.wobble <= 0.0f)
            return heldWobbleRatio_ = 1.0f;
        if (controlTick_ % kControlSamples == 0)
            heldWobbleRatio_ = (float) std::exp2(movement_.wobble * kWobbleOctaves * swing(wobblePhase_));
        wobblePhase_ = wrap(wobblePhase_ + movement_.wobbleHz * secondsPerSample_);
        return heldWobbleRatio_;
    }

    static double swing(double phase) noexcept { return std::sin(juce::MathConstants<double>::twoPi * phase); }

    /** @p phase within 0..1, without the call std::floor can cost. */
    static double wrap(double phase) noexcept
    {
        phase -= (double) (int) phase;
        return phase < 0.0 ? phase + 1.0 : phase;
    }

    bool isPulse() const noexcept { return waveform_ == Waveform::Square && sources_.pulseWidth < 0.5f; }

    /** The main oscillator, its phase pushed about by @p fmOffset cycles. */
    float mainOscillator(double phase, double increment, double fmOffset) const noexcept
    {
        if (sources_.fmAmount > 0.0f)
        {
            phase = wrap(phase + fmOffset);
            // How far it really moved, which is what smooths a saw's or square's
            // edges. It may have gone backwards; the edge is the same shape.
            increment = std::min(0.5, std::abs(increment + fmOffset - lastFmOffset_));
        }
        return isPulse() ? Oscillator::pulse(phase, increment, (double) sources_.pulseWidth)
                         : Oscillator::sample(oscillatorWaveformFor(waveform_), phase, increment);
    }

    /** One sample of the unheard sine that bends the main oscillator, in cycles. */
    double nextFmOffset(double pitchRatio) noexcept
    {
        if (sources_.fmAmount <= 0.0f)
            return 0.0;

        const double offset = fmDepth_ * fmEnvelope_ * std::sin(juce::MathConstants<double>::twoPi * fmPhase_);
        fmPhase_ = wrap(fmPhase_ + fmIncrement_ * pitchRatio);
        fmEnvelope_ *= fmFade_;
        return offset;
    }

    float nextNoise() noexcept // -1..1
    {
        noiseState_ = noiseState_ * 1664525u + 1013904223u;
        return (float) (noiseState_ >> 8) / 8388608.0f - 1.0f;
    }

    double random() noexcept // 0..1
    {
        randomState_ = randomState_ * 1664525u + 1013904223u;
        return (double) (randomState_ >> 8) / 16777216.0;
    }

    /** Eases towards the wheel and volume, which arrive in steps, and lands on
        them exactly. */
    void advancePerformance() noexcept
    {
        if (performance_ == nullptr
            || (bendRatio_ == performance_->bendRatio && performanceGain_ == performance_->gain))
            return;

        bendRatio_ += (performance_->bendRatio - bendRatio_) * performanceCoeff_;
        if (std::abs(performance_->bendRatio - bendRatio_) < 1.0e-7)
            bendRatio_ = performance_->bendRatio;

        performanceGain_ += (performance_->gain - performanceGain_) * (float) performanceCoeff_;
        if (std::abs(performance_->gain - performanceGain_) < 1.0e-5f)
            performanceGain_ = performance_->gain;
    }

    /** Band-limited waveform generation (see engine::Oscillator, where the
        anti-aliasing lives and is measured). Used by the fast path only.

        The sine case deliberately still reads the radian phase directly
        rather than going through Oscillator: it is the default waveform, and
        computing it as sin(2*pi*normalised) instead would round differently
        and shift every existing project's output — including the bounce
        tool's rmsDry sentinel — for no audible gain. Sine has no harmonics to
        band-limit, so there is nothing to gain by routing it through. */
    float renderWaveform() const noexcept
    {
        if (waveform_ == Waveform::Sine)
            return (float) std::sin(phase_);

        constexpr double twoPi = juce::MathConstants<double>::twoPi;
        const double normalisedPhase     = phase_ / twoPi;
        const double normalisedIncrement = increment_ / twoPi;

        switch (waveform_)
        {
            case Waveform::Saw:
                return Oscillator::sample(Oscillator::Waveform::Saw, normalisedPhase, normalisedIncrement);
            case Waveform::Square:
                return Oscillator::sample(Oscillator::Waveform::Square, normalisedPhase, normalisedIncrement);
            case Waveform::Triangle:
                return Oscillator::sample(Oscillator::Waveform::Triangle, normalisedPhase, normalisedIncrement);
            case Waveform::Sine:
                break; // handled above
        }
        return 0.0f;
    }

    static Oscillator::Waveform oscillatorWaveformFor(Waveform w) noexcept
    {
        switch (w)
        {
            case Waveform::Sine:     return Oscillator::Waveform::Sine;
            case Waveform::Saw:      return Oscillator::Waveform::Saw;
            case Waveform::Square:   return Oscillator::Waveform::Square;
            case Waveform::Triangle: return Oscillator::Waveform::Triangle;
        }
        return Oscillator::Waveform::Sine;
    }

    /** Recomputes every unison voice's (and the sub-oscillator's) per-sample
        phase increment from the current note frequency — once per block,
        the same "increment refreshed each render call, phase persists
        across calls" pattern the fast path's own increment_ already uses.
        Detune is spread symmetrically about the fundamental, so a single
        active voice (unisonVoices == 1, reached here only because
        sub-osc/filter-envelope pulled in the general path) always lands at
        exactly 0 cents — i.e. the plain fundamental, undetuned. */
    void refreshGeneralPathIncrements(int numSamples) noexcept
    {
        const double sampleRate = getSampleRate();
        if (sampleRate <= 0.0)
            return;

        for (int u = 0; u < unisonVoices_; ++u)
        {
            const double centered = unisonVoices_ > 1
                ? ((double) u / (double) (unisonVoices_ - 1) - 0.5) * 2.0 // -1..1 across the stack
                : 0.0;
            double cents = centered * (double) unisonDetuneCents_;

            // Each oscillator wanders by itself, slowly and by a few cents.
            if (analog_ > 0.0f)
            {
                driftPhases_[u] += driftHz_[u] * numSamples / sampleRate;
                driftPhases_[u] -= std::floor(driftPhases_[u]);
                cents += (double) analog_ * kDriftCents
                       * std::sin(juce::MathConstants<double>::twoPi * driftPhases_[u]);
            }

            // Alternate pairs swap sides, so that flat isn't simply left and
            // sharp right. Never hard over: some of each copy is in both ears.
            const int   ring = std::min(u, unisonVoices_ - 1 - u);
            const float pan  = (float) centered * (ring % 2 == 0 ? 1.0f : -1.0f) * unisonWidth_ * 0.9f;
            // The near side gains what the far side loses, so width doesn't cost level.
            const float farSide  = 1.0f - std::abs(pan);
            const float nearSide = std::sqrt(2.0f / (1.0f + farSide * farSide));
            unisonGainLeft_[u]  = pan <= 0.0f ? nearSide : nearSide * farSide;
            unisonGainRight_[u] = pan >= 0.0f ? nearSide : nearSide * farSide;
            const double freq  = frequency_ * std::pow(2.0, cents / 1200.0);
            unisonIncrements_[u] = freq / sampleRate; // normalised (0..1) phase per sample
        }
        subIncrement_ = (frequency_ * 0.5) / sampleRate; // one octave down

        osc2Increment_ = frequency_ * std::exp2((sources_.osc2Semitones + sources_.osc2Cents / 100.0) / 12.0) / sampleRate;

        fmIncrement_ = frequency_ * sources_.fmRatio / sampleRate;
        fmFade_      = sources_.fmDecayMs > 0.0f ? std::exp(-3.0 / (sources_.fmDecayMs * 0.001 * sampleRate)) : 1.0;
        // Struck harder, it is brighter. The tones it adds reach about index + 1
        // steps of the ratio above the note, so high up there is room for fewer
        // before they would fold back down as harshness.
        const double room  = (0.45 - frequency_ / sampleRate) / std::max(1.0e-9, fmIncrement_) - 1.0;
        const double index = sources_.fmAmount * kMaxFmIndex * level_ / kReferenceVelocity;
        fmDepth_ = std::clamp(index, 0.0, std::max(0.0, room)) / juce::MathConstants<double>::twoPi;
    }

    static constexpr double kTailSeconds    = 0.005;
    static constexpr int    kMaxTailSamples = 960; // 5ms at 192kHz
    std::array<std::array<float, kMaxTailSamples>, 2> tail_ {};
    int tailLength_   = 0;
    int tailPosition_ = 0;

    NoteEnvelope adsr_;
    double     phase_     = 0.0;
    double     increment_ = 0.0; // radians per sample, refreshed each block (fast path only)
    double     frequency_ = 440.0;
    float      level_     = 0.0f;

    static constexpr double kPerformanceSmoothSeconds = 0.004;
    const SynthPerformance* performance_      = nullptr;
    double                  bendRatio_        = 1.0;
    float                   performanceGain_  = 1.0f;
    double                  performanceCoeff_ = 1.0;

    Waveform             waveform_      = Waveform::Sine;
    bool                 filterEnabled_ = false;
    StateVariableFilter  filter_;
    float                baseFilterCutoff_ = 1000.0f;
    float                outputGain_       = 1.0f;

    // For width, and for the steeper slope: the second stage is broad so that the
    // resonance control means the same with it as without.
    static constexpr float kSecondStageResonance = 0.54f;
    StateVariableFilter    filterRight_, secondFilter_, secondFilterRight_;
    bool                   filterSteep_    = false;
    float                  filterKeyTrack_ = 0.0f;
    int                    midiNote_       = 60;

    static constexpr float  kReferenceVelocity  = 0.8f; // what a drawn note has
    static constexpr float  kVelocityOctaves    = 5.0f; // one up at full strength, four down at nothing
    static constexpr double kWobbleOctaves      = 2.5;  // either way
    static constexpr double kVibratoEaseSeconds = 0.4;
    // Slide, vibrato and wobble move far too slowly to need working out for
    // every sample, and the powers and sines they take are the dear part.
    static constexpr uint32_t kControlSamples = 8;
    uint32_t      controlTick_      = 0;
    double        secondsPerSample_ = 0.0;
    double        heldPitchRatio_   = 1.0;
    float         heldWobbleRatio_  = 1.0f;
    SynthMovement movement_;
    double        vibratoPhase_   = 0.0; // 0..1, as is the next
    double        wobblePhase_    = 0.0;
    double        vibratoDepth_   = 0.0;
    double        slideSemitones_ = 0.0; // still to go
    double        slideStep_      = 0.0;

    static constexpr double kMaxFmIndex = 6.0; // radians
    SynthSources sources_;
    uint32_t     noiseState_    = 1;
    double       osc2Phase_     = 0.0; // all phases 0..1
    double       osc2Increment_ = 0.0;
    double       fmPhase_       = 0.0;
    double       fmIncrement_   = 0.0;
    double       fmDepth_       = 0.0; // cycles
    double       fmEnvelope_    = 1.0;
    double       fmFade_        = 1.0;
    double       lastFmOffset_  = 0.0;

    NoteEnvelope filterEnv_;
    float      filterEnvAmount_ = 0.0f;

    bool   subOscEnabled_ = false;
    float  subOscLevel_   = 0.3f;
    double subPhase_      = 0.0; // normalised 0..1 (general path only)
    double subIncrement_  = 0.0;

    int    unisonVoices_      = 1;
    float  unisonDetuneCents_ = 12.0f;
    double unisonPhases_[kMaxUnisonVoices]     = {}; // normalised 0..1 (general path only)
    double unisonIncrements_[kMaxUnisonVoices] = {};
    float  unisonGainLeft_[kMaxUnisonVoices]   = {};
    float  unisonGainRight_[kMaxUnisonVoices]  = {};
    float  unisonWidth_ = 0.0f;

    static constexpr double kDriftCents = 5.0; // either way, at most
    float    analog_ = 0.0f;
    double   driftPhases_[kMaxUnisonVoices] = {};
    double   driftHz_[kMaxUnisonVoices]     = {};
    uint32_t randomState_ = 1;
};

} // namespace looper::engine
