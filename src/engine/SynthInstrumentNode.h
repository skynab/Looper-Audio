#pragma once

#include <atomic>
#include <cmath>

#include "engine/Node.h"
#include "engine/PerformanceControls.h"
#include "engine/SynthVoice.h"

namespace looper::engine
{
/**
    A polyphonic instrument node driven by the per-block MIDI buffer. Wraps
    juce::Synthesiser, which dispatches note on/off from the MIDI at sample
    accuracy and renders the active voices additively into the output.

    Every voice shares one timbre — the track's model::SynthSettings, mirrored
    here as atomics settable from the message thread (see the setters below,
    same shape as AudioEngine's other per-track setters e.g. setTrackGainDb).
    refreshVoiceSettings() copies them into every voice once per block, the
    same "coefficients refreshed once per block" convention FilterEffect uses
    for the master filter — cheap enough not to need a dirty flag.
*/
class SynthInstrumentNode final : public Node
{
public:
    SynthInstrumentNode()
    {
        synth_.addSound(new SynthSound());

        const juce::ADSR::Parameters params { 0.005f, 0.12f, 0.7f, 0.25f };
        for (int i = 0; i < numVoices_; ++i)
        {
            auto* voice = new SynthVoice();
            voice->setADSR(params);
            voice->setSeed((uint32_t) i + 1);
            voice->setPerformance(&synth_.performance);
            synth_.addVoice(voice);
        }
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        synth_.setCurrentPlaybackSampleRate(sampleRate);
        synth_.resetPerformance();
    }

    void process(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi, const ProcessContext& /*context*/) override
    {
        refreshVoiceSettings();
        synth_.renderNextBlock(buffer, midi, 0, buffer.getNumSamples());
    }

    // ---- message thread (mirrors AudioEngine's other per-track setters) ----
    void setWaveform(int waveform)         { waveform_.store(waveform, std::memory_order_relaxed); }
    void setAttackMs(float ms)             { attackMs_.store(ms, std::memory_order_relaxed); }
    void setDecayMs(float ms)              { decayMs_.store(ms, std::memory_order_relaxed); }
    void setSustain(float level)           { sustain_.store(level, std::memory_order_relaxed); }
    void setReleaseMs(float ms)            { releaseMs_.store(ms, std::memory_order_relaxed); }
    void setFilterEnabled(bool enabled)    { filterEnabled_.store(enabled, std::memory_order_relaxed); }
    void setFilterMode(int mode)           { filterMode_.store(mode, std::memory_order_relaxed); }
    void setFilterCutoff(float hz)         { filterCutoff_.store(hz, std::memory_order_relaxed); }
    void setFilterResonance(float q)       { filterResonance_.store(q, std::memory_order_relaxed); }
    void setGainDb(float db)               { gainDb_.store(db, std::memory_order_relaxed); }

    void setFilterEnvAmount(float hz)      { filterEnvAmount_.store(hz, std::memory_order_relaxed); }
    void setFilterEnvAttackMs(float ms)    { filterEnvAttackMs_.store(ms, std::memory_order_relaxed); }
    void setFilterEnvDecayMs(float ms)     { filterEnvDecayMs_.store(ms, std::memory_order_relaxed); }
    void setFilterEnvSustain(float level)  { filterEnvSustain_.store(level, std::memory_order_relaxed); }
    void setFilterEnvReleaseMs(float ms)   { filterEnvReleaseMs_.store(ms, std::memory_order_relaxed); }
    void setSubOscEnabled(bool enabled)    { subOscEnabled_.store(enabled, std::memory_order_relaxed); }
    void setSubOscLevel(float level)       { subOscLevel_.store(level, std::memory_order_relaxed); }
    void setUnisonVoices(int voices)       { unisonVoices_.store(voices, std::memory_order_relaxed); }
    void setUnisonDetuneCents(float cents) { unisonDetuneCents_.store(cents, std::memory_order_relaxed); }

    /** See model::SynthSettings: width, analog and key tracking are 0..1. */
    void setCharacter(float unisonWidth, float analog, float filterKeyTrack, bool filterSteep)
    {
        unisonWidth_.store(unisonWidth, std::memory_order_relaxed);
        analog_.store(analog, std::memory_order_relaxed);
        filterKeyTrack_.store(filterKeyTrack, std::memory_order_relaxed);
        filterSteep_.store(filterSteep, std::memory_order_relaxed);
    }

    void setMovement(const SynthMovement& m)
    {
        filterVelocity_.store(m.filterVelocity, std::memory_order_relaxed);
        vibratoCents_.store(m.vibratoCents, std::memory_order_relaxed);
        vibratoHz_.store(m.vibratoHz, std::memory_order_relaxed);
        wobble_.store(m.wobble, std::memory_order_relaxed);
        wobbleHz_.store(m.wobbleHz, std::memory_order_relaxed);
        slideMs_.store(m.slideMs, std::memory_order_relaxed);
    }

    void setSources(const SynthSources& s)
    {
        pulseWidth_.store(s.pulseWidth, std::memory_order_relaxed);
        noise_.store(s.noise, std::memory_order_relaxed);
        osc2Waveform_.store((int) s.osc2Waveform, std::memory_order_relaxed);
        osc2Level_.store(s.osc2Level, std::memory_order_relaxed);
        osc2Semitones_.store(s.osc2Semitones, std::memory_order_relaxed);
        osc2Cents_.store(s.osc2Cents, std::memory_order_relaxed);
        fmAmount_.store(s.fmAmount, std::memory_order_relaxed);
        fmRatio_.store(s.fmRatio, std::memory_order_relaxed);
        fmDecayMs_.store(s.fmDecayMs, std::memory_order_relaxed);
    }

private:
    void refreshVoiceSettings()
    {
        SynthVoiceSettings settings;
        settings.waveform = (Waveform) waveform_.load(std::memory_order_relaxed);
        settings.adsr = { attackMs_.load(std::memory_order_relaxed) / 1000.0f,
                          decayMs_.load(std::memory_order_relaxed) / 1000.0f,
                          sustain_.load(std::memory_order_relaxed),
                          releaseMs_.load(std::memory_order_relaxed) / 1000.0f };

        settings.filterEnabled   = filterEnabled_.load(std::memory_order_relaxed);
        settings.filterMode      = filterMode_.load(std::memory_order_relaxed);
        settings.filterCutoff    = filterCutoff_.load(std::memory_order_relaxed);
        settings.filterResonance = filterResonance_.load(std::memory_order_relaxed);

        settings.filterEnvAmount = filterEnvAmount_.load(std::memory_order_relaxed);
        settings.filterEnvAdsr = { filterEnvAttackMs_.load(std::memory_order_relaxed) / 1000.0f,
                                   filterEnvDecayMs_.load(std::memory_order_relaxed) / 1000.0f,
                                   filterEnvSustain_.load(std::memory_order_relaxed),
                                   filterEnvReleaseMs_.load(std::memory_order_relaxed) / 1000.0f };

        settings.subOscEnabled = subOscEnabled_.load(std::memory_order_relaxed);
        settings.subOscLevel   = subOscLevel_.load(std::memory_order_relaxed);

        settings.unisonVoices      = unisonVoices_.load(std::memory_order_relaxed);
        settings.unisonDetuneCents = unisonDetuneCents_.load(std::memory_order_relaxed);

        settings.unisonWidth    = unisonWidth_.load(std::memory_order_relaxed);
        settings.analog         = analog_.load(std::memory_order_relaxed);
        settings.filterKeyTrack = filterKeyTrack_.load(std::memory_order_relaxed);
        settings.filterSteep    = filterSteep_.load(std::memory_order_relaxed);

        settings.movement = { filterVelocity_.load(std::memory_order_relaxed),
                              vibratoCents_.load(std::memory_order_relaxed),
                              vibratoHz_.load(std::memory_order_relaxed),
                              wobble_.load(std::memory_order_relaxed),
                              wobbleHz_.load(std::memory_order_relaxed),
                              slideMs_.load(std::memory_order_relaxed) };

        settings.sources = { pulseWidth_.load(std::memory_order_relaxed),
                             noise_.load(std::memory_order_relaxed),
                             (Waveform) osc2Waveform_.load(std::memory_order_relaxed),
                             osc2Level_.load(std::memory_order_relaxed),
                             osc2Semitones_.load(std::memory_order_relaxed),
                             osc2Cents_.load(std::memory_order_relaxed),
                             fmAmount_.load(std::memory_order_relaxed),
                             fmRatio_.load(std::memory_order_relaxed),
                             fmDecayMs_.load(std::memory_order_relaxed) };

        settings.outputGain = juce::Decibels::decibelsToGain(gainDb_.load(std::memory_order_relaxed));

        for (int i = 0; i < synth_.getNumVoices(); ++i)
            if (auto* voice = dynamic_cast<SynthVoice*>(synth_.getVoice(i)))
                voice->applySettings(settings);
    }

    /** Takes the wheel and volume for the whole instrument. JUCE would tell
        only the voices already playing, on that message's own channel, and a
        note started later would not know the volume at all. */
    struct BendableSynthesiser final : juce::Synthesiser
    {
        SynthPerformance performance;

        void resetPerformance() noexcept
        {
            performance = {};
            latestNote_ = -1;
        }

        /** All on one channel. A note's articulation arrives as its channel (see
            PatternPlayback::channelFor) but its end always on the first, and JUCE
            only ends a note on the channel that began it: a guitar part's palm
            mutes, copied here, would never stop. */
        void handleMidiEvent(const juce::MidiMessage& message) override
        {
            if (message.getChannel() <= 1)
                return juce::Synthesiser::handleMidiEvent(message);
            auto onFirst = message;
            onFirst.setChannel(1);
            juce::Synthesiser::handleMidiEvent(onFirst);
        }

        void noteOn(int midiChannel, int midiNoteNumber, float velocity) override
        {
            // The notes of a chord all slide from what came before it, not
            // from each other, even when they aren't played quite together.
            if (secondsSinceNote_ > kChordSeconds)
                performance.slideFromNote = latestNote_;
            juce::Synthesiser::noteOn(midiChannel, midiNoteNumber, velocity);
            latestNote_       = midiNoteNumber;
            secondsSinceNote_ = 0.0;
        }

        using juce::Synthesiser::renderVoices;
        void renderVoices(juce::AudioBuffer<float>& buffer, int startSample, int numSamples) override
        {
            bool sounding = false;
            for (auto* voice : voices)
                sounding = sounding || voice->isVoiceActive();

            const double seconds = numSamples / getSampleRate();
            secondsSinceNote_ += seconds;
            silentSeconds_ = sounding ? 0.0 : silentSeconds_ + seconds;

            // After a real gap a note starts afresh, so a song doesn't open by
            // sliding from wherever it was last stopped.
            if (silentSeconds_ > kForgetSeconds)
                latestNote_ = -1;

            juce::Synthesiser::renderVoices(buffer, startSample, numSamples);
        }

        void handlePitchWheel(int, int wheelValue) override
        {
            const double semitones = (double) (PerformanceControls::bendFromWheel(wheelValue)
                                               * PerformanceControls::kBendSemitones);
            performance.bendRatio = std::exp2(semitones / 12.0);
        }

        void handleController(int midiChannel, int controllerNumber, int controllerValue) override
        {
            if (controllerNumber == PerformanceControls::kVolumeCc || controllerNumber == 7)
            {
                const float volume = PerformanceControls::volumeFromCc(controllerValue);
                performance.gain   = volume * volume; // the MIDI standard's curve
            }
            juce::Synthesiser::handleController(midiChannel, controllerNumber, controllerValue);
        }

    private:
        static constexpr double kChordSeconds  = 0.03;
        static constexpr double kForgetSeconds = 0.5;
        int    latestNote_       = -1;
        double secondsSinceNote_ = 1.0;
        double silentSeconds_    = 0.0;
    };

    // Notes in their release count too, so chords on a slow pad add up fast.
    static constexpr int numVoices_ = 32;
    BendableSynthesiser  synth_;

    std::atomic<int>   waveform_ { 0 }; // engine::Waveform, stored as int for atomic use
    std::atomic<float> attackMs_ { 5.0f };
    std::atomic<float> decayMs_  { 120.0f };
    std::atomic<float> sustain_  { 0.7f };
    std::atomic<float> releaseMs_ { 250.0f };
    std::atomic<bool>  filterEnabled_ { false };
    std::atomic<int>   filterMode_ { 0 };
    std::atomic<float> filterCutoff_ { 1000.0f };
    std::atomic<float> filterResonance_ { 0.707f };
    std::atomic<float> gainDb_ { 0.0f };

    std::atomic<float> filterEnvAmount_    { 0.0f };
    std::atomic<float> filterEnvAttackMs_  { 0.0f };
    std::atomic<float> filterEnvDecayMs_   { 0.0f };
    std::atomic<float> filterEnvSustain_   { 1.0f };
    std::atomic<float> filterEnvReleaseMs_ { 0.0f };
    std::atomic<bool>  subOscEnabled_      { false };
    std::atomic<float> subOscLevel_        { 0.3f };
    std::atomic<int>   unisonVoices_       { 1 };
    std::atomic<float> unisonDetuneCents_  { 12.0f };
    std::atomic<float> unisonWidth_        { 0.0f };
    std::atomic<float> analog_             { 0.0f };
    std::atomic<float> filterKeyTrack_     { 0.0f };
    std::atomic<bool>  filterSteep_        { false };
    std::atomic<float> filterVelocity_     { 0.0f };
    std::atomic<float> vibratoCents_       { 0.0f };
    std::atomic<float> vibratoHz_          { 5.5f };
    std::atomic<float> wobble_             { 0.0f };
    std::atomic<float> wobbleHz_           { 2.0f };
    std::atomic<float> slideMs_            { 0.0f };
    std::atomic<float> pulseWidth_         { 0.5f };
    std::atomic<float> noise_              { 0.0f };
    std::atomic<int>   osc2Waveform_       { 0 };
    std::atomic<float> osc2Level_          { 0.0f };
    std::atomic<float> osc2Semitones_      { 0.0f };
    std::atomic<float> osc2Cents_          { 0.0f };
    std::atomic<float> fmAmount_           { 0.0f };
    std::atomic<float> fmRatio_            { 1.0f };
    std::atomic<float> fmDecayMs_          { 0.0f };
};

} // namespace looper::engine
