#pragma once

#include <string>
#include <vector>

#include "model/History.h"
#include "model/Song.h"

namespace looper
{
/** A hosted plugin's settings, and the effect slot they belong to. */
struct CapturedPluginSettings
{
    int         track = 0;
    int         slot  = 0;
    std::string state;
};

/** Writes settings changed in plugins' own windows into the document.

    The app only finds out afterwards that a plugin has changed, so this runs
    from a timer as well as before a save. A run of changes makes one undo step,
    not one each time it looks. And it never takes redo away: a plugin that keeps
    reporting changes by itself would otherwise clear it moments after an undo.

    Returns false, leaving the document alone, if there was nothing to write. */
inline bool commitPluginSettings(model::History<model::Song>& history,
                                 const std::vector<CapturedPluginSettings>& captured)
{
    static const std::string label = "Change plugin settings";

    if (captured.empty())
        return false;

    const auto write = [&captured](model::Song& song)
    {
        for (const auto& c : captured)
            song.tracks[(size_t) c.track].effectChain[(size_t) c.slot].plugin.state = c.state;
    };

    if (history.canRedo() || history.undoLabel() == label)
        write(history.mutableCurrent());
    else
        history.edit(label, write);

    return true;
}

} // namespace looper
