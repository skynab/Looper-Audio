#include <catch2/catch_test_macros.hpp>

#include <engine/ControlCurve.h>
#include <engine/MidiCapture.h>
#include <engine/ThereminVoice.h>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace looper::engine;

namespace
{
    using Points = std::vector<ControlPoint>;

    bool near(double a, double b, double within = 1.0e-4) { return std::abs(a - b) <= within; }

    TimedMidiEvent moved(CapturedControl control, double beats, float value)
    {
        TimedMidiEvent event;
        event.beats        = beats;
        event.control      = control;
        event.controlValue = value;
        return event;
    }

    /** Cycles per second, by counting upward zero crossings. */
    double pitchOf(ThereminVoice& voice, int samples, double rate)
    {
        int   crossings = 0;
        float last      = voice.process();
        for (int i = 1; i < samples; ++i)
        {
            const float now = voice.process();
            if (last < 0.0f && now >= 0.0f)
                ++crossings;
            last = now;
        }
        return crossings * rate / samples;
    }
}

TEST_CASE("A curve holds at its ends, slopes between points, and jumps where two share a beat", "[engine][controlcurve]")
{
    const Points curve { { 1.0, 0.0f }, { 2.0, 1.0f }, { 2.0, 0.5f }, { 3.0, 0.5f } };
    REQUIRE(ControlCurve::valueAt(curve, 0.0, 9.0f) == 0.0f);
    REQUIRE(near(ControlCurve::valueAt(curve, 1.5, 9.0f), 0.5));
    REQUIRE(near(ControlCurve::valueAt(curve, 1.999, 9.0f), 0.999));
    REQUIRE(ControlCurve::valueAt(curve, 2.0, 9.0f) == 0.5f);
    REQUIRE(ControlCurve::valueAt(curve, 7.0, 9.0f) == 0.5f);
    REQUIRE(ControlCurve::valueAt({}, 1.0, 9.0f) == 9.0f);
}

TEST_CASE("Drawing changes only what was drawn over", "[engine][controlcurve]")
{
    // On an empty lane: a bend in the middle must not leave the rest bent.
    const auto bent = ControlCurve::withStroke({}, { { 1.0, 0.5f }, { 2.0, 1.0f } }, 4.0, 0.0f);
    REQUIRE(ControlCurve::valueAt(bent, 0.0, 0.0f) == 0.0f);
    REQUIRE(ControlCurve::valueAt(bent, 0.99, 0.0f) == 0.0f);
    REQUIRE(near(ControlCurve::valueAt(bent, 1.5, 0.0f), 0.75));
    REQUIRE(ControlCurve::valueAt(bent, 2.0, 0.0f) == 0.0f);
    REQUIRE(ControlCurve::valueAt(bent, 3.9, 0.0f) == 0.0f);

    // Over a slope: either side of the stroke stays on the line it was on.
    const Points slope { { 0.0, 0.0f }, { 4.0, 1.0f } };
    const auto   cut = ControlCurve::withStroke(slope, { { 1.0, 1.0f }, { 2.0, 1.0f } }, 4.0, 0.0f);
    REQUIRE(near(ControlCurve::valueAt(cut, 0.5, 0.0f), 0.125));
    REQUIRE(near(ControlCurve::valueAt(cut, 1.5, 0.0f), 1.0));
    REQUIRE(near(ControlCurve::valueAt(cut, 3.0, 0.0f), 0.75));

    for (size_t i = 1; i < cut.size(); ++i)
        REQUIRE(cut[i].beat >= cut[i - 1].beat); // playback searches them
}

TEST_CASE("Erasing everything drawn leaves no curve at all", "[engine][controlcurve]")
{
    const auto drawn = ControlCurve::withStroke({}, { { 1.0, 0.2f }, { 2.0, 0.2f } }, 4.0, 1.0f);
    REQUIRE_FALSE(drawn.empty());
    REQUIRE(ControlCurve::withStroke(drawn, { { 0.0, 1.0f }, { 4.0, 1.0f } }, 4.0, 1.0f).empty());
}

TEST_CASE("Thinning a recorded sweep keeps its shape", "[engine][controlcurve]")
{
    Points sweep;
    for (int i = 0; i <= 400; ++i)
        sweep.push_back({ i * 0.01, (float) std::sin(i * 0.01) });

    const auto thin = ControlCurve::simplify(sweep, 0.004f);
    REQUIRE(thin.size() < 40);
    for (const auto& p : sweep)
        REQUIRE(near(ControlCurve::valueAt(thin, p.beat, 0.0f), p.value, 0.0045));
}

TEST_CASE("Shortening a pattern keeps what is left of its curve", "[engine][controlcurve]")
{
    const Points slope { { 0.0, 0.0f }, { 8.0, 1.0f } };
    const auto   half = ControlCurve::trimmed(slope, 4.0, 0.0f);
    REQUIRE(near(ControlCurve::valueAt(half, 2.0, 0.0f), 0.25));
    REQUIRE(half.back().beat <= 4.0);
    REQUIRE(ControlCurve::trimmed({ { 0.0, 0.0f }, { 5.0, 0.0f }, { 6.0, 1.0f } }, 4.0, 0.0f).empty());
}

TEST_CASE("Drawing the pedal holds, joins, splits, and never stays down past the end", "[engine][controlcurve]")
{
    using Pedals = std::vector<PedalEvent>;
    auto pedals = ControlCurve::withPedal({}, 1.0, 2.0, true, 4.0);
    REQUIRE(pedals == Pedals { { 1.0, true }, { 2.0, false } });

    pedals = ControlCurve::withPedal(pedals, 2.0, 3.0, true, 4.0);
    REQUIRE(pedals == Pedals { { 1.0, true }, { 3.0, false } });

    pedals = ControlCurve::withPedal(pedals, 1.5, 2.0, false, 4.0);
    REQUIRE(pedals == Pedals { { 1.0, true }, { 1.5, false }, { 2.0, true }, { 3.0, false } });

    pedals = ControlCurve::withPedal({}, 0.0, 4.0, true, 4.0);
    REQUIRE(pedals.size() == 2);
    REQUIRE_FALSE(pedals.back().down);
    REQUIRE(pedals.back().beat < 4.0);

    REQUIRE(ControlCurve::withPedal(pedals, 0.0, 4.0, false, 4.0).empty());
}

TEST_CASE("A recorded wheel holds still until it moves", "[engine][midicapture]")
{
    // Silence from a wheel means it has not moved. Joining up its messages
    // instead would turn a quick bend at beat 3 into a slow slide from beat 0.
    const std::vector<TimedMidiEvent> events { moved(CapturedControl::Bend, 3.0, 0.5f),
                                               moved(CapturedControl::Volume, 3.1, 0.2f),
                                               moved(CapturedControl::Bend, 3.05, 1.0f),
                                               moved(CapturedControl::Bend, 3.5, 0.0f) };

    const auto bend = MidiCapture::curveFromEvents(events, CapturedControl::Bend, 4.0, 0.0f);
    REQUIRE(ControlCurve::valueAt(bend, 2.9, 0.0f) == 0.0f);
    REQUIRE(near(ControlCurve::valueAt(bend, 3.2, 0.0f), 1.0));
    REQUIRE(ControlCurve::valueAt(bend, 3.8, 0.0f) == 0.0f);

    const auto volume = MidiCapture::curveFromEvents(events, CapturedControl::Volume, 4.0, 1.0f);
    REQUIRE(ControlCurve::valueAt(volume, 3.0, 1.0f) == 1.0f);
    REQUIRE(near(ControlCurve::valueAt(volume, 3.5, 1.0f), 0.2));

    REQUIRE(MidiCapture::notesFromEvents(events, 4.0).empty());
    REQUIRE(MidiCapture::pedalsFromEvents(events, 4.0).empty());
    REQUIRE(MidiCapture::curveFromEvents({}, CapturedControl::Bend, 4.0, 0.0f).empty());
}

TEST_CASE("The theremin bends and swells within one note", "[engine][theremin]")
{
    constexpr double rate = 48000.0;
    ThereminVoice    voice;
    voice.setVibratoCents(0.0);
    voice.setBrightness(0.0);
    voice.prepare(rate);
    voice.noteOn(69, 1.0f);
    pitchOf(voice, 4800, rate);
    REQUIRE(near(pitchOf(voice, 48000, rate), 440.0, 1.5));

    voice.setBend(2.0);
    pitchOf(voice, 4800, rate);
    REQUIRE(near(pitchOf(voice, 48000, rate), 493.88, 1.5));

    voice.setBend(0.0);
    voice.setVolume(0.5);
    pitchOf(voice, 9600, rate);
    float peak = 0.0f;
    for (int i = 0; i < 4800; ++i)
        peak = std::max(peak, std::abs(voice.process()));
    REQUIRE(near(peak, ThereminVoice::kOutputLevel * std::pow(0.5, 1.66), 0.002));

    // Silenced by the volume hand, not released: it comes back by itself.
    voice.setVolume(0.0);
    for (int i = 0; i < 48000; ++i)
        voice.process();
    REQUIRE(voice.process() == 0.0f);
    voice.setVolume(1.0);
    pitchOf(voice, 9600, rate);
    REQUIRE(near(pitchOf(voice, 48000, rate), 440.0, 1.5));
}

TEST_CASE("A slow fade stays a slope, not a staircase", "[engine][midicapture]")
{
    // One step of 127 every quarter beat: too far apart to look like movement.
    std::vector<TimedMidiEvent> events;
    for (int i = 0; i <= 127; ++i)
        events.push_back(moved(CapturedControl::Volume, i * 0.25, 1.0f - (float) i / 127.0f));

    const auto fade = MidiCapture::curveFromEvents(events, CapturedControl::Volume, 32.0, 1.0f);
    REQUIRE(fade.size() < 6);
    REQUIRE(near(ControlCurve::valueAt(fade, 16.0, 1.0f), 1.0 - 64.0 / 127.0, 0.01));
}
