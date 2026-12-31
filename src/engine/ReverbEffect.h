#pragma once

#include <atomic>

#include <juce_audio_basics/juce_audio_basics.h>

#include "engine/Reverb.h"
#include "engine/SpaceReverb.h"
#include "engine/SwitchFade.h"

namespace looper::engine
{
/**
    Stereo reverb wrapping the JUCE-free cores: Reverb (style 0, Classic) and
    SpaceReverb (1, a room; 2, a hall). Changing style fades the old tail out over
    one block, and what the new one hears in over the next. Parameters are
    atomics set from the message thread and read on the audio thread; mix maps to
    wet = mix, dry = 1 - mix. Passes audio through untouched when disabled.
*/
class ReverbEffect
{
public:
    void prepare(double sampleRate, int blockSize)
    {
        fade_.prepare(sampleRate, blockSize);
        mixNow_.prepare(sampleRate);
        reverb_.prepare(sampleRate);
        space_.prepare(sampleRate);
        fresh_    = true;
        arriving_ = false;
    }

    /** Forgets whatever is still ringing. Audio thread. */
    void reset() noexcept
    {
        reverb_.reset();
        space_.reset();
        mixNow_.settle();
        fresh_    = true;
        arriving_ = false;
    }

    void setEnabled(bool enabled)  { enabled_.store(enabled, std::memory_order_relaxed); }
    void setRoomSize(float v)      { roomSize_.store(v, std::memory_order_relaxed); }
    void setDamping(float v)       { damping_.store(v, std::memory_order_relaxed); }
    void setMix(float v)           { mix_.store(v, std::memory_order_relaxed); }

    void setStyle(int style)       { style_.store(style, std::memory_order_relaxed); }

    void process(juce::AudioBuffer<float>& buffer)
    {
        if (! fade_.begin(enabled_.load(std::memory_order_relaxed), buffer))
        {
            if (fade_.justStopped())
                reset();
            return;
        }
        mixNow_.set(mix_.load(std::memory_order_relaxed));

        const int wanted = style_.load(std::memory_order_relaxed);
        if (fresh_)
            playing_ = wanted; // nothing has sounded yet, so there is nothing to fade
        fresh_ = false;

        const bool leaving = wanted != playing_;
        if (playing_ == 0)
            processClassic(buffer, arriving_, leaving);
        else
            processSpace(buffer, arriving_, leaving);
        arriving_ = leaving;

        if (leaving)
        {
            reverb_.reset();
            space_.reset();
            playing_ = wanted;
        }

        fade_.end(buffer);
    }

private:
    SwitchFade fade_;
    Glide      mixNow_;

    void processClassic(juce::AudioBuffer<float>& buffer, bool fadeIn, bool fadeOut)
    {
        reverb_.setRoomSize(roomSize_.load(std::memory_order_relaxed));
        reverb_.setDamping(damping_.load(std::memory_order_relaxed));
        reverb_.setWidth(1.0f);
        reverb_.setWet(mixNow_.value());
        reverb_.setDry(1.0f - mixNow_.value());
        const bool mixMoving = mixNow_.moving();

        forEachSample(buffer, [&](float& left, float& right, int i, int numSamples)
        {
            const float along = (float) (i + 1) / (float) numSamples;
            const float mix   = mixNow_.next();
            if (fadeOut || mixMoving)
            {
                reverb_.setWet(fadeOut ? mix * (1.0f - along) : mix);
                reverb_.setDry(1.0f - mix);
            }

            // Fading in turns down what the reverb hears and not the dry sound
            // it passes through, so the difference is put back.
            const float missedLeft  = fadeIn ? left * (1.0f - along) : 0.0f;
            const float missedRight = fadeIn ? right * (1.0f - along) : 0.0f;
            if (fadeIn)
            {
                left -= missedLeft;
                right -= missedRight;
            }
            reverb_.processStereo(left, right);
            if (fadeIn)
            {
                left += missedLeft * (1.0f - mix);
                right += missedRight * (1.0f - mix);
            }
        });
    }

    void processSpace(juce::AudioBuffer<float>& buffer, bool fadeIn, bool fadeOut)
    {
        space_.configure(playing_ == 1 ? SpaceReverb::Space::Room : SpaceReverb::Space::Hall,
                         roomSize_.load(std::memory_order_relaxed), damping_.load(std::memory_order_relaxed));

        forEachSample(buffer, [&](float& left, float& right, int i, int numSamples)
        {
            const float along = (float) (i + 1) / (float) numSamples;
            const float mix   = mixNow_.next();
            const float wet   = fadeOut ? mix * (1.0f - along) : mix;
            const float heard = fadeIn ? along : 1.0f;
            float       l = left * heard, r = right * heard;
            space_.process(l, r);
            left  = left * (1.0f - mix) + l * wet;
            right = right * (1.0f - mix) + r * wet;
        });
    }

    template <typename Process>
    static void forEachSample(juce::AudioBuffer<float>& buffer, Process&& process)
    {
        const int numSamples = buffer.getNumSamples();
        if (buffer.getNumChannels() >= 2)
        {
            float* left  = buffer.getWritePointer(0);
            float* right = buffer.getWritePointer(1);
            for (int i = 0; i < numSamples; ++i)
                process(left[i], right[i], i, numSamples);
        }
        else if (buffer.getNumChannels() == 1)
        {
            float* mono = buffer.getWritePointer(0);
            for (int i = 0; i < numSamples; ++i)
            {
                float l = mono[i], r = mono[i];
                process(l, r, i, numSamples);
                mono[i] = 0.5f * (l + r);
            }
        }
    }

    Reverb             reverb_;
    SpaceReverb        space_;
    int                playing_ = 0;    // audio thread: the style now sounding
    bool               fresh_    = true;
    bool               arriving_ = false; // the block after a change of style
    std::atomic<int>   style_    { 0 };
    std::atomic<bool>  enabled_  { false };
    std::atomic<float> roomSize_ { 0.5f };
    std::atomic<float> damping_  { 0.5f };
    std::atomic<float> mix_      { 0.3f };
};

} // namespace looper::engine
