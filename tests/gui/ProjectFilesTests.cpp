#include <catch2/catch_test_macros.hpp>

#include "PaneAudit.h"

#include <app/MissingFilesPanel.h>
#include <app/ProjectFiles.h>
#include <model/Serialization.h>

#include <string>
#include <vector>

using namespace looper;

namespace
{
    /** A folder of its own, gone afterwards. */
    struct Folder
    {
        juce::File root = juce::File::createTempFile("looper-files");
        Folder()  { root.createDirectory(); }
        ~Folder() { root.deleteRecursively(); }

        juce::File write(const juce::String& path, const juce::String& content = "sound") const
        {
            const auto file = root.getChildFile(path);
            file.getParentDirectory().createDirectory();
            file.replaceWithText(content);
            return file;
        }
    };

    std::string pathOf(const juce::File& file) { return file.getFullPathName().toStdString(); }

    model::Song songUsing(const std::vector<std::string>& paths)
    {
        model::Song song;
        model::addTrack(song, model::TrackType::Audio, "Audio");
        for (const auto& path : paths)
        {
            model::Clip clip;
            clip.type      = model::ClipType::Audio;
            clip.audioFile = path;
            model::addClip(song, song.tracks[0].id, clip);
        }
        return song;
    }

    std::string fileOf(const model::Song& song, size_t clip) { return song.tracks[0].clips[clip].audioFile; }

    const auto never     = [] { return false; };
    const auto keepGoing = [](int, const juce::String&) { return true; };
}

TEST_CASE("A project folder can be moved, and still finds its files", "[gui][files]")
{
    Folder     folder;
    const auto name    = juce::String::fromUTF8("My Song Files/Gro\xc3\x9f 1.wav");
    const auto inside  = folder.write("before/" + name);
    const auto outside = folder.write("library/loop.wav");
    const auto project = folder.root.getChildFile("before/song.looper");

    const auto song = songUsing({ pathOf(inside), pathOf(outside) });
    auto       saved = song;
    projectfiles::makePortable(saved, project.getParentDirectory());
    CHECK(fileOf(saved, 0) == name.toStdString()); // with / on every system
    CHECK(fileOf(saved, 1) == pathOf(outside));

    const auto text = model::serialize(saved);
    REQUIRE(project.getParentDirectory().moveFileTo(folder.root.getChildFile("after")));

    model::Song opened;
    REQUIRE(model::deserialize(text, opened));
    projectfiles::makeAbsolute(opened, folder.root.getChildFile("after"));
    CHECK(fileOf(opened, 0) == pathOf(folder.root.getChildFile("after/" + name)));
    CHECK(fileOf(opened, 1) == pathOf(outside));
    CHECK(projectfiles::missingFiles(opened).empty());
}

TEST_CASE("Missing files are listed once each, with the tracks that use them", "[gui][files]")
{
    Folder     folder;
    const auto here = pathOf(folder.write("here.wav"));
    const auto gone = pathOf(folder.root.getChildFile("gone.wav"));

    auto song = songUsing({ here, gone, gone });
    song.tracks.push_back(song.tracks[0]);
    song.tracks[1].name = "Copy";
    song.tracks[1].clips[0].audioFile = "C:\\from another system.wav";

    const auto missing = projectfiles::missingFiles(song);
    REQUIRE(missing.size() == 2);
    for (const auto& file : missing)
        CHECK(file.tracks == (file.path == gone ? std::set<std::string> { "Audio", "Copy" } : std::set<std::string> { "Copy" }));
}

TEST_CASE("Searching a folder finds files that have moved", "[gui][files]")
{
    Folder     folder;
    const auto kick = folder.write("new/deep/down/Kick.wav");
    const auto rec1 = folder.write("new/Vocals/Recording.wav");
    folder.write("new/Bass/Recording.wav");
    folder.write("new/a/Twice.wav");
    folder.write("new/b/Twice.wav");

    const std::vector<std::string> missing { "/old/kick.wav", "/old/Vocals/Recording.wav", "/old/Twice.wav", "/old/None.wav" };
    const auto moves = projectfiles::findIn(folder.root, missing, never);
    CHECK(moves == projectfiles::Moves { { missing[0], pathOf(kick) }, { missing[1], pathOf(rec1) } });

    CHECK(projectfiles::findIn(folder.root, missing, [] { return true; }).empty()); // cancelled

    auto song = songUsing(missing);
    projectfiles::applyMoves(song, moves);
    CHECK(fileOf(song, 0) == pathOf(kick));
    CHECK(fileOf(song, 3) == missing[3]);
}

TEST_CASE("Pointing out one file finds those that were with it", "[gui][files]")
{
    Folder     folder;
    const auto one   = folder.write("new/one renamed.wav");
    const auto two   = folder.write("new/two.wav");
    const auto three = folder.write("new/more/three.wav");
    folder.write("new/elsewhere.wav");

    const std::vector<std::string> missing { "/old/set/one.wav", "/old/set/two.wav", "/old/set/more/three.wav",
                                             "/other/elsewhere.wav" };
    CHECK(projectfiles::alongside(missing[0], one, missing)
          == projectfiles::Moves { { missing[0], pathOf(one) }, { missing[1], pathOf(two) }, { missing[2], pathOf(three) } });
}

TEST_CASE("Collecting copies what is elsewhere, without mixing up files of one name", "[gui][files]")
{
    Folder     folder;
    const auto project = folder.root.getChildFile("project");
    const auto into    = project.getChildFile("Song Files");
    const auto inside  = folder.write("project/already.wav");
    const auto a       = folder.write("a/Kick.wav", "from a");
    const auto b       = folder.write("b/kick.wav", "from b");
    folder.write("project/Song Files/Kick.wav", "from before");
    const auto gone    = pathOf(folder.root.getChildFile("gone.wav"));

    auto       song  = songUsing({ pathOf(inside), pathOf(a), pathOf(b), pathOf(a), gone });
    const auto moves = projectfiles::planCollection(song, project, into);
    REQUIRE(moves.size() == 2);
    REQUIRE(projectfiles::copyAll(moves, keepGoing).isEmpty());
    projectfiles::applyMoves(song, moves);

    CHECK(fileOf(song, 0) == pathOf(inside));
    CHECK(projectfiles::fileAt(fileOf(song, 1)).loadFileAsString() == "from a");
    CHECK(projectfiles::fileAt(fileOf(song, 2)).loadFileAsString() == "from b");
    CHECK(fileOf(song, 3) == fileOf(song, 1));
    CHECK(fileOf(song, 4) == gone);
    CHECK(into.getChildFile("Kick.wav").loadFileAsString() == "from before");
    CHECK(a.existsAsFile());

    CHECK(projectfiles::planCollection(song, project, into).empty()); // nothing left to do
}

TEST_CASE("Collecting leaves an SFZ instrument where its recordings are", "[gui][files]")
{
    Folder      folder;
    model::Song song;
    auto&       track = model::addTrack(song, model::TrackType::Sampler, "Strings");
    const auto  into  = folder.root.getChildFile("project/Files");

    track.samplerSettings.file = pathOf(folder.write("library/Strings.sfz"));
    CHECK(projectfiles::planCollection(song, folder.root.getChildFile("project"), into).empty());
    CHECK(projectfiles::missingFiles(song).empty());

    track.samplerSettings.file = pathOf(folder.write("library/One.wav")); // all there is to it
    CHECK(projectfiles::planCollection(song, folder.root.getChildFile("project"), into).size() == 1);
}

TEST_CASE("Collecting that is stopped leaves nothing behind", "[gui][files]")
{
    Folder     folder;
    const auto into  = folder.root.getChildFile("project/Files");
    const auto song  = songUsing({ pathOf(folder.write("a/1.wav")), pathOf(folder.write("a/2.wav")) });
    const auto moves = projectfiles::planCollection(song, folder.root.getChildFile("project"), into);
    REQUIRE(moves.size() == 2);

    CHECK(projectfiles::copyAll(moves, [](int done, const juce::String&) { return done < 1; }).isNotEmpty());
    CHECK(into.getNumberOfChildFiles(juce::File::findFiles) == 0);

    // Something else has taken a name since it was planned.
    const auto last = projectfiles::fileAt(moves.rbegin()->second);
    last.getParentDirectory().createDirectory();
    last.replaceWithText("not ours");
    CHECK(projectfiles::copyAll(moves, keepGoing).isNotEmpty());
    CHECK(last.loadFileAsString() == "not ours");
    CHECK(into.getNumberOfChildFiles(juce::File::findFiles) == 1);
}

TEST_CASE("The missing files window asks about the file that is selected", "[gui][files]")
{
    const juce::ScopedJuceInitialiser_GUI juce;

    MissingFilesPanel panel;
    paneaudit::requireWired(panel, "MissingFilesPanel");

    std::string asked;
    panel.onLocate = [&](const std::string& path)
    {
        panel.setFiles({}); // as finding it does
        asked = path;
    };
    panel.setFiles({ { "/old/one.wav", { "Vocals" } }, { "/old/two.wav", { "Bass", "Drums" } } });

    juce::TextButton* locate = nullptr;
    juce::ListBox*    list   = nullptr;
    for (auto* child : panel.getChildren())
    {
        if (auto* button = dynamic_cast<juce::TextButton*>(child); button != nullptr && button->getButtonText().startsWith("Locate"))
            locate = button;
        if (auto* box = dynamic_cast<juce::ListBox*>(child))
            list = box;
    }
    REQUIRE(locate != nullptr);
    REQUIRE(list != nullptr);

    list->selectRow(1);
    locate->onClick();
    CHECK(asked == "/old/two.wav");
    CHECK_FALSE(locate->isEnabled());
}
