#pragma once

#include <algorithm>

namespace looper::engine
{
/**
    A control on its way to where it was last put.

    A value that jumps puts a step in whatever it multiplies, and a step is a
    click. This takes 10ms instead, whatever the block size. The first value it
    is given is adopted outright, and once it arrives it is exactly the value
    asked for, so a control nobody touches changes nothing.
*/
class Glide
{
public:
    Glide() = default;
    explicit Glide(float initial) noexcept : now_(initial), goal_(initial) {}

    void prepare(double sampleRate, double seconds = 0.010) noexcept
    {
        length_ = std::max(1, (int) (sampleRate * seconds));
        settle();
    }

    /** Forget where it was: the next value set is adopted outright. */
    void settle() noexcept { fresh_ = true; left_ = 0; }

    void set(float value) noexcept
    {
        if (fresh_)
        {
            now_ = goal_ = value;
            return;
        }
        if (value == goal_)
            return;
        goal_ = value;
        left_ = length_;
        step_ = (goal_ - now_) / (float) left_;
    }

    /** One sample along. */
    float next() noexcept
    {
        fresh_ = false;
        if (left_ > 0)
        {
            now_ += step_;
            if (--left_ == 0)
                now_ = goal_;
        }
        return now_;
    }

    bool  moving() const noexcept { return left_ > 0; }
    float value() const noexcept  { return now_; }

private:
    float now_ = 0.0f, goal_ = 0.0f, step_ = 0.0f;
    int   length_ = 441, left_ = 0;
    bool  fresh_ = true;
};

} // namespace looper::engine
