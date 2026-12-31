#pragma once

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>

#include "engine/GuitarString.h"
#include "engine/PianoNote.h"

namespace looper::engine
{
/**
    The strings of a piano that nobody struck, answering the ones somebody did.

    Pressing the sustain pedal lifts the dampers off every string at once. Play
    one note then and the others are free to move, so any with a partial near one
    of its partials picks it up, and all of them catch some of the hammer's blow.
    That is the wash behind a pedalled note, and it is there even for a single
    short one.

    PianoNode's own voices cannot do it: a voice is a key that has been struck,
    and running a full string for each key that has not would cost far more than
    the notes themselves. But a string that is only ever driven gently is just its
    partials, and a partial is a resonator. So this is one small resonator for each
    of the lowest partials of every key that has a damper.

    **Tuned from the string model itself**, stiffness included, not from a formula
    for a piano. A string rings for seconds, so it answers only what is within a
    fraction of a hertz of it: strings tuned to a different piano would not answer.

    **It cannot run away.** It listens to the struck notes and is added to what is
    heard, and nothing goes back.

    JUCE-free, and allocates only in prepare().
*/
class SympatheticStrings
{
public:
    static constexpr int kLowestKey  = 21;
    static constexpr int kHighestKey = 92; // above this there are no dampers to lift
    static constexpr int kKeys       = kHighestKey - kLowestKey + 1;
    static constexpr int kPartials   = 8;

    /** One flag per MIDI note. */
    using Keys = std::bitset<128>;

    void prepare(double sampleRate)
    {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        damping_    = (float) std::pow(10.0, -3.0 / (kDamperSeconds * sampleRate_));
        reference_.prepare(sampleRate_);

        // How many partials each key gets depends only on its nominal pitch, so
        // the layout is fixed here and later retuning just refills it.
        modes_ = 0;
        for (int k = 0; k < kKeys; ++k)
        {
            const double limit = std::min(kHighestPartialHz, 0.4 * sampleRate_);
            firstMode_[(size_t) k] = modes_;
            modes_ += std::clamp((int) (limit / hertzOf(k)), 1, kPartials);
        }
        firstMode_[kKeys] = modes_;

        for (int k = 0; k < kKeys; ++k)
            tuneKey(k);
        nextKey_ = kKeys;
        reset();
    }

    void reset() noexcept
    {
        x_.fill(0.0f);
        y_.fill(0.0f);
        drive_.fill(0.0f);
        ringing_ = lifted_ = false;
    }

    /** 0 is none at all; 1 is a very live piano. */
    void setAmount(float amount) noexcept { amount_ = std::clamp(amount, 0.0f, 1.0f); }

    /** Matches the strings to the struck ones: @p stiffnessScale and
        @p decaySeconds are PianoNode's settings. A change is worked in over the
        next few calls to update(), since retuning everything at once is a lot to
        ask of one audio block. */
    void setStrings(float stiffnessScale, double decaySeconds) noexcept
    {
        if (std::abs(stiffnessScale - stiffnessScale_) < 1.0e-6f && std::abs(decaySeconds - decaySeconds_) < 1.0e-6)
            return;
        stiffnessScale_ = stiffnessScale;
        decaySeconds_   = decaySeconds;
        nextKey_        = 0;
    }

    void setWidth(float width) noexcept
    {
        if (std::abs(width - width_) < 1.0e-6f)
            return;
        width_   = width;
        nextKey_ = 0;
    }

    /** Call before each stretch of samples. @p lifted is whether the dampers are
        up, and @p sounding which keys have a struck note ringing: those strings
        are already being modelled, properly, by their own voices. */
    void update(bool lifted, const Keys& sounding) noexcept
    {
        for (int i = 0; i < kKeysPerUpdate && nextKey_ < kKeys; ++i)
            tuneKey(nextKey_++);

        lifted_ = lifted && amount_ > 0.0f;
        if (lifted_)
        {
            for (int k = 0; k < kKeys; ++k)
            {
                const bool driven = ! sounding.test((size_t) (kLowestKey + k));
                for (int m = firstMode_[(size_t) k]; m < firstMode_[(size_t) k + 1]; ++m)
                    drive_[(size_t) m] = driven ? coupling_[(size_t) m] : 0.0f;
            }
        }

        // A held pedal over silence should cost nothing.
        if (ringing_ && (! lifted_ || sounding.none()))
        {
            float loudest = 0.0f;
            for (int m = 0; m < modes_; ++m)
                loudest = std::max(loudest, std::abs(x_[(size_t) m]) + std::abs(y_[(size_t) m]));
            if (loudest < 1.0e-6f)
            {
                x_.fill(0.0f);
                y_.fill(0.0f);
                ringing_ = false;
            }
        }
    }

    bool isRinging() const noexcept { return ringing_; }

    /** One sample. @p struck is every struck note's sum; what the other strings
        make of it is added to @p left and @p right. */
    void process(float struck, float& left, float& right) noexcept
    {
        const float input = lifted_ ? struck : 0.0f;
        if (! ringing_ && std::abs(input) <= 0.0f)
            return;
        ringing_ = true;

        const float hold  = lifted_ ? 1.0f : damping_;

        // Each partial is a point going round a circle and slowly inwards. In
        // this form a 27Hz one is still in tune in single precision, which the
        // usual two-pole filter is not. Written so that the compiler can do
        // several at once.
        float* const __restrict       x = x_.data();
        float* const __restrict       y = y_.data();
        const float* const __restrict c = cosine_.data();
        const float* const __restrict s = sine_.data();
        const float* const __restrict d = drive_.data();
        const int count = modes_;
        for (int m = 0; m < count; ++m)
        {
            const float nx = hold * (c[m] * x[m] - s[m] * y[m]) + d[m] * input;
            const float ny = hold * (s[m] * x[m] + c[m] * y[m]);
            x[m] = nx;
            y[m] = ny;
        }

        // Heard through x, the string's speed, not y, its position. Well below its
        // own pitch a string still leans with whatever pushes it: too little to
        // matter once, but every string leans the same way, and hundreds together
        // came to a bass boost half as loud as the resonance itself. A lean that
        // slow has next to no speed.
        //
        // Four running sums, so that one addition need not wait for the last.
        const float* const __restrict gl = gainLeft_.data();
        const float* const __restrict gr = gainRight_.data();
        std::array<float, 4> l {}, r {};
        for (int m = 0; m < count; m += 4) // the arrays have room to round up
            for (int lane = 0; lane < 4; ++lane)
            {
                l[(size_t) lane] += x[m + lane] * gl[m + lane];
                r[(size_t) lane] += x[m + lane] * gr[m + lane];
            }
        left  += amount_ * (l[0] + l[1] + l[2] + l[3]);
        right += amount_ * (r[0] + r[1] + r[2] + r[3]);
    }

    int modeCount() const noexcept { return modes_; }

private:
    static constexpr double kPi               = 3.14159265358979323846;
    static constexpr double kHighestPartialHz = 3200.0;
    static constexpr double kDamperSeconds    = 0.15; // to fall 60dB
    static constexpr double kLongestRing      = 8.0;
    static constexpr int    kKeysPerUpdate    = 4;

    /** How loudly a string answers a steady tone exactly on one of its partials,
        next to that tone, once it has fully built up. */
    static constexpr double kResponse = 0.25;

    static double hertzOf(int k) { return 440.0 * std::pow(2.0, (kLowestKey + k - 69) / 12.0); }

    void tuneKey(int k) noexcept
    {
        const int note = kLowestKey + k;
        reference_.setStiffness(pianoStiffness(note) * stiffnessScale_);
        reference_.setFrequency(hertzOf(k));

        const double ring = std::min(kLongestRing, pianoDecaySeconds(note, decaySeconds_));
        const float  pan  = pianoPan(note, width_);

        for (int m = firstMode_[(size_t) k]; m < firstMode_[(size_t) k + 1]; ++m)
        {
            const auto   i       = (size_t) m;
            const int    partial = 1 + m - firstMode_[(size_t) k];
            const double t60     = ring / (1.0 + 0.3 * (partial - 1)); // higher ones die sooner
            const double radius  = std::pow(10.0, -3.0 / (t60 * sampleRate_));
            const double omega   = 2.0 * kPi * reference_.partialHz(partial) / sampleRate_;

            cosine_[i]   = (float) (radius * std::cos(omega));
            sine_[i]     = (float) (radius * std::sin(omega));
            coupling_[i] = (float) (kResponse * 2.0 * (1.0 - radius) / std::sqrt((double) partial));

            gainLeft_[i]  = pan <= 0.0f ? 1.0f : 1.0f - pan;
            gainRight_[i] = pan >= 0.0f ? 1.0f : 1.0f + pan;
        }
    }

    using Modes = std::array<float, (size_t) (kKeys * kPartials + 4)>;
    Modes x_ {};
    Modes y_ {};
    Modes cosine_ {};
    Modes sine_ {};
    Modes coupling_ {}; // drive when the key's string is free
    Modes drive_ {};    // ...and as it is now
    Modes gainLeft_ {};
    Modes gainRight_ {};
    std::array<int, (size_t) kKeys + 1> firstMode_ {};

    GuitarString reference_; // never sounded: only asked where its partials lie

    double sampleRate_     = 48000.0;
    double decaySeconds_   = 20.0;
    float  stiffnessScale_ = 0.8f;
    float  width_          = 0.35f;
    float  amount_         = 0.4f;
    float  damping_        = 0.999f;
    int    modes_          = 0;
    int    nextKey_        = kKeys;
    bool   lifted_ = false, ringing_ = false;
};

} // namespace looper::engine
