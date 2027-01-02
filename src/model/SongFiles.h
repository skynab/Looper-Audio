#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

#include "model/Song.h"

namespace looper::model
{
/** Calls @p visit (path, track) for every file @p song refers to: clips, their
    takes, the session grid's, drum pads, and a sampler's instrument. The path can be changed in place.
    One place to know them all, so that nothing is saved, searched for or
    collected without the rest. */
template <typename SongType, typename Visit>
void forEachFile(SongType& song, Visit&& visit)
{
    const auto visitClip = [&](auto& clip, auto& track)
    {
        if (! clip.audioFile.empty())
            visit(clip.audioFile, track);
        for (auto& take : clip.takes)
            if (! take.audioFile.empty())
                visit(take.audioFile, track);
    };

    for (auto& track : song.tracks)
    {
        for (auto& clip : track.clips)
            visitClip(clip, track);
        for (auto& slot : track.sessionSlots)
            if (slot.hasClip)
                visitClip(slot.clip, track);
        for (auto& pad : track.drumKit.pads)
            if (! pad.samplePath.empty() && pad.sound.empty()) // a built-in sound is played instead
                visit(pad.samplePath, track);
        if (track.type == TrackType::Sampler && ! track.samplerSettings.file.empty())
            visit(track.samplerSettings.file, track);
    }
}

/** The parts of a path, whichever system wrote it. */
inline std::vector<std::string> pathParts(const std::string& path)
{
    std::vector<std::string> parts;
    std::string              part;
    for (char c : path)
    {
        if (c != '/' && c != '\\')
        {
            part += c;
            continue;
        }
        if (! part.empty())
            parts.push_back(std::move(part));
        part.clear();
    }
    if (! part.empty())
        parts.push_back(std::move(part));
    return parts;
}

inline std::string fileNameOf(const std::string& path)
{
    const auto parts = pathParts(path);
    return parts.empty() ? std::string() : parts.back();
}

/** On any system: a project can have been saved on another. */
inline bool isAbsolutePath(const std::string& path)
{
    return ! path.empty()
        && (path[0] == '/' || path[0] == '\\'
            || (path.size() > 1 && path[1] == ':' && std::isalpha((unsigned char) path[0]) != 0));
}

inline bool sameIgnoringCase(const std::string& a, const std::string& b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y)
    {
        return std::tolower((unsigned char) x) == std::tolower((unsigned char) y);
    });
}

/** Which of @p candidates is the file that used to be at @p missing: the one
    whose folders agree furthest up. -1 if none has its name, or if two are as
    good as each other. Names like "Recording.wav" turn up everywhere, and the
    wrong sound is worse than none. */
inline int bestMatchFor(const std::string& missing, const std::vector<std::string>& candidates)
{
    const auto wanted = pathParts(missing);
    int        best = -1, bestAgreement = 0;
    bool       tied = false;

    for (int i = 0; i < (int) candidates.size(); ++i)
    {
        const auto parts     = pathParts(candidates[(size_t) i]);
        int        agreement = 0;
        while (agreement < (int) std::min(wanted.size(), parts.size())
               && sameIgnoringCase(wanted[wanted.size() - 1 - (size_t) agreement], parts[parts.size() - 1 - (size_t) agreement]))
            ++agreement;

        if (agreement > bestAgreement)
        {
            best          = i;
            bestAgreement = agreement;
            tied          = false;
        }
        else if (agreement == bestAgreement && agreement > 0)
        {
            tied = true;
        }
    }
    return tied ? -1 : best;
}

} // namespace looper::model
