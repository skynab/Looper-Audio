#include <catch2/catch_test_macros.hpp>

#include <engine/RoomReverb.h>
#include <engine/ThereminVoice.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

using looper::engine::RoomResponse;
using looper::engine::RoomReverb;
using looper::engine::ThereminVoice;

namespace
{
constexpr double kPi = 3.14159265358979323846;

ThereminVoice voiceAt(double rate, double brightness, double cents)
{
    ThereminVoice voice;
    voice.setGlideMs(40.0);
    voice.setBrightness(brightness);
    voice.setVibratoHz(5.5);
    voice.setVibratoCents(cents);
    voice.prepare(rate);
    return voice;
}

std::vector<float> render(ThereminVoice& voice, int samples)
{
    std::vector<float> out;
    out.reserve((size_t) samples);
    for (int i = 0; i < samples; ++i)
        out.push_back(voice.process());
    return out;
}

double rms(const std::vector<float>& signal, size_t from, size_t to)
{
    double sum = 0.0;
    for (size_t i = from; i < to; ++i)
        sum += (double) signal[i] * (double) signal[i];
    return std::sqrt(sum / (double) (to - from));
}

double magnitudeAt(const std::vector<float>& signal, size_t from, double hz, double rate)
{
    double re = 0.0, im = 0.0;
    for (size_t i = from; i < signal.size(); ++i)
    {
        re += signal[i] * std::cos(2.0 * kPi * hz * (double) i / rate);
        im += signal[i] * std::sin(2.0 * kPi * hz * (double) i / rate);
    }
    return 2.0 * std::sqrt(re * re + im * im) / (double) (signal.size() - from);
}

/** Compares against samples rendered by the original theremin.py at 44.1kHz,
    velocity 0.8, with its output cap taken out. */
void requireMatches(const std::vector<float>& actual, const std::vector<std::pair<size_t, double>>& original)
{
    for (const auto& [index, expected] : original)
    {
        const double got = (double) actual[index] / ThereminVoice::kOutputLevel;
        INFO("sample " << index << ": original " << expected << ", port " << got);
        REQUIRE(std::abs(got - expected) < 1.0e-5);
    }
}
}

TEST_CASE("A held note matches the original theremin, sample for sample", "[engine][theremin]")
{
    // A4 at the default brightness and vibrato, through the swell of the
    // volume and the vibrato fading in.
    auto voice = voiceAt(44100.0, 0.5, 15.0);
    voice.noteOn(69, 0.8f);
    requireMatches(render(voice, 22050),
                   { { 50, 0.000473032 }, { 500, -0.08143091 }, { 3000, -0.447432176 },
                     { 9000, -0.603952267 }, { 15000, -0.348541323 }, { 22049, -0.109732385 } });
}

TEST_CASE("A glide matches the original theremin, sample for sample", "[engine][theremin]")
{
    auto voice = voiceAt(44100.0, 0.8, 0.0);
    voice.noteOn(69, 0.8f);
    render(voice, 4410);
    voice.noteOn(76, 0.8f); // A4 still held: slides up to E5
    requireMatches(render(voice, 8820),
                   { { 10, 0.735667856 }, { 400, 0.668036637 }, { 1500, 0.723601 },
                     { 4000, 0.583129893 }, { 8819, 0.537404135 } });
}

TEST_CASE("Theremin notes glide when joined and start in tune when not", "[engine][theremin]")
{
    auto voice = voiceAt(48000.0, 0.5, 0.0);
    voice.noteOn(60, 0.8f);
    render(voice, 24000);
    REQUIRE(std::abs(voice.currentFrequency() - 261.6256) < 0.01);

    // Joined: part of the way there after 20ms, arrived after half a second.
    voice.noteOn(72, 0.8f);
    render(voice, 960);
    REQUIRE(voice.currentFrequency() > 300.0);
    REQUIRE(voice.currentFrequency() < 500.0);
    render(voice, 24000);
    REQUIRE(std::abs(voice.currentFrequency() - 523.2511) < 0.01);

    // Letting the upper key go slides back to the one still held.
    voice.noteOff(72);
    render(voice, 24000);
    REQUIRE(std::abs(voice.currentFrequency() - 261.6256) < 0.01);

    // Separated: silence, then straight in at the new pitch.
    voice.noteOff(60);
    render(voice, 24000);
    REQUIRE_FALSE(voice.isSounding());
    voice.noteOn(81, 0.8f);
    render(voice, 1);
    REQUIRE(std::abs(voice.currentFrequency() - 880.0) < 0.01);
}

TEST_CASE("Theremin velocity is loudness and brightness is not", "[engine][theremin]")
{
    const auto levelOf = [](float velocity, double brightness)
    {
        auto voice = voiceAt(48000.0, brightness, 0.0);
        voice.noteOn(69, velocity);
        return rms(render(voice, 48000), 24000, 48000);
    };

    // Half the velocity is about 10dB down: half as loud, not half the signal.
    const double halfDb = 20.0 * std::log10(levelOf(0.5f, 0.5) / levelOf(1.0f, 0.5));
    REQUIRE(std::abs(halfDb + 10.0) < 0.1);

    const double brightDb = 20.0 * std::log10(levelOf(1.0f, 1.0) / levelOf(1.0f, 0.0));
    REQUIRE(std::abs(brightDb) < 0.1);
}

TEST_CASE("High theremin notes do not alias", "[engine][theremin]")
{
    // C8 with every harmonic asked for. Its sixth (25.1kHz) would fold back to
    // 22.9kHz and its seventh to 18.7kHz.
    auto voice = voiceAt(48000.0, 1.0, 0.0);
    voice.noteOn(108, 1.0f);
    const auto out = render(voice, 48000);

    const double fundamental = magnitudeAt(out, 24000, 4186.009, 48000.0);
    REQUIRE(fundamental > 0.1);
    REQUIRE(magnitudeAt(out, 24000, 48000.0 - 6.0 * 4186.009, 48000.0) < fundamental * 1.0e-3);
    REQUIRE(magnitudeAt(out, 24000, 48000.0 - 7.0 * 4186.009, 48000.0) < fundamental * 1.0e-3);
}

TEST_CASE("More held keys than the theremin remembers is harmless", "[engine][theremin]")
{
    auto voice = voiceAt(48000.0, 0.5, 15.0);
    for (int note = 30; note < 100; ++note)
        voice.noteOn(note, 0.7f);
    for (int note = 30; note < 100; ++note)
        voice.noteOff(note);
    render(voice, 24000);
    REQUIRE_FALSE(voice.isSounding());
}

TEST_CASE("The room fades by 60dB in the time asked for", "[engine][theremin][reverb]")
{
    for (double rate : { 44100.0, 96000.0 })
    {
        const double seconds = 0.8;
        auto         room    = RoomResponse::make(rate, seconds);
        RoomReverb   reverb;
        reverb.prepare();

        std::vector<float> out;
        for (int i = 0; i < (int) (1.5 * rate); ++i)
            out.push_back(reverb.process(i == 0 ? 1.0f : 0.0f, *room));

        // Nothing before the pre-delay, unit energy overall.
        const auto start = (size_t) (0.012 * rate) + RoomReverb::kBlock;
        for (size_t i = 0; i + 2 < start; ++i)
            REQUIRE(std::abs(out[i]) < 1.0e-5f);

        double energy = 0.0;
        for (float x : out)
            energy += (double) x * (double) x;
        REQUIRE(std::abs(energy - 1.0) < 0.01);

        // The slope between two windows 0.19s apart: 60 * 0.19 / 0.8 = 14.25dB.
        // Long ones, because this is noise: at 50ms the figure wanders by half
        // a dB from one room to the next. Both sit past the first half of the tail, where the crossfade from
        // bright noise to dark dips the level by a couple of dB of its own.
        const auto   window = (size_t) (0.19 * rate);
        const auto   early  = start + (size_t) (0.41 * rate);
        const auto   late   = early + (size_t) (0.19 * rate);
        const double fellDb = 20.0 * std::log10(rms(out, early, early + window) / rms(out, late, late + window));
        INFO("rate " << rate << " fell " << fellDb << " dB");
        REQUIRE(std::abs(fellDb - 14.25) < 1.0);

        REQUIRE(reverb.isIdle()); // and it stops costing anything
    }
}

TEST_CASE("The room convolves exactly, whatever the input", "[engine][theremin][reverb]")
{
    // A linear, time-invariant system: two impulses must give the sum of two
    // shifted responses. Partition bookkeeping errors all break this.
    auto       roomA = RoomResponse::make(44100.0, 0.2);
    auto       roomB = RoomResponse::make(44100.0, 0.2);
    RoomReverb one, two;
    one.prepare();
    two.prepare();

    std::vector<float> single, pair;
    for (int i = 0; i < 12000; ++i)
    {
        single.push_back(one.process(i == 0 ? 1.0f : 0.0f, *roomA));
        pair.push_back(two.process(i == 0 ? 1.0f : i == 777 ? -0.5f : 0.0f, *roomB));
    }

    for (size_t i = 777; i < pair.size(); ++i)
        REQUIRE(std::abs(pair[i] - (single[i] - 0.5f * single[i - 777])) < 1.0e-5f);
}

TEST_CASE("Changing the room mid-tail keeps the tail", "[engine][theremin][reverb]")
{
    auto       before = RoomResponse::make(44100.0, 1.0);
    auto       after  = RoomResponse::make(44100.0, 2.0);
    RoomReverb reverb;
    reverb.prepare();

    for (int i = 0; i < 20000; ++i)
        reverb.process((float) std::sin(0.06 * i), *before);

    after->adoptHistory(*before);
    std::vector<float> out;
    for (int i = 0; i < 4096; ++i)
        out.push_back(reverb.process(0.0f, *after));
    REQUIRE(rms(out, 1024, 4096) > 0.05);
}
