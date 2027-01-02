#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>

#include "model/SongFiles.h"

namespace looper::projectfiles
{
/**
    The files a project uses, and keeping hold of them.

    In memory every path is a full one, so nothing else in the app has to care
    where the project is. In the project file, one that is beneath the project's
    own folder is written relative to it: move or copy the folder, to another
    machine even, and the project still finds them.
*/

inline juce::File fileAt(const std::string& path)
{
    const auto text = juce::String::fromUTF8(path.c_str());
    return juce::File::isAbsolutePath(text) ? juce::File(text) : juce::File();
}

inline bool exists(const std::string& path) { return fileAt(path).existsAsFile(); }

/** For saving to @p folder. */
inline void makePortable(model::Song& song, const juce::File& folder)
{
    model::forEachFile(song, [&folder](std::string& path, const model::Track&)
    {
        const auto file = fileAt(path);
        if (file != juce::File() && file.isAChildOf(folder))
            path = file.getRelativePathFrom(folder).replaceCharacter('\\', '/').toStdString();
    });
}

/** The reverse, for a song just read from @p folder. */
inline void makeAbsolute(model::Song& song, const juce::File& folder)
{
    model::forEachFile(song, [&folder](std::string& path, const model::Track&)
    {
        if (! model::isAbsolutePath(path))
            path = folder.getChildFile(juce::String::fromUTF8(path.c_str())
                                           .replaceCharacter('/', juce::File::getSeparatorChar()))
                       .getFullPathName().toStdString();
    });
}

struct MissingFile
{
    std::string           path;
    std::set<std::string> tracks; // the names of those that use it
};

inline std::vector<MissingFile> missingFiles(const model::Song& song)
{
    std::map<std::string, std::set<std::string>> users;
    model::forEachFile(song, [&users](const std::string& path, const model::Track& track)
    {
        users[path].insert(track.name.empty() ? "Untitled track" : track.name);
    });

    std::vector<MissingFile> missing;
    for (auto& [path, tracks] : users)
        if (! exists(path))
            missing.push_back({ path, std::move(tracks) });
    return missing;
}

/** Old path to new. */
using Moves = std::map<std::string, std::string>;

inline void applyMoves(model::Song& song, const Moves& moves)
{
    model::forEachFile(song, [&moves](std::string& path, const model::Track&)
    {
        if (const auto move = moves.find(path); move != moves.end())
            path = move->second;
    });
}

/** Looks for @p missing anywhere under @p folder. Can take a while, so
    @p shouldStop is asked as it goes. */
template <typename ShouldStop>
Moves findIn(const juce::File& folder, const std::vector<std::string>& missing, ShouldStop&& shouldStop)
{
    std::map<std::string, std::vector<std::string>> found; // by missing path
    std::map<juce::String, std::vector<std::string>> wanted; // by lower-case name
    for (const auto& path : missing)
        wanted[juce::String::fromUTF8(model::fileNameOf(path).c_str()).toLowerCase()].push_back(path);

    for (const auto& entry : juce::RangedDirectoryIterator(folder, true, "*", juce::File::findFiles,
                                                           juce::File::FollowSymlinks::noCycles))
    {
        if (shouldStop())
            return {};
        const auto file = entry.getFile();
        if (const auto match = wanted.find(file.getFileName().toLowerCase()); match != wanted.end())
            for (const auto& path : match->second)
                found[path].push_back(file.getFullPathName().toStdString());
    }

    Moves moves;
    for (const auto& [path, candidates] : found)
        if (const int best = model::bestMatchFor(path, candidates); best >= 0)
            moves[path] = candidates[(size_t) best];
    return moves;
}

/** Once the user has pointed out where one missing file went, the others that
    were beside it, or in folders beneath, have most likely gone with it. */
inline Moves alongside(const std::string& oldPath, const juce::File& newFile, const std::vector<std::string>& missing)
{
    Moves moves { { oldPath, newFile.getFullPathName().toStdString() } };

    auto folder = model::pathParts(oldPath);
    if (! folder.empty())
        folder.pop_back();

    for (const auto& other : missing)
    {
        const auto parts = model::pathParts(other);
        if (other == oldPath || parts.size() <= folder.size() || ! std::equal(folder.begin(), folder.end(), parts.begin()))
            continue;

        auto file = newFile.getParentDirectory();
        for (size_t i = folder.size(); i < parts.size(); ++i)
            file = file.getChildFile(juce::String::fromUTF8(parts[i].c_str()));
        if (file.existsAsFile())
            moves[other] = file.getFullPathName().toStdString();
    }
    return moves;
}

/** Which files must be copied, and where to, for all of @p song's to be beneath
    @p projectFolder. New ones go in @p into, under a name nothing else has.
    Missing ones are left out, and so are .sfz instruments. */
inline Moves planCollection(const model::Song& song, const juce::File& projectFolder, const juce::File& into)
{
    Moves                  moves;
    std::set<juce::String> taken; // lower case: "Kick.wav" and "kick.wav" can be one file
    model::forEachFile(song, [&](const std::string& path, const model::Track&)
    {
        const auto file = fileAt(path);
        if (moves.count(path) != 0 || ! file.existsAsFile() || file.isAChildOf(projectFolder))
            return;
        if (file.hasFileExtension("sfz")) // no use without the recordings beside it, which can be gigabytes
            return;

        auto target = into.getChildFile(file.getFileName());
        for (int n = 2; target.exists() || taken.count(target.getFileName().toLowerCase()) != 0; ++n)
            target = into.getChildFile(file.getFileNameWithoutExtension() + " (" + juce::String(n) + ")"
                                       + file.getFileExtension());
        taken.insert(target.getFileName().toLowerCase());
        moves[path] = target.getFullPathName().toStdString();
    });
    return moves;
}

/** Copies them. All or nothing: if one fails, or @p keepGoing (how many are done,
    the next one's name) says to stop, those already copied are deleted again.
    Returns what went wrong, or an empty string. */
template <typename KeepGoing>
juce::String copyAll(const Moves& moves, KeepGoing&& keepGoing)
{
    std::vector<juce::File> copied;
    juce::String            problem;

    for (const auto& [from, to] : moves)
    {
        const auto source = fileAt(from), target = fileAt(to);
        if (! keepGoing((int) copied.size(), source.getFileName()))
        {
            problem = "Cancelled";
            break;
        }
        // Checked again, as the plan is a moment old: nothing may be overwritten.
        if (target.exists() || ! target.getParentDirectory().createDirectory())
        {
            problem = "Could not copy " + source.getFileName();
            break;
        }
        if (! source.copyFileTo(target))
        {
            target.deleteFile(); // as much as was written, on a full disk
            problem = "Could not copy " + source.getFileName();
            break;
        }
        copied.push_back(target);
    }

    if (problem.isNotEmpty())
        for (const auto& file : copied)
            file.deleteFile();
    return problem;
}

} // namespace looper::projectfiles
