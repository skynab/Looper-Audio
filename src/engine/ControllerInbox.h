#pragma once

#include <array>
#include <atomic>
#include <cstddef>

namespace looper::engine
{
/**
    Where a MIDI controller's knobs have got to, for the message thread to read.

    One slot per controller rather than a queue: each device can call in on a
    thread of its own, and of a knob swept quickly only the latest position
    matters. Nothing here waits or allocates.
*/
class ControllerInbox
{
public:
    static constexpr int kChannels    = 16;
    static constexpr int kControllers = 128;

    ControllerInbox()
    {
        for (auto& value : latest_)
            value.store(kNone, std::memory_order_relaxed);
    }

    // ---- any thread ----
    void push(int channel, int controller, int value) noexcept
    {
        if (! isValid(channel, controller))
            return;
        latest_[index(channel, controller)].store(value, std::memory_order_relaxed);
        anyWaiting_.store(true, std::memory_order_release);
    }

    /** Whether this knob is for the app, and so must not also play the notes'
        instrument. */
    bool isTaken(int channel, int controller) const noexcept
    {
        return isValid(channel, controller) && taken_[index(channel, controller)].load(std::memory_order_relaxed);
    }

    // ---- message thread ----
    void setTaken(int channel, int controller, bool taken) noexcept
    {
        if (isValid(channel, controller))
            taken_[index(channel, controller)].store(taken, std::memory_order_relaxed);
    }

    void clearTaken() noexcept
    {
        for (auto& taken : taken_)
            taken.store(false, std::memory_order_relaxed);
    }

    /** Calls @p moved (channel, controller, value) for each knob that has moved
        since the last time. */
    template <typename Moved>
    void drain(Moved&& moved)
    {
        if (! anyWaiting_.exchange(false, std::memory_order_acquire))
            return;
        for (int channel = 1; channel <= kChannels; ++channel)
            for (int controller = 0; controller < kControllers; ++controller)
            {
                const int value = latest_[index(channel, controller)].exchange(kNone, std::memory_order_relaxed);
                if (value != kNone)
                    moved(channel, controller, value);
            }
    }

private:
    static constexpr int kNone = -1;

    static bool isValid(int channel, int controller) noexcept
    {
        return channel >= 1 && channel <= kChannels && controller >= 0 && controller < kControllers;
    }
    static std::size_t index(int channel, int controller) noexcept
    {
        return (std::size_t) ((channel - 1) * kControllers + controller);
    }

    std::array<std::atomic<int>, kChannels * kControllers>  latest_;
    std::array<std::atomic<bool>, kChannels * kControllers> taken_ {};
    std::atomic<bool>                                       anyWaiting_ { false };
};

} // namespace looper::engine
