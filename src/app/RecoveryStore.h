#pragma once

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <juce_events/juce_events.h>

#include "RecoverySnapshot.h"

namespace looper
{
/**
    Keeps this session's recovery snapshot on disk, and finds those that
    earlier sessions left behind.

    **Every session has its own file and its own lock.** The app allows several
    copies to run at once, so a snapshot existing doesn't mean its session
    crashed: it may be open in the next window. The operating system drops a
    lock when its process ends, however it ends, so a snapshot whose lock can
    be taken is one nobody is using.

    **Writes happen on a background thread**, one at a time and in order. A
    write goes to a temporary file that then replaces the old snapshot, so a
    crash during one leaves the previous snapshot intact.
*/
class RecoveryStore
{
public:
    /** A snapshot from a session that is gone. Holding this holds its lock, so
        a second copy of the app launched meanwhile doesn't offer it too. */
    struct Orphan
    {
        juce::File                              file;
        juce::Time                              taken;
        RecoverySnapshot                        snapshot;
        std::shared_ptr<juce::InterProcessLock> lock;
    };

    explicit RecoveryStore(juce::File folder)
        : folder_(std::move(folder)),
          file_(folder_.getChildFile(juce::Uuid().toString() + kExtension))
    {
    }

    ~RecoveryStore() { flush(); }

    /** Replaces this session's snapshot. @p onDone is called on the message
        thread with whether it reached disk. */
    void write(const RecoverySnapshot& snapshot, std::function<void(bool)> onDone = {})
    {
        // Locked before the file exists, so there is no moment at which
        // another copy could mistake it for an orphan.
        if (lock_ == nullptr)
        {
            lock_ = std::make_shared<juce::InterProcessLock>(lockName(file_));
            lock_->enter(0);
        }

        writer_.addJob([file = file_, text = encodeRecoverySnapshot(snapshot), onDone]
        {
            const bool ok = file.getParentDirectory().createDirectory().wasOk()
                         && file.replaceWithData(text.data(), text.size());
            if (onDone)
                juce::MessageManager::callAsync([onDone, ok] { onDone(ok); });
        });
    }

    /** Removes this session's snapshot. Queued behind any write in progress,
        so a late write can't bring it back. */
    void clear()
    {
        writer_.addJob([file = file_] { file.deleteFile(); });
    }

    /** Waits for everything queued to reach disk. */
    void flush()
    {
        while (writer_.getNumJobs() > 0)
            juce::Thread::sleep(1);
    }

    /** Snapshots left by sessions that never finished, newest first. A damaged
        one is skipped and left where it is. */
    std::vector<Orphan> findOrphans() const
    {
        std::vector<Orphan> orphans;

        for (const auto& file : folder_.findChildFiles(juce::File::findFiles, false,
                                                       juce::String("*") + kExtension))
        {
            // POSIX locks are per process, so this session could "take" its own.
            if (file == file_)
                continue;

            auto lock = std::make_shared<juce::InterProcessLock>(lockName(file));
            if (! lock->enter(0))
                continue; // open in another copy of the app

            juce::MemoryBlock data;
            Orphan            orphan { file, file.getLastModificationTime(), {}, lock };

            if (file.loadFileAsData(data)
                && decodeRecoverySnapshot(std::string(static_cast<const char*>(data.getData()), data.getSize()),
                                          orphan.snapshot))
                orphans.push_back(std::move(orphan));
            else
                juce::Logger::writeToLog("Recovery: could not read " + file.getFullPathName());
        }

        std::sort(orphans.begin(), orphans.end(),
                  [](const Orphan& a, const Orphan& b) { return a.taken > b.taken; });
        return orphans;
    }

private:
    static constexpr const char* kExtension = ".looper-recovery";

    static juce::String lockName(const juce::File& file)
    {
        return "Looper-Audio-Recovery-" + file.getFileNameWithoutExtension();
    }

    juce::File                              folder_;
    juce::File                              file_;
    std::shared_ptr<juce::InterProcessLock> lock_;
    juce::ThreadPool                        writer_ { 1 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RecoveryStore)
};

} // namespace looper
