#pragma once

#include <atomic>
#include <memory>

namespace looper::rt
{
/**
    Hands the newest version of something from the message thread to the audio
    thread, where only the newest matters.

    A queue is the wrong shape for that. One that nobody is emptying, because the
    track is silent or there is no audio device, fills up, and then it is the
    newest version that has nowhere to go. Here a new one takes the place of any
    still waiting, so there is always room and what waits is always the latest.

    Neither side locks, and the audio thread neither allocates nor frees.
*/
template <typename T>
class LatestHandoff
{
public:
    LatestHandoff() = default;
    ~LatestHandoff() { delete waiting_.load(std::memory_order_acquire); }

    LatestHandoff(const LatestHandoff&) = delete;
    LatestHandoff& operator=(const LatestHandoff&) = delete;

    /** Message thread. Returns the one this replaced, if it was never taken:
        the audio thread has not seen it, and never will. */
    std::unique_ptr<T> submit(std::unique_ptr<T> next) noexcept
    {
        return std::unique_ptr<T>(waiting_.exchange(next.release(), std::memory_order_acq_rel));
    }

    /** Audio thread. The newest submitted since last time, now the caller's to
        give back, or nullptr. */
    T* take() noexcept
    {
        // Looked at first, so a block with nothing new writes nothing shared.
        return waiting_.load(std::memory_order_relaxed) == nullptr
                   ? nullptr : waiting_.exchange(nullptr, std::memory_order_acq_rel);
    }

private:
    std::atomic<T*> waiting_ { nullptr };
};

} // namespace looper::rt
