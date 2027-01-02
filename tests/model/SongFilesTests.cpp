#include <catch2/catch_test_macros.hpp>

#include <model/SongFiles.h>

#include <string>
#include <vector>

using namespace looper::model;

TEST_CASE("Every file a song uses is visited", "[model][files]")
{
    Song song;
    addScene(song, "One");

    auto& audio = addTrack(song, TrackType::Audio, "Vocals");
    Clip  clip;
    clip.type      = ClipType::Audio;
    clip.audioFile = "take2";
    clip.takes     = { { "take1", {} }, { "take2", {} } };
    audio.clips    = { clip, Clip {} }; // one with no file at all
    Clip session;
    session.audioFile = "session";
    setSessionClip(song, 0, 0, session);

    auto& drums = addTrack(song, TrackType::Drum, "Drums");
    drums.drumKit.pads = { { 36, "Kick", "kick" }, { 38, "Snare", "" }, { 42, "Hat", "unused", "studio-hat" } };

    // Only a sampler's own: another kind of track may have been one before.
    addTrack(song, TrackType::Sampler, "Strings").samplerSettings.file = "strings";
    addTrack(song, TrackType::Piano, "Piano").samplerSettings.file     = "unused";

    std::vector<std::string> seen;
    forEachFile(song, [&](std::string& path, const Track& track) { seen.push_back(track.name + ":" + path); path += "!"; });
    CHECK(seen == std::vector<std::string> { "Vocals:take2", "Vocals:take1", "Vocals:take2", "Vocals:session", "Drums:kick", "Strings:strings" });
    CHECK(song.tracks[0].clips[0].takes[0].audioFile == "take1!");
    CHECK(song.tracks[1].drumKit.pads[2].samplePath == "unused");
}

TEST_CASE("Paths are understood whichever system wrote them", "[model][files]")
{
    CHECK(fileNameOf("C:\\Users\\a\\My Loop.wav") == "My Loop.wav");
    CHECK(fileNameOf("/home/a/My Loop.wav") == "My Loop.wav");
    CHECK(fileNameOf("") == "");

    CHECK(isAbsolutePath("C:\\a.wav"));
    CHECK(isAbsolutePath("/a.wav"));
    CHECK(isAbsolutePath("\\\\server\\a.wav"));
    CHECK_FALSE(isAbsolutePath("Files/a.wav"));
    CHECK_FALSE(isAbsolutePath("a.wav"));
    CHECK_FALSE(isAbsolutePath(""));
}

TEST_CASE("A missing file is matched by how much of its path agrees", "[model][files]")
{
    const std::string missing = "D:\\Music\\Song\\Vocals\\Recording.wav";

    CHECK(bestMatchFor(missing, { "/new/Drums/Recording.wav", "/new/vocals/recording.WAV" }) == 1);
    CHECK(bestMatchFor(missing, { "/anywhere/Recording.wav" }) == 0);
    CHECK(bestMatchFor(missing, { "/anywhere/Other.wav" }) == -1);
    CHECK(bestMatchFor(missing, {}) == -1);

    // Two as good as each other: a guess would be the wrong one half the time.
    CHECK(bestMatchFor(missing, { "/a/Recording.wav", "/b/Recording.wav" }) == -1);
    CHECK(bestMatchFor(missing, { "/a/Recording.wav", "/b/Recording.wav", "/c/Vocals/Recording.wav" }) == 2);
}
