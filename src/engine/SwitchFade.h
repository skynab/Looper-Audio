#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include "engine/Glide.h"

namespace looper::engine
{
/**
    Turns an effect on and off without a click, by crossing between the
    untouched sound and the effect's.

        if (! fade_.begin(enabled, buffer)) { ...off... return; }
        ...process buffer...
        fade_.end(buffer);

    What goes into the effect fades as well as what comes out. A delay switched on
    mid-note would otherwise hear the note start dead, and repeat that click.

    An effect that is steadily on or off is left exactly alone, including from
    its first block: only a change is faded. Allocates in prepare() only.
*/
class SwitchFade
{
public:
    void prepare(double sampleRate, int blockSize)
    {
        // An offline pass may hand over a whole file as one block. Nothing is
        // switched during one, so it isn't worth a copy of the file.
        dry_.setSize(2, juce::jlimit(1, 8192, blockSize));
        amount_.prepare(sampleRate);
        fading_ = wasOn_ = justStopped_ = false;
    }

    /** True if the effect should process this block. */
    bool begin(bool enabled, juce::AudioBuffer<float>& buffer) noexcept
    {
        amount_.set(enabled ? 1.0f : 0.0f);
        const int numSamples = buffer.getNumSamples();
        if (amount_.moving() && numSamples > dry_.getNumSamples())
        {
            amount_.settle();
            amount_.set(enabled ? 1.0f : 0.0f);
        }

        fading_ = amount_.moving();
        if (fading_)
            for (int ch = 0; ch < juce::jmin(buffer.getNumChannels(), 2); ++ch)
            {
                dry_.copyFrom(ch, 0, buffer, ch, 0, numSamples);
                auto  amount  = amount_; // a copy: end() makes the same journey
                auto* samples = buffer.getWritePointer(ch);
                for (int i = 0; i < numSamples; ++i)
                    samples[i] *= amount.next();
            }
        else if (numSamples > 0)
            amount_.next(); // seen: from here on, a change is a change

        const bool on = fading_ || enabled;
        justStopped_  = wasOn_ && ! on;
        wasOn_        = on;
        return on;
    }

    /** After begin(): what to cross to and from in place of what went in, for an
        effect whose sound comes out late. */
    void replaceDry(const juce::AudioBuffer<float>& dry, int numSamples) noexcept
    {
        if (fading_)
            for (int ch = 0; ch < juce::jmin(dry.getNumChannels(), 2); ++ch)
                dry_.copyFrom(ch, 0, dry, ch, 0, numSamples);
    }

    void end(juce::AudioBuffer<float>& buffer) noexcept
    {
        if (! fading_)
            return;

        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const float amount = amount_.next();
            for (int ch = 0; ch < juce::jmin(buffer.getNumChannels(), 2); ++ch)
            {
                const float dry = dry_.getSample(ch, i);
                buffer.setSample(ch, i, dry + amount * (buffer.getSample(ch, i) - dry));
            }
        }
    }

    /** True for the first block after the fade out: the moment to forget old
        echoes, which would otherwise be waiting when it is switched on again. */
    bool justStopped() const noexcept { return justStopped_; }

private:
    juce::AudioBuffer<float> dry_;
    Glide                    amount_;
    bool                     fading_ = false, wasOn_ = false, justStopped_ = false;
};

} // namespace looper::engine
