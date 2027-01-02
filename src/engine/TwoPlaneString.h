#pragma once

#include <algorithm>
#include <cmath>

#include "engine/GuitarString.h"

namespace looper::engine
{
/**
    A guitar string free to swing both ways: towards the body, and across it.

    GuitarString moves in one plane, so its level falls in a straight line from
    the first moment to the last. A real one is picked at an angle and does
    both at once. Swinging towards the body drives the bridge, so that half is
    loud and soon spent; swinging across it hardly moves the bridge, so that
    half is quieter and lasts. A note therefore settles fast and then hangs on.
    The two are not quite in tune with each other either, since the bridge
    gives more in one direction, and what is left drifts slowly as they beat.

    Bloom is how much of the second there is. At 0 it isn't run at all and this
    is exactly a GuitarString.
*/
class TwoPlaneString
{
public:
    void prepare(double sampleRate)
    {
        towards_.prepare(sampleRate);
        across_.prepare(sampleRate);
        glide_  = (float) (1.0 - std::exp(-1.0 / (0.01 * std::max(1.0, sampleRate))));
        amount_ = target_;
    }

    void setBloom(float bloom) noexcept
    {
        bloom_ = std::clamp(bloom, 0.0f, 1.0f);
        const float target = kMostAcross * bloom_;

        // It is plucked even while it isn't run, so that the two stay in step,
        // and whatever that has left waiting in it is old.
        if (target > 0.0f && target_ <= 0.0f && amount_ <= 0.0f)
            across_.reset();
        target_ = target;
    }

    /** @p damped is a hand resting on the string, which stops both ways alike. */
    void setDecaySeconds(double seconds, bool damped) noexcept
    {
        const double spread = damped ? 0.0 : (double) bloom_;
        towards_.setDecaySeconds(seconds * (1.0 - 0.5 * spread));
        across_.setDecaySeconds(seconds * (1.0 + 1.1 * spread));
    }

    void setFrequency(double hz) noexcept
    {
        towards_.setFrequency(hz);
        across_.setFrequency(acrossHz(hz));
    }

    void refret(double hz, float velocity) noexcept
    {
        towards_.refret(hz, velocity);
        across_.refret(acrossHz(hz), velocity);
    }

    void slideTo(double hz) noexcept
    {
        towards_.slideTo(hz);
        across_.slideTo(acrossHz(hz));
    }

    float level() const noexcept { return towards_.level(); }

    void setPickNoise(float amount) noexcept     { both([=](GuitarString& s) { s.setPickNoise(amount); }); }
    void setSlap(float amount) noexcept          { both([=](GuitarString& s) { s.setSlap(amount); }); }
    void pluck(float velocity) noexcept          { both([=](GuitarString& s) { s.pluck(velocity); }); }
    void setBend(double ratio, int n) noexcept   { both([=](GuitarString& s) { s.setBend(ratio, n); }); }
    void mute(float amount) noexcept             { both([=](GuitarString& s) { s.mute(amount); }); }
    void couple(float bridge) noexcept           { both([=](GuitarString& s) { s.couple(bridge); }); }
    /** See GuitarString::trade. Only the swing towards the body moves the bridge. */
    void trade(TwoPlaneString& other, float cosine, float sine) noexcept { towards_.trade(other.towards_, cosine, sine); }

    void setNaturalPick(bool natural) noexcept   { both([=](GuitarString& s) { s.setNaturalPick(natural); }); }
    void setStiffness(float value) noexcept      { both([=](GuitarString& s) { s.setStiffness(value); }); }
    void setBrightness(float value) noexcept     { both([=](GuitarString& s) { s.setBrightness(value); }); }
    void setPickPosition(float value) noexcept   { both([=](GuitarString& s) { s.setPickPosition(value); }); }
    void setPickHardness(float value) noexcept   { both([=](GuitarString& s) { s.setPickHardness(value); }); }
    void setVelocitySensitivity(float v) noexcept { both([=](GuitarString& s) { s.setVelocitySensitivity(v); }); }

    bool isRinging() const noexcept
    {
        return towards_.isRinging() || ((amount_ > 0.0f || target_ > 0.0f) && across_.isRinging());
    }

    float process() noexcept
    {
        const float towards = towards_.process();
        if (amount_ <= 0.0f && target_ <= 0.0f)
            return towards;

        if (amount_ != target_)
        {
            amount_ += (target_ - amount_) * glide_;
            if (std::abs(target_ - amount_) < 1.0e-4f)
                amount_ = target_;
        }

        // They leave the pick together, so sharing out the level this way
        // keeps the attack exactly as loud as with one.
        return (towards + amount_ * across_.process()) / (1.0f + amount_);
    }

private:
    template <typename Do>
    void both(Do&& apply) noexcept
    {
        apply(towards_);
        apply(across_);
    }

    /** A little sharp, by up to 2.5 cents: a beat every few seconds, low down
        and high up alike, and never enough to sound out of tune. */
    static double acrossHz(double hz) noexcept { return std::min(hz + 0.4, hz * 1.001445); }

    static constexpr float kMostAcross = 0.6f;

    GuitarString towards_, across_;
    float        bloom_ = 0.0f, target_ = 0.0f, amount_ = 0.0f, glide_ = 0.002f;
};

} // namespace looper::engine
