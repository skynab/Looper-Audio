#pragma once

#include <algorithm>
#include <utility>
#include <vector>

#include "model/Clip.h"

namespace looper::model
{
/**
    Alternative recordings of one clip.

    The clip itself always holds what is playing, so nothing that reads or edits
    a clip needs to know about takes. Its entry in the list goes stale as the
    clip is edited, and is brought up to date when another take is chosen.
*/

/** Puts the clip's present content back into its place in the list. */
inline void storeActiveTake(Clip& clip)
{
    if (clip.activeTake >= 0 && clip.activeTake < (int) clip.takes.size())
        clip.takes[(size_t) clip.activeTake] = { clip.audioFile, clip.pattern };
}

/** Plays take @p index instead. The clip keeps its own place, length and gain. */
inline bool selectTake(Clip& clip, int index)
{
    if (index < 0 || index >= (int) clip.takes.size())
        return false;

    storeActiveTake(clip);
    clip.activeTake = index;
    clip.audioFile  = clip.takes[(size_t) index].audioFile;
    clip.pattern    = clip.takes[(size_t) index].pattern;
    return true;
}

/** Adds @p takes after any the clip has, and plays the one at @p active of them.
    What a clip without takes was playing becomes its first. */
inline void addTakes(Clip& clip, std::vector<ClipTake> takes, int active)
{
    if (takes.empty())
        return;

    const bool hasContent = ! clip.audioFile.empty() || ! clip.pattern.notes.empty();
    if (clip.takes.empty() && hasContent)
    {
        clip.takes.push_back({ clip.audioFile, clip.pattern });
        clip.activeTake = 0;
    }
    storeActiveTake(clip);

    const int first = (int) clip.takes.size();
    const int last  = (int) takes.size() - 1;
    for (auto& take : takes)
        clip.takes.push_back(std::move(take));

    // Not selectTake: a clip that had nothing in it has nothing to put back.
    clip.activeTake = first + std::clamp(active, 0, last);
    clip.audioFile  = clip.takes[(size_t) clip.activeTake].audioFile;
    clip.pattern    = clip.takes[(size_t) clip.activeTake].pattern;
}

/** Forgets every take but the one playing. */
inline void dropOtherTakes(Clip& clip)
{
    clip.takes.clear();
    clip.activeTake = 0;
}

} // namespace looper::model
