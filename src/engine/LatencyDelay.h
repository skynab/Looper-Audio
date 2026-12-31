#pragma once

#include <atomic>
#include <memory>

#include <juce_audio_basics/juce_audio_basics.h>

namespace looper::engine
{
/**
    Holds a stereo sound back by a whole number of samples.

    Changing how many crosses from the old delay to the new over a block. While
    there is nothing to hold back it takes no part at all (see isNeeded), so that
    a song without latent plugins is mixed exactly as it always was.

    Allocates when made, and not after.
*/
class LatencyDelay
{
public:
    /** The longest delay that is made up for. Past this a plugin is late. */
    static constexpr double kMaxSeconds = 1.0;

    static int maxSamples(double sampleRate) noexcept { return (int) (kMaxSeconds * sampleRate); }

    LatencyDelay(double sampleRate, int blockSize)
        : limit_(maxSamples(sampleRate)), size_(juce::nextPowerOfTwo(limit_ + juce::jmax(1, blockSize) + 1))
    {
        ring_.setSize(2, size_);
        ring_.clear();
    }

    /** Whether process() has to be called for this block. */
    bool isNeeded(int delay) const noexcept { return delay > 0 || delay_ > 0; }

    /** Takes up @p delay at once. For before anything has been heard, when there is
        no sound to cross over from. */
    void startAt(int delay) noexcept
    {
        if (delay_ == 0 && delay > 0)
            ring_.clear(); // see process()
        delay_ = juce::jlimit(0, limit_, delay);
    }

    /** Adds @p source, @p delay samples late, to @p destination. The gains are for
        each side, ramped across the block, and apply to what goes in. No source
        is silence, for letting out what is still held. */
    void process(juce::AudioBuffer<float>& destination, const juce::AudioBuffer<float>* source, int numSamples,
                 int delay, const float (&gainStart)[2], const float (&gainEnd)[2]) noexcept
    {
        delay = juce::jlimit(0, limit_, delay);
        jassert(numSamples < size_ - limit_);

        if (delay_ == 0 && delay > 0)
            ring_.clear(); // it has not been kept up while it wasn't needed

        const int   mask  = size_ - 1;
        const float step  = 1.0f / (float) juce::jmax(1, numSamples);
        const bool  cross = delay != delay_;

        for (int ch = 0; ch < 2; ++ch)
        {
            float*       ring = ring_.getWritePointer(ch);
            const float* in   = source != nullptr && ch < source->getNumChannels() ? source->getReadPointer(ch) : nullptr;
            float*       out  = ch < destination.getNumChannels() ? destination.getWritePointer(ch) : nullptr;

            const float slope = (gainEnd[ch] - gainStart[ch]) * step;
            for (int i = 0; i < numSamples; ++i)
            {
                ring[(at_ + i) & mask] = in != nullptr ? in[i] * (gainStart[ch] + slope * (float) i) : 0.0f;
                if (out == nullptr)
                    continue;

                const float now = ring[(at_ + i - delay) & mask];
                if (! cross)
                    out[i] += now;
                else
                {
                    const float before = ring[(at_ + i - delay_) & mask];
                    out[i] += before + (now - before) * (float) i * step;
                }
            }
        }
        at_    = (at_ + numSamples) & mask;
        delay_ = delay;
    }

private:
    const int                limit_, size_;
    juce::AudioBuffer<float> ring_;
    int                      at_    = 0;
    int                      delay_ = 0;
};

/** A LatencyDelay made by the message thread the first time one is wanted, and
    used by the audio thread. Most tracks never want one, and it is not small. */
template <typename Delay = LatencyDelay>
class OnDemand
{
public:
    /** Message thread. */
    template <typename... Args>
    void ensure(Args&&... args)
    {
        if (owned_ != nullptr)
            return;
        owned_ = std::make_unique<Delay>(std::forward<Args>(args)...);
        live_.store(owned_.get(), std::memory_order_release);
    }

    /** Only while the audio thread isn't running. */
    void reset()
    {
        live_.store(nullptr, std::memory_order_release);
        owned_.reset();
    }

    /** Audio thread. Null until there has been a need. */
    Delay* get() const noexcept { return live_.load(std::memory_order_acquire); }

private:
    std::unique_ptr<Delay> owned_;
    std::atomic<Delay*>    live_ { nullptr };
};

} // namespace looper::engine
