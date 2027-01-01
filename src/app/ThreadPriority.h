#pragma once

#include <juce_core/juce_core.h>

namespace looper
{
/**
    Gives a thread that is already running the same share of the processor as
    everything else. Returns false where there is no way to do it from outside,
    which is everywhere but Windows.

    For a thread that JUCE starts itself, at a low priority nobody can choose.
    Windows runs a low priority thread only when a core has nothing better to
    do, so on a busy machine it can go several seconds without running at all.
    Linux ignores JUCE's priorities, and macOS still gives a low one a turn.

    Not juce::Thread::setPriority: that must be called by the thread itself,
    which is no use when the trouble is that the thread isn't getting to run.
*/
bool raiseToNormalPriority(juce::Thread::ThreadID thread);

} // namespace looper
