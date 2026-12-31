#pragma once

#include <atomic>
#include <cmath>
#include <memory>

#include <juce_audio_basics/juce_audio_basics.h>

#include "engine/Node.h"
#include "engine/PerformanceControls.h"
#include "engine/RoomReverb.h"
#include "engine/ThereminVoice.h"
#include "rt/SpscRingBuffer.h"

namespace looper::engine
{
/**
    A theremin track's instrument: ThereminVoice through its own RoomReverb.

    The reverb is part of the instrument rather than left to the effect chain
    because it is part of the sound being carried over: the original always
    plays through it, and the chain's reverb is a different design. Mix 0 turns
    it off.

    Built like PianoNode — atomics read once per block, MIDI rendered in spans
    — except for the reverb time, which needs a new impulse response. That is
    built on the message thread and handed over; the newest always wins, so
    dragging the slider while audio is stopped can't leave a stale one behind.
*/
class ThereminNode final : public Node
{
public:
    ThereminNode() = default;

    ~ThereminNode() override
    {
        collectRetired();
        delete pending_.load();
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sampleRate_ = sampleRate;
        voice_.prepare(sampleRate);
        reverb_.prepare();

        delete pending_.exchange(nullptr);
        room_ = RoomResponse::make(sampleRate, reverbSeconds_);

        mixCoeff_ = std::exp(-1.0f / (float) (0.010 * sampleRate));
        dryGain_  = targetDry();
        wetGain_  = targetWet();
    }

    // ---- message thread ----
    void setGlideMs(float value)      { glideMs_.store(value, std::memory_order_relaxed); }
    void setBrightness(float value)   { brightness_.store(value, std::memory_order_relaxed); }
    void setVibratoHz(float value)    { vibratoHz_.store(value, std::memory_order_relaxed); }
    void setVibratoCents(float value) { vibratoCents_.store(value, std::memory_order_relaxed); }
    void setReverbMix(float value)    { reverbMix_.store(value, std::memory_order_relaxed); }

    void setReverbSeconds(float seconds)
    {
        collectRetired();

        if (std::abs(seconds - reverbSeconds_) < 1.0e-3f)
            return; // called on every sync, and a room takes milliseconds to build

        reverbSeconds_ = seconds;
        if (sampleRate_ > 0.0)
            delete pending_.exchange(RoomResponse::make(sampleRate_, seconds).release(),
                                     std::memory_order_acq_rel);
    }

    // ---- audio thread ----
    void process(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi,
                 const ProcessContext& context) override
    {
        adoptPendingRoom();

        voice_.setGlideMs(glideMs_.load(std::memory_order_relaxed));
        voice_.setBrightness(brightness_.load(std::memory_order_relaxed));
        voice_.setVibratoHz(vibratoHz_.load(std::memory_order_relaxed));
        voice_.setVibratoCents(vibratoCents_.load(std::memory_order_relaxed));

        // Stop means stop. The room's tail still rings out, as it would.
        if (wasPlaying_ && ! context.transport.playing)
            voice_.allNotesOff();
        wasPlaying_ = context.transport.playing;

        const int numSamples = buffer.getNumSamples();
        int       position   = 0;

        for (const auto metadata : midi)
        {
            const int eventTime = juce::jlimit(position, numSamples, metadata.samplePosition);
            renderSpan(buffer, position, eventTime - position);
            position = eventTime;

            const auto message = metadata.getMessage();

            if (message.isNoteOn())
                voice_.noteOn(message.getNoteNumber(), message.getFloatVelocity());
            else if (message.isNoteOff())
                voice_.noteOff(message.getNoteNumber());
            else if (message.isPitchWheel())
                voice_.setBend((double) (PerformanceControls::bendFromWheel(message.getPitchWheelValue())
                                         * PerformanceControls::kBendSemitones));
            else if (PerformanceControls::isVolume(message))
                voice_.setVolume((double) PerformanceControls::volumeFromCc(message.getControllerValue()));
            else if (message.isAllNotesOff() || message.isAllSoundOff())
                voice_.allNotesOff();
        }

        renderSpan(buffer, position, numSamples - position);
    }

private:
    /** Brings the wet level to about the dry one: a room boosts some pitches
        and cuts others, so a steady tone averages ~3 dB louder through it. */
    static constexpr float kWetGain = 0.6f;

    // Equal-power, so the level holds steady as the mix moves.
    float mixAngle() const
    {
        return juce::jlimit(0.0f, 1.0f, reverbMix_.load(std::memory_order_relaxed))
               * juce::MathConstants<float>::halfPi;
    }
    float targetDry() const { return std::cos(mixAngle()); }
    float targetWet() const { return std::sin(mixAngle()) * kWetGain; }

    void adoptPendingRoom()
    {
        // Only when there is somewhere to put the old one: this thread must
        // not free it.
        if (retired_.size() >= retired_.capacity())
            return;

        if (auto* fresh = pending_.exchange(nullptr, std::memory_order_acq_rel))
        {
            fresh->adoptHistory(*room_);
            retired_.push(room_.release());
            room_.reset(fresh);
        }
    }

    void collectRetired()
    {
        RoomResponse* old = nullptr;
        while (retired_.pop(old))
            delete old;
    }

    void renderSpan(juce::AudioBuffer<float>& buffer, int start, int count)
    {
        if (count <= 0 || (! voice_.isSounding() && reverb_.isIdle()))
            return;

        const float dryTarget = targetDry();
        const float wetTarget = targetWet();
        const int   channels  = buffer.getNumChannels();

        for (int i = 0; i < count; ++i)
        {
            dryGain_ = dryTarget + (dryGain_ - dryTarget) * mixCoeff_;
            wetGain_ = wetTarget + (wetGain_ - wetTarget) * mixCoeff_;

            // The room runs even at mix 0, so turning it up mid-note finds a
            // tail already there.
            const float dry = voice_.process();
            const float wet = reverb_.process(dry, *room_);
            const float out = dryGain_ * dry + wetGain_ * wet;

            for (int channel = 0; channel < channels; ++channel)
                buffer.addSample(channel, start + i, out);
        }
    }

    ThereminVoice                    voice_;
    RoomReverb                       reverb_;
    std::unique_ptr<RoomResponse>    room_;                 // audio thread's
    std::atomic<RoomResponse*>       pending_ { nullptr };  // message -> audio
    rt::SpscRingBuffer<RoomResponse*> retired_ { 8 };       // audio -> message

    double sampleRate_    = 0.0;
    float  reverbSeconds_ = 1.8f; // message thread's
    float  mixCoeff_ = 0.0f, dryGain_ = 1.0f, wetGain_ = 0.0f;
    bool   wasPlaying_ = false;

    std::atomic<float> glideMs_ { 40.0f };
    std::atomic<float> brightness_ { 0.5f };
    std::atomic<float> vibratoHz_ { 5.5f };
    std::atomic<float> vibratoCents_ { 15.0f };
    std::atomic<float> reverbMix_ { 0.25f };
};

} // namespace looper::engine
