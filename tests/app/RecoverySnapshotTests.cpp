#include <catch2/catch_test_macros.hpp>

#include <app/RecoverySnapshot.h>

using namespace looper;

namespace
{
constexpr double kInterval = RecoverySchedule::kIntervalSeconds;
}

TEST_CASE("Autosave leaves a saved document alone", "[recovery]")
{
    RecoverySchedule schedule;
    REQUIRE(schedule.next(1, false, 0.0) == RecoveryAction::None);
    REQUIRE(schedule.next(1, false, 1000.0) == RecoveryAction::None);
}

TEST_CASE("Autosave writes the first unsaved edit at once, then at intervals", "[recovery]")
{
    RecoverySchedule schedule;
    REQUIRE(schedule.next(2, true, 5.0) == RecoveryAction::Write);
    schedule.writeStarted(2, 5.0);

    // A drag moves the state id many times a second.
    REQUIRE(schedule.next(3, true, 5.1) == RecoveryAction::None);
    REQUIRE(schedule.next(9, true, 5.0 + kInterval) == RecoveryAction::Write);
}

TEST_CASE("Autosave does not rewrite an unchanged document", "[recovery]")
{
    RecoverySchedule schedule;
    schedule.writeStarted(2, 0.0);
    REQUIRE(schedule.next(2, true, 100.0 * kInterval) == RecoveryAction::None);

    // Undoing to an older state that is still unsaved is a change.
    REQUIRE(schedule.next(1, true, 100.0 * kInterval) == RecoveryAction::Write);
}

TEST_CASE("Autosave clears its snapshot once nothing is unsaved", "[recovery]")
{
    RecoverySchedule schedule;
    schedule.writeStarted(2, 0.0);

    // At once: a snapshot outliving the save would be offered after a crash.
    REQUIRE(schedule.next(2, false, 0.1) == RecoveryAction::Clear);
    schedule.cleared();
    REQUIRE(schedule.next(2, false, 0.2) == RecoveryAction::None);

    // Undoing past the save brings back a state written before. Its snapshot
    // is gone, so it has to be written again.
    REQUIRE(schedule.next(2, true, kInterval) == RecoveryAction::Write);
}

TEST_CASE("Autosave retries a failed write, and still clears after one", "[recovery]")
{
    RecoverySchedule schedule;
    schedule.writeStarted(2, 0.0);
    schedule.writeFailed();

    REQUIRE(schedule.next(2, true, 0.1) == RecoveryAction::None); // not 30 times a second
    REQUIRE(schedule.next(2, true, kInterval) == RecoveryAction::Write);
    REQUIRE(schedule.next(2, false, 0.1) == RecoveryAction::Clear);
}

TEST_CASE("A recovery snapshot survives being written and read", "[recovery]")
{
    RecoverySnapshot in, out;
    in.projectPath = "C:/M\xc3\xbasica/My song.looper";
    in.document    = "LOOPER 52\nPROJECT not a header\n\nlast line without a break";

    REQUIRE(decodeRecoverySnapshot(encodeRecoverySnapshot(in), out));
    REQUIRE(out.projectPath == in.projectPath);
    REQUIRE(out.document == in.document);

    in.projectPath.clear();
    REQUIRE(decodeRecoverySnapshot(encodeRecoverySnapshot(in), out));
    REQUIRE(out.projectPath.empty());

    // The path is given up rather than the work.
    in.projectPath = "/home/a\nb.looper";
    REQUIRE(decodeRecoverySnapshot(encodeRecoverySnapshot(in), out));
    REQUIRE(out.projectPath.empty());
    REQUIRE(out.document == in.document);
}

TEST_CASE("A damaged recovery snapshot is refused, wherever it was cut", "[recovery]")
{
    RecoverySnapshot in, out;
    in.projectPath = "song.looper";
    in.document    = "some document\n";
    const auto text = encodeRecoverySnapshot(in);

    for (size_t length = 0; length < text.size(); ++length)
        REQUIRE_FALSE(decodeRecoverySnapshot(text.substr(0, length), out));

    REQUIRE_FALSE(decodeRecoverySnapshot(text + "x", out));
    REQUIRE_FALSE(decodeRecoverySnapshot("LOOPER-RECOVERY 2\nPROJECT \nBYTES 0\n", out));
    REQUIRE_FALSE(decodeRecoverySnapshot("LOOPER-RECOVERY 1\nPROJECT \nBYTES -1\n", out));
}

TEST_CASE("Recovered work never saves over a newer project file", "[recovery]")
{
    REQUIRE(recoveryKeepsProjectFile(true, 1000, 2000));
    REQUIRE_FALSE(recoveryKeepsProjectFile(true, 3000, 2000));
    REQUIRE(recoveryKeepsProjectFile(false, 0, 2000)); // moved or deleted: nothing to overwrite
}
