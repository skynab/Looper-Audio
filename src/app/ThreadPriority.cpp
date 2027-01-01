#include "app/ThreadPriority.h"

#if JUCE_WINDOWS
 #include <windows.h>
#endif

namespace looper
{
bool raiseToNormalPriority([[maybe_unused]] juce::Thread::ThreadID thread)
{
   #if JUCE_WINDOWS
    // JUCE's ThreadID is the Windows thread id, kept in a pointer.
    const auto handle = OpenThread(THREAD_SET_INFORMATION, FALSE,
                                   (DWORD) (juce::pointer_sized_uint) thread);
    if (handle == nullptr)
        return false;

    const bool raised = SetThreadPriority(handle, THREAD_PRIORITY_NORMAL) != FALSE;
    CloseHandle(handle);
    return raised;
   #else
    return false;
   #endif
}

} // namespace looper
