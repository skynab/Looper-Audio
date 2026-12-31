#include <catch2/catch_test_macros.hpp>

#include <engine/DelayEffect.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

using looper::engine::DelayEffect;

namespace
{
    constexpr double kRate  = 44100.0;
    constexpr int    kBlock = 441; // 10ms

    using Setup = std::function<void(DelayEffect&, int block)>;

    /** Runs @p audio through a fully wet delay, calling @p setUp before each block. */
    void run(juce::AudioBuffer<float>& audio, const Setup& setUp)
    {
        DelayEffect delay;
        delay.prepare(kRate, kBlock);
        delay.setEnabled(true);
        delay.setMix(1.0f);
        for (int pos = 0, block = 0; pos < audio.getNumSamples(); pos += kBlock, ++block)
        {
            setUp(delay, block);
            juce::AudioBuffer<float> view(audio.getArrayOfWritePointers(), audio.getNumChannels(), pos, kBlock);
            delay.process(view);
        }
    }

    juce::AudioBuffer<float> tone(double hz, int blocks)
    {
        juce::AudioBuffer<float> audio(2, blocks * kBlock);
        for (int i = 0; i < audio.getNumSamples(); ++i)
            for (int ch = 0; ch < 2; ++ch)
                audio.setSample(ch, i, 0.5f * (float) std::sin(juce::MathConstants<double>::twoPi * hz * i / kRate));
        return audio;
    }

    juce::AudioBuffer<float> click(int blocks)
    {
        juce::AudioBuffer<float> audio(2, blocks * kBlock);
        audio.clear();
        audio.setSample(0, 0, 1.0f);
        audio.setSample(1, 0, 1.0f);
        return audio;
    }

    float sharpestCorner(const juce::AudioBuffer<float>& audio, int from)
    {
        const float* x     = audio.getReadPointer(0);
        float        worst = 0.0f;
        for (int i = from + 1; i + 1 < audio.getNumSamples(); ++i)
            worst = std::max(worst, std::abs(x[i + 1] - 2.0f * x[i] + x[i - 1]));
        return worst;
    }

    /** Where the first echo peaks, in samples. */
    int firstEcho(const juce::AudioBuffer<float>& audio)
    {
        for (int i = 0; i < audio.getNumSamples(); ++i)
            if (std::abs(audio.getSample(0, i)) > 0.3f)
                return i;
        return -1;
    }
}

TEST_CASE("A delay left alone repeats exactly", "[engine][delay]")
{
    // What every project saved before the tone control relies on.
    auto audio = tone(330.0, 100);
    const auto dry = audio;
    run(audio, [](DelayEffect& d, int) { d.setTimeMs(100.0f); d.setFeedback(0.5f); });

    std::vector<float> line((size_t) audio.getNumSamples());
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const float echo = i >= 4410 ? line[(size_t) i - 4410] : 0.0f;
        line[(size_t) i] = dry.getSample(0, i) + 0.5f * echo;
        REQUIRE(audio.getSample(0, i) == echo);
    }
}

TEST_CASE("Moving a delay's controls does not click", "[engine][delay]")
{
    // The tone's own sharpest corner is 0.0005 at this level.
    auto audio = tone(220.0, 300);
    run(audio, [](DelayEffect& d, int block)
    {
        d.setTimeMs(200.0f + (float) ((block / 5) * 7 % 90));
        d.setFeedback(block / 9 % 2 == 0 ? 0.2f : 0.5f);
        d.setMix(block / 7 % 2 == 0 ? 1.0f : 0.4f);
        d.setPingPong(block / 40 % 2 == 1);
    });
    const float corner = sharpestCorner(audio, 40 * kBlock); // past the tone's abrupt start
    INFO("corner " << corner);
    REQUIRE(corner < 0.005f);
}

TEST_CASE("A time in beats follows the tempo", "[engine][delay]")
{
    const auto echoAt = [](float beats, double bpm)
    {
        auto audio = click(600);
        run(audio, [=](DelayEffect& d, int) { d.setTimeMs(50.0f); d.setTimeBeats(beats); d.setBpm(bpm); });
        return firstEcho(audio);
    };
    REQUIRE(echoAt(0.75f, 120.0) == 16538); // 375ms
    REQUIRE(echoAt(0.75f, 90.0) == 22050);  // 500ms
    REQUIRE(echoAt(0.0f, 90.0) == 2205);    // free
    REQUIRE(echoAt(2.0f, 20.0) == 132300);  // six seconds is too long to hold, so half of it
}

TEST_CASE("Ping-pong alternates sides and fades as usual", "[engine][delay]")
{
    auto audio = click(60);
    run(audio, [](DelayEffect& d, int) { d.setTimeMs(100.0f); d.setFeedback(0.5f); d.setPingPong(true); });

    const float expected[3][2] = { { 1.0f, 0.0f }, { 0.0f, 0.5f }, { 0.25f, 0.0f } };
    for (int echo = 0; echo < 3; ++echo)
        for (int ch = 0; ch < 2; ++ch)
            REQUIRE(std::abs(audio.getSample(ch, 4410 * (echo + 1)) - expected[echo][ch]) < 1.0e-6f);
}

TEST_CASE("Tone wears down each repeat's highs more than the last", "[engine][delay]")
{
    // A short burst, so that each echo stands alone.
    const auto echoLevels = [](double hz, float amount)
    {
        auto audio = tone(hz, 60);
        audio.clear(2205, audio.getNumSamples() - 2205);
        run(audio, [=](DelayEffect& d, int) { d.setTimeMs(100.0f); d.setFeedback(0.5f); d.setTone(amount); });
        return std::vector<float> { audio.getRMSLevel(0, 4410, 2205), audio.getRMSLevel(0, 13230, 2205) };
    };
    const auto plain = echoLevels(6000.0, 0.0f), worn = echoLevels(6000.0, 0.5f), middle = echoLevels(700.0, 0.5f);

    REQUIRE(worn[0] < 0.8f * plain[0]);
    REQUIRE(worn[1] / worn[0] < 0.6f * plain[1] / plain[0]);
    REQUIRE(middle[0] > 0.8f * plain[0]);
}

TEST_CASE("A delay stays bounded at full feedback, and works in mono", "[engine][delay]")
{
    juce::AudioBuffer<float> audio(1, 500 * kBlock);
    for (int i = 0; i < audio.getNumSamples(); ++i)
        audio.setSample(0, i, i % 97 < 48 ? 0.5f : -0.5f);
    run(audio, [](DelayEffect& d, int) { d.setTimeMs(20.0f); d.setFeedback(2.0f); d.setTone(1.0f); d.setPingPong(true); });
    const float peak = audio.getMagnitude(0, audio.getNumSamples());
    REQUIRE(std::isfinite(peak));
    REQUIRE(peak <= 11.0f); // 0.5 / (1 - 0.95), and a little for the filters
    REQUIRE(peak > 0.1f);
}
