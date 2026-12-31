#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "engine/Fft.h"

namespace looper::engine
{
/**
    The room a RoomReverb plays into: its impulse response, already transformed,
    plus the input history a response that long needs.

    Built on the message thread (it allocates and takes milliseconds) and then
    handed over whole.

    Ported from theremin.py in the NatNet-Theremin project (MIT, © 2026 Anthony
    Lazzaro). The response is noise decaying by 60 dB over the given time,
    darkening as it goes the way air and walls absorb highs, after a 12 ms
    pre-delay, and scaled to unit energy so a steady tone comes out about as
    loud as it went in. The recipe is the same; the noise itself comes from a
    different generator, so it is a different room of the same kind.
*/
struct RoomResponse
{
    static constexpr size_t kBlock = 512;        // partition length
    static constexpr size_t kBins  = kBlock + 1; // of a 2 * kBlock real FFT

    static std::unique_ptr<RoomResponse> make(double sampleRate, double decaySeconds)
    {
        const double decay  = std::clamp(decaySeconds, 0.2, 6.0);
        const auto   length = (size_t) (decay * sampleRate);
        const auto   delay  = (size_t) (0.012 * sampleRate);

        uint32_t   state   = 7; // the same room every time
        const auto uniform = [&state]
        {
            state = state * 1664525u + 1013904223u;
            return ((double) (state >> 8) + 0.5) / 16777216.0;
        };
        const auto gaussian = [&uniform] // Box-Muller
        {
            const double radius = std::sqrt(-2.0 * std::log(uniform()));
            return radius * std::cos(2.0 * fft::kPi * uniform());
        };

        // The original darkens with an 8-sample average at 44.1kHz; the same
        // *time* at any rate keeps the room sounding the same.
        const auto          span = (size_t) std::max(2.0, std::round(8.0 * sampleRate / 44100.0));
        std::vector<double> recent(span, 0.0);
        double              recentSum = 0.0;

        std::vector<double> response(delay + length, 0.0);
        double energy = 0.0;

        for (size_t i = 0; i < length; ++i)
        {
            const double t      = (double) i / sampleRate;
            const double bright = gaussian();

            const double fresh = gaussian();
            recentSum += fresh - recent[i % span];
            recent[i % span] = fresh;
            const double dark = recentSum / std::sqrt((double) span);

            const double fade   = std::clamp(t / (0.5 * decay), 0.0, 1.0);
            const double sample = ((1.0 - fade) * bright + fade * dark) * std::exp(-6.9 * t / decay);

            response[delay + i] = sample;
            energy += sample * sample;
        }

        const double scale = energy > 0.0 ? 1.0 / std::sqrt(energy) : 0.0;

        auto room        = std::make_unique<RoomResponse>();
        room->partitions = (response.size() + kBlock - 1) / kBlock;

        const size_t total = room->partitions * kBins;
        room->re.resize(total);
        room->im.resize(total);
        room->historyRe.assign(total, 0.0f);
        room->historyIm.assign(total, 0.0f);

        std::vector<float> re(2 * kBlock), im(2 * kBlock);
        for (size_t p = 0; p < room->partitions; ++p)
        {
            std::fill(re.begin(), re.end(), 0.0f);
            std::fill(im.begin(), im.end(), 0.0f);
            for (size_t i = 0; i < kBlock && p * kBlock + i < response.size(); ++i)
                re[i] = (float) (response[p * kBlock + i] * scale);

            fft::transform(re, im, false);
            std::copy_n(re.begin(), kBins, room->re.begin() + (std::ptrdiff_t) (p * kBins));
            std::copy_n(im.begin(), kBins, room->im.begin() + (std::ptrdiff_t) (p * kBins));
        }
        return room;
    }

    /** Takes over what @p other has heard so far, as much as fits, so changing
        the room mid-note doesn't cut its tail off. Allocation-free. */
    void adoptHistory(const RoomResponse& other) noexcept
    {
        const size_t count = std::min(partitions, other.partitions);
        for (size_t p = 0; p < count; ++p)
        {
            const size_t from = ((other.newest + p) % other.partitions) * kBins;
            const size_t to   = p * kBins;
            std::copy_n(other.historyRe.begin() + (std::ptrdiff_t) from, kBins, historyRe.begin() + (std::ptrdiff_t) to);
            std::copy_n(other.historyIm.begin() + (std::ptrdiff_t) from, kBins, historyIm.begin() + (std::ptrdiff_t) to);
        }
        newest = 0;
    }

    size_t             partitions = 0;
    std::vector<float> re, im;               // the response's spectra, partition by partition
    std::vector<float> historyRe, historyIm; // past input blocks' spectra, a ring
    size_t             newest = 0;           // where the ring's latest block is
};

/**
    A mono convolution reverb: uniformly partitioned overlap-save, one block
    (512 samples) of latency on the wet signal only, on top of the pre-delay.

    Unlike engine::Reverb (a Freeverb-style network), this has no resonances of
    its own to colour a sustained near-sine tone, which is exactly what a
    theremin is and what a comb network flatters least.

    Allocation-free once prepared. It does not own its room; the caller passes
    one in and is responsible for handing it between threads.
*/
class RoomReverb
{
public:
    static constexpr size_t kBlock = RoomResponse::kBlock;

    void prepare()
    {
        input_.assign(2 * kBlock, 0.0f);
        output_.assign(kBlock, 0.0f);
        workRe_.assign(2 * kBlock, 0.0f);
        workIm_.assign(2 * kBlock, 0.0f);
        position_    = 0;
        quietBlocks_ = kIdle;
    }

    /** True once the tail has fully died away and nothing new has come in. */
    bool isIdle() const noexcept { return quietBlocks_ >= kIdle; }

    /** One dry sample in, one wet sample out. */
    float process(float in, RoomResponse& room) noexcept
    {
        if (isIdle())
        {
            // Skipped only between blocks, so an idle reverb always resumes
            // with a clean, aligned one.
            if (in == 0.0f)
                return 0.0f;
            quietBlocks_ = 0;
        }

        input_[kBlock + position_] = in;
        const float wet = output_[position_];

        if (++position_ == kBlock)
        {
            position_ = 0;
            runBlock(room);
        }
        return wet;
    }

private:
    static constexpr size_t kIdle = (size_t) -1;

    void runBlock(RoomResponse& room) noexcept
    {
        constexpr size_t kBins = RoomResponse::kBins;

        const bool silent = std::all_of(input_.begin() + (std::ptrdiff_t) kBlock, input_.end(),
                                        [](float x) { return x == 0.0f; });
        quietBlocks_ = silent ? quietBlocks_ + 1 : 0;

        if (quietBlocks_ > room.partitions + 1)
        {
            // Everything in the history is silence by now, and this makes sure:
            // otherwise old audio could echo back when sound resumes.
            std::fill(room.historyRe.begin(), room.historyRe.end(), 0.0f);
            std::fill(room.historyIm.begin(), room.historyIm.end(), 0.0f);
            std::fill(input_.begin(), input_.end(), 0.0f);
            std::fill(output_.begin(), output_.end(), 0.0f);
            quietBlocks_ = kIdle;
            return;
        }

        std::copy(input_.begin(), input_.end(), workRe_.begin());
        std::fill(workIm_.begin(), workIm_.end(), 0.0f);
        fft::transform(workRe_, workIm_, false);
        std::copy(input_.begin() + (std::ptrdiff_t) kBlock, input_.end(), input_.begin());

        room.newest = (room.newest + room.partitions - 1) % room.partitions;
        std::copy_n(workRe_.begin(), kBins, room.historyRe.begin() + (std::ptrdiff_t) (room.newest * kBins));
        std::copy_n(workIm_.begin(), kBins, room.historyIm.begin() + (std::ptrdiff_t) (room.newest * kBins));

        std::fill(workRe_.begin(), workRe_.end(), 0.0f);
        std::fill(workIm_.begin(), workIm_.end(), 0.0f);

        float* const sumRe = workRe_.data();
        float* const sumIm = workIm_.data();
        for (size_t p = 0; p < room.partitions; ++p)
        {
            const size_t slot = (room.newest + p) % room.partitions;
            const float* xr = room.historyRe.data() + slot * kBins;
            const float* xi = room.historyIm.data() + slot * kBins;
            const float* hr = room.re.data() + p * kBins;
            const float* hi = room.im.data() + p * kBins;
            for (size_t k = 0; k < kBins; ++k)
            {
                sumRe[k] += xr[k] * hr[k] - xi[k] * hi[k];
                sumIm[k] += xr[k] * hi[k] + xi[k] * hr[k];
            }
        }

        // The signal is real, so the upper half mirrors the lower.
        for (size_t k = 1; k < kBlock; ++k)
        {
            sumRe[2 * kBlock - k] = sumRe[k];
            sumIm[2 * kBlock - k] = -sumIm[k];
        }

        fft::transform(workRe_, workIm_, true);
        std::copy(workRe_.begin() + (std::ptrdiff_t) kBlock, workRe_.end(), output_.begin());
    }

    std::vector<float> input_;  // the previous block, then the one filling up
    std::vector<float> output_; // wet samples ready to play
    std::vector<float> workRe_, workIm_;
    size_t             position_    = 0;
    size_t             quietBlocks_ = kIdle;
};

} // namespace looper::engine
