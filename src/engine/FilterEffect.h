#pragma once

#include <atomic>

#include <juce_audio_basics/juce_audio_basics.h>

#include "engine/StateVariableFilter.h"
#include "engine/SwitchFade.h"

namespace looper::engine
{
/**
    A stereo master filter built on two StateVariableFilters. Parameters are
    atomics set from the message thread and read on the audio thread; coefficients
    are refreshed once per block. Passes audio through untouched when disabled.
    Mode: 0 = low-pass, 1 = high-pass, 2 = band-pass.
*/
class FilterEffect
{
public:
    void prepare(double sampleRate, int blockSize)
    {
        fade_.prepare(sampleRate, blockSize);
        playedMode_ = -1;
        left_.prepare(sampleRate);
        right_.prepare(sampleRate);
    }

    void setEnabled(bool enabled)  { enabled_.store(enabled, std::memory_order_relaxed); }
    void setCutoff(float hz)       { cutoff_.store(hz, std::memory_order_relaxed); }
    void setResonance(float q)     { resonance_.store(q, std::memory_order_relaxed); }
    void setMode(int mode)         { mode_.store(mode, std::memory_order_relaxed); }

    void process(juce::AudioBuffer<float>& buffer)
    {
        if (! fade_.begin(enabled_.load(std::memory_order_relaxed), buffer))
            return;

        const auto  mode      = (StateVariableFilter::Mode) mode_.load(std::memory_order_relaxed);
        const float cutoff    = cutoff_.load(std::memory_order_relaxed);
        const float resonance = resonance_.load(std::memory_order_relaxed);

        // The three modes come out of the filter at quite different levels, so a
        // change of mode crosses from the old one over the block.
        const bool newMode = playedMode_ >= 0 && playedMode_ != (int) mode;
        auto       oldLeft = left_, oldRight = right_;
        playedMode_        = (int) mode;

        for (auto* svf : { &left_, &right_ })
        {
            svf->setMode(mode);
            svf->setCutoff(cutoff);
            svf->setResonance(resonance);
        }

        const int numSamples  = buffer.getNumSamples();
        const int numChannels = buffer.getNumChannels();
        for (int i = 0; i < numSamples; ++i)
        {
            const float along = newMode ? (float) (i + 1) / (float) numSamples : 1.0f;
            for (int ch = 0; ch < juce::jmin(numChannels, 2); ++ch)
            {
                const float in  = buffer.getSample(ch, i);
                float       out = (ch == 0 ? left_ : right_).processSample(in);
                if (newMode)
                {
                    const float old = (ch == 0 ? oldLeft : oldRight).processSample(in);
                    out             = old + along * (out - old);
                }
                buffer.setSample(ch, i, out);
            }
        }

        fade_.end(buffer);
    }

private:
    SwitchFade          fade_;
    int                 playedMode_ = -1; // audio thread; -1 before the first block
    StateVariableFilter left_, right_;
    std::atomic<bool>   enabled_   { false };
    std::atomic<float>  cutoff_    { 1000.0f };
    std::atomic<float>  resonance_ { 0.707f };
    std::atomic<int>    mode_      { 0 };
};

} // namespace looper::engine
