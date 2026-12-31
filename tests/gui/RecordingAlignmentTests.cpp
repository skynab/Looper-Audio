#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

#include <juce_audio_utils/juce_audio_utils.h>

#include "app/AudioSettingsPanel.h"
#include "engine/AudioRecorder.h"

using namespace looper;

namespace
{
/** A take made through a simulated loopback. */
struct Take
{
    int64_t            start = -1;
    std::vector<float> samples;

    /** Timeline positions of every click in the take. */
    std::vector<int64_t> clicks() const
    {
        std::vector<int64_t> found;
        for (size_t i = 0; i < samples.size(); ++i)
            if (samples[i] > 0.25f)
                found.push_back(start + (int64_t) i);
        return found;
    }
};

/**
    Runs the real recorder against a player who hits exactly on each of
    @p playedAt, as they hear it: each hit arrives @p actualLatency samples
    after the playhead passed that position.
*/
Take record(int64_t playheadStart, int64_t leadIn, int64_t roundTrip, int actualLatency,
            const std::vector<int64_t>& playedAt, int blockSize = 512, int blocks = 40)
{
    juce::TimeSliceThread thread("RecordingAlignmentTests");
    thread.startThread();

    const auto file = juce::File::createTempFile(".wav");

    engine::AudioRecorder recorder;
    recorder.prepare(48000.0, 1);
    REQUIRE(recorder.arm(file, thread, leadIn, roundTrip));

    std::vector<float> input((size_t) blockSize);
    int64_t            playhead = playheadStart;

    for (int b = 0; b < blocks; ++b, playhead += blockSize)
    {
        std::fill(input.begin(), input.end(), 0.0f);
        for (const auto hit : playedAt)
        {
            const int64_t at = hit + actualLatency - playhead;
            if (at >= 0 && at < blockSize)
                input[(size_t) at] = 0.5f;
        }

        const float* channels[] { input.data() };
        recorder.process(channels, 1, blockSize, true, playhead);
    }

    recorder.disarm();
    recorder.process(nullptr, 0, blockSize, false, playhead);
    REQUIRE(recorder.isFinished());
    CHECK(recorder.droppedSampleCount() == 0);

    Take take;
    take.start = recorder.startPlayheadSamples();

    const auto captured = recorder.recordedSampleCount();
    const auto written  = recorder.finishTake();
    if (written != juce::File{})
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(written));
        REQUIRE(reader != nullptr);
        CHECK(reader->lengthInSamples == captured);

        juce::AudioBuffer<float> audio(1, (int) reader->lengthInSamples);
        reader->read(&audio, 0, audio.getNumSamples(), 0, true, false);
        take.samples.assign(audio.getReadPointer(0), audio.getReadPointer(0) + audio.getNumSamples());
        reader.reset();
        written.deleteFile();
    }

    thread.stopThread(2000);
    return take;
}

using Positions = std::vector<int64_t>;
} // namespace

TEST_CASE("A take lines up with what the player heard", "[recordingalignment]")
{
    // Block sizes either side of the latency, and a latency on no boundary.
    for (const int blockSize : { 64, 480, 512, 2048 })
    {
        INFO("block " << blockSize);
        const auto take = record(48000, 0, 1307, 1307, { 48000, 50000 }, blockSize, 8192 / blockSize);
        CHECK(take.start == 48000);
        CHECK(take.clicks() == Positions { 48000, 50000 });
    }
}

TEST_CASE("Uncorrected, a take lands late by the round trip", "[recordingalignment]")
{
    const auto take = record(48000, 0, 0, 1307, { 50000 });
    CHECK(take.clicks() == Positions { 51307 });
}

TEST_CASE("A take at the start of the timeline keeps its first note", "[recordingalignment]")
{
    const auto take = record(0, 0, 1307, 1307, { 0, 3000 });
    CHECK(take.start == 0);
    CHECK(take.clicks() == Positions { 0, 3000 });
}

TEST_CASE("After a count-in the take starts on the downbeat, mid-block or not", "[recordingalignment]")
{
    for (const int64_t leadIn : { (int64_t) 1024, (int64_t) 1000, (int64_t) 1 })
        for (const int latency : { 0, 7, 512, 1307 })
        {
            INFO("count-in " << leadIn << ", latency " << latency);
            const auto take = record(9600, leadIn, latency, latency, { 9600 + leadIn, 14000 });
            CHECK(take.start == 9600 + leadIn);
            CHECK(take.clicks() == Positions { 9600 + leadIn, 14000 });
        }
}

TEST_CASE("Recording just after the loop wrapped does not reach back across it", "[recordingalignment]")
{
    // The first input to arrive was played to the end of the loop, at a
    // position the take must not claim to start from.
    const auto take = record(10, 0, 1307, 1307, { -500, 200 });
    CHECK(take.start == 10);
    CHECK(take.clicks() == Positions { 200 });
}

TEST_CASE("A negative correction places the take later without losing any", "[recordingalignment]")
{
    const auto take = record(1000, 0, -240, 0, { 1000 });
    CHECK(take.start == 1240);
    CHECK(take.clicks() == Positions { 1240 });
}

TEST_CASE("A take shorter than the round trip is empty, not a stray file", "[recordingalignment]")
{
    const auto take = record(0, 0, 4096, 4096, { 0 }, 512, 4);
    CHECK(take.samples.empty());
}

TEST_CASE("The recording offset row fits and says what the device reports", "[recordingalignment]")
{
    juce::ScopedJuceInitialiser_GUI gui;

    RecordingOffsetRow row;
    row.setSize(476, 52);

    for (auto* child : row.getChildren())
    {
        CHECK_FALSE(child->getBounds().isEmpty());
        CHECK(row.getLocalBounds().contains(child->getBounds()));
    }

    row.showReported(480, 960, 48000.0);
    CHECK(row.readout.getText().contains("10.0 ms in"));
    CHECK(row.readout.getText().contains("20.0 ms out"));

    row.showReported(0, 0, 0.0);
    CHECK(row.readout.getText().contains("No audio device"));
}
