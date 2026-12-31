#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace looper::engine
{
/**
    A room or a hall: sixteen delay lines that all feed one another.

    engine::Reverb runs its echoes side by side, each repeating at its own fixed
    pitch, and a held note picks out the nearest ones: the metallic ring. Here
    every echo is shared out among all the lines each time round, so repeats pile
    up into a smooth wash within a few passes, and each line's length drifts
    slightly so that no pitch stays favoured.

    It also keeps left and right apart on the way in, waits a moment before
    answering as a real space does, loses its highs faster than its middle, and
    leaves the deepest bass out, which is what turns a mix to mud.

    Wet only, and about as loud as what goes in at any size. JUCE-free. prepare()
    allocates; nothing else does.
*/
class SpaceReverb
{
public:
    enum class Space { Room, Hall };

    void prepare(double sampleRate)
    {
        sampleRate_ = sampleRate;
        for (size_t i = 0; i < kLines; ++i)
            lines_[i].allocate((size_t) (kLineMs[i] * 0.001 * sampleRate) + 64);
        for (auto& side : sides_)
        {
            side.wait.allocate((size_t) (kHallWaitMs * 0.001 * sampleRate) + 4);
            for (size_t i = 0; i < kDiffusers; ++i)
                side.diffusers[i].allocate((size_t) (1.1 * kDiffuserMs[i] * 0.001 * sampleRate) + 4);
        }
        configured_ = false;
        configure(space_, size_, damping_);
        reset();
    }

    void reset() noexcept
    {
        for (auto& line : lines_)
            line.clear();
        for (auto& side : sides_)
        {
            side.wait.clear();
            for (auto& diffuser : side.diffusers)
                diffuser.clear();
            side.lowCut = 0.0f;
        }
        lowPass_.fill(0.0f);
        untilDrift_ = 0;
        for (size_t i = 0; i < kLines; ++i)
            drift_[i] = driftTarget(i);
    }

    /** @p size and @p damping are 0..1. Cheap when nothing has changed. */
    void configure(Space space, float size, float damping) noexcept
    {
        size    = std::clamp(size, 0.0f, 1.0f);
        damping = std::clamp(damping, 0.0f, 1.0f);
        if (sampleRate_ <= 0.0
            || (configured_ && space == space_ && size == size_ && damping == damping_))
        {
            space_ = space; size_ = size; damping_ = damping;
            return;
        }
        space_ = space; size_ = size; damping_ = damping;
        configured_ = true;

        const bool   hall     = space == Space::Hall;
        const double scale    = hall ? 1.0 : 0.42;
        const double decay    = decaySeconds(space, size);
        const double topDecay = decay * (1.0 - 0.85 * damping);

        double kept = 0.0;
        for (size_t i = 0; i < kLines; ++i)
        {
            const double seconds = kLineMs[i] * 0.001 * scale;
            length_[i] = (float) (seconds * sampleRate_);

            // Each line loses what a sound loses in the time it takes to cross
            // it, so that they all die away together; the highs lose more.
            const double gain = std::pow(10.0, -3.0 * seconds / decay);
            const double top  = std::pow(10.0, -3.0 * seconds / topDecay) / gain;
            pole_[i] = (float) ((1.0 - top) / (1.0 + top));
            gain_[i] = (float) (gain * (1.0 - pole_[i]));
            kept += gain * gain / (double) kLines;
        }

        // A longer tail holds more sound, so it is turned down to match.
        level_      = (float) std::sqrt((1.0 - kept) / 2.0 / std::max(0.05, kept));
        wait_       = (size_t) ((hall ? kHallWaitMs : 5.0) * 0.001 * sampleRate_);
        driftDepth_ = (float) ((hall ? 0.00022 : 0.00010) * sampleRate_);
        lowCutCoeff_ = (float) (1.0 - std::exp(-2.0 * kPi * 140.0 / sampleRate_));
        for (size_t s = 0; s < 2; ++s)
            for (size_t i = 0; i < kDiffusers; ++i)
                diffuserLength_[s][i] = std::max<size_t>(
                    1, (size_t) (kDiffuserMs[i] * (s == 0 ? 1.0 : 1.07) * (hall ? 1.0 : 0.6) * 0.001 * sampleRate_));
    }

    /** How long the tail takes to fall by 60dB. */
    static double decaySeconds(Space space, float size) noexcept
    {
        return space == Space::Hall ? 0.8 * std::pow(7.5, (double) size)
                                    : 0.25 * std::pow(6.0, (double) size);
    }

    /** Replaces the dry sound with the wet. */
    void process(float& left, float& right) noexcept
    {
        const std::array<float, 2> in { enter(0, left), enter(1, right) };

        if (--untilDrift_ < 0)
            moveDrift();

        std::array<float, kLines> out;
        float                     wetLeft = 0.0f, wetRight = 0.0f;
        for (size_t i = 0; i < kLines; ++i)
        {
            drift_[i] += driftStep_[i];
            const float heard = lines_[i].readBetween(length_[i] + drift_[i]);
            lowPass_[i] = heard * gain_[i] + lowPass_[i] * pole_[i];
            out[i]      = lowPass_[i];

            // Lines fed from the left are heard more from the left, until the
            // mixing below has spread the sound everywhere.
            const bool fromLeft = i < kLines / 2;
            wetLeft += out[i] * (fromLeft ? kNear : kFar) * kLeftSigns[i];
            wetRight += out[i] * (fromLeft ? kFar : kNear) * kRightSigns[i];
        }

        // Every line into every other, losing nothing: a Hadamard matrix.
        for (size_t span = 1; span < kLines; span *= 2)
            for (size_t i = 0; i < kLines; i += 2 * span)
                for (size_t j = i; j < i + span; ++j)
                {
                    const float a = out[j], b = out[j + span];
                    out[j]        = a + b;
                    out[j + span] = a - b;
                }

        for (size_t i = 0; i < kLines; ++i)
            lines_[i].write(out[i] * 0.25f + in[i < kLines / 2 ? 0 : 1] * kIntoLine * (i % 2 == 0 ? 1.0f : -1.0f));

        left  = wetLeft * level_;
        right = wetRight * level_;
    }

private:
    static constexpr double kPi        = 3.14159265358979323846;
    static constexpr size_t kLines     = 16;
    static constexpr size_t kDiffusers = 4;

    // Spread unevenly so that few of their echoes ever coincide.
    static constexpr std::array<double, kLines> kLineMs {
        31.7, 40.3, 47.9, 55.1, 61.3, 68.9, 77.7, 87.1,
        34.1, 37.3, 44.3, 51.7, 58.7, 64.9, 73.3, 82.3 };
    static constexpr std::array<double, kDiffusers> kDiffuserMs { 4.77, 3.59, 12.73, 9.31 };
    static constexpr double kHallWaitMs = 18.0;
    static constexpr float  kIntoLine   = 0.35355339f; // eight lines a side, together as loud as the input
    static constexpr float  kNear = 1.22f, kFar = 0.71f;
    static constexpr std::array<float, kLines> kLeftSigns  { 1, 1, -1, -1, 1, 1, -1, -1, 1, -1, -1, 1, 1, -1, -1, 1 };
    static constexpr std::array<float, kLines> kRightSigns { 1, -1, -1, 1, 1, -1, -1, 1, 1, 1, -1, -1, 1, 1, -1, -1 };
    static constexpr int kDriftInterval = 64;

    struct Delay
    {
        std::vector<float> buffer;
        size_t             mask = 0, position = 0;

        void allocate(size_t longest)
        {
            size_t size = 1;
            while (size < longest)
                size *= 2;
            buffer.assign(size, 0.0f);
            mask     = size - 1;
            position = 0;
        }
        void clear() noexcept { std::fill(buffer.begin(), buffer.end(), 0.0f); }

        /** What was written @p ago writes back; 1 is the latest. */
        float read(size_t ago) const noexcept { return buffer[(position - ago) & mask]; }
        float readBetween(float ago) const noexcept
        {
            const auto  whole    = (size_t) ago;
            const float fraction = ago - (float) whole;
            const float a = read(whole), b = read(whole + 1);
            return a + fraction * (b - a);
        }
        void write(float x) noexcept
        {
            buffer[position & mask] = x;
            ++position;
        }
    };

    struct Side
    {
        Delay                         wait;
        std::array<Delay, kDiffusers> diffusers;
        float                         lowCut = 0.0f;
    };

    /** The low cut, the wait, and four all-pass filters that smear a click into
        a burst before it reaches the lines. */
    float enter(size_t s, float x) noexcept
    {
        auto& side = sides_[s];
        side.lowCut += (x - side.lowCut) * lowCutCoeff_;
        side.wait.write(x - side.lowCut);
        float y = side.wait.read(wait_ + 1);

        for (size_t i = 0; i < kDiffusers; ++i)
        {
            const float g       = i < 2 ? 0.7f : 0.6f;
            const float delayed = side.diffusers[i].read(diffuserLength_[s][i]);
            const float held    = y - g * delayed;
            side.diffusers[i].write(held);
            y = delayed + g * held;
        }
        return y;
    }

    float driftTarget(size_t i) const noexcept
    {
        return driftDepth_ * (1.0f + (float) std::sin(2.0 * kPi * driftPhase_[i]));
    }

    void moveDrift() noexcept
    {
        untilDrift_ = kDriftInterval - 1;
        for (size_t i = 0; i < kLines; ++i)
        {
            driftPhase_[i] += (0.31 + 0.037 * (double) i) * kDriftInterval / sampleRate_;
            driftPhase_[i] -= std::floor(driftPhase_[i]);
            driftStep_[i] = (driftTarget(i) - drift_[i]) / (float) kDriftInterval;
        }
    }

    double sampleRate_ = 0.0;
    Space  space_      = Space::Hall;
    float  size_ = 0.5f, damping_ = 0.5f;
    bool   configured_ = false;

    std::array<Delay, kLines> lines_;
    std::array<Side, 2>       sides_;
    std::array<std::array<size_t, kDiffusers>, 2> diffuserLength_ {};
    size_t                    wait_ = 0;

    std::array<float, kLines>  length_ {}, gain_ {}, pole_ {}, lowPass_ {};
    std::array<float, kLines>  drift_ {}, driftStep_ {};
    std::array<double, kLines> driftPhase_ { 0.00, 0.62, 0.24, 0.85, 0.47, 0.09, 0.71, 0.33,
                                             0.94, 0.56, 0.18, 0.80, 0.42, 0.04, 0.66, 0.28 };
    float level_ = 0.0f, driftDepth_ = 0.0f, lowCutCoeff_ = 0.0f;
    int   untilDrift_ = 0;
};

} // namespace looper::engine
