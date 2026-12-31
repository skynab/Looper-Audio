#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

#include <juce_audio_basics/juce_audio_basics.h>

#include "engine/DelayLine.h"
#include "engine/SwitchFade.h"

namespace looper::engine
{
/**
    A stereo feedback delay built on two DelayLines. Parameters are atomics set
    from the message thread and read on the audio thread; when disabled it passes
    audio through untouched.

    A new delay time is faded to rather than jumped to: the old and new echoes
    cross over a few milliseconds, so neither a drag nor a tempo change clicks.

    Three things are off unless asked for. Tone wears each repeat down a little,
    losing highs and some lows, as tape and analogue echoes do, so repeats sit
    behind the playing instead of competing with it. Ping-pong sends them from
    side to side. And a time in beats follows the song.
*/
class DelayEffect
{
public:
    void prepare(double sampleRate, int blockSize)
    {
        fade_.prepare(sampleRate, blockSize);
        sampleRate_ = sampleRate;
        for (auto& line : lines_)
            line.prepare((int) (sampleRate * kMaxSeconds));
        lowPass_ = {};
        lowCut_  = {};
        fresh_   = true;
    }

    /** Forgets every echo still to come. Audio thread. */
    void reset() noexcept
    {
        for (auto& line : lines_)
            line.reset();
        lowPass_ = {};
        lowCut_  = {};
        fresh_   = true;
    }

    void setEnabled(bool enabled)   { enabled_.store(enabled, std::memory_order_relaxed); }
    void setTimeMs(float ms)        { timeMs_.store(ms, std::memory_order_relaxed); }
    void setFeedback(float amount)  { feedback_.store(juce::jlimit(0.0f, 0.95f, amount), std::memory_order_relaxed); }
    void setMix(float amount)       { mix_.store(juce::jlimit(0.0f, 1.0f, amount), std::memory_order_relaxed); }
    void setTone(float amount)      { tone_.store(juce::jlimit(0.0f, 1.0f, amount), std::memory_order_relaxed); }
    void setPingPong(bool on)       { pingPong_.store(on, std::memory_order_relaxed); }

    /** The time in beats, or 0 to use setTimeMs. */
    void setTimeBeats(float beats)  { beats_.store(beats, std::memory_order_relaxed); }
    void setBpm(double bpm)         { bpm_.store(bpm, std::memory_order_relaxed); }

    void process(juce::AudioBuffer<float>& buffer)
    {
        if (sampleRate_ <= 0.0)
            return;
        if (! fade_.begin(enabled_.load(std::memory_order_relaxed), buffer))
        {
            if (fade_.justStopped())
                reset();
            return;
        }

        const int numSamples  = buffer.getNumSamples();
        const int numChannels = juce::jmin(buffer.getNumChannels(), 2);
        if (numSamples <= 0 || numChannels <= 0)
            return;

        const int   wantedDelay    = delayInSamples();
        const float wantedFeedback = feedback_.load(std::memory_order_relaxed);
        const float wantedMix      = mix_.load(std::memory_order_relaxed);
        const float wantedPing     = numChannels == 2 && pingPong_.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        const float tone           = tone_.load(std::memory_order_relaxed);

        if (fresh_)
        {
            delay_ = nextDelay_ = wantedDelay;
            crossing_        = 1.0f;
            feedbackNow_ = wantedFeedback;
            mixNow_      = wantedMix;
            pingNow_     = wantedPing;
            fresh_       = false;
        }

        const float fadeStep     = (float) (1.0 / (kFadeSeconds * sampleRate_));
        const float feedbackStep = (wantedFeedback - feedbackNow_) / (float) numSamples;
        const float mixStep      = (wantedMix - mixNow_) / (float) numSamples;

        // From barely noticeable to a telephone.
        const float lowPassCoeff = coefficient(16000.0 * std::pow(0.06, (double) tone));
        const float lowCutCoeff  = coefficient(20.0 * std::pow(15.0, (double) tone));

        for (int i = 0; i < numSamples; ++i)
        {
            if (crossing_ >= 1.0f && wantedDelay != delay_)
            {
                nextDelay_ = wantedDelay;
                crossing_      = 0.0f;
            }
            if (crossing_ < 1.0f)
            {
                crossing_ += fadeStep;
                if (crossing_ >= 1.0f)
                {
                    crossing_  = 1.0f;
                    delay_ = nextDelay_;
                }
            }
            feedbackNow_ += feedbackStep;
            mixNow_ += mixStep;
            pingNow_ = pingNow_ < wantedPing ? juce::jmin(wantedPing, pingNow_ + fadeStep)
                                             : juce::jmax(wantedPing, pingNow_ - fadeStep);

            std::array<float, 2> dry {}, wet {};
            for (int ch = 0; ch < numChannels; ++ch)
            {
                const auto c = (size_t) ch;
                dry[c] = buffer.getSample(ch, i);
                wet[c] = lines_[c].read(delay_);
                if (crossing_ < 1.0f)
                    wet[c] += crossing_ * (lines_[c].read(nextDelay_) - wet[c]);

                if (tone > 0.0f)
                {
                    lowPass_[c] += (wet[c] - lowPass_[c]) * lowPassCoeff;
                    lowCut_[c] += (lowPass_[c] - lowCut_[c]) * lowCutCoeff;
                    wet[c] = lowPass_[c] - lowCut_[c];
                }
            }

            if (pingNow_ > 0.0f)
            {
                // Everything goes in on the left, and each side feeds the other.
                const float middle = 0.5f * (dry[0] + dry[1]);
                const float left   = middle + feedbackNow_ * wet[1];
                const float right  = feedbackNow_ * wet[0];
                const float rest   = 1.0f - pingNow_;
                lines_[0].write(rest * (dry[0] + feedbackNow_ * wet[0]) + pingNow_ * left);
                lines_[1].write(rest * (dry[1] + feedbackNow_ * wet[1]) + pingNow_ * right);
            }
            else
            {
                for (int ch = 0; ch < numChannels; ++ch)
                    lines_[(size_t) ch].write(dry[(size_t) ch] + feedbackNow_ * wet[(size_t) ch]);
            }

            for (int ch = 0; ch < numChannels; ++ch)
                buffer.setSample(ch, i, dry[(size_t) ch] * (1.0f - mixNow_) + wet[(size_t) ch] * mixNow_);
        }

        // Exactly, so that a steady setting adds nothing from here on.
        feedbackNow_ = wantedFeedback;
        mixNow_      = wantedMix;

        fade_.end(buffer);
    }

private:
    SwitchFade fade_; // on and off

    static constexpr double kMaxSeconds  = 4.0;
    static constexpr double kFadeSeconds = 0.025;

    int delayInSamples() const noexcept
    {
        const float  beats = beats_.load(std::memory_order_relaxed);
        const double bpm   = bpm_.load(std::memory_order_relaxed);
        if (beats <= 0.0f || bpm <= 0.0)
            return (int) (timeMs_.load(std::memory_order_relaxed) * 0.001 * sampleRate_);

        // Too long to hold at a very slow tempo: half of it is still in time.
        double seconds = beats * 60.0 / bpm;
        while (seconds > kMaxSeconds)
            seconds *= 0.5;
        return (int) std::lround(seconds * sampleRate_);
    }

    float coefficient(double hz) const noexcept
    {
        return (float) (1.0 - std::exp(-juce::MathConstants<double>::twoPi * hz / sampleRate_));
    }

    std::array<DelayLine, 2> lines_;
    std::array<float, 2>     lowPass_ {}, lowCut_ {};
    double                   sampleRate_ = 0.0;

    // Audio thread: where each setting has got to on its way to the wanted one.
    bool  fresh_ = true;
    int   delay_ = 0, nextDelay_ = 0;
    float crossing_ = 1.0f; // from delay_ to nextDelay_
    float feedbackNow_ = 0.0f, mixNow_ = 0.0f, pingNow_ = 0.0f;

    std::atomic<bool>   enabled_  { false };
    std::atomic<float>  timeMs_   { 300.0f };
    std::atomic<float>  feedback_ { 0.35f };
    std::atomic<float>  mix_      { 0.30f };
    std::atomic<float>  tone_     { 0.0f };
    std::atomic<bool>   pingPong_ { false };
    std::atomic<float>  beats_    { 0.0f };
    std::atomic<double> bpm_      { 120.0 };
};

} // namespace looper::engine
