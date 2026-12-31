#include <catch2/catch_test_macros.hpp>

#include "app/RecoveryStore.h"
#include "model/Serialization.h"

using namespace looper;

namespace
{
struct TempFolder
{
    juce::File folder = juce::File::createTempFile("recovery");
    ~TempFolder() { folder.deleteRecursively(); }
    int count() const { return folder.getNumberOfChildFiles(juce::File::findFiles); }
};
}

TEST_CASE("A snapshot left behind is found, and opens as the same song", "[recovery]")
{
    TempFolder  temp;
    model::Song song;
    song.bpm = 93.0;
    model::addTrack(song, model::TrackType::Instrument, "Lead");

    {
        RecoveryStore crashed(temp.folder);
        crashed.write({ "song.looper", model::serialize(song) });
    } // gone without clearing, as a crash would leave it

    RecoveryStore next(temp.folder);
    const auto    orphans = next.findOrphans();
    REQUIRE(orphans.size() == 1);
    REQUIRE(orphans[0].snapshot.projectPath == "song.looper");

    model::Song restored;
    REQUIRE(model::deserialize(orphans[0].snapshot.document, restored));
    REQUIRE(model::serialize(restored) == model::serialize(song));
}

TEST_CASE("Clearing a snapshot beats the writes queued before it", "[recovery]")
{
    TempFolder    temp;
    RecoveryStore store(temp.folder);
    for (int i = 0; i < 20; ++i)
        store.write({ {}, std::string(10000, 'x') });
    store.clear();
    store.flush();
    REQUIRE(temp.count() == 0);
}

TEST_CASE("A session never offers its own snapshot, and skips damaged ones", "[recovery]")
{
    TempFolder    temp;
    RecoveryStore store(temp.folder);
    store.write({ {}, "mine" });
    store.flush();
    REQUIRE(temp.count() == 1);
    REQUIRE(temp.folder.getChildFile("bad.looper-recovery").replaceWithText("LOOPER-RECOV"));
    REQUIRE(store.findOrphans().empty());
}

#if JUCE_WINDOWS // elsewhere a lock doesn't exclude its own process, so one test can't show this
TEST_CASE("A snapshot in use by a running session is not offered", "[recovery]")
{
    TempFolder temp;
    RecoveryStore looking(temp.folder);
    {
        RecoveryStore running(temp.folder);
        running.write({ {}, "theirs" });
        running.flush();
        REQUIRE(looking.findOrphans().empty());
    }
    REQUIRE(looking.findOrphans().size() == 1);
}
#endif
