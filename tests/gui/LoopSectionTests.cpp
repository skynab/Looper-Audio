#include <catch2/catch_test_macros.hpp>

#include <app/ArrangementView.h>
#include <engine/LoopTakeFiles.h>
#include <engine/Sequencer.h>
#include <engine/Transport.h>

#include <memory>
#include <vector>

using namespace looper;

namespace
{
    juce::MouseEvent mouseAt(juce::Component& c, juce::Point<float> at, juce::Point<float> from, int modifiers)
    {
        return { juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(modifiers),
                 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &c, &c, juce::Time(), from, juce::Time(), 1, at != from };
    }

    float xForBeat(const ArrangementView& view, double beat)
    {
        const float a = 300.0f, b = 400.0f; // the mapping is a straight line past the gutter
        const double beatA = view.beatForXForTesting(a), beatB = view.beatForXForTesting(b);
        return a + (float) ((beat - beatA) * (b - a) / (beatB - beatA));
    }
}

TEST_CASE("Every pass of a loop starts with its first note, and leaves none hanging", "[gui][loop]")
{
    // A second at 120 BPM and 48kHz is two beats. The loop is beats 1 to 3, and
    // no block boundary falls on either end of it.
    constexpr int kBlock = 500;

    engine::Transport transport;
    transport.prepare(48000.0);
    transport.setTempo(120.0);
    transport.setLoopRegion(24000, 72000);
    transport.setLooping(true);
    transport.setPlaying(true);
    transport.seek(24000);

    engine::ClipSlot slot;
    slot.lengthBeats         = 8.0;
    slot.pattern.lengthBeats = 8.0;
    slot.pattern.notes       = { { 1.0, 0.5, 60, 0.8f },    // on the loop's first sample
                                 { 2.5, 3.0, 64, 0.8f } };  // still held when it wraps
    engine::Sequencer sequencer;
    sequencer.submitClips(new engine::Sequencer::ClipList { slot });

    std::vector<int64_t> downbeats;
    int                  held = 0, mostHeld = 0;
    int64_t              rendered = 0;

    while (rendered < 48000 * 4)
    {
        int done = 0;
        while (done < kBlock)
        {
            const int count = transport.samplesBeforeWrap(kBlock - done);

            engine::ProcessContext context;
            context.sampleRate = 48000.0;
            context.numSamples = count;
            context.transport  = transport.snapshot(count);

            juce::MidiBuffer midi;
            sequencer.renderBlock(midi, context);
            for (const auto metadata : midi)
            {
                const auto message = metadata.getMessage();
                if (message.isNoteOn() && message.getNoteNumber() == 60)
                    downbeats.push_back(rendered + done + metadata.samplePosition);
                if (message.getNoteNumber() == 64 && message.isNoteOnOrOff())
                    held += message.isNoteOn() ? 1 : -1;
                mostHeld = std::max(mostHeld, held);
            }

            transport.advance(count);
            done += count;
        }
        rendered += kBlock;
    }

    CHECK(downbeats == std::vector<int64_t> { 0, 48000, 96000, 144000 });
    CHECK(mostHeld == 1);
}

TEST_CASE("Shift-dragging the ruler loops a section", "[gui][arrangement][loop]")
{
    const juce::ScopedJuceInitialiser_GUI juce;

    ArrangementView  view;
    juce::Component& mouse = view; // where the mouse handlers are public
    model::Song      song;
    model::addTrack(song, model::TrackType::Instrument, "Synth");
    view.setSong(song);

    double start = -1.0, end = -1.0;
    int    calls = 0;
    bool   sought = false;
    view.onLoopSectionChanged = [&](double s, double e) { start = s; end = e; ++calls; };
    view.onSeek               = [&](double) { sought = true; };

    const int  shift = juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier;
    const auto drag  = [&](double from, double to, int modifiers)
    {
        const juce::Point<float> a { xForBeat(view, from), 5.0f }, b { xForBeat(view, to), 5.0f };
        mouse.mouseDown(mouseAt(view, a, a, modifiers));
        mouse.mouseDrag(mouseAt(view, b, a, modifiers));
        mouse.mouseUp(mouseAt(view, b, a, modifiers));
    };

    drag(4.2, 11.9, shift);
    CHECK(calls == 1);
    CHECK(start == 4.0); // snapped to the beat
    CHECK(end == 12.0);

    drag(12.1, 3.9, shift); // backwards is the same section
    CHECK(start == 4.0);
    CHECK(end == 12.0);
    CHECK_FALSE(sought);

    drag(6.0, 6.1, shift); // too short to be one
    CHECK(calls == 2);

    drag(4.0, 8.0, juce::ModifierKeys::leftButtonModifier); // still scrubs
    CHECK(calls == 2);
    CHECK(sought);
}

TEST_CASE("Right-clicking a clip asks for its menu, and doesn't move it", "[gui][arrangement]")
{
    const juce::ScopedJuceInitialiser_GUI juce;

    ArrangementView  view;
    juce::Component& mouse = view; // where the mouse handlers are public
    model::Song      song;
    const int       id = model::addTrack(song, model::TrackType::Instrument, "Synth").id;
    model::addClip(song, id, model::Clip {});
    view.setSong(song);

    int  menuTrack = -1, menuClip = -1;
    bool moved = false;
    view.onClipMenuRequested = [&](int track, int clip) { menuTrack = track; menuClip = clip; };
    view.onClipMoved         = [&](int, int, double) { moved = true; };

    const juce::Point<float> a { xForBeat(view, 2.0), 40.0f }, b { xForBeat(view, 9.0), 40.0f };
    mouse.mouseDown(mouseAt(view, a, a, juce::ModifierKeys::rightButtonModifier));
    mouse.mouseDrag(mouseAt(view, b, a, juce::ModifierKeys::rightButtonModifier));
    mouse.mouseUp(mouseAt(view, b, a, juce::ModifierKeys::rightButtonModifier));

    CHECK(menuTrack == 0);
    CHECK(menuClip == 0);
    CHECK_FALSE(moved);
}

TEST_CASE("Every take's file is the loop's length, with the sound where it was played", "[gui][takes]")
{
    // A recording whose every sample says where it is.
    constexpr int            kLength = 200000;
    juce::AudioBuffer<float> ramp(1, kLength);
    for (int i = 0; i < kLength; ++i)
        ramp.setSample(0, i, (float) (i + 1) / (float) kLength);

    const juce::TemporaryFile recording(".wav"), first(".wav"), second(".wav");
    juce::WavAudioFormat      format;
    {
        std::unique_ptr<juce::OutputStream> stream(recording.getFile().createOutputStream());
        auto writer = format.createWriterFor(stream, juce::AudioFormatWriterOptions{}
                                                         .withSampleRate(48000.0).withNumChannels(1).withBitsPerSample(24));
        REQUIRE(writer != nullptr);
        REQUIRE(writer->writeFromAudioSampleBuffer(ramp, 0, kLength));
    }

    const auto open = [&](const juce::File& file)
    {
        return std::unique_ptr<juce::AudioFormatReader>(format.createReaderFor(new juce::FileInputStream(file), true));
    };
    auto reader = open(recording.getFile());
    REQUIRE(reader != nullptr);

    constexpr int64_t kLoop  = 150000; // longer than one chunk of the copy
    const auto        passes = engine::LoopTakes::passes(60000, kLength, 0, kLoop);
    REQUIRE(passes.size() == 2);
    REQUIRE(engine::writeLoopTake(*reader, first.getFile(), passes[0], kLoop));
    REQUIRE(engine::writeLoopTake(*reader, second.getFile(), passes[1], kLoop));

    const auto check = [&](const juce::File& file, int64_t at, int recordedSample) // -1 for silence
    {
        auto take = open(file);
        REQUIRE(take != nullptr);
        CHECK(take->lengthInSamples == kLoop);
        juce::AudioBuffer<float> one(1, 1);
        take->read(&one, 0, 1, at, true, false);
        const float expected = recordedSample < 0 ? 0.0f : ramp.getSample(0, recordedSample);
        CHECK(std::abs(one.getSample(0, 0) - expected) < 1.0e-6f);
    };
    check(first.getFile(), 59999, -1);
    check(first.getFile(), 60000, 0);
    check(first.getFile(), kLoop - 1, 89999);
    check(second.getFile(), 0, 90000);
    check(second.getFile(), 70000, 160000);
    check(second.getFile(), 109999, kLength - 1);
    check(second.getFile(), 110000, -1);
}
