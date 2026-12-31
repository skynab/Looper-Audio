#pragma once

#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>

namespace looper
{
/**
    The decisions behind autosave, kept free of JUCE so they can be tested
    without files, clocks or a window. RecoveryStore does the actual writing.

    A snapshot is a copy of unsaved work, kept apart from the user's own
    `.looper` file. It should exist exactly when there is something to lose, so
    finding one at launch means the last session didn't end properly.
*/
enum class RecoveryAction
{
    None,
    Write, // the document has moved on from what the snapshot holds
    Clear  // nothing is unsaved any more, so there is nothing to recover
};

/** Decides, each time it is asked, what to do about the snapshot.

    Driven by the document's state rather than by hooks in save, discard, New
    and Open: all of them end with the document reading as saved, and a hook
    can be forgotten in the next one added. */
class RecoverySchedule
{
public:
    /** The most work a crash can cost, give or take the write itself. */
    static constexpr double kIntervalSeconds = 10.0;

    RecoveryAction next(unsigned long long stateId, bool unsaved, double nowSeconds) const noexcept
    {
        if (! unsaved)
            return mayExist_ ? RecoveryAction::Clear : RecoveryAction::None;

        if (holdsState_ && heldStateId_ == stateId)
            return RecoveryAction::None;

        return nowSeconds - lastAttempt_ >= kIntervalSeconds ? RecoveryAction::Write
                                                             : RecoveryAction::None;
    }

    void writeStarted(unsigned long long stateId, double nowSeconds) noexcept
    {
        mayExist_    = true;
        holdsState_  = true;
        heldStateId_ = stateId;
        lastAttempt_ = nowSeconds;
    }

    /** The write didn't reach disk: try again after the usual interval, even
        if the document hasn't changed. An earlier snapshot may still be there,
        so it still needs clearing. */
    void writeFailed() noexcept { holdsState_ = false; }

    void cleared() noexcept
    {
        mayExist_   = false;
        holdsState_ = false;
    }

private:
    bool               mayExist_    = false;
    bool               holdsState_  = false;
    unsigned long long heldStateId_ = 0;
    double             lastAttempt_ = -std::numeric_limits<double>::infinity();
};

/** A snapshot as stored: the document, and the file it belongs to. */
struct RecoverySnapshot
{
    std::string projectPath; // UTF-8; empty if the project was never saved
    std::string document;    // model::serialize's output, untouched
};

/** A small header, then the document verbatim. The length is there so that a
    file cut short is recognised as damaged instead of opening as a project
    with its last tracks missing. */
inline std::string encodeRecoverySnapshot(const RecoverySnapshot& snapshot)
{
    // A path with a line break in it (legal on Linux) would break the header.
    // Losing the path costs a Save As; losing the snapshot costs the work.
    const bool pathFits = snapshot.projectPath.find_first_of("\r\n") == std::string::npos;

    return "LOOPER-RECOVERY 1\nPROJECT " + (pathFits ? snapshot.projectPath : std::string{})
         + "\nBYTES " + std::to_string(snapshot.document.size()) + "\n" + snapshot.document;
}

inline bool decodeRecoverySnapshot(const std::string& text, RecoverySnapshot& out)
{
    size_t cursor = 0;

    auto readLine = [&](const std::string& prefix, std::string& rest)
    {
        const auto end = text.find('\n', cursor);
        if (end == std::string::npos || text.compare(cursor, prefix.size(), prefix) != 0)
            return false;

        rest   = text.substr(cursor + prefix.size(), end - cursor - prefix.size());
        cursor = end + 1;
        return true;
    };

    std::string version, path, bytes;
    if (! readLine("LOOPER-RECOVERY ", version) || version != "1"
        || ! readLine("PROJECT ", path) || ! readLine("BYTES ", bytes))
        return false;

    if (bytes.empty() || bytes.find_first_not_of("0123456789") != std::string::npos
        || std::strtoull(bytes.c_str(), nullptr, 10) != text.size() - cursor)
        return false;

    out.projectPath = path;
    out.document    = text.substr(cursor);
    return true;
}

/** Whether recovered work should Save over the project it came from.

    Not if that file was saved after the snapshot was taken: it then holds
    newer work, and one press of Save would replace it with older. The
    recovered project opens untitled instead, so Save asks where to put it. */
inline bool recoveryKeepsProjectFile(bool projectExists, std::int64_t projectModifiedMs,
                                     std::int64_t snapshotTakenMs) noexcept
{
    return ! projectExists || projectModifiedMs <= snapshotTakenMs;
}

} // namespace looper
